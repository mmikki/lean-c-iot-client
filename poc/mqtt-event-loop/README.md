# PoC-2: coreMQTT in a strict event loop

Status, 2026-12-07: **done**, on Linux against Mosquitto through
tiny-test-harness's MQTT proxy.

The question, from [requirements.md](../../docs/requirements.md), section 6:
`MQTT_Connect()` waits for CONNACK, which the event loop cannot allow
(EVT-2). Can CONNECT and CONNACK be steps of the state machine (D-14)
without redoing the session handling that `MQTT_Connect()` does (R-2)?

## Result

**Yes, with coreMQTT 2.3.1 and its public API only: option A, in a form
that keeps `MQTT_Connect()`.** The loop sends CONNECT itself, reads the
four bytes of CONNACK as they arrive, and then calls `MQTT_Connect()`,
which finds CONNACK already there and returns at once. coreMQTT's session
handling runs unchanged.

| PoC-2 question | Answer |
|---|---|
| 1. Which way works | **A**, with a twist: CONNECT is serialized with `MQTT_SerializeConnect()` and sent by the loop. When CONNACK's four bytes are in, `MQTT_Connect()` runs with the transport in a replay mode: the CONNECT it sends is discarded, and it reads the CONNACK already received. It sets the context to connected, starts keep-alive, and resends PUBRELs on a resumed session or clears the records on a new one, as usual. No coreMQTT field is written by us. **B** is not needed. **C** does not exist: 5.0.2's `MQTT_Connect()` still waits for CONNACK. |
| 2. Nothing else waits | True with three settings and two rules (section "What makes it non-blocking"). Tested: a CONNACK held for 1.5 s, every packet read one byte at a time, and keep-alive with a lost PINGRESP. The longest step in any test was 0.16 ms. One case is left, from reading the code: a packet larger than the buffer, if its rest has not yet arrived, drops the connection (finding 4). |
| 3. MQTT-6 | Works. A QoS 1 message whose PUBACK is lost with the connection is resent after the reconnect with DUP and the same packet ID, and the client does not subscribe again. When the broker restarts without its sessions, the client subscribes again and publishes the message again as a new one. |
| 4. Does coreMQTT 5.x support MQTT 3.1.1? | **No.** 5.0.0 to 5.0.2 always send protocol level 5. So MQTT-1 (3.1.1, must) needs coreMQTT 2.3.x. MQTT 5 (MQTT-2, should) would need 5.x, which still waits for CONNACK, so it would need the same split. |
| 5. Code added compared with `MQTT_Connect()` | **About 400 bytes on a Cortex-M4** (`-Os`): 286 for the connect step (`src/mqtt_conn.c`, 67 lines of code) and 116 for `MQTT_SerializeConnect()`, which `MQTT_Connect()` alone does not use. coreMQTT itself is 6.7 KB. |

## How it works

```
loop (main.c): poll(socket, next deadline) ──> client_step(now_ms)
                                                   │
state machine (client.c):                          ▼
  Idle ─> TcpConnecting ─> MqttConnecting ─> Connected ─> Backoff ─> ...
                              │                  │
  mqtt_conn.c:                │ 1. send CONNECT (serializer)
                              │ 2. read CONNACK, 4 bytes, over any number of steps
                              │ 3. MQTT_Connect() on the replayed CONNACK
                                                 │
                                   MQTT_ProcessLoop() up to 8 times per step,
                                   then MQTT_Publish() when the queue has room
transport.c: non-blocking TCP, a 2 KiB send queue that takes a whole packet or nothing
```

- **Session (MQTT-6).** The client keeps up to two unacknowledged QoS 1
  messages in slots; coreMQTT keeps their packet IDs and states. After a
  CONNACK with `session present`, `MQTT_PublishToResend()` lists the packet
  IDs to resend, and the client sends each again with DUP. Without it,
  coreMQTT has cleared its records, so the client publishes the slots
  again as new messages and subscribes again. coreMQTT 2.3.1 resends no
  PUBLISH itself, with or without `MQTT_Connect()`: this part is needed
  either way.
- **Time.** coreMQTT's clock (`getTime`) returns the step's `now_ms`, so
  coreMQTT reads time only through the core, as EVT-7 asks. The next
  deadline includes keep-alive's: the next PINGREQ from
  `lastPacketTxTime`, or the end of the PINGRESP wait.
- **A bounded step (EVT-3).** `MQTT_ProcessLoop()` handles at most one
  packet per call. The step calls it up to eight times, while bytes arrive
  or coreMQTT's buffer still holds some. If it stops at eight, the next
  deadline is "now".
