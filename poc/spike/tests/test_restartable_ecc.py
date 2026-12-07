"""Restartable ECC (R-8, EVT-4): the server's chain check, split into steps.

The longest handshake step was the check of the server's chain (README,
milestone 2). Mbed TLS 4.1 can split it with MBEDTLS_ECP_RESTARTABLE
(config/trim-restartable), but only in a TLS 1.2 client's ECDHE-ECDSA
handshake: the chain and the ServerKeyExchange signature are checked through
PSA's interruptible verify, at most --ecc-max-ops basic ECC operations per
step, and the step returns MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS. The ECDHE key
pair and shared secret are not split, nor is anything in TLS 1.3.

Run with SPIKE_BUILD=linux-trim-restartable. With another build only the
refusal test runs.
"""

from __future__ import annotations

import pytest

from conftest import RESTARTABLE, event, record_measurement

needs_restartable = pytest.mark.skipif(not RESTARTABLE, reason="needs SPIKE_BUILD=linux-trim-restartable")


def handshake(device, cloud, **options):
    dut = device(publish_every=300, **options)
    hs = event(dut, "tls.handshake", timeout=10)
    seq = cloud.wait_for_publish("poc/out").json()["seq"]
    assert event(dut, "mqtt.puback", seq=seq)
    dut.stop()
    stopped = event(dut, "client.stopped")
    assert stopped["heap_leaked"] == 0
    return hs, stopped


@needs_restartable
@pytest.mark.parametrize("max_ops", [0, 2000, 500, 100])
def test_the_chain_check_runs_in_steps_in_tls12(device, proxy, cloud, max_ops):
    hs, stopped = handshake(device, cloud, tls="1.2", ecc_max_ops=max_ops)
    assert hs["version"] == "TLSv1.2"
    assert hs["ciphersuite"].startswith("TLS-ECDHE-ECDSA-")
    if max_ops == 0:
        assert hs["ecc_steps"] == 0      # no limit: the checks run whole
    else:
        # The chain (one signature, the cloud root's on the server's
        # certificate) and the ServerKeyExchange signature, each in steps.
        assert hs["ecc_steps"] >= 2
    record_measurement(test="restartable", tls="1.2", ecc_max_ops=max_ops,
                       handshake_ms=hs["ms"], steps=hs["steps"], ecc_steps=hs["ecc_steps"],
                       ecc_step_max_us=hs["ecc_step_max_us"], busy_us=hs["busy_us"],
                       max_hs_step_us=hs["max_hs_step_us"], max_hs_state=hs["max_hs_state"],
                       max_step_us=stopped["max_step_us"], heap_peak=stopped["heap_peak"])


@needs_restartable
def test_tls13_is_not_split(device, proxy, cloud):
    """A documented limitation of Mbed TLS 4.1: the limit changes nothing."""
    hs, stopped = handshake(device, cloud, tls="1.3", ecc_max_ops=100)
    assert hs["version"] == "TLSv1.3"
    assert hs["ecc_steps"] == 0
    record_measurement(test="restartable", tls="1.3", ecc_max_ops=100,
                       handshake_ms=hs["ms"], steps=hs["steps"], ecc_steps=hs["ecc_steps"],
                       busy_us=hs["busy_us"], max_hs_step_us=hs["max_hs_step_us"],
                       max_hs_state=hs["max_hs_state"], max_step_us=stopped["max_step_us"],
                       heap_peak=stopped["heap_peak"])


@pytest.mark.skipif(RESTARTABLE, reason="a build without MBEDTLS_ECP_RESTARTABLE")
def test_a_limit_without_restartable_ecc_is_refused(device):
    """Not silently ignored: the limit would do nothing."""
    dut = device(tls="1.2", ecc_max_ops=500)
    failed = event(dut, "identity.error", timeout=10)
    assert "MBEDTLS_ECP_RESTARTABLE" in failed["step"]
    dut.wait_for_exit(timeout=10, code=2)
