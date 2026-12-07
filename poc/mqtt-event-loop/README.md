# PoC-2: coreMQTT in a strict event loop

Status, 2026-12-07: **done**, for **MQTT 5 with coreMQTT 5.0.2, the
default,** and for MQTT 3.1.1 with coreMQTT 2.3.1, on Linux against
Mosquitto through tiny-test-harness's MQTT proxy.

The question, from [requirements.md](../../docs/requirements.md), section 6:
`MQTT_Connect()` waits for CONNACK, which the event loop cannot allow
(EVT-2). Can CONNECT and CONNACK be steps of the state machine (D-14)
without redoing the session handling that `MQTT_Connect()` does (R-2)?

## Result

**Yes, with both coreMQTT versions and their public API only: option A, in
a form that keeps `MQTT_Connect()`.** The loop sends CONNECT itself, reads
CONNACK as it arrives, and then calls `MQTT_Connect()`, which finds CONNACK
already there and returns at once. coreMQTT's session handling runs
unchanged.

After the first results, the owner made MQTT 5 the default and kept MQTT
3.1.1 as a build option (requirements, MQTT-1, MQTT-2, Q-7). The PoC builds
both from the same source (`POC_MQTT5`), and every test runs on both.

| PoC-2 question | Answer |
|---|---|
| 1. Which way works | **A**, with a twist: CONNECT is serialized with `MQTT_SerializeConnect()` and sent by the loop. When CONNACK is in, `MQTT_Connect()` runs with the transport in a replay mode: the CONNECT it sends is discarded, and it reads the CONNACK already received. It reads the server's limits (MQTT 5), sets the context to connected, starts keep-alive, and clears the records on a new session, as usual. No coreMQTT field is written by us. **B** is not needed. **C** does not exist: 5.0.2's `MQTT_Connect()` still waits for CONNACK. |
| 2. Nothing else waits | True with three settings and two rules (section "What makes it non-blocking"), on both versions. Tested: a CONNACK held for 1.5 s, every packet read one byte at a time, and keep-alive with a lost PINGRESP. The longest step in any test was 0.16 ms. With 3.1.1, a packet larger than the buffer can still drop the connection (finding 5); MQTT 5 avoids it. |
| 3. MQTT-6 | Works on both. A QoS 1 message whose PUBACK is lost with the connection is resent after the reconnect with DUP and the same packet ID, and the client does not subscribe again. When the broker restarts without its sessions, the client subscribes again and publishes the message again as a new one. |
| 4. Does coreMQTT 5.x support MQTT 3.1.1? | **No.** 5.0.0 to 5.0.2 always send protocol level 5. The 3.1.1 build uses coreMQTT 2.3.1. |
| 5. Code added compared with `MQTT_Connect()` | **460 bytes on a Cortex-M4** (`-Os`) with MQTT 5, 360 with 3.1.1: the connect step, `src/mqtt_conn.c`. coreMQTT itself, as the client links it, is **13.4 KB for 5.0.2** and 5.0 KB for 2.3.1. |

## How it works

```
loop (main.c): poll(socket, next deadline) ──> client_step(now_ms)
                                                   │
state machine (client.c):                          ▼
  Idle ─> TcpConnecting ─> MqttConnecting ─> Connected ─> Backoff ─> ...
                              │                  │
  mqtt_conn.c:                │ 1. send CONNECT (serializer)
                              │ 2. read CONNACK over any number of steps, to its end
                              │ 3. MQTT_Connect() on the replayed CONNACK
                                                 │
                                   MQTT_ProcessLoop() up to 8 times per step,
                                   then MQTT_Publish() when the queue has room
transport.c: non-blocking TCP, a 2 KiB send queue that takes a whole packet or nothing
```

- **CONNACK.** MQTT 3.1.1's is always four bytes. MQTT 5's carries the
  server's properties, so the step reads the fixed header, then the length,
  then exactly that many bytes (up to 128). Mosquitto's is 11 bytes. The
  broker may send other packets right behind CONNACK; they stay in the
  socket for `MQTT_ProcessLoop()`.
- **CONNECT properties (MQTT 5).** The client sends a Session Expiry
  Interval (3600 s; without one an MQTT 5 session ends with the
  connection), its Maximum Packet Size (its receive buffer, so the broker
  never sends a larger message), and Request Problem Information (finding
  1).
- **Reconnecting (MQTT 5).** After a lost connection coreMQTT 5 stays
  "connected" or "disconnect pending", and refuses `MQTT_Connect()`. The
  step resets it with `MQTT_Disconnect()`, whose DISCONNECT the replay
  mode discards. 2.3.1 connects again from any state.