- **Logs.** Events are JSON lines on stderr (LOG-2), and coreMQTT's own
  errors and warnings become `coremqtt.error` and `coremqtt.warn` events.
  Every 200 ms, `loop.stats` reports the longest step (EVT-8).

## What makes it non-blocking

coreMQTT 2.3.1 has three loops that call the transport again until a time
runs out. Its settings, in `src/core_mqtt_config.h`:

| Setting | Default | Here | Why |
|---|---|---|---|
| `MQTT_SEND_TIMEOUT_MS` | 20000 | 1 | Sends repeat while the transport returns 0. Ours never does. Not 0: see finding 3. |
| `MQTT_RECV_POLLING_TIMEOUT_MS` | 10 | 0 | `recvExact()` repeats while recv returns 0. It is used to read CONNACK and to discard a packet larger than the buffer. |
| `MQTT_MAX_CONNACK_RECEIVE_RETRY_COUNT` | 5 | 0 | `MQTT_Connect()` with a timeout of 0 retries this often. CONNACK is always complete here. |

And two rules for the code around it:
1. **The transport takes a whole packet or fails.** Its send and writev
   copy the packet into a fixed queue, or return -1 and take nothing. They
   never return 0, which would make coreMQTT call again. The loop writes the
   queue out when the socket is writable.
2. **The client checks for room before it hands coreMQTT a packet.** It
   asks `MQTT_GetPublishPacketSize()` before `MQTT_Publish()`, and calls
   `MQTT_ProcessLoop()` only with room for a PUBACK or PINGREQ (4 bytes),
   the most one call sends. A full queue therefore means waiting for the
   socket, not a failed send.

The CONNACK read stops at four bytes, because the broker may send queued
messages right behind it. They stay in the socket for `MQTT_ProcessLoop()`.

## Running it

Everything runs in a container (`Containerfile`: Debian trixie, GCC,
`arm-none-eabi-gcc` for code size, Mosquitto, tiny-test-harness 0.3.0):

```sh
scripts/podman.sh scripts/build.sh            # fetch coreMQTT 2.3.1, build, Cortex-M4 sizes
scripts/podman.sh python -m pytest -v tests   # 7 tests, about 11 s
```

Measurements go to `build/measurements.jsonl`, and the harness's journal
to `harness.db`.

## The tests

`tests/test_event_loop.py`. The device speaks plain TCP to the harness's
`MqttProxy`, which opens TLS to Mosquitto with a certificate named after
the device's client ID. TLS without blocking is the spike's.

| Test | Checks |
|---|---|
| `test_connects_publishes_and_receives` | CONNECT is MQTT 3.1.1 with a persistent session; SUBSCRIBE, PUBLISH and PUBACK both ways; DISCONNECT on SIGTERM. |
| `test_the_loop_runs_while_connack_is_held` | The proxy holds CONNACK for 1.5 s. The loop keeps reporting every 200 ms, in `mqtt_connecting`, and its longest step is 0.06 ms. |
| `test_packets_split_over_many_steps` | Each read returns one byte (TEST ONLY, `--recv-chunk 1`). CONNACK, SUBACK, PUBACK and a 300-byte PUBLISH all arrive over many steps; 323 steps ended with a partial packet. |
| `test_unacknowledged_message_is_resent_with_dup` | The proxy holds the broker's PUBACK and drops the connection. After the reconnect the session is present; the message is resent with DUP and the same packet ID, the broker acknowledges it, and there is no new SUBSCRIBE. |
| `test_subscribes_again_when_the_session_is_gone` | PUBACK held, then the broker restarts without its sessions. The client publishes the message again as new, subscribes again, and receives messages. |
| `test_keep_alive_and_a_lost_pingresp` | Keep-alive 1 s: PINGREQ 1.000 s after CONNACK. The proxy drops a PINGRESP; the client gives up the connection 1.00 s later (`MQTT_PINGRESP_TIMEOUT_MS`) and reconnects to its session. |
| `test_a_message_larger_than_the_buffer` | A 1000-byte message to a 256-byte buffer is discarded and the connection stays up (MQTT-8), when the whole packet has already arrived. |

## Measurements

Linux, x86-64, in the container; 5 runs.

| | Value |
|---|---|
| Longest step, any test | 0.06 to 0.16 ms |
| Steps with a partial packet, one byte per read | 323 |
| PINGREQ after CONNACK, keep-alive 1 s | 1.000 to 1.001 s |
| Connection given up after a lost PINGRESP | 1.001 to 1.009 s |

Code size for a Cortex-M4 (`arm-none-eabi-gcc -Os -mthumb`, objects, `.text`
only, no logging):

