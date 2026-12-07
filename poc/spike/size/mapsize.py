"""What a GNU ld map file kept, per library: flash and static RAM.

    python3 size/mapsize.py build/m4-trim/spike-size.map [--json]
    python3 size/mapsize.py build/fw-trim/spike-fw.map     # the firmware

In the firmware's map, FreeRTOS-Plus-TCP's static RAM is the network
stack's static part (MEM-6); its dynamic part is logged (fw.network_stack).

Flash is code, constants and initialised data; static RAM is initialised
and zeroed data. The heap and the stack are not in the map: the tests
measure Mbed TLS's heap (src/heap.c).
"""
import json
import re
import sys
from collections import defaultdict

GROUPS = [
    ("libspike_core.a", "core: state machine (client.c, mqtt_conn.c)"),
    ("libspike_tls.a", "core: TLS transport, identity"),
    ("libspike_token.a", "core: token bridge (p11.c, driver)"),
    ("libcoremqtt.a", "coreMQTT 5.0.2"),
    ("libbackoff.a", "backoffAlgorithm 1.4.2"),
    ("libmbedtls.a", "Mbed TLS: TLS"),
    ("libmbedx509.a", "Mbed TLS: X.509"),
    ("libtfpsacrypto.a", "Mbed TLS: TF-PSA-Crypto"),
    ("libfreertos_tcp.a", "FreeRTOS-Plus-TCP (firmware)"),
    ("libfreertos.a", "FreeRTOS kernel (firmware)"),
]
OURS = {"core: state machine (client.c, mqtt_conn.c)", "core: TLS transport, identity",
        "core: token bridge (p11.c, driver)", "coreMQTT 5.0.2", "backoffAlgorithm 1.4.2"}
MBEDTLS = {"Mbed TLS: TLS", "Mbed TLS: X.509", "Mbed TLS: TF-PSA-Crypto"}


def group_of(obj: str) -> str:
    for archive, name in GROUPS:
        if f"/{archive}(" in obj or obj.startswith(f"{archive}("):
            return name
    if re.search(r"lib(c|c_nano|g|g_nano|gcc|nosys|m)\.a\(", obj) or "crt" in obj:
        return "C library, start-up"
    if "fw_main.c.obj" in obj:
        return "firmware: client_t, task stacks, blob parsing"
    if "main.c.obj" in obj:
        return "client state (client_t, static in main.c)"
    return "stubs (the platform's; not the client)"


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
    order = [name for _, name in GROUPS] + ["client state (client_t, static in main.c)",
                                            "firmware: client_t, task stacks, blob parsing",
                                            "C library, start-up", "stubs (the platform's; not the client)"]
    print(f"  {'':44} {'flash':>7} {'RAM':>7}")
    for name in order:
        if name in sizes:
            print(f"  {name:44} {sizes[name]['flash']:7} {sizes[name]['ram']:7}")
    for label, members in (("core, coreMQTT, backoff (MEM-2: 24 KiB)", OURS),
                           ("client state", {"client state (client_t, static in main.c)"}),
                           ("Mbed TLS", MBEDTLS),
                           ("all of the client (MEM-2: 96 KiB)",
                            OURS | MBEDTLS | {"client state (client_t, static in main.c)"})):
        flash = sum(sizes.get(m, {}).get("flash", 0) for m in members)
        ram = sum(sizes.get(m, {}).get("ram", 0) for m in members)
        print(f"  {label:44} {flash:7} {ram:7}")


if __name__ == "__main__":
    main()