- **Session (MQTT-6).** The client keeps up to two unacknowledged QoS 1
  messages in slots; coreMQTT keeps their packet IDs and states. After a
  CONNACK with `session present`, `MQTT_PublishToResend()` lists the packet
  IDs to resend, and the client sends each again with DUP. Without it,
  coreMQTT has cleared its records, so the client publishes the slots
  again as new messages and subscribes again. coreMQTT 5 can resend by
  itself (`MQTT_InitRetransmits()`), but only from a serialized copy of
  each message that the application stores. Keeping the payload costs less
  RAM, and works the same on both versions.
- **Reason codes (MQTT 5).** The client logs the reason code of CONNACK,
  PUBACK, SUBACK and a DISCONNECT from the server, and the reason string
  when there is one. A PUBACK with a failure code is reported to the
  application (`app.publish_failed`) and not resent.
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

Both coreMQTT versions have three loops that call the transport again until
a time runs out. Their settings, in `src/core_mqtt_config.h`:

| Setting | Default | Here | Why |
|---|---|---|---|
| `MQTT_SEND_TIMEOUT_MS` | 20000 | 1 | Sends repeat while the transport returns 0. Ours never does. Not 0: see finding 6. |
| `MQTT_RECV_POLLING_TIMEOUT_MS` | 10 | 0 | `recvExact()` repeats while recv returns 0. It is used to read CONNACK and, in 2.3.1, to discard a packet larger than the buffer. |
| `MQTT_MAX_CONNACK_RECEIVE_RETRY_COUNT` | 5 | 0 | `MQTT_Connect()` with a timeout of 0 retries this often. CONNACK is always complete here. |

And two rules for the code around it:
1. **The transport takes a whole packet or fails.** Its send and writev
   copy the packet into a fixed queue, or return -1 and take nothing. They
   never return 0, which would make coreMQTT call again. The loop writes the
   queue out when the socket is writable.
2. **The client checks for room before it hands coreMQTT a packet.** It
   asks `MQTT_GetPublishPacketSize()` before `MQTT_Publish()`, and calls
   `MQTT_ProcessLoop()` only with room for the most one call sends: a
   PUBACK or a PINGREQ (8 bytes allowed). A full queue therefore means
   waiting for the socket, not a failed send.

## Running it

Everything runs in a container (`Containerfile`: Debian trixie, GCC,
`arm-none-eabi-gcc` for code size, Mosquitto, tiny-test-harness 0.3.0):

```sh
scripts/podman.sh scripts/build.sh            # fetch coreMQTT, build both, Cortex-M4 sizes
scripts/podman.sh python -m pytest -v tests   # 18 tests, about 23 s
```

`build/mqtt5/poc-mqtt` is the MQTT 5 build, `build/mqtt3/poc-mqtt` the
3.1.1 one. Measurements go to `build/measurements.jsonl`, and the harness's
journal to `harness.db`.

## The tests

`tests/test_event_loop.py`. The device speaks plain TCP to the harness's
`MqttProxy`, which opens TLS to Mosquitto with a certificate named after
the device's client ID. TLS without blocking is the spike's. Tests marked
"both" run on each build.

| Test | Runs on | Checks |
|---|---|---|
| `test_connects_publishes_and_receives` | both | CONNECT is level 5 with session expiry and maximum packet size, or 3.1.1; persistent session; SUBSCRIBE, PUBLISH and PUBACK both ways; DISCONNECT on SIGTERM. |
| `test_the_loop_runs_while_connack_is_held` | both | The proxy holds CONNACK for 1.5 s. The loop keeps reporting every 200 ms, in `mqtt_connecting`, and its longest step stays below 0.11 ms. |
| `test_packets_split_over_many_steps` | both | Each read returns one byte (TEST ONLY, `--recv-chunk 1`). CONNACK, SUBACK, PUBACK and a 300-byte PUBLISH all arrive over many steps; about 325 steps ended with a partial packet. |
| `test_unacknowledged_message_is_resent_with_dup` | both | The proxy holds the broker's PUBACK and drops the connection. After the reconnect the session is present; the message is resent with DUP and the same packet ID, the broker acknowledges it, and there is no new SUBSCRIBE. |
| `test_subscribes_again_when_the_session_is_gone` | both | PUBACK held, then the broker restarts without its sessions. The client publishes the message again as new, subscribes again, and receives messages. |
| `test_keep_alive_and_a_lost_pingresp` | both | Keep-alive 1 s: PINGREQ 1.000 s after CONNACK. The proxy drops a PINGRESP; the client gives up the connection 1.00 s later (`MQTT_PINGRESP_TIMEOUT_MS`) and reconnects to its session. |
| `test_a_message_larger_than_the_buffer_mqtt3` | 3.1.1 | A 1000-byte message to a 256-byte buffer is discarded and the connection stays up, when the whole packet has already arrived. |
| `test_a_message_larger_than_the_buffer_mqtt5` | MQTT 5 | The broker never sends the 1000-byte message, because CONNECT said 256 bytes is the most the client takes. |
| `test_a_refused_connect_says_why` | MQTT 5 | The proxy turns CONNACK into "not authorized" (0x87). The client reports the code, backs off and connects. |
| `test_a_refused_publish_says_why` (an empty property list, and a reason string) | MQTT 5 | The proxy turns a PUBACK into "not authorized". The client reports it, with the reason string if there is one, to the application, keeps the connection, and does not resend. |
| `test_a_disconnect_from_the_server_says_why` | MQTT 5 | The proxy sends DISCONNECT "session taken over" (0x8E) with a reason string. The client reports both and reconnects to its session. |

