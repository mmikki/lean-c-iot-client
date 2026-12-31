# Cloud interoperability: what servers may do differently

Status: **notes for further thinking**, started on 2026-12-16 from the
tests of step 16 (api-design.md, section 27). It collects what the
client does when an MQTT server uses the freedom the standard gives it,
what the tests have found, and the questions it raised. All are decided
but question 8, which waits for AWS IoT Core. Decisions,
when made, go to the requirements and api-design.md; this page keeps
the questions and the reasons.

CLOUD-1 says the client works with any MQTT server that supports MQTT 5,
or 3.1.1 with the 3.1.1 build. Its tests run Mosquitto, the fake broker
and, for a subset, EMQX (api-design.md, section 27); AWS IoT Core comes
with milestone 3.

## 1. What a server tells the client, and what the client does

MQTT 5's CONNACK carries the server's limits (MQTT 5, 3.2.2.3). MQTT
3.1.1's has none: the client assumes everything it uses is allowed.

| The server's | The client | Tested |
|---|---|---|
| Maximum Packet Size | A message larger fails at once (`IOTC_E_TOO_LARGE`); a QoS 1 message still to resend after a reconnect to a server with a lower limit fails then, given back to the application as `IOTC_PUB_FAILED` with `why` `IOTC_FAIL_TOO_LARGE`, its place freed (issue #7). It isn't held for a larger server: holding it would let such a server keep the device's QoS 1 places taken. The forwarder holds a message within the profile's limit but over this server's until the next connection, while later ones on other topics pass it, and says so once (`fwd.over_server`); one over the profile's is dropped (`fwd.too_large`, question 2). A registration larger is said once (`reg.failed`, `server_too_small`) and not sent again on that connection; a reconciliation message larger is said once (`recon.failed`, `server_too_small`) and tried at the resend time (CLOUD-8, question 7). | `test_session.c`, `test_fwd.c`, `test_reg.c`, `test_recon.c` |
| Receive Maximum | QoS 1 publishes wait for a place. The forwarder logs `fwd.window` if it is below its window. | `test_session.c`, `test_fwd.c` |
| Maximum QoS 0 | A QoS 1 publish fails, the connection stays. The forwarder holds QoS 1 messages (stall cause `qos`) and lets QoS 0 pass, and logs `fwd.cloud_limits`. | `test_session.c`, `test_fwd.c` |
| Retain Available 0 | A retained publish fails, the connection stays. The forwarder holds a retained QoS 1 message until a connection that keeps it, while later ones on other topics pass it, counted (`no_retain`); it drops a retained QoS 0 (`qos0_stall`), and logs `fwd.cloud_limits` (question 4). | `test_session.c`, `test_fwd.c` |
| Wildcard Subscription Available 0 | A wildcard subscription fails, the connection stays. Both configuration models need one (`config/+`, `cfg/#`): they say so once (`reg.failed` or `recon.failed`, `no_wildcards`) and don't subscribe on that connection. The simple model's is a refusal registration takes as the server's (REG-6). | `test_session.c`, `test_cfg_simple.c`, `test_recon.c` |
| Server Keep Alive | A shorter one is used in place of the client's. A longer one, or 0, which is none, changes nothing: the device says itself how soon it finds a dead connection, and MQTT 5 allows a ping at any time (3.1.2.10). If the application set its own to 0, the server's is used, whatever it is. The forwarder's connection to the local broker does the same. | `test_session.c`, `test_local_leg.c`, `test_hostile_server.py` |
| Topic Alias Maximum | Not used: the client sends no aliases. | — |
| Subscription Identifiers, Shared Subscriptions Available | Not used by the client's modules; an application's subscription that needs them fails as above. | — |
| Assigned Client Identifier | Not used: the client always sends its ID, the serial. | — |
| Server Reference (with 0x9C, 0x9D) | Not followed: the client connects again to its own server, after its backoff. | — |
| Reason Strings | Logged with the refusal they come with. | `test_session.c` |
| A property left out | MQTT's default for it, whatever an earlier server said (UP-15). | `test_session.c` |

The client has a limit of its own: with MQTT 5 it announces its Maximum
Packet Size, and a server sends nothing larger (but see section 2: too
many of them still stop what comes after). MQTT 3.1.1 has no such
announcement. The device drops a message too large for it (MQTT-8), and
acknowledges it if it came at QoS 1. **With MQTT 3.1.1 the server then
believes that it arrived,** as its PUBACK can't say otherwise. The device
logs and counts it (`mqtt.dropped`).

## 2. What the tests have found

- **A subscription the client couldn't send was asked for again at
  once** (registration, the simple model): a loop with no time passing
  on a server whose Maximum Packet Size is below the SUBSCRIBE. Fixed
  in 0.2.1: they wait their retry time.
- **The forwarder tried a message the cloud forbids again at once:**
  QoS 1 to a server of Maximum QoS 0, or retained to one without
  retain. A loop, as above. Fixed with section 1's behaviour (step 16,
  27a).
