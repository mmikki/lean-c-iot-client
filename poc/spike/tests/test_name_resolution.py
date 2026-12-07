"""Spike, milestone 2: name resolution in the event loop (EVT-5, D-13).

The device looks the broker's name up with c-ares, inside the loop: c-ares's
socket joins the loop's poll() set, and its timeouts the loop's deadline. The
device is given its DNS server (tests/dns_server.py), as a device whose DNS
setup is strictly controlled would be. These tests check that:
- the name is looked up, for IPv4 only, and the client connects;
- a DNS server that doesn't answer delays nothing else: the loop keeps
  stepping, c-ares gives up after its tries, and the client backs off;
- an unknown name is a failure with backoff, not a fast retry loop;
- every connection attempt looks the name up again, or takes c-ares's
  cached answer while its TTL lasts.
"""

from __future__ import annotations

import pytest

from conftest import BROKER_NAME, event

SLOW_STEP_US = 50_000


def lookup_options(dns, **more):
    return {"host": BROKER_NAME, "dns_server": dns.address, **more}


def test_looks_the_name_up_and_connects(device, dns, proxy, cloud):
    dut = device(publish_every=300, **lookup_options(dns))

    resolved = event(dut, "dns.resolved", timeout=10)
    assert resolved["name"] == BROKER_NAME and resolved["address"] == "127.0.0.1"
    assert event(dut, "tls.handshake", after=resolved.record.seq, timeout=10)
    connack = event(dut, "mqtt.connack", timeout=10)
    assert connack["status"] == "MQTTSuccess"
    seq = cloud.wait_for_publish("poc/out").json()["seq"]
    assert event(dut, "mqtt.puback", seq=seq)

    queries = dns.queries(BROKER_NAME)
    assert [q.attributes["type"] for q in queries] == ["A"]     # IPv4 only, one query
    assert max(s["max_step_us_all"] for s in dut.log_events("loop.stats")) < SLOW_STEP_US


def test_a_dns_server_that_does_not_answer(device, dns, proxy):
    """Two tries of 200 ms, then c-ares gives up. The loop keeps running
    meanwhile, and after the backoff the client looks the name up again."""
    dns.behave(BROKER_NAME, "drop")
    dut = device(**lookup_options(dns, dns_timeout=200, dns_tries=2))

    failed = event(dut, "dns.failed", timeout=10)
    assert "Timeout" in failed["error"]
    assert 300 <= failed["ms"] <= 1500
    # Two tries before it gave up. The next attempt may already have asked
    # again: full jitter can make the backoff almost 0 ms.
    assert len([q for q in dns.queries(BROKER_NAME) if q.seq < failed.record.seq]) == 2
    lost = event(dut, "conn.lost", after=failed.record.seq)
    assert lost["reason"] == "dns_failed" and lost["state"] == "resolving"

    # While c-ares waited, the loop woke for its timeouts and nothing else
    # waited: the stats kept coming, in the resolving state.
    during = [s for s in dut.log_events("loop.stats") if s.record.seq < failed.record.seq]
    assert any(s["state"] == "resolving" for s in during)
    assert all(s["max_step_us"] < SLOW_STEP_US for s in during)

    dns.behave(BROKER_NAME, "answer")
    assert event(dut, "dns.resolved", after=lost.record.seq, timeout=15)
    assert event(dut, "mqtt.connack", after=lost.record.seq, timeout=10)["status"] == "MQTTSuccess"
    # No connection was tried before the name was known.
    assert dut.log_events("tcp.connecting")[0].record.seq > lost.record.seq


def test_an_unknown_name_backs_off(device, dns, proxy):
    """NXDOMAIN: the client never connects, and asks again only after the
    backoff's growing delays (CONN-3)."""
    dns.behave(BROKER_NAME, "nxdomain")
    dut = device(**lookup_options(dns))

    failures = [event(dut, "dns.failed", timeout=10)]
    for _ in range(3):
        failures.append(event(dut, "dns.failed", after=failures[-1].record.seq, timeout=10))
    assert all("not found" in f["error"] for f in failures)
    delays = [e["delay_ms"] for e in dut.log_events("conn.lost")][:4]
    for attempt, delay in enumerate(delays):
        assert 0 <= delay <= min(250 * 2 ** (attempt + 1), 4000)
    assert not dut.log_events("tcp.connecting")
    # One query per attempt, counted up to the fourth failure.
    assert len([q for q in dns.queries(BROKER_NAME) if q.seq < failures[-1].record.seq]) == 4


@pytest.mark.parametrize("ttl, queries", [(0, 2), (60, 1)])
def test_every_attempt_looks_the_name_up_again(device, dns, proxy, ttl, queries):
    """A cloud service's addresses change: a lost connection is made again
    to the name's address now. c-ares keeps an answer for its TTL, so a new
    query goes out only when the TTL has passed."""
    dns.ttl = ttl
    dut = device(**lookup_options(dns))
    event(dut, "mqtt.connack", timeout=10)
    assert len(dns.queries(BROKER_NAME)) == 1

    proxy.drop_connections()
    lost = event(dut, "conn.lost")
    assert event(dut, "dns.resolved", after=lost.record.seq, timeout=10)
    assert event(dut, "mqtt.connack", after=lost.record.seq, timeout=10)["session_present"] is True
    assert len(dns.queries(BROKER_NAME)) == queries
