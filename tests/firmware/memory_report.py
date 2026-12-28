"""The device's figures (api-design.md, section 17, 7e), from what
test_memory.py measured in QEMU and the measurement firmware's map:

    python3 tests/firmware/memory_report.py build/fw-memory.json build/fw-measure/iotc_ref.map

- MEM-1: the client's RAM: its static data, its iotc_t and the PAL's
  iotc_pal_t, Mbed TLS's pool at its peak with the blocks' headers, and
  the client task's stack at its deepest. The software token's own RAM is
  left out: it stands in for a secure element. Beside it, the same with
  the pool as built (IOTC_TLS_POOL), which must be within the budget.
- MEM-6: the network stack: Plus-TCP's static data and FreeRTOS's heap at
  its peak, which holds Plus-TCP's tasks, buffers and sockets (and a few
  hundred bytes of the PAL's and the application's mutexes).
- MEM-4: the pool and the heap after the reconnects, against the second
  connection.
"""
import importlib.util
import json
import sys
from pathlib import Path

spec = importlib.util.spec_from_file_location("mapram", Path(__file__).parent / "mapram.py")
mapram = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mapram)

KIB = 1024
MEM1 = 52 * KIB  # the budget (owner, 2026-12-24)
# One Plus-TCP socket on the heap, as in test_memory.py (R-19).
ONE_SOCKET = 2 * (2 * 1460) + 1024
OTHER = ("reconnects", "two sockets")  # results that aren't a run's figures


def kb(n: int) -> str:
    return f"{n:>7} B {n / KIB:6.1f} KiB"


def main(results_path: str, map_path: str) -> None:
    results = json.loads(Path(results_path).read_text())
    sizes = mapram.parse(map_path)
    client_static = sizes[mapram.CLIENT]["ram"]
    tcp_static = sizes[mapram.TCP]["ram"]

    print(f"MEM-1, the client's RAM ({MEM1 // KIB} KiB), per run:")
    most = 0
    print(f"  {'':22} {'static':>7} {'iotc_t':>7} {'PAL':>5} {'pool':>7} {'stack':>6} {'total':>16} "
          f"{'with the pool as built':>24}")
    for name, r in sorted((k, v) for k, v in results.items() if k not in OTHER):
        base = client_static + r["client_size"] + r["pal_size"] + r["stack"]
        total, built = base + r["pool_needed"], base + r["pool_size"]
        most = max(most, built)
        print(f"  {name:22} {client_static:7} {r['client_size']:7} {r['pal_size']:5} {r['pool_needed']:7} "
              f"{r['stack']:6} {kb(total)} {kb(built)}")
    worst = max((v for k, v in results.items() if k not in OTHER), key=lambda v: v["pool_needed"])
    rest = client_static + worst["client_size"] + worst["pal_size"] + worst["stack"]
    print(f"  pool peak with headers, at most: {worst['pool_needed']} B; MEM-1 leaves the pool "
          f"{MEM1 - rest} B")
    print(f"  with the pool as built, at most: {kb(most).strip()}, {MEM1 - most} B within")
    print(f"  client task's stack: {max(v['stack'] for k, v in results.items() if k not in OTHER)} B "
          f"used of {worst['stack_size']} B")
    reg = results.get("tls1.3-recon-store")
    if reg:
        print(f"  registration module, beside it: iotc_reg_t {reg['reg_size']} B, static "
              f"{sizes.get(mapram.REG, {}).get('ram', 0)} B")
        health = sizes[mapram.HEALTH]
        print(f"  health report, beside it too: iotc_health_t {reg['health_size']} B, static {health['ram']} B; "
              f"code {health['flash']} B")

    print("MEM-6, the network stack's RAM (budgeted apart):")
    heap_peak = max(v["heap_peak"] for k, v in results.items() if k not in OTHER)
    print(f"  Plus-TCP static {tcp_static} B + FreeRTOS heap peak {heap_peak} B (of {worst['heap_size']} B) "
          f"= {kb(tcp_static + heap_peak)}")
    if "two sockets" in results:
        rc_peak = results["two sockets"]["heap_peak"]
        print(f"  with two sockets in a reconnect (R-19): heap peak {rc_peak} B = {kb(tcp_static + rc_peak)}")
    print(f"  IP task stack {worst['ip_stack']} B used of {worst['ip_stack_size']} B; EMAC task "
          f"{worst['emac_stack_free']} B free; network buffers: at least {worst['buffers_min_free']} of "
          f"{worst['buffers']} free")

    print("MEM-2, the FreeRTOS PAL's code (tests/size stubs it):")
    print(f"  {sizes[mapram.PAL]['flash']} B, with Mbed TLS's hooks")
    counted = mapram.mapsize.PAL_FLASH
    outgrown = sizes[mapram.PAL]["flash"] > counted

    rc = results.get("reconnects")
    if rc:
        print(f"MEM-4, after {rc['reconnects']} reconnects, against the second connection:")
        for k in ("pool_used", "pool_blocks", "pool_peak", "heap_used", "heap_peak"):
            same = "same" if rc["last"][k] == rc["second"][k] else "DIFFERENT"
            if k == "heap_peak" and rc["second"][k] < rc["last"][k] <= rc["second"][k] + ONE_SOCKET:
                same = "one socket more (R-19)"
            print(f"  {k:12} {rc['second'][k]:7} {rc['last'][k]:7}  {same}")
    if most > MEM1:
        sys.exit(f"MEM-1: the client takes {most} B with the pool as built, over its {MEM1} B")
    if outgrown:
        sys.exit(f"The FreeRTOS PAL's code is more than the {counted} B that MEM-2's check counts: "
                 "raise PAL_FLASH in tests/size/mapsize.py")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
