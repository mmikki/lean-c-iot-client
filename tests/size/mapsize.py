"""What a GNU ld map file kept, per part of the client: flash and static RAM.

    python3 tests/size/mapsize.py build/m4-tls12/iotc-size.map [--json] [--check]

--check fails (exit 1) when MEM-2's two lines are over their budgets.

Flash is code, constants and initialised data; static RAM is initialised
and zeroed data, the client's state and Mbed TLS's pool among it. The stack
is not in the map. From the spike's size/mapsize.py.
"""
import json
import re
import sys
from collections import defaultdict

CORE = "core (src/core, profiles)"
TLS = "TLS transport, identity, pool"
TOKEN = "token bridge (p11.c, PSA driver)"
LOG = "compact log writer (the PAL's)"
REG = "registration module (src/reg)"
SIMPLE = "simple configuration model (src/cfg_simple)"
RECON = "reconciled configuration model (src/recon)"
JSON = "JSON writer and reader (src/json)"
HEALTH = "health report (src/health)"
MODEM = "its part about the modem (modem.c)"
HEALTH_STATE = "its state (size_health.c)"
REG_STATE = "state, a section, a domain (size_re*.c)"
GROUPS = [
    # (archive, object or None for any, group)
    ("libiotc.a", ("transport_tls.c.obj", "identity.c.obj", "pool.c.obj"), TLS),
    ("libiotc.a", None, CORE),
    ("libiotc_p11.a", ("pool_watch.c.obj",), TLS),
    ("libiotc_p11.a", None, TOKEN),
    ("libiotc_log_compact.a", None, LOG),
    ("libcoremqtt.a", None, "coreMQTT 5.0.2"),
    ("libmbedtls.a", None, "Mbed TLS: TLS"),
    ("libmbedx509.a", None, "Mbed TLS: X.509"),
    ("libtfpsacrypto.a", None, "Mbed TLS: TF-PSA-Crypto"),
    ("libiotc_reg.a", None, REG),
    ("libiotc_cfg_simple.a", None, SIMPLE),
    ("libiotc_recon.a", None, RECON),
    ("libiotc_json.a", None, JSON),
    ("libiotc_health.a", ("modem.c.obj",), MODEM),
    ("libiotc_health.a", None, HEALTH),
    ("libcorejson.a", None, "coreJSON"),
]
OURS = {CORE, TLS, TOKEN, LOG, "coreMQTT 5.0.2"}
MBEDTLS = {"Mbed TLS: TLS", "Mbed TLS: X.509", "Mbed TLS: TF-PSA-Crypto"}
STATE = "the application's iotc_t (size_main.c)"
REGISTRATION = {REG, SIMPLE, RECON, JSON, "coreJSON", REG_STATE}

# MEM-2's budgets (decided by the owner on 2026-12-22): 32 KiB for the
# core, coreMQTT and PAL, 96 KiB for all of the client. The size program's
# PAL is stubs, so the FreeRTOS PAL's measured code (scripts/memory.sh
# firmware, which fails once it is more than this figure) is added to both
# lines until a device's can be measured.
PAL_FLASH = 2232   # with the health report's calls, 102 B, which a product without it hasn't
CORE_BUDGET = 32 * 1024
ALL_BUDGET = 96 * 1024


def group_of(obj: str) -> str:
    for archive, members, name in GROUPS:
        m = re.search(r"(?:^|/)" + re.escape(archive) + r"\((.*)\)$", obj)
        if m and (members is None or m.group(1) in members):
            return name
    if re.search(r"lib(c|c_nano|g|g_nano|gcc|nosys|m)\.a\(", obj) or "crt" in obj:
        return "C library, start-up"
    if "size_reg.c.obj" in obj or "size_recon.c.obj" in obj:
        return REG_STATE
    if "size_health.c.obj" in obj:
        return HEALTH_STATE
    if "size_main.c.obj" in obj:
        return STATE
    return "other"


