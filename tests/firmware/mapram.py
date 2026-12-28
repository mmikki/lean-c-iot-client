"""The reference firmware's flash and static RAM per part, from its linker
map (api-design.md, section 17, 7e), with tests/size/mapsize.py's reading
of the map.

    python3 tests/firmware/mapram.py build/fw-measure/iotc_ref.map [--json]

The application's object holds the client's iotc_t, its iotc_reg_t, its
iotc_health_t and the tasks' static stacks; FreeRTOS's holds its heap, configTOTAL_HEAP_SIZE,
where the network stack takes its buffers, sockets and IP task.
"""
import importlib.util
import json
import re
import sys
from pathlib import Path

spec = importlib.util.spec_from_file_location("mapsize", Path(__file__).parents[1] / "size" / "mapsize.py")
mapsize = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mapsize)

CLIENT = "client: core, TLS transport, identity, coreMQTT, log"
POOL = "Mbed TLS's pool (IOTC_TLS_POOL)"
MBEDTLS = "Mbed TLS"
REG = "registration module, JSON"
HEALTH = "health report"
PAL = "FreeRTOS PAL"
TOKEN = "software token, areas"
APP = "application: iotc_t, iotc_reg_t, iotc_health_t, stacks"
KERNEL = "FreeRTOS: kernel, heap"
TCP = "FreeRTOS-Plus-TCP (static)"
BOARD = "board, test entropy"
LIBC = "C library, start-up"
GROUPS = [
    # (archive, object or None for any, group)
    ("libiotc.a", ("pool.c.obj",), POOL),
    ("libiotc.a", None, CLIENT),
    ("libcoremqtt.a", None, CLIENT),
    ("libiotc_p11.a", None, CLIENT),
    ("libiotc_log_compact.a", None, CLIENT),
    ("libmbedtls.a", None, MBEDTLS),
    ("libmbedx509.a", None, MBEDTLS),
    ("libtfpsacrypto.a", None, MBEDTLS),
    ("libiotc_reg.a", None, REG),
    ("libiotc_json.a", None, REG),
    ("libiotc_health.a", None, HEALTH),
    ("libiotc_health_recon.a", None, HEALTH),
    ("libcorejson.a", None, REG),
    ("libiotc_pal_freertos.a", None, PAL),
    ("libiotc_pal_freertos_mbedtls.a", None, PAL),
    ("libiotc_token.a", None, TOKEN),
    ("libarea.a", None, TOKEN),
    ("libfreertos.a", None, KERNEL),
    ("libfreertos_tcp.a", None, TCP),
    ("libboard.a", None, BOARD),
    ("libboard_net.a", None, BOARD),
    ("libtest_entropy.a", None, BOARD),
]
ORDER = [CLIENT, POOL, MBEDTLS, REG, HEALTH, PAL, TOKEN, APP, KERNEL, TCP, BOARD, LIBC, "other"]


def group_of(obj: str) -> str:
    for archive, members, name in GROUPS:
        m = re.search(r"(?:^|/)" + re.escape(archive) + r"\((.*)\)$", obj)
        if m and (members is None or m.group(1) in members):
            return name
    if re.search(r"lib(c|c_nano|g|g_nano|gcc|nosys|m)\.a\(", obj) or "crt" in obj:
        return LIBC
    if obj.endswith("iotc_ref_fw.c.obj"):
        return APP
    return "other"


def parse(path: str) -> dict:
    mapsize.group_of = group_of
    return mapsize.parse(path)


def main() -> None:
    sizes = parse(sys.argv[1])
    if "--json" in sys.argv:
        print(json.dumps(sizes))
        return
    print(f"  {'':50} {'flash':>7} {'RAM':>7}")
    for name in ORDER:
        if name in sizes:
            print(f"  {name:50} {sizes[name]['flash']:7} {sizes[name]['ram']:7}")


if __name__ == "__main__":
    main()