| | Bytes |
|---|---|
| coreMQTT 2.3.1 (`core_mqtt.c`, `core_mqtt_state.c`, `core_mqtt_serializer.c`) | 6,732 |
| the connect step, `mqtt_conn.c` | 286 |
| `MQTT_SerializeConnect()`, linked only because of the step | 116 |

RAM: the step keeps 12 bytes (`mqtt_conn_t`) and uses 96 bytes of stack for
CONNECT. The PoC's whole client state is 6.7 KB on x86-64, of which 4 KiB is
coreMQTT's receive buffer (set to 1 KiB in the tests) and 2 KiB the send
queue.

## Findings

1. **coreMQTT 2.3.1 can connect without waiting, through its public API.**
   The replay keeps `MQTT_Connect()` in charge of the session, so nothing
   it does is duplicated, and an upgrade of coreMQTT keeps working as long
   as `MQTT_Connect()` sends one CONNECT and reads one CONNACK. The step
   checks that: if coreMQTT's CONNECT differs in length, or it reads less
   than the four bytes, the connect fails with `MQTTIllegalState`.
2. **coreMQTT 5.x is MQTT 5 only, and still waits for CONNACK.** No
   version offers option C. MQTT-1 decides for 2.3.x. Q-7 and MQTT-2 should
   say that MQTT 5 means coreMQTT 5.x, the same split, and its larger code.
3. **A send timeout of 0 makes coreMQTT log an error after every send.**
   `sendBuffer()` checks the time after each successful send too, and with
   0 it always logs "Unable to send packet: Timed out", although the send
   succeeded. With 1 it is silent. It is safe because the transport never
   returns 0 and coreMQTT's clock does not move within a step. But
   `sendMessageVector()` would spin forever if the transport returned 0
   with such a clock: rule 1 is a must, not a nicety.
4. **A packet larger than the buffer is only safe if it has all arrived**
   (MQTT-8). coreMQTT discards it in one call, reading the rest with
   `recvExact()`. If the rest is not there yet, the read fails after
   `MQTT_RECV_POLLING_TIMEOUT_MS`, and the connection is dropped, which is
   what EVT-2 forces with a value of 0. A QoS 1 message discarded this way
   is never acknowledged, so a persistent session redelivers it after each
   reconnect. Read from the code; the test covers only the case where the
   whole packet has arrived. The client should look at the fixed header
   first (`MQTT_ProcessIncomingPacketTypeAndLength()` is public), and skip
   an oversized packet over several steps in the transport, acknowledging
   it if it is QoS 1. That needs its packet ID, which comes after the
   topic, so the buffer must hold at least the topic.
5. **The loop must look at coreMQTT's buffer, not only the socket.** A
   packet already read into coreMQTT's buffer does not wake `poll()`. The
   step keeps calling `MQTT_ProcessLoop()` while `index` (a public field)
   is not 0, within its bound.
6. **The next deadline needs coreMQTT's keep-alive state.** coreMQTT has
   no function that says when it next wants to run. The client reads
   `lastPacketTxTime`, `waitingForPingResp` and `pingReqSendTimeMs`, which
   are public fields, and repeats coreMQTT's rule (keep-alive capped at
   `PACKET_TX_TIMEOUT_MS`). It does not cover the PINGREQ coreMQTT also
   sends after `PACKET_RX_TIMEOUT_MS` (30 s) without received data, which
   only matters with a keep-alive above 30 s.
7. **coreMQTT's callback and clock have no context pointer.** `getTime`
   takes no argument, so the step's time is a static, and there is one
   client per process. The callback gets the `MQTTContext_t`, from which
   the client finds itself with `offsetof`.
8. **coreMQTT logs errors on normal paths.** A DUP resend logs "Collision
   when adding PacketID", and a lost connection logs two errors before the
   client logs its own event. The client's logs should not pass
   coreMQTT's errors on as errors.
9. **Name resolution and TLS are not part of this PoC.** The device takes
   an IPv4 address, and speaks plain TCP to the proxy. For TLS, the
   transport has one more case to handle: Mbed TLS may hold decrypted bytes
   that `poll()` cannot see (`mbedtls_ssl_get_bytes_avail()`), like
   finding 5.

## What is left

- The spike: TLS through Mbed TLS in the same transport, with the
  handshake as steps, and c-ares (D-13).
- Finding 4: the skip of an oversized packet, and a test with a packet
  that arrives in pieces. The harness's proxy forwards whole packets, so the
  test needs a way to split one, such as a delay inside a packet.
- The command queue from other tasks (section 4.3), and unit tests of the
  state machine with a fake PAL and a clock across the 32-bit wrap.