## Measurements

Linux, x86-64, in the container; 5 runs of each build. The two versions
behave the same.

| | MQTT 5 | MQTT 3.1.1 |
|---|---|---|
| Longest step, any test | 0.06 to 0.16 ms | 0.06 to 0.14 ms |
| Steps with a partial packet, one byte per read | 325 | 323 to 324 |
| PINGREQ after CONNACK, keep-alive 1 s | 1.000 s | 1.000 s |
| Connection given up after a lost PINGRESP | 1.001 to 1.002 s | 1.001 to 1.014 s |

Code size for a Cortex-M4 (`arm-none-eabi-gcc -Os -mthumb`, no logging),
from `scripts/size.sh`. coreMQTT is measured as linked by a program that
uses the same functions as the client (`size/`), with unused code removed:

| Bytes | coreMQTT 5.0.2 | coreMQTT 2.3.1 |
|---|---|---|
| `core_mqtt.c` | 5,374 | 2,654 |
| serializer (with properties in 5.0.2) | 7,159 | 1,483 |
| `core_mqtt_state.c` | 886 | 886 |
| **coreMQTT, linked** | **13,419** | **5,023** |
| the connect step, `mqtt_conn.c` | 460 | 360 |

coreMQTT 5 is bigger even without MQTT 5 features, because CONNACK,
PUBLISH and the acknowledgements may carry properties that it must parse.
MEM-2 allows 24 KiB for the core, coreMQTT and PAL: with MQTT 5 that leaves
about 10.6 KB for the core and PAL (architecture, R-11).

RAM: coreMQTT's context is 140 bytes with 5.0.2 and 80 with 2.3.1. The step
keeps a CONNACK buffer of 128 bytes with MQTT 5 (4 with 3.1.1), and uses
112 bytes of stack for CONNECT. The PoC's whole client state is 7.0 KB on
x86-64 with MQTT 5, of which 4 KiB is coreMQTT's receive buffer (set to
1 KiB in the tests) and 2 KiB the send queue.

## Findings

1. **coreMQTT 5.0.2 drops the connection on a valid acknowledgement, unless
   the client asks for problem information.** When CONNECT has properties
   but no Request Problem Information, coreMQTT takes it as 0. MQTT 5 says
   it is 1 when absent (3.1.2.11.7). With 0, coreMQTT rejects any PUBACK,
   PUBREC, PUBREL or PUBCOMP that has a property list, even an empty one, as
   a bad response, and the connection is dropped. Mosquitto happens not to
   send an empty list; other brokers may. The client sets Request Problem
   Information to 1, which also lets brokers send reason strings. Without
   properties, `MQTT_Connect()` adds only Maximum Packet Size and keeps the
   right default, but a persistent session needs Session Expiry. Found by
   `test_a_refused_publish_says_why`.
2. **coreMQTT 5.0.2 can't read the properties of most incoming
   packets.** For a PUBACK, PUBREC, PUBREL, PUBCOMP, SUBACK, UNSUBACK or
   DISCONNECT, the property buffer's end (`currentIndex`) is left at 0, so
   `MQTT_GetNextPropertyType()` and every `MQTTPropGet_*` function find
   nothing: the server's reason strings are lost. The client gives them a
   copy of the buffer with its end set. Found by
   `test_a_disconnect_from_the_server_says_why`; the PUBACK case by
   `test_a_refused_publish_says_why` and `probes/reason_strings.c`.
   coreMQTT's main branch fixes SUBACK and UNSUBACK, not yet released.
   This PoC first also reported that `MQTT_GetNextPropertyType()` never
   reads the type byte; that was a symptom of the same bug, and is
   withdrawn. Findings 1 and 2 are UP-1 and UP-3 in
   docs/upstream-issues.md, checked upstream and to be reported.