- **Without wildcard subscriptions the configuration models waited
  silently for good,** asking every 100 ms or 10 s, and registration
  with the simple model never completed. Fixed with section 1's
  behaviour (27a).
- **A server's limits outlive its connection.** coreMQTT 5.0.2 sets the
  server's limits to MQTT's defaults once, at `MQTT_Init()`; a CONNACK
  updates only the properties it carries. A later CONNACK without one
  leaves the earlier server's value: after a connection that said
  Maximum Packet Size 128, a 300-byte publish fails on the next one,
  which set no limit; the same holds for Maximum QoS, Retain Available,
  wildcards and Receive Maximum. MQTT 5 says a property left out means
  its default. coreMQTT also lowers its count of QoS 1 records to a
  server's Receive Maximum and never raises it: one server's limit of 1
  held every later connection to one QoS 1 publish in flight. Found in
  27a, 2026-12-16. Fixed: the core sets the server's limits back to
  MQTT's defaults before each CONNACK is read (UP-15 in
  [upstream-issues.md](upstream-issues.md), to report).
- **A few messages too large made a device deaf for good, with MQTT
  3.1.1.** The client dropped them without a PUBACK. Mosquitto has at most
  20 messages under way to a client, so after 20 of them it sent the
  device nothing more at QoS 1, and a new connection or a restart of the
  device began with the same 20. Found on 2026-12-31. Fixed: they are
  acknowledged.
- **With MQTT 5 the same happens in the servers, and the client can't
  help.** Mosquitto 2.0.21 and EMQX 6.3.3 discard a QoS 1 message over the
  device's Maximum Packet Size, as they should, but seem to go on counting
  it as under way. After 20 of them Mosquitto, and after 32 EMQX, sends
  the device nothing more at QoS 1. With a kept session, Mosquitto frees
  20 at each new connection, and EMQX freed none in three. Found on 2026-12-31, not reported yet. **So the cloud must check
  the size before it publishes** (`max_packet`, in the registration).
- **Against EMQX** (27c), the same system tests pass as against
  Mosquitto, on both MQTT versions. Where the servers differ, the
  client is right with both (section 3).

## 3. Where Mosquitto and EMQX differ

As the system tests see them, both run with the same rules (devices
publish on `d2c/{serial}/#` and subscribe to `c2d/{serial}/#`).

| What | Mosquitto | EMQX | The client |
|---|---|---|---|
| A subscription the rules don't allow, such as another device's topic or `#` | Granted. Its rule decides what is delivered, and nothing is delivered. | Refused: SUBACK 0x87 (0x80 with 3.1.1). | Reports a refusal (`app.subscribed` ok false, `mqtt.refused`). Either way, nothing arrives. |
| A publish the rules don't allow | PUBACK 0x87 with MQTT 5; dropped unseen with 3.1.1 | The same | Reports the refusal with MQTT 5 (CONN-9). |
| A session across a restart of the server | Kept (persistence) | Lost: sessions are kept in memory unless durable sessions are enabled | Finds `session_present` false and subscribes again by itself (MQTT-6), and logs `mqtt.resubscribed` when they are all answered. |
| Its log | Logs each connection with its user name | Doesn't log connections at the info level | — |
| Rules changed while a device is connected (probed: api-design.md, 32.2) | `acl_file` reloaded by SIGHUP: applies to each message from then on, and the connection stays up. The dynamic security plugin ends the connection when a client's roles change. | Checks a publish when it is made, so rules loaded again (`emqx ctl conf load`) apply to connections already up; a subscription only when it is made; may cache its decisions. Its kick is a DISCONNECT 0x98 with MQTT 5, a close with 3.1.1 (`test_authorization.py`) | Unaffected, until a refusal; a kick is retried at the normal backoff (CONN-9) |
| Refusing one certificate's identity (probed: api-design.md, 32.9) | Not by itself: with `use_identity_as_username`, the dynamic security plugin lets in a client it doesn't know, and one it has disabled | Its ban list | A refused CONNACK is a refusal (CONN-9, CONN-10) |

## 4. The questions