def entries(path: str) -> list[list]:
    """[section, address, size, object, size before merging or None] for
    each input section the linker kept."""
    lines = open(path).read().split("\n")
    start = next(i for i, line in enumerate(lines) if line.startswith("Linker script and memory map"))
    out: list[list] = []
    section = None
    for line in lines[start:]:
        before = re.match(r"^\s+0x([0-9a-f]+) \(size before relaxing\)", line)
        if before and out:
            out[-1][4] = int(before.group(1), 16)
            continue
        one = re.match(r"^ (\.\S+|COMMON)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)", line)
        if one:
            name, addr, size, obj = one.groups()
        else:
            alone = re.match(r"^ (\.\S+|COMMON)\s*$", line)
            if alone:
                section = alone.group(1)
                continue
            cont = re.match(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)", line)
            if not (cont and section):
                section = None
                continue
            name, (addr, size, obj) = section, cont.groups()
            section = None
        out.append([name, int(addr, 16), int(size, 16), obj, None])
    return out


def parse(path: str) -> dict:
    """Flash and RAM per group. The linker merges equal string constants
    (.rodata.*.str*) into the first object's section: the merged size is
    shared out in proportion to each object's size before merging."""
    sizes: dict = defaultdict(lambda: {"flash": 0, "ram": 0})
    kept = [e for e in entries(path)
            if e[1] and not e[0].startswith((".debug", ".comment", ".ARM.attr"))]
    merged = [e for e in kept if ".str" in e[0] and e[0].startswith(".rodata")]
    merged_size = sum(e[2] for e in merged)
    merged_before = sum(e[4] if e[4] is not None else e[2] for e in merged) or 1
    for name, _, size, obj, before in kept:
        if name.startswith(".rodata") and ".str" in name:
            size = (before if before is not None else size) * merged_size / merged_before
        if size == 0:
            continue
        group = group_of(obj)
        if name.startswith((".bss", "COMMON")):
            sizes[group]["ram"] += size
        elif name.startswith(".data"):
            sizes[group]["ram"] += size
            sizes[group]["flash"] += size
        else:
            sizes[group]["flash"] += size
    return {g: {k: round(v) for k, v in d.items()} for g, d in sizes.items()}


def main() -> None:
    sizes = parse(sys.argv[1])
    if "--json" in sys.argv:
        print(json.dumps(sizes))
        return
    order = [name for _, _, name in GROUPS] + [STATE, REG_STATE, HEALTH_STATE, "C library, start-up", "other"]
    print(f"  {'':50} {'flash':>7} {'RAM':>7}")
    for name in dict.fromkeys(order):
        if name in sizes:
            print(f"  {name:50} {sizes[name]['flash']:7} {sizes[name]['ram']:7}")
    over = []
    registering = bool({REG, SIMPLE, RECON} & sizes.keys())
    health = {HEALTH, MODEM, HEALTH_STATE} | (set() if registering else {JSON})   # the writer's, once
    for label, members, pal, budget in (
            ("core, coreMQTT and PAL (MEM-2: 32 KiB)", OURS, PAL_FLASH, CORE_BUDGET),
            ("Mbed TLS", MBEDTLS, 0, None),
            ("all of the client (MEM-2: 96 KiB)", OURS | MBEDTLS | {STATE}, PAL_FLASH, ALL_BUDGET),
            ("the health report, beside MEM-2 (HLT-1)", health, 0, None),
            ("registration and its model, beside MEM-2 (REG-1)", REGISTRATION, 0, None)):
        if (label.startswith("registration") and not registering) or (label.startswith("the health") and HEALTH not in sizes):
            continue
        flash = sum(sizes[g]["flash"] for g in members if g in sizes) + pal
        ram = sum(sizes[g]["ram"] for g in members if g in sizes)
        print(f"  {label:50} {flash:7} {ram:7}")
        if budget is not None and flash > budget:
            over.append(f"{label}: {flash} B, {flash - budget} B over")
    print(f"  (the PAL's {PAL_FLASH} B, the FreeRTOS PAL's as measured, counted in MEM-2's lines)")
    if "--check" in sys.argv and over:
        print("over MEM-2's budget: " + "; ".join(over))
        sys.exit(1)

if __name__ == "__main__":
    main()
