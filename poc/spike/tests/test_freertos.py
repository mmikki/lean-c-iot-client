"""Spike on FreeRTOS: the spike's own client (src/, unchanged) as firmware in
QEMU's mps2-an385 (Cortex-M3), to measure its RAM where it will run (MEM-1).

The firmware (freertos/, built by scripts/build-freertos.sh) runs the
event loop in one task over FreeRTOS-Plus-TCP, with PoC-1's stub token on
PSA linked in, because the board has no secure element. The token's
objects, the broker's address and the trust anchors come from a
configuration blob that QEMU loads into RAM (freertos/fw_main.c describes
the format). QEMU's user network takes the firmware's connection to
10.0.2.2 to the host's 127.0.0.1, where the proxy listens.

The firmware writes its JSON log events to UART0, which QEMU sends to its
stderr. After RUN_MS it stops the client, logs fw.resources and stops QEMU
through semihosting: exit code 0 if it was connected, else 1.
"""

from __future__ import annotations

import os
import struct
from pathlib import Path

import pytest
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

from tiny_test_harness import DutProcess

from conftest import ROOT, event, make_root, record_measurement

BLOB_ADDR = 0x20380000   # freertos/board/mps2_m3.ld
TIMEOUT = float(os.environ.get("SPIKE_QEMU_TIMEOUT", "60"))
SERIAL = "SN0300"
CONFIGS = ["trim", "default", "trim-netdemo"]   # fw-trim-netdemo: PoC-1's network configuration (MEM-6)
VERSION_NAMES = {"1.2": "TLSv1.2", "1.3": "TLSv1.3"}

TAG = {
    "key": 1, "cert": 2, "chain": 3, "cloud_ca": 4, "broker_ip": 5, "port": 6,
    "tls": 7, "client_id": 8, "server_name": 9, "seed": 10,
    "run_ms": 12, "publish_every": 13, "buffer": 14, "ecc_max_ops": 15,
}


def blob(**values: bytes) -> bytes:
    out = bytearray(b"PCFG")
    for name, value in values.items():
        out += struct.pack("<HH", TAG[name], len(value)) + value
    out += struct.pack("<HH", 0, 0)
    return bytes(out)


def qemu(firmware: Path, blob_file: Path) -> list[str]:
    return [
        "qemu-system-arm", "-machine", "mps2-an385", "-cpu", "cortex-m3",
        "-kernel", str(firmware), "-monitor", "null", "-nographic",
        "-semihosting-config", "enable=on,target=native",
        "-chardev", "file,id=uart,path=/dev/stderr", "-serial", "chardev:uart",
        "-netdev", "user,id=n0", "-net", "nic,model=lan9118,netdev=n0",
        "-device", f"loader,file={blob_file},addr={BLOB_ADDR:#x},force-raw=on",
    ]


def firmware(config: str) -> Path:
    path = ROOT / "build" / f"fw-{config}" / "spike-fw.axf"
    if not path.exists():
        pytest.fail(f"{path} is missing: run scripts/build-freertos.sh first")
    return path


def device_blob(pki, tmp_path: Path, port: int, *, tls: str, run_ms: int,
                publish_every: int = 1000, buffer: int = 1024, cloud_ca: bytes | None = None,
                ecc_max_ops: int = 0) -> Path:
    key = ec.generate_private_key(ec.SECP256R1())
    der = serialization.Encoding.DER
    path = tmp_path / "config.bin"
    path.write_bytes(blob(
        key=key.private_numbers().private_value.to_bytes(32, "big"),
        cert=pki.idevid(key.public_key(), SERIAL).public_bytes(der),
        chain=pki.idevid_ca.cert.public_bytes(der),
        cloud_ca=cloud_ca or pki.cloud_root.cert.public_bytes(serialization.Encoding.PEM),
        broker_ip=bytes([10, 0, 2, 2]),
        port=struct.pack("<H", port),
        tls=tls.encode(),
        client_id=b"spike-fw",
        server_name=b"localhost",
        seed=os.urandom(32),   # TEST ONLY: stands in for the board's TRNG
        run_ms=struct.pack("<I", run_ms),
        publish_every=struct.pack("<I", publish_every),
        buffer=struct.pack("<I", buffer),
        ecc_max_ops=struct.pack("<I", ecc_max_ops),
    ))
    return path