1. **A failure doesn't say why.** `IOTC_PUB_FAILED` and a failed
   subscription mean "not sent": gated, disconnected, the session lost,
   or forbidden by the server. A module can't tell what passes from what
   won't, so each guesses: section 2's loops came from guessing
   "passes". The connection info now tells a module the server's limits
   up front; a reason in the event would let it tell afterwards too.

   **Decided by the owner on 2026-12-21** (MQTT-11). The event says why,
   by the client's own judgement: `published.why` and
   `subscription.why`, an `iotc_fail_t`:

   | Reason | Where it comes from | May it pass later? |
   |---|---|---|
   | `GATED` | A module holds the application's publishes (REG-8) | Yes, once the gate opens |
   | `DISCONNECTED` | No connection when its turn came, or it ended before the answer | Yes, on a connection |
   | `SEND` | The transport failed as it went, and the connection with it | Yes, on the next |
   | `SESSION_LOST` | In flight when a clean session ended | Unknown: it may have arrived, so sent again it may come twice |
   | `TOO_LARGE` | Over the server's Maximum Packet Size, or the send buffer | Not on this connection |
   | `NOT_ALLOWED` | QoS 1, retain or a wildcard the server's CONNACK doesn't allow | Not on this connection |

   A refusal by the server keeps `NONE`, with its code and string in
   `server`, as before. The client's modules use it for a subscription:
   over the server's limit (`server_too_small`) or not allowed by its
   CONNACK (`not_allowed`), registration, the simple model and the
   reconciled model say so once and ask again only on the next
   connection, rather than after a while on the same one. The other
   reasons may pass, so they keep their retry after a while. No test
   server can make a module's subscription `NOT_ALLOWED` today, as the
   models check for wildcards at the connection; the unit tests give
   the modules the event directly.
   The forwarder is unchanged: whether it holds a QoS 1 message too
   large for the server is issue #7's question.

   A field in the event, rather than a function to call during the
   callback, because the reason belongs with the event it explains. It
   sits in what was padding, so no field moves and the event keeps its
   size on 32 and 64 bits (a test checks); the pack still counts the
   struct's text as changed, so it is listed under Breaking.

   **Security.** A server chooses, through its limits, which reason the
   device sees. So a reason only changes when a module tries again and
   what it logs, never what is sent: no lower QoS, no flag left off, no
   smaller message. Nothing of it outlives the connection. It carries
   none of the server's text: the server's string stays in `server`,
   valid only during the callback. And its logs follow CLOUD-8's: once
   a connection, not at each try.