3. **Both coreMQTT versions can connect without waiting, through their
   public API.** The replay keeps `MQTT_Connect()` in charge of the session,
   so nothing it does is duplicated. An upgrade keeps working as long as
   `MQTT_Connect()` sends one CONNECT and reads one CONNACK: if coreMQTT's
   CONNECT differs in length, or it reads less than the CONNACK, the step
   fails with `MQTTIllegalState`.
4. **coreMQTT 5.x is MQTT 5 only, and still waits for CONNACK.** No version
   offers option C, and 3.1.1 needs 2.3.x. Its MQTT 5 support costs 8.4 KB
   more than 2.3.1 for the same use, and this PoC alone met two bugs: it
   is new (5.0.0, March 2026).
5. **With 3.1.1, a packet larger than the buffer is only safe if it has all
   arrived** (MQTT-8). coreMQTT 2.3.1 discards it in one call, reading the
   rest with `recvExact()`. If the rest is not there yet, the read fails and
   the connection is dropped. A QoS 1 message discarded this way is never
   acknowledged, so a persistent session redelivers it after each
   reconnect. Read from the code; the test covers only the case where the
   whole packet has arrived. MQTT 5 avoids this: the client's Maximum
   Packet Size makes the broker drop such a message instead of sending it.
   A 3.1.1 build should look at the fixed header first
   (`MQTT_ProcessIncomingPacketTypeAndLength()` is public), and skip an
   oversized packet over several steps in the transport.
6. **A send timeout of 0 makes coreMQTT 2.3.1 log an error after every
   send.** `sendBuffer()` checks the time after each successful send too,
   and with 0 it always logs "Unable to send packet: Timed out", although
   the send succeeded. With 1 it is silent. It is safe because the
   transport never returns 0 and coreMQTT's clock does not move within a
   step. But `sendMessageVector()` would spin forever if the transport
   returned 0 with such a clock: rule 1 is a must, not a nicety.
7. **The loop must look at coreMQTT's buffer, not only the socket.** A
   packet already read into coreMQTT's buffer does not wake `poll()`. The
   step keeps calling `MQTT_ProcessLoop()` while `index` (a public field)
   is not 0, within its bound.
8. **The next deadline needs coreMQTT's keep-alive state.** coreMQTT has
   no function that says when it next wants to run. The client reads
   `lastPacketTxTime`, `waitingForPingResp` and `pingReqSendTimeMs`, which
   are public fields, and repeats coreMQTT's rule (keep-alive capped at
   `PACKET_TX_TIMEOUT_MS`). With MQTT 5, the keep-alive is the server's if
   it sets one in CONNACK; coreMQTT uses it, and so does the deadline. It
   does not cover the PINGREQ coreMQTT also sends after
   `PACKET_RX_TIMEOUT_MS` (30 s) without received data, which only matters
   with a keep-alive above 30 s.
9. **coreMQTT 5's callback can push back.** Returning false asks coreMQTT
   to hand the same packet over again on a later `MQTT_ProcessLoop()`. It
   lets the application refuse a message it has no room for, without
   losing it. 2.3.1's callback returns nothing.
10. **coreMQTT's callback and clock have no context pointer.** `getTime`
    takes no argument, so the step's time is a static, and there is one
    client per process. The callback gets the `MQTTContext_t`, from which
    the client finds itself with `offsetof`.
11. **coreMQTT logs errors on normal paths.** A DUP resend logs "Collision
    when adding PacketID", and a lost connection logs two errors before the
    client logs its own event. The client's logs should not pass
    coreMQTT's errors on as errors.
12. **Name resolution and TLS are not part of this PoC.** The device takes
    an IPv4 address, and speaks plain TCP to the proxy. For TLS, the
    transport has one more case to handle: Mbed TLS may hold decrypted bytes
    that `poll()` cannot see (`mbedtls_ssl_get_bytes_avail()`), like
    finding 7.

## What is left

- Report findings 1 and 2 to coreMQTT (docs/upstream-issues.md, UP-1,
  UP-3 and UP-6).
- The spike: TLS through Mbed TLS in the same transport, with the
  handshake as steps, and c-ares (D-13). Measure the core and PAL against
  what MEM-2 leaves with MQTT 5 (R-11).
- The reason string of a refused CONNACK: coreMQTT parses CONNACK's
  properties inside `MQTT_Connect()` and keeps only the limits, so the
  step would have to read it from its own copy.
- Finding 5, for the 3.1.1 build: the skip of an oversized packet, and a
  test with a packet that arrives in pieces.
- The command queue from other tasks (section 4.3), and unit tests of the
  state machine with a fake PAL and a clock across the 32-bit wrap.