@pytest.mark.parametrize("tls", ["1.2", "1.3"])
@pytest.mark.parametrize("config", CONFIGS)
def test_firmware_runs_the_whole_path(journal, pki, proxy, cloud, tmp_path, config, tls):
    start = journal.last_seq
    blob_file = device_blob(pki, tmp_path, proxy.port, tls=tls, run_ms=10000)
    with DutProcess(journal, qemu(firmware(config), blob_file), name="device") as dut:
        dut.start()
        started = event(dut, "client.started", timeout=TIMEOUT)
        handshake = event(dut, "tls.handshake", timeout=TIMEOUT)
        assert handshake["version"] == VERSION_NAMES[tls]
        assert handshake["signatures"] == 1
        seen = journal.wait(lambda r: r.type == "tls.handshake" and r.channel == "mqtt",
                            after=start, timeout=TIMEOUT)
        assert seen is not None
        assert seen.attributes["peer_certificate"]["common_name"] == f"device-{SERIAL}"
        assert event(dut, "mqtt.connack", timeout=TIMEOUT)["status"] == "MQTTSuccess"
        assert event(dut, "mqtt.suback", timeout=TIMEOUT)["granted"] == 1

        seq = cloud.wait_for_publish("poc/out", timeout=TIMEOUT).json()["seq"]
        assert event(dut, "mqtt.puback", seq=seq, timeout=TIMEOUT)
        cloud.publish("poc/in/greeting", b"hello", qos=1)
        assert event(dut, "mqtt.received", topic="poc/in/greeting", timeout=TIMEOUT)["payload"] == "hello"

        network = event(dut, "fw.network_stack", timeout=TIMEOUT)
        resources = event(dut, "fw.resources", timeout=TIMEOUT)
        dut.wait_for_exit(timeout=TIMEOUT, code=0)
    # The firmware sent its DISCONNECT before it closed (sockets.c lingers).
    proxy.wait_for_packet("DISCONNECT", sender="client", timeout=TIMEOUT)
    assert resources["mbedtls_heap_leaked"] == 0
    stats = dut.log_events("loop.stats")
    record_measurement(test="freertos", firmware=f"fw-{config}", tls=tls,
                       handshake_ms=handshake["ms"], handshake_steps=handshake["steps"],
                       sizeof_client=resources["sizeof_client"],
                       stack_used_bytes=resources["stack_used_bytes"],
                       mbedtls_heap_idle=started["heap_now"],
                       mbedtls_heap_peak=resources["mbedtls_heap_peak"],
                       mbedtls_allocs=resources["mbedtls_allocs"],
                       max_step_us=resources["max_step_us"],
                       max_step_state=resources["max_step_state"],
                       malloc_arena=resources["malloc_arena"],
                       net_heap_peak=network["heap_peak"], net_allocs=network["allocs"],
                       net_ip_task_stack_used=network["ip_task_stack_used_bytes"],
                       net_ip_task_stack=network["ip_task_stack_bytes"],
                       net_driver_task_stack_used=network["driver_task_stack_used_bytes"],
                       net_driver_task_stack=network["driver_task_stack_bytes"],
                       net_buffers=network["buffers"], net_buffers_min_free=network["buffers_min_free"],
                       net_tcp_rx=network["tcp_rx"], net_tcp_tx=network["tcp_tx"],
                       loop_stats=len(stats))


def test_firmware_refuses_a_broker_it_does_not_trust(journal, pki, proxy, tmp_path):
    """The firmware checks the server's certificate (TLS-4), and backs off."""
    other = make_root("Another Cloud CA").cert.public_bytes(serialization.Encoding.PEM)
    blob_file = device_blob(pki, tmp_path, proxy.port, tls="1.3", run_ms=4000, cloud_ca=other)
    with DutProcess(journal, qemu(firmware("trim"), blob_file), name="device") as dut:
        dut.start()
        failed = event(dut, "tls.handshake_failed", timeout=TIMEOUT)
        assert failed["verify"] != 0
        event(dut, "conn.lost", timeout=TIMEOUT)
        resources = event(dut, "fw.resources", timeout=TIMEOUT)
        dut.wait_for_exit(timeout=TIMEOUT, code=1)
    assert resources["mbedtls_heap_leaked"] == 0


@pytest.mark.parametrize("max_ops", [0, 2000, 500, 200])
def test_restartable_ecc_splits_the_chain_check(journal, pki, proxy, cloud, tmp_path, max_ops):
    """Restartable ECC (R-8, EVT-4; test_restartable_ecc.py on Linux), where
    the steps' times mean something: TLS 1.2 ECDHE-ECDSA, with the server's
    chain and its ServerKeyExchange signature checked in steps of at most
    max_ops basic ECC operations (0: no limit)."""
    blob_file = device_blob(pki, tmp_path, proxy.port, tls="1.2", run_ms=6000, ecc_max_ops=max_ops)
    with DutProcess(journal, qemu(firmware("trim-restartable"), blob_file), name="device") as dut:
        dut.start()
        handshake = event(dut, "tls.handshake", timeout=TIMEOUT)
        assert handshake["version"] == "TLSv1.2"
        assert (handshake["ecc_steps"] > 0) == (max_ops > 0)
        assert event(dut, "mqtt.connack", timeout=TIMEOUT)["status"] == "MQTTSuccess"
        seq = cloud.wait_for_publish("poc/out", timeout=TIMEOUT).json()["seq"]
        assert event(dut, "mqtt.puback", seq=seq, timeout=TIMEOUT)
        resources = event(dut, "fw.resources", timeout=TIMEOUT)
        dut.wait_for_exit(timeout=TIMEOUT, code=0)
    assert resources["mbedtls_heap_leaked"] == 0
    record_measurement(test="freertos-restartable", firmware="fw-trim-restartable", tls="1.2",
                       ecc_max_ops=max_ops, handshake_ms=handshake["ms"],
                       handshake_steps=handshake["steps"], ecc_steps=handshake["ecc_steps"],
                       ecc_step_max_us=handshake["ecc_step_max_us"], busy_us=handshake["busy_us"],
                       max_hs_step_us=handshake["max_hs_step_us"],
                       max_hs_state=handshake["max_hs_state"],
                       max_step_us=resources["max_step_us"], max_step_state=resources["max_step_state"],
                       mbedtls_heap_peak=resources["mbedtls_heap_peak"],
                       stack_used_bytes=resources["stack_used_bytes"])