2. **How long may QoS 1 wait for a cloud that takes it?** On a server
   of Maximum QoS 0 the forwarder holds QoS 1 messages until a
   connection that takes QoS 1, which may never come; the local broker
   holds them too, and its own limits decide what then. A time limit,
   after which they are dropped and counted, would bound it; sending
   them at QoS 0 would not keep their guarantee.

   **Decided by the owner on 2026-12-21: a server's limits count as an
   outage, with no time limit of their own.**

   | Option | What changes | A server in an attacker's hands can |
   |---|---|---|
   | **A, chosen** | A message within the cloud profile's limit but over one server's Maximum Packet Size waits for the next connection, as QoS 1 waits on a server of Maximum QoS 0; later messages on other topics pass it. Only one over the profile's limit is dropped. | only delay messages, as an outage does |
   | B | A, and a time limit after which held messages are dropped | erase what is held, by keeping its limits past the time limit |
   | C | As before: a message over the server's limit dropped, and acknowledged to the local broker | erase every message over a small limit it advertises, for good |

   - **No time limit:** what bounds the wait is what bounds an outage:
     the message's own expiry, and the local broker's queue limits,
     sized for the longest stall the product must survive (FWD-34).
     A time limit would let a server erase the backlog by keeping its
     limits for longer.
   - **The profile is the product's limit,** chosen by the integrator.
     Over it, a message never goes: dropped and said at error level,
     once a connection (`fwd.too_large`), as it means a sender that
     doesn't know the product's limit. The forwarder guide asks for the
     local broker's `max_packet_size` at that limit, so such a sender
     is refused when it publishes, in its own error handling, where its
     tests find it: a message sent rarely could otherwise first meet
     the limit in production.
   - **Within it, the server's word:** the message waits in its window
     slot while later ones on other topics pass it, counted (`over_server`) and said
     once a connection (`fwd.over_server`). A cloud really smaller than
     the profile leaves such messages waiting until their expiry; the
     guide says to choose the profile of the cloud deployed to.
   - **The client's own publishes don't wait** (issue #7): a kept QoS 1
     publish too large for a new server is given back as
     `IOTC_FAIL_TOO_LARGE`. The client has a few QoS 1 places, shared
     with every new publish, and no broker behind it: holding there
     would let a server keep them taken. The application decides
     whether to send it again.
   - **Seeing it in the field** is a question of its own: issue #14.
3. **QoS 0 overtakes QoS 1** while the cloud takes no QoS 1: order
   between the two isn't kept. Does any integrator rely on it? Since
   question 2, a message held for one server's Maximum Packet Size is
   overtaken too, by later messages of either QoS.

   **Decided by the owner on 2026-12-21: order is kept per cloud
   topic.** A consumer that takes a topic's latest message as its
   current value, and the cloud's retained message on a topic, both
   rely on it; and since question 2, a server that advertises a small
   limit could otherwise plant a stale value: a large older message,
   held, arriving after a newer one.

   | Option | Order kept | Against |
   |---|---|---|
   | **A, chosen: per cloud topic** | Nothing overtakes an older message on its own cloud topic. A later QoS 1 waits behind it; a later QoS 0, which can't wait, is dropped and counted (FWD-16). Other topics pass. | One message held back holds its own topic until the next connection, or until it expires |
   | B: none, documented | Neither | Every consumer must order by the payload; a retained value can still be overwritten by a stale one |
   | C: across all topics | Everything | One oversized message stalls the whole up direction, and on a server of Maximum QoS 0 every QoS 0 is dropped while any QoS 1 waits |

   The cloud topic is the one after the rule's template, so local topics
   that map to one cloud topic keep their order with each other. Across
   topics, order isn't promised: the forwarder guide says so.
4. **A retained message without its flag** loses what retain was for: a
   new subscriber gets no last value. Should a rule say whether to send
   it anyway, or hold it?

   **Decided by the owner on 2026-12-21: it waits, as for the other
   server limits.** Sent without its flag, it would do worse than lose
   its value: the cloud's older retained message on the topic would stay
   its value for every new subscriber, until the next retained one. A
   server in an attacker's hands, advertising Retain Available 0, could
   freeze the cloud's retained values so, past its own time in control;
   on a topic updated rarely, for days.

   | Option | What changes | A server in an attacker's hands can |
   |---|---|---|
   | **A, chosen: wait** | A retained QoS 1 message waits for a connection that keeps retained messages, as for question 2; later messages on other topics pass it, its own topic waits behind it (question 3). A retained QoS 0 can't wait: dropped and counted (FWD-16). | only delay them, as an outage does |
   | B: send without the flag, documented | As before | freeze the cloud's retained values at stale ones |
   | C: send without the flag, then send the latest again flagged on a connection that keeps it | A second local subscription that replays the local broker's retained messages | only delay them; but replayed values may be stale, and some brokers deliver overlapping subscriptions twice |

   - **Counted,** in `iotc_fwd_stats_t`'s `no_retain`, so a fleet sees
     it (issue #14); `fwd.cloud_limits` says once a connection that the
     server keeps none.
   - **A cloud that keeps no retained messages at all,** with a rule
     that asks for retain, leaves that rule's topics waiting until their
     messages expire: a visible failure, not a silent one. The rules
     come from the cloud (FWD-25), which knows whether its broker keeps
     retained messages; the forwarder guide says not to ask for retain
     there.
   - **The client's own retained publishes** fail on such a server, as
     before (`IOTC_FAIL_NOT_ALLOWED`): the application decides.
5. **A stall that changes cause is reported by its last one:** a QoS
   stall ended by a lost connection counts as `disconnected`.

   **Decided by the owner on 2026-12-21: each cause keeps its time.**
   Counted by its last cause, a server's own limits (`qos`, held for
   questions 2 to 4 as an outage) read as network loss when the stall
   ends with a lost connection, which a server in an attacker's hands
   can cause too; and a fleet's `stalled_ms` by cause, how operations
   see why forwarding stops, points at the wrong cause.

   | Option | What changes | Against |
   |---|---|---|
   | **A, chosen: time split by cause, one stall** | Each cause's time within a stall goes to its own `stalled_ms`. The stall counts once, in `stalls` under the cause that began it, and `fwd.stall` gives that cause and the one it ended under (`last_cause`). | A log key more |
   | B: a new stall at each change of cause | Each part counted and said as a stall | Causes that alternate, such as `rate` and `slots_full`, give bursts of `fwd.stall`; parts shorter than `stall_report_ms` lose their time |
   | C: as before, documented | — | The wrong cause stays in the fleet's data |

   - **The sum of `stalled_ms` is the stall's length,** each
     millisecond under the cause in force then.
   - **A stall still going shows in no counter** until it ends, which
     may be hours. Seeing it while it lasts belongs with the regular
     performance telemetry of issue #14.
6. **Server Reference** (a server moving its clients elsewhere) isn't
   followed. AWS IoT Core doesn't use it, as far as we know; EMQX may.
   Should the client follow it, and how would that fit the identity's
   server name and the TLS checks?

   **Decided by the owner on 2026-12-21: never followed, by design
   (CONN-11).** The device connects only where the integrator
   configured it, with the trust configured. A reference, in a CONNACK
   or a DISCONNECT, is logged once (`mqtt.server_reference`, with the
   reason code but not the text, which is the server's), and the device
   reconnects to its configured host after the normal backoff.

   | Option | What it means | A server in an attacker's hands can |
   |---|---|---|
   | **A, chosen: never follow** | As before, now decided, logged and tested | only make the device reconnect to its configured host |
   | B: follow within a local allowlist | The integrator lists the hosts; TLS checks the configured name or the listed one; nothing kept past the connection | move devices between the listed hosts, with code and configuration added to the security core for little gain |
   | C: follow freely, TLS checking the referenced name | MQTT 5's full behaviour | send the device, its identity, its control and its data to any host with a certificate the trust anchors accept |

   - **Following one opens questions with no safe default:** which
     name TLS checks (the referenced one accepts anyone the trust
     anchors accept, which with a public CA is almost anyone; the
     configured one only works within one cluster, which a load
     balancer already covers); whether a "server moved" is kept, which
     lets a server outlive its control, as questions 2 to 5 and RCN-22
     guard against, or not, which makes it pointless; where the
     device's certificate and serial are shown; and how loops end.
   - **The new server would run the device:** the cloud is
     authoritative for its configuration (RCN-21), and whatever server
     the device reaches answers its registration and sends its rules
     and domains. One redirect done wrong could hand an integrator's
     whole fleet to someone else, for good.
   - **So any implementation needs a careful security design of its
     own first,** one that weighs each of these with the integrator's
     safety, and the fleet's, as its measure, and is decided by the
     owner; not a change to the connection code alone.
   - **Not needed:** EMQX's node evacuation and rebalancing work without
     it, when the device's host is the cluster's load-balanced name: the
     device reconnects there and reaches another node. The cloud guide
     says so.
7. **A server too small for the device's own messages.** A
   registration or a reconciled report larger than the server's Maximum
   Packet Size can never go on that connection; registration says
   `too_large` at each try, the reconciled model only that its report
   wasn't queued. Should both say once, at the connection, that the
   server is too small, as RCN-5 does at start for the profile's limits?
   (The simple model's acknowledgements are smaller than the
   registration, which goes first.)

   **Decided by the owner on 2026-12-21** (CLOUD-8). Both say it once a
   connection, at the first message that doesn't fit, as `reg.failed`
   or `recon.failed` with the reason `server_too_small`, the message's
   size and the server's limit. A new reason, not `too_large`, so that
   a log tells a build that can't work from a server that is too small.
   Registration then sends nothing more on that connection: the limit
   holds for the whole connection, so another try can't pass. A
   reconciliation message is lost, as QoS 0 allows, and tried at the
   resend time, as before. Said at the first message rather than by a
   check at CONNACK, because that measures the message the device
   actually sends, not the largest it could.

   **Security.** The limit is the server's word, and a server may be in
   an attacker's hands for a while. A server that small can only stop
   the device's messages, which a server it controls can do anyway, by
   refusing or dropping them; the design adds nothing to that, and
   makes sure of these:
   - **Nothing cut down to fit:** a message is sent whole or not at
     all, so a server can't make the device send a registration without
     a section, or a report without a part.
   - **Nothing kept:** the limit, and that it was said, last only for
     their connection; the next starts afresh, so a server's influence
     ends with its connection. It doesn't count toward the mqtt
     domain's fallback (RCN-22), which counts how connections end.
   - **Shut, not open:** registration's gate stays shut, so the
     application's messages wait (REG-8).
   - **Any value taken safely:** MQTT 5 allows 1 to 268,435,455 (coreMQTT
     refuses 0); a test takes a one-byte limit.
   - **Bounded logs:** once a connection rather than at each try, so a
     server can't make the device fill its log; reconnects are bounded
     by the backoff (CONN-9).
   - **Visible:** at error level. A cloud's limit doesn't shrink in
     normal operation, so a fleet that starts saying it is worth an
     alert.

   Splitting the audit report at the server's limit, which is the only
   report that can be split, was left out: it would make the device
   write its counters more often for a small server, and question 7
   asks only that it be said.
8. **Cloud-specific limits** the profiles hold today (topic length and
   levels, keep-alive range, publish rate) are each cloud's documented
   ones. To check with milestone 3, against AWS IoT Core itself: its
   Maximum QoS, Receive Maximum and Maximum Packet Size as its CONNACK
   gives them, its session expiry, retained messages, and how it
   refuses.
9. **Azure IoT Hub (CLOUD-3)** fixes its device topics
   (`devices/{id}/messages/events/` and its own for commands and
   twins), which the client's layout (`d2c/{serial}/...`) doesn't
   match: a profile would have to map topics, not only limits. To check
   before planning it, as with its MQTT 5 support.

   **Decided by the owner on 2026-12-22: postponed (D below).** MQTT 5
   matters too much to the client to build on IoT Hub's MQTT 3.1.1, so
   this is analysed again when IoT Hub's MQTT v5 connection profile is
   generally available. What Microsoft's documentation said on
   2026-12-22:
   - **IoT Hub, classic profile:** MQTT 3.1.1 only, and only its own
     topics ("it only supports the documented topic names and topic
     filters"): telemetry on `devices/{id}/messages/events/`, messages
     to the device on `devices/{id}/messages/devicebound/#`, at most
     five subscriptions. The CONNECT carries the user name
     `{hub}.azure-devices.net/{deviceId}/?api-version=2021-04-12` and
     the device ID as client ID. It doesn't keep retained messages,
     closes the connection on a QoS 2 publish, takes a keep-alive of at
     most 1177 s, and messages of 256 KB up and 64 KB down. A device is
     held to its own topics, but there is nothing finer, so the broker
     can't hold a device to its registration until the cloud releases
     it (CLOUD-7).
   - **IoT Hub, MQTT v5 connection profile:** in preview, "shouldn't
     be used for production", chosen only when a hub is created, in
     five regions. Custom topics are publish only, from templates with
     `{deviceId}`; a device can't subscribe to them, and the cloud
     can't send it messages, only twins and direct methods. It
     "doesn't support topic-level RBAC for devices": a device could
     publish on another's topic, against CLOUD-6.
   - **Azure Event Grid's MQTT broker** (Event Grid namespaces) is a
     general MQTT broker, MQTT 5 and 3.1.1: QoS 0 and 1, retained
     messages, messages of 1 MB, topics of 256 bytes and 15 levels, a
     keep-alive of at most 1160 s, 50 subscriptions a session. Its
     topic spaces grant topics per client
     (`${client.authenticationName}`, `${client.attributes.x}`), and
     its client groups are queries on attributes, so CLOUD-7's limited
     and released devices could be two groups. It takes the client's
     name from the certificate's subject DN or a SAN, not from the
     subject's serialNumber alone.

   | Option | What it means |
   |---|---|
   | A: Event Grid's MQTT broker as CLOUD-3's Azure | A profile of its limits and a cloud-guide section: the client's layout and security model as they are, CLOUD-3 reworded |
   | B: IoT Hub classic, topics mapped | A mapping layer in the core, a user name, the 3.1.1 build only; CLOUD-7 held only by the backend, not the broker |
   | C: IoT Hub's MQTT v5 profile | Not now: a preview, nothing sent to the device, no per-device topic authorization |
   | **D, chosen: postponed** | These findings kept; analysed again when IoT Hub's MQTT v5 profile is generally available, with subscriptions and per-device authorization to check then |

   A stays possible meanwhile, as CLOUD-1 already covers any MQTT 5
   server; it wasn't chosen now because CLOUD-3 asks for IoT Hub.
10. **The time between a reconnect and a subscription made again.**
    **Decided by the owner on 2026-12-16** (B and D below).

    On a server that lost the session, a message to the device after
    it has connected but before its new SUBACK is lost, even at QoS 1:
    MQTT delivers only to a subscription the server has. EMQX's system
    test hit this.
    - **When it happens:** the server restarted without persistent
      sessions, or the device was away longer than its session expiry,
      or the server dropped the session for its own reasons.
    - **What the client did:** it makes the subscriptions again by
      itself, a few at a time as its queue allows. It tells the
      application only of a refusal. Neither the application nor the
      cloud could know when messages reach the device again.
    - **Who is affected:** only subscriptions the core keeps and makes
      again by itself: the application's, such as commands, and the
      forwarder's down subscription. Registration and the configuration
      models subscribe on every connection, and wait for the SUBACK
      before they send. The cloud answers only what they sent, so its
      answer always finds the subscription.

    The options were:
    - **A.** An event to the application when every subscription is
      back.
    - **B.** A log event.
    - **C.** A "ready" message to the cloud, in the contract.
    - **D.** A rule for the cloud: a command expects a reply and is
      sent again without one, and state goes as configuration or
      retained.

    **Decided: B and D.**
    - **B:** the core logs `mqtt.resubscribed` once, when every
      subscription made again has its answer. It gives `subs`, the
      number the server granted, and `ms`, the time since the CONNACK:
      how long the gap lasted. A refusal is said apart, as before. The
      tests are in `test_resume.c`; the EMQX restart test
      (`test_messages.py`) waits for it.
    - **D:** the rule is in [cloud-guide.md](cloud-guide.md), section 7.
      A cloud that waits for replies already copes with the gap by
      sending again, and a command can be lost for other reasons too.
    - **A and C** stay possible, if a product must know the moment it
      can receive, for example to report itself online only then. A
      changes the public API, and C the device–cloud contract.
11. **Trust on reconnect, a device the cloud no longer trusts, and a
    lost device.** Raised by the owner on 2026-12-17; **the owner's
    views on the options are below; A to D are done, and E is out of
    scope** (the notes at its end).

    The owner's first idea: every device with a valid certificate may
    connect; a revoked one is refused; with `session_present` false the
    device enters a limited mode and reports its state in full, for the
    cloud to accept or reconfigure it; with `session_present` true it
    takes the reconnect as routine.
    - **What the client does today:** on every connection, whatever
      `session_present` says, registration closes the gate (REG-8), the
      cloud must acknowledge a new registration, and the reconciled
      model then sends its full report. `refused` (REG-6) keeps the
      device quiet on the connection, and away from registering for the
      refused delay. Skipping this on a kept session would weaken it.
    - **Why `session_present` can't say the cloud trusts the device:** it
      is the broker's fact, not the cloud's. Persistence, session
      expiry, failover and restarts decide it; the device service may
      have changed its mind meanwhile. It fails open: to check a device
      again, the cloud must remember to discard its session too. A
      safety signal must fail closed, as a check on every connection
      does. What it would save is small: the full report carries hashes,
      and the cloud fetches only the domains that differ.
    - **The device's gate is no security boundary.** A compromised
      device won't keep its own limited mode. The gate protects against
      an honest device that is out of date; a hostile one is stopped by
      the broker's ACLs and by refusing its identity. The cloud guide
      should say so.

    **Gaps found:**
    - **G1. The gate opens before the cloud has seen the state.** The
      registration announces the model and limits only (RCN-4); the
      gate opens at `stored`, and the full report goes at the same
      moment as the application's first publishes. The cloud
      acknowledges a device whose configuration it hasn't seen.
    - **G2. Queued messages arrive before the registration.** On a kept
      session, the broker delivers queued QoS 1 messages, old commands
      among them, right after CONNACK. The gate holds publishes, not
      what is received: a command queued for days can act on a device
      the cloud now wants held.
    - **G3. The device acts offline on its kept configuration** (RCN-14,
      RCN-21), by design. Neither a hold nor a quarantine reaches a
      device with no connection.
    - **G4. A device is deauthorized while connected.** Its next
      registration can be answered; the live connection needs the
      cloud to disconnect it, or to hold it on a topic it already has.
    - **G5. A device refused at the TLS layer retries every minute,
      for good.** A refused CONNACK (not authorized, banned) is a
      refusal: the device waits the refused delay (CONN-9;
      `IOTC_REFUSED_DELAY_MS`, 10 minutes), flat, without jitter or
      growth. But a certificate refused in the handshake, or by a fatal
      alert after it (TLS 1.3), is backed off as a lost connection:
      the normal backoff, at most `IOTC_BACKOFF_MAX_MS` (60 s), and a
      full handshake each time. Deauthorization at the first component
      that meets the identity, as the owner proposes below, shows the
      device exactly this.

    **The owner's points (2026-12-17):**
    - **Deauthorize, don't revoke.** Revocation is permanent and leaves
      no way back. The identity should rather be deauthorized by the
      component that first meets it, such as the TLS terminator or the
      broker's authentication, so a stolen device reaches as little of
      the cloud as possible, and can be authorized again when found.
      Revocation stays for keys known to be compromised. Revocation
      lists are also late: brokers often load them at start or on a
      timer, and a connection already up isn't checked again.
    - **A lost device must back off gracefully.** A technician may lose
      a device that stays connected to the network; operations, unable
      to account for it, treat it as possibly compromised and
      deauthorize it. With field processes that leave tens of such
      devices at a time, each must cost the cloud, and itself (battery,
      data plan), next to nothing: a delay that grows to hours, with
      jitter so a batch deauthorized together doesn't retry in step,
      and back to normal at the first connection that is accepted. G5
      is where the client falls short of this today.

    **The options:**
    - **A.** The registration carries each domain's hash, and the cloud
      may answer `hold`: registered, with the gate kept shut until the
      cloud has reconciled and released it. Fails closed, needs no
      `session_present`. Changes the registration schema, REG-6 and
      REG-8.
    - **B.** Commands carry an expiry: MQTT 5 Message Expiry, or a
      deadline in the payload that the cloud guide requires; or the
      client holds received messages from the application until the
      device is registered. Closes G2.
    - **C.** A refusal that retrying won't fix, at the TLS layer too
      (a fatal alert such as `certificate_revoked`, `access_denied` or
      `bad_certificate`, or a handshake refused for the client's
      certificate), is a refusal (CONN-9); and the refused delay grows,
      with jitter, up to a long maximum, set back by an accepted
      connection. Closes G5 and meets the second point.
    - **D.** Rules for the cloud in cloud-guide.md: deauthorize at the
      first component rather than revoke; quarantine with the broker's
      ACLs (only `register` and `cfg` topics), so a suspect device can
      still be inspected and reconfigured; disconnect a device when it
      is deauthorized; the gate is no access control.
    - **E.** A product policy for G3, not the client's: capabilities off
      after so long without an accepted registration. Possible through
      the application today.

    **The owner's views (2026-12-17):**
    - **A: yes.** Registration becomes the critical checkpoint. If a
      device has taken a bad configuration, by accident or from an
      attacker with an operator's stolen credentials, the integrator can
      hold it there, stop the damage, and let the real operator send the
      right configuration or firmware again.
    - **B: likely.** Sending commands only at QoS 0 would also close G2,
      but is probably too restrictive.
    - **C: yes,** with the long maximum the integrator's to set, as
      fleets differ.
    - **D: yes,** as good security and safety practice.
    - **E: out of scope.** An integrator who needs a specific offline
      behaviour is best served by a separate monitoring application,
      which can act on the device's availability.

    **To think through when planning:**
    - **A, the checkpoint's own authority.** An attacker with an
      operator's credentials may also be able to release a hold. A hold
      stops the damage only if releasing it takes more than changing a
      configuration: another role, a second person, or a signed
      configuration the device checks. That is the cloud's to decide;
      the guide should name it.
    - **A, a device already connected.** A hold is answered at the next
      registration. A device misbehaving now must be disconnected by the
      cloud (G4), or held by a message on a topic it already has.
    - **A, a configuration that breaks the connection itself,** such as
      a wrong `mqtt` domain, may keep the device from ever reaching the
      checkpoint. A fallback to the last configuration that connected,
      after so many failed connections, would cover it.
    - **The principle behind it (the owner, 2026-12-17): no remote
      operation may be irreversible, or end remote access for good.**
      Well-financed attackers have turned vendors' own management
      channels against their fleets; whatever the defences, one may get
      through, so the capabilities they find must be ones whose damage
      can be undone. Integrators are told so in
      [cloud-guide.md](cloud-guide.md), section 8; the client applies it
      to itself (the `mqtt` domain's limits, CONN-10's cap of a day).

    - **B, which expiry.** MQTT 5's Message Expiry is the broker's and
      needs no clock on the device, but the 3.1.1 build lacks it. A
      deadline in the payload works on both, but needs a trusted time on
      the device at connection. QoS 0 loses a command at any disconnect,
      which is why it is too restrictive.

    **C is done,** as step 17 (api-design.md, section 28; CONN-10),
    which closes G5. A fatal alert that refuses the device's certificate
    or access is a refusal, and the refused delay grows with jitter from
    10 minutes to 6 hours, never past a day. Both Mosquitto and EMQX
    refuse a device from an unknown CA with `unknown_ca` (48), after the
    handshake with TLS 1.3. A server's silent close isn't a refusal, and
    registration refusals wait for A.

    **A is done,** as step 18 (api-design.md, section 29; REG-13,
    REG-14), which closes G1: the registration carries the state's
    digest, and the cloud may answer `hold`. Its third point, a
    configuration that breaks the connection, is step 19 (section 30;
    RCN-22): the `mqtt` domain falls back by itself.

    **B is done,** as step 20 (api-design.md, section 31; REG-15),
    which closes G2: until `stored`, and while held or refused, the
    device drops what arrives on the application's and the forwarder's
    topics. A subscription the application marks for maintenance passes
    once held, so a held device can still be updated or restarted
    (`c2d/{serial}/maint`). The expiry is the cloud guide's: MQTT 5's
    Message Expiry for commands, and commands only after `stored`.

    **D is done,** as step 21 (api-design.md, section 32; CLOUD-7).
    The owner widened it (2026-12-19): every device is limited at the
    broker until the cloud releases it, so a new, held or quarantined
    device can only register and take its configuration and
    maintenance, and releasing a hold widens its authorization. The
    cloud guide says so, in sections 2 and 5; the client retries a kick
    at the normal backoff (CONN-9); and `test_authorization.py` runs it
    on Mosquitto and EMQX, both builds.
