# PoC-3: forwarding

Status, 2026-12-11: **all five questions answered**: feasibility
(Mosquitto in a stall), how often the forwarder reconnects, the local leg
(libmosquitto, and our own client on coreMQTT's codec, in the client's
loop), the forwarder against Mosquitto's bridge, and the bridge with a
PKCS#11 key. PoC-3 is planned in
[requirements.md](../../docs/requirements.md), section 6, and the design
it checks is in [architecture.md](../../docs/architecture.md), section 11.

## Question 1: does Mosquitto keep QoS 1 through a stall?

[`stall_check.py`](stall_check.py) runs a real Mosquitto 2.0.21 (the
version of Debian's libmosquitto) with each scenario's settings. A paho
client plays the forwarder:
- MQTT 5, with a fixed client ID, no clean start, and a 7-day session
  expiry;
- subscribed to `cloud/out/#` with QoS 1;
- like libmosquitto, it acknowledges a message as soon as it has read it.

During the stall, a publisher sends QoS 1 and QoS 0 messages,
interleaved, to topics under `cloud/out/`. Then the forwarder resumes, and
reads until the broker has been quiet for 2 s. The stall modes are:

- **read**: the forwarder stops calling its client's loop, so it reads
  nothing;
- **disconnect**: it disconnects cleanly and keeps its session;
- **drop**: it stops reading, then closes the socket without a word, as a
  crash would.

```sh
scripts/podman.sh python3 poc/forwarding/stall_check.py [SCENARIO ...]
```

### Results

Message sizes are 100 bytes unless the table says otherwise.
"Broker's drops" is the change in `$SYS/broker/publish/messages/dropped`.
Mosquitto's defaults are `max_inflight_messages 20`,
`max_queued_messages 1000`, no byte limit, `queue_qos0_messages false`,
`persistence false`, and `autosave_interval 1800`.

| Scenario | Mode | Published (QoS 1 / QoS 0) | Broker settings | QoS 1 arrived | QoS 0 arrived | Broker's drops |
|---|---|---|---|---|---|---|
| read-defaults | read | 500 / 500 | defaults | 500 | 500 | 0 |
| read-queue-full | read | 500 / 0 | queue 100 | **140** | n/a | 360 |
| read-bytes | read | 500 / 0, 1 KB | byte limit 100 KB | **121** | n/a | 379 |
| read-big | read | 400 / 0, 10 KB | queue 1000 | 400 | n/a | 0 |
| read-qos0-crowding | read | 50 / 500 | queue 100 | 50 | 500 | 0 |
| read-qos0-flood | read | 0 / 2000, 10 KB | defaults | n/a | 1266 | 734 |
| read-qos0-flood-mixed | read | 50 / 2000, 10 KB | queue 100 | **20** | 346 | 1674 |
| read-keepalive | read, keep-alive 5 s, 10 s stall | 50 / 50 | defaults | 50, 1 twice | 0 | 0 |
| drop-big | drop | 400 / 0, 10 KB | queue 1000 | 400, 20 with DUP | n/a | 0 |
| disc-defaults | disconnect | 500 / 500 | defaults | 500 | **0** | 0 |
| disc-queue-full | disconnect | 500 / 0 | queue 100 | **100** | n/a | 400 |
| disc-queue-qos0 | disconnect | 50 / 500 | queue 100, `queue_qos0_messages true` | **10** | 500 | **0** |
| disc-restart | disconnect, broker stopped and started | 500 / 500 | persistence | 500 | 0 | 0 |
| disc-restart-nopersist | as above | 500 / 0 | defaults | **0**, session gone | n/a | 0 |
| disc-crash | disconnect, broker killed | 500 / 0 | persistence | **0**, session gone | n/a | 0 |
| disc-crash-autosave | as above | 500 / 0 | persistence, `autosave_interval 1`, `autosave_on_changes true` | 500 | n/a | 0 |

Every QoS 1 message that arrived arrived in order. The full output is
reproducible with the command above.

### Findings

1. **Feasible.** Within the broker's limits, both stall modes keep every
   QoS 1 message, in order, and the persistent session survives a clean
   restart of the broker with persistence on (FWD-14).
2. **The limits are hard, and they count messages already in flight.**
   With `max_queued_messages 100`, a stall that doesn't read kept 140:
   20 in flight, 100 queued, and about 20 already in the kernel's socket
   buffer. A disconnected session kept exactly 100. Past the limit,
   Mosquitto drops new messages and still acknowledges them to the
   publisher. `max_queued_bytes` works the same way.
3. **In the read mode, QoS 0 crowds out QoS 1** (FR-1 confirmed). For a
   connected session, QoS 0 messages count against `max_queued_messages`.
   Small ones fit in the socket buffer and do no harm
   (read-qos0-crowding). 20 MB of them filled the queue, and 30 of 50
   QoS 1 messages were lost (read-qos0-flood-mixed).
4. **In the disconnect mode, QoS 0 doesn't crowd QoS 1,** with the default
   `queue_qos0_messages false`: the broker drops QoS 0 for a disconnected
   session, which is FWD-16's policy. With `queue_qos0_messages true`, QoS
   0 took the queue and 40 of 50 QoS 1 were lost. **The integrator's
   guide must forbid it.**
5. **The broker's drop counter is partial.**
   `$SYS/broker/publish/messages/dropped` counted QoS 1 dropped at the
   queue limit, in both modes. It didn't count:
   - QoS 0 dropped for a disconnected session;
   - QoS 1 dropped when `queue_qos0_messages` was on.

   It is also for the whole broker, not one session. The forwarder can
   report it as "the broker dropped messages during this stall", not as
   an exact count of its own.
6. **The keep-alive is harmless.** When the forwarder doesn't read for
   longer than 1.5 times the keep-alive, Mosquitto drops the connection
   and keeps the session. The forwarder reconnects, and every QoS 1
   message arrives: the ones in flight again with DUP, and one twice
   because it had been read before the stall. FR-2's worry, that the
   local connection drops, is real but costs nothing more than the drop
   mode.
7. **A crash of the forwarder loses nothing unread** (drop-big). The QoS 1
   messages left unread in the socket were never acknowledged, so the
   broker sent them again with DUP. Only what the forwarder had read
   and not yet passed on can be lost (FWD-15).
8. **The broker's persistence decides what survives the broker.**
   - Without persistence, a restart loses every queued message, and the
     session with its subscription.
   - With persistence and the default autosave, which is every 30
     minutes, a crash (SIGKILL) loses the same.
   - A clean stop (SIGTERM) saves everything.
   - Saving after every change (`autosave_on_changes true` with
     `autosave_interval 1`) kept all 500 through a crash. But Mosquitto
     writes its whole database each time, which costs flash wear and
     time under load (not measured).
9. **Memory.** The read mode keeps the backlog in the broker's RAM: 4 MB
   of QoS 1 grew its RSS by 4 MB. The queue limits bound it.

### What this means for the design

- **Disconnect is the safe stall mode.** The read mode exposes QoS 1 to
  QoS 0 crowding, and only the kernel's buffer size decides how much.
  Proposal: stop reading only to ride out a short wait for a PUBACK, and
  disconnect after about 1 s, instead of the 30 s in the configuration
  draft. Reconnecting to a local broker over a Unix socket without TLS
  is cheap. PoC-3, question 2, measures the churn.
- **Subscribe on every connection where the session isn't present.** A
  broker that restarts without its database loses the forwarder's
  subscription, and nothing would be forwarded again.
- **The integrator's guide** sets, for the forwarder's broker:
  - `persistence true`;
  - an autosave policy, chosen for the product: how much a broker crash
    may lose, against how often it writes to flash;
  - `max_queued_messages` and `max_queued_bytes` sized for the longest
    stall the product must survive;
  - `queue_qos0_messages false`.
- **Diagnostics** report the broker's drop counter during stalls, but
  only as a hint (finding 5), with a `session_present = false` after a
  stall counted as "the broker lost the session".

### Added on 2026-12-11: the stall of our own local leg (noack)

Our own local leg (question 3, option C) stalls differently. It keeps
reading, and acknowledges no QoS 1 message until the cloud has it, with
Receive Maximum set to its window. The `noack` mode plays that: paho's
`manual_ack` holds the PUBACKs back during the stall, with Receive
Maximum 16, and they are sent when the stall ends.

| Scenario | Mode | Published (QoS 1 / QoS 0) | Broker settings | QoS 1 arrived | QoS 0 arrived | Broker's drops |
|---|---|---|---|---|---|---|
| noack-defaults | noack | 500 / 500 | defaults | 500 | 500 | 0 |
| noack-queue-full | noack | 500 / 0 | queue 100 | **132** | n/a | 368 |
| noack-qos0-crowding | noack | 50 / 500 | queue 100 | 50 | 500 | 0 |
| noack-qos0-flood-mixed (4 runs) | noack | 50 / 2000, 10 KB | queue 100 | **50, every run** | 677 to 722 | 1278 to 1323 |
| noack-qos0-flood-2k (4 runs) | noack | 50 / 2000, 2 KB | queue 100 | **50, every run** | 1528 to 1699 | 301 to 472 |
| noack-keepalive | noack, keep-alive 5 s, 10 s stall | 50 / 50 | defaults | 50 | 50 | 0 |

43. **A forwarder that keeps reading needs no local disconnect.** The
    flood that cost the read mode 30 of 50 QoS 1 messages (finding 3)
    cost the noack mode none, in four runs out of four, and so did the
    same flood with 2 KB messages, the client's largest. The broker held
    the QoS 1 backlog behind Receive Maximum. When the socket couldn't
    take the QoS 0 flood, the broker dropped QoS 0, as FWD-16 wants. The
    queue limit itself is as hard as before (noack-queue-full: 16 in
    flight and the queue kept, the rest dropped). The keep-alive runs on
    through the stall. So the design drops the 1 s local disconnect,
    the session check while disconnected (finding 23, FR-9), and the
    remote stall settings (architecture, section 11.3).

## Question 2: how often does the forwarder reconnect, and at what cost?

[`churn_check.py`](churn_check.py) models the forwarder as designed
(architecture, section 11.3). It runs on paho, driven the way libmosquitto's
external loop would be: its own `select()`, then `loop_read(1)`,
`loop_write()` and `loop_misc()`. The forwarder:
- has 8 slots for QoS 1 messages the cloud hasn't acknowledged;
- stops reading when they are full;
- disconnects after 1 s, keeping its session;
- reads again, or reconnects, when a slot frees up.

**The cloud is simulated,** because only the local side is measured here.
It acknowledges each QoS 1 message after a latency (20 ms unless the table
says otherwise), optionally at a limited rate, and not at all during its
scripted stalls. QoS 0 goes to the cloud for free when the forwarder has a
free slot, and is dropped otherwise. A real cloud would charge it against
the publish rate (FWD-18).

A publisher sends 200 QoS 1 and 200 QoS 0 messages a second for 20 s,
under Mosquitto's defaults (a queue of 1000), over a Unix socket.

```sh
scripts/podman.sh sh -c 'cd poc/forwarding && python3 churn_check.py [SCENARIO ...]'
```

### Results

| Scenario | The cloud | QoS 1 arrived | QoS 0 forwarded | Reconnects (a minute) | Reconnect time, average / longest | QoS 1 latency, median / p99 |
|---|---|---|---|---|---|---|
| steady | no stalls | 4000/4000 | 4000/4000 | 0 | n/a | 0.04 / 0.06 s |
| short | 0.3 s stalls every 2 s | 4000/4000 | 4000/4000 | 0 | n/a | 0.05 / 0.33 s |
| near | 1.2 s stalls every 3 s | 4000/4000 | 2570/4000 | 6 (18) | 0.9 / 1.2 ms | 0.46 / 1.22 s |
| near-tcp | as near, over TCP loopback | 4000/4000 | 2573/4000 | 6 (18) | 1.1 / 1.4 ms | 0.46 / 1.22 s |
| flapping | 1.2 s stalls every 1.5 s | **2790/4000** | 999/4000 | 12 (36) | 0.8 / 1.4 ms | 6.1 / 11.2 s |
| flapping-3s | as flapping, disconnect after 3 s | **2722/4000** | 4000/4000 | 0 | n/a | 6.2 / 11.6 s |
| long | one 10 s stall | **3024/4000** | 2003/4000 | 1 | 0.8 ms | 1.6 / 10.0 s |
| slow-cloud | 150 acknowledgements a second | 4000/4000 | 4000/4000 | 0 | n/a | 3.3 / 6.6 s |
| slow-cloud-latency | PUBACK after 300 ms | **1568/4000** | 4000/4000 | 0 | n/a | 26 / 40 s |
| slow-cloud-latency-noqos0 | as above, no QoS 0 published | **1576/4000** | n/a | 0 | n/a | 26 / 39 s |
| slow-cloud-latency-32 | PUBACK after 300 ms, 32 slots | **3163/4000** | 4000/4000 | 0 | n/a | 7.3 / 10.2 s |

No QoS 1 message arrived twice or out of order in any scenario, and the
forwarder never read a QoS 1 message without a free slot for it.

### Findings

10. **Reconnects are cheap, and cost nothing in messages.** The forwarder
    reconnects once for each stall longer than the threshold, and never
    for shorter ones. A reconnect takes about 1 ms over a Unix socket,
    and a little more over TCP loopback. Even the worst pattern, 36 a
    minute, costs nothing that matters. With reconnects, every QoS 1
    message arrived, in order, none twice (near). So the threshold isn't
    a cost question, and 1 s stays (FR-2).
11. **Every QoS 1 loss was overload.** Wherever QoS 1 messages were lost,
    the cloud carried less than was published, and the backlog
    outgrew the broker's queue of 1000. In long, 10 s of 200 a second is
    2000, of which about 1000 queued and 20 in flight survived; 976 were
    lost. No policy of the forwarder's saves those: only the broker's
    limits (FWD-34) or a faster cloud do. A longer threshold didn't help
    (flapping-3s).
12. **The window sets the throughput.** A forwarder carries at most
    `slots` QoS 1 messages per acknowledgement time. That is 8 / 0.3 s,
    about 27 a second, in slow-cloud-latency. In the real design, the
    window is the smallest of:
    - the forwarder's slots;
    - the client's QoS 1 slots (`IOTC_QOS1_SLOTS`, 4 by default);
    - the server's Receive Maximum.

    With 4 client slots and a 100 ms round trip to the cloud, that is 40
    QoS 1 messages a second. **The forwarder's Linux build needs larger
    client slots,** sized from the rate it must carry and the cloud's
    round trip.
13. **A slow cloud doesn't let QoS 0 crowd QoS 1 out.** When the cloud is
    slow but not stopped, the forwarder's pauses are short and it never
    disconnects, so finding 3's crowding could have happened. It didn't:
    as many QoS 1 arrived with QoS 0 as without (1568 and 1576). The
    forwarder keeps reading, so Mosquitto sends QoS 0 at once instead of
    queuing it. But QoS 0 kept flowing while QoS 1 waited. With a real
    cloud, QoS 0 would then spend the publish rate that the waiting QoS 1
    needs.
14. **Short pauses are common and mean nothing.** Even without stalls,
    the slots filled about 20 times a second, for a few milliseconds,
    from bursts in the publisher. Diagnostics must report a stall only
    when it lasts, such as longer than the cloud's round trip, or the
    stall log fills with noise (FWD-21).

### What this means for the design

- **Keep the threshold at 1 s.** Reconnects cost about a millisecond and
  no messages.
- **Size the window.** The forwarder's slots and the client's QoS 1
  slots, in the forwarder's build, come from the rate the product must
  forward and the cloud's round trip. The integrator's guide gives the
  rule, and the diagnostics report the time spent with the window full.
- **Drop QoS 0 while QoS 1 waits.** The forwarder drops QoS 0 not only
  when it has no free slot, but whenever it has been stalled within the
  last moment, such as one round trip. Then QoS 0 never spends the cloud's
  publish rate while QoS 1 waits (FWD-16, FWD-18).
- **Report stalls that last,** not every full window.

## Question 5: can Mosquitto's bridge use the IDevID's key in a PKCS#11 token?

Mosquitto 2.0.21's bridge has no engine or key-form option: its options
are `bridge_cafile`, `bridge_certfile`, `bridge_keyfile` and the like, and
`tls_engine` and `tls_keyform` exist only for listeners. So the bridge
reads its key with OpenSSL from a file. OpenSSL 3's **pkcs11-provider**
(Debian trixie: 1.0) can load a key from a PEM file that holds only a
PKCS#11 URI, so the bridge can use a token's key without knowing it.

[`bridge_pkcs11.sh`](bridge_pkcs11.sh) tries it end to end:
- a SoftHSM2 token with a P-256 key generated in it, which is sensitive
  and never extractable;
- a test CA that signs the device's certificate for that key;
- a "cloud" Mosquitto that requires a client certificate from the CA;
- a local Mosquitto, with persistence, and a bridge to the cloud. The
  bridge's `bridge_keyfile` is the URI file, and OpenSSL loads the
  provider through `OPENSSL_CONF`.

The script sends a message through the bridge, restarts the cloud broker,
sends another, and stops the local broker.

```sh
scripts/podman.sh sh poc/forwarding/bridge_pkcs11.sh
```

### Findings

15. **Yes, with OpenSSL 3's pkcs11-provider.** The bridge connected as
    `SN-0001` with the token's key, and a message published locally to
    `cloud/out/telemetry/7` arrived in the cloud as
    `d2c/SN-0001/fwd/telemetry/7`. Mosquitto needs no change. It needs:
    - an OpenSSL configuration that loads the provider, with the token's
      PIN, for the broker's process only;
    - the key file holding the URI. Its description must be exactly
      `PKCS#11 Provider URI v1.0`, or the provider refuses it. The
      provider writes such a file itself with
      `pkcs11-module-encode-provider-uri-to-pem = true`.
16. **The bridge does things in the cloud that a cloud policy would
    refuse, by default.** It publishes its connection state, retained, to
    `$SYS/broker/connection/SN-0001/state`, and sends UNSUBSCRIBE for
    the remote side of its topics. AWS IoT Core's policy would refuse
    both, and with MQTT 3.1.1 an unauthorized publish closes the
    connection. `notifications false` (or `notifications_local_only
    true`) and `bridge_attempt_unsubscribe false` turn them off.
17. **With the provider's key cache, the bridge can't connect a second
    time.** After the cloud restarted, the bridge's reconnect failed to
    sign: `pkcs11::reason(130)`, which is `CKR_OBJECT_HANDLE_INVALID`.
    The provider kept a key handle that SoftHSM2 had invalidated with the
    first connection's session. `pkcs11-module-cache-keys = false` fixes
    it. Caching sessions or logging in every time didn't help.
18. **With the key cache off, Mosquitto crashes on exit** (SIGSEGV).
    `openssl`'s own command does the same with this provider and
    SoftHSM2. The crash comes after Mosquitto has saved its persistence
    database, so nothing queued is lost. But a crash at every stop is a
    failure under systemd, and a sign of an unfinished combination.
    Whether a TPM's token (tpm2-pkcs11, as the harness's `TpmToken`)
    behaves better is to check, on the bench or in the harness.
19. **The bridge is a second connection with the device's identity.** It
    connects with the IDevID's client ID, so the client and the bridge
    can't both be connected: each would take the other's session
    (architecture, R-17). With the bridge, everything the device sends
    goes through the local broker, the client isn't used, and nothing
    holds back the device's messages until registration is acknowledged
    (REG-8).

### What this means for the comparison

The bridge's case is stronger than the documentation suggested: it can
use the IDevID's key in a token, without changes to Mosquitto. But that
takes three things:
- an OpenSSL provider whose key cache must be off;
- an exit that crashes, with SoftHSM2 at least;
- turning off two defaults that a cloud's policy would refuse.

And it makes the bridge the device's only cloud connection. Question 4
runs the stall scenarios against this bridge, with these settings.

## Question 4: Mosquitto's bridge and the forwarder under the same faults

[`compare_check.py`](compare_check.py) runs both behind
tiny-test-harness's TCP proxy, which holds, drops or refuses the cloud
connection on cue. Both forward `cloud/out/X` from a local Mosquitto to
`d2c/SN-0001/fwd/X` on a "cloud" Mosquitto, over mutual TLS. The two
paths:

- **bridge:** Mosquitto's own bridge, with question 5's settings:
  notifications off, and no remote UNSUBSCRIBE.
- **forwarder:** [`fwd_model.py`](fwd_model.py), a model of the
  forwarder as designed, in its own process, because the module isn't
  built yet. Its local leg is paho, driven like libmosquitto's external
  loop. Its cloud leg is paho standing in for the iotc client, with an
  MQTT 5 persistent session. It follows the stall policy of architecture
  section 11.3.

Both have:
- a window of 20 QoS 1 messages in flight (Mosquitto's
  `max_inflight_messages`);
- a keep-alive of 10 s;
- reconnects after 1 to 10 s;
- the same local broker settings: persistence on, and a queue that
  doesn't overflow, except in outage-40.

Both use key files; question 5 covers the token. A local program
publishes 100 QoS 1 and 100 QoS 0 messages a second, and a cloud
application records what arrives.

```sh
scripts/podman.sh sh -c 'cd poc/forwarding && python3 compare_check.py [SCENARIO ...] [--only bridge|forwarder]'
```

### Results

In the fault scenarios the fault starts 5 s in. "Lost" counts QoS 1
messages that never arrived; the forwarder model's QoS 0 drops are its
policy (FWD-16).

| Scenario | Fault | Bridge: QoS 1 | Forwarder: QoS 1 | Bridge: QoS 0 | Forwarder: QoS 0 | QoS 1 latency, median / longest (bridge; forwarder) |
|---|---|---|---|---|---|---|
| none | none | 3000/3000 | 3000/3000 | 3000/3000 | 3000/3000 | 0.02 / 0.07 s; 0.03 / 0.09 s |
| hold-5 | the cloud silent for 5 s, the connection kept | 3000/3000 | 3000/3000 | 3000/3000 | 2515/3000 | 0.02 / 5.1 s; 0.04 / 5.0 s |
| hold-30 | silent for 30 s: the keep-alive ends the connection | 4500/4500, 3 twice | 4500/4500, 1 twice | 2383/4500 | 1493/4500 | 7.7 / 30 s; 10.4 / 30 s |
| outage-20 | dropped, and refused for 20 s | 3500/3500 | 3500/3500 | 1416/3500 | 991/3500 | 3.5 / 21 s; 9.5 / 25 s |
| outage-40 | refused for 40 s, with a queue of 1000 | **1759/5500** | **2013/5500** | 747/5500 | 992/5500 | 39 / 48 s; 36 / 45 s |
| broker-crash | outage, the local broker killed at 15 s, default autosave | **2503/3500** | **2501/3500** | 675/3360 | 994/3359 | 5.9 / 18 s; 3.9 / 25 s |
| broker-crash-saved | as above, the broker saving on every change | 3500/3500, **140 out of order** | 3500/3500 | 1309/3360 | 995/3360 | 6.8 / 22 s; 10.0 / 25 s |
| forwarder-crash | outage, the forwarding component killed at 15 s (for the bridge, the broker) | **2498/3500** | 3500/3500 | 933/3360 | 887/3500 | 3.3 / 16 s; 10.9 / 26 s |

Every scenario had caught up by the time publishing ended.

### Findings

20. **In stalls and outages, both keep every QoS 1 message,** as long as
    the local broker's queue holds the backlog (hold-30, outage-20).
    Neither reorders; each sent one to three twice after a lost
    connection, as QoS 1 allows.
21. **Past the queue, both lose the same way** (outage-40). The broker
    keeps the oldest messages and drops the newest. How many arrived
    depends on when each happened to reconnect after the outage, by its
    backoff, not on the design.
22. **The forwarder's own crash costs at most its window; the bridge's
    crash is the broker's.** Killing the forwarder lost 0 to 5 QoS 1
    messages across runs: those in flight to the cloud when it died
    (FWD-15). Killing the bridge means killing the broker, which lost
    the whole backlog, about 1000, with the default autosave.
23. **A broker crash costs both the same, if the forwarder checks its
    session.** A broker that restarts without its state has lost the
    forwarder's session and subscription. The bridge's subscription is
    part of the broker's configuration, so it is back at once. **The
    first model lost 2507 instead of 997:** it was disconnected for the
    stall, didn't notice, and everything published until the cloud came
    back had no subscriber. The model now reconnects every 5 s while
    disconnected for a stall, to check its session and subscribe again.
    With that, both lost only the backlog from before the crash (997 and
    999). Up to 5 s of messages after a restart can still be lost if the
    check comes late; a shorter period costs one local reconnect each
    time.
24. **Saving on every change keeps everything through a broker crash, for
    both,** but the bridge sent 140 of its backlog out of order after
    the restart. The forwarder kept the order.
25. **The bridge is quicker after an outage.** Its median latency in
    outage-20 was 3.5 s against the forwarder's 9.5 s. The forwarder
    disconnects locally during a stall, so after the cloud is back it
    first reconnects locally, and then drains the backlog through its
    window. The longest latencies were alike.
26. **QoS 0 shows the two policies.** The forwarder drops QoS 0 during a
    stall, as designed (FWD-16). The bridge sent all of it into the held
    connection (hold-5). That is partly the proxy's doing, as it buffers
    without limit. A real network would fill the socket's buffer, and
    then QoS 0 would count against the queue of a bridge that is still
    connected. That is finding 3's crowding, which the bridge can't
    avoid by disconnecting. Measuring it needs a proxy that bounds its
    buffer: to do.
27. **What this test doesn't show:**
    - registration's gate (REG-8), the cloud's rate limit (FWD-18) and
      diagnostics, which the bridge doesn't have at all;
    - the bridge with a PKCS#11 key and its caveats, from question 5;
    - and the real client: the forwarder here is a model.

### What this means for the comparison

On keeping QoS 1 messages through a stall, **the bridge is as good as
the forwarder.** It is better in two ways: it is quicker after an
outage, and its subscription survives a broker restart by itself. The
forwarder is better in three:
- its own crash costs a few messages, not the broker's backlog;
- it keeps the order after a broker restart;
- its QoS 0 policy can protect QoS 1, where finding 26 suggests the
  bridge's can't.

So the case for building the forwarder doesn't rest on delivery. It
rests on what the bridge can't do:
- registration's gate;
- the cloud's rate limit;
- diagnostics;
- one connection shared with the client;
- and fewer workarounds for the key (question 5).

**The design gets one change from this:** while disconnected for a stall,
the forwarder checks its local session every few seconds (finding 23).

## Question 3: the local leg, libmosquitto or a second `iotc_t`?

### libmosquitto, in a prototype

[`leg/fwd_proto.c`](leg/fwd_proto.c) is a forwarder for the up direction
only. It has the real client on the cloud side and libmosquitto 2.0.21 on
the local side, in one loop and one `poll()`. Left out, because question
3 doesn't need them:
- rules beyond one prefix;
- the local disconnect in a long stall;
- the session check;
- the diagnostics.

[`leg/test_leg.py`](leg/test_leg.py) runs it with the system tests'
fixtures:
- the IDevID in a SoftHSM2 token;
- the cloud broker with its access rules, behind the harness's TCP proxy;
- a real local Mosquitto, reached over its Unix socket.

A local program publishes 200 QoS 1 and 200 QoS 0 messages a second, of
about 110 bytes, for 10 s. The test runs once without a fault, and once
with the cloud held for 5 s.

```sh
scripts/podman.sh sh -c 'apt-get update -qq && apt-get install -y -qq libmosquitto-dev &&
  cmake -S poc/forwarding/leg -B build/fwd-proto -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel &&
  cmake --build build/fwd-proto && cd poc/forwarding/leg && python3 -m pytest -q -s -p no:cacheprovider'
```

**Results** (window 16, the client built with 16 QoS 1 slots, MinSizeRel,
x86-64):

| | Steady | Cloud held for 5 s |
|---|---|---|
| QoS 1 arrived | 2000/2000, in order, none twice | 2000/2000, in order, none twice |
| QoS 1 read past the window | 0 | 0 |
| Messages per `mosquitto_loop_read()` | at most 1 | at most 1 |

With the client's default of 4 QoS 1 slots, the same steady run lost 798
of 2000 QoS 1 messages. `iotc_publish()` refused them (`IOTC_E_FULL`)
after libmosquitto had already acknowledged them to the local broker.

| Cost | libmosquitto (option B in architecture section 11.2) |
|---|---|
| The prototype's own code | 3.9 KB (`fwd_proto.c`; up only, without rules or diagnostics) |
| libmosquitto's code | 104 KB, a shared library |
| What libmosquitto brings into the process | Debian's build links OpenSSL: libssl (1.0 MB of code) and libcrypto (6.0 MB), shared with a Mosquitto broker on the same device |
| libmosquitto's heap | 1.7 KB for its client. The heap's growth of about 7.4 KB while forwarding is not libmosquitto's: `fwd_core.c`, without it, grows 7.2 KB too (finding 40) |
| The program, against the reference application | 270 KB of code against 287 KB: the prototype leaves out registration and its JSON |
| The client (`sizeof(iotc_t)`) | 4.8 KB with 4 QoS 1 slots, 5.8 KB with 16 |
| The slots | the window × (topic + largest message): 16 × 4.3 KB here |

### A second `iotc_t` (option A in architecture section 11.2), from the code

A second client in the same task is allowed (`iotc.h`, `iotc_step()`), and
it would add no code: about 5 KB of RAM, plus a receive buffer big enough
for local messages. But the client is built for one connection to one
cloud. Making a second one a local leg would need:

1. **A plain transport in release builds, chosen per client.** The
   transport is chosen at link time, one per program
   (`src/core/transport.h`). The TLS transport's state is static, and
   the plain one is linked only into unit tests, because TLS-4 forbids a
   release without certificate checks. A per-client transport, with plain
   TCP allowed only to a Unix socket or loopback, changes TLS-4.
2. **No identity.** `iotc_init()` opens the IDevID's token. The identity
   is static too, one per program (`src/core/identity.h`).
3. **A PAL that serves two clients.** The Linux PAL is one client per PAL,
   and its `pal_wait()` polls that client's socket. Two clients need one
   wait for both sockets, and the PAL needs Unix sockets.
4. **Log events that say which client.** The log contract (LOG-2) has no
   instance field. Two clients' `conn.state` events would be
   indistinguishable.
5. **Larger buffers for one instance.** The receive buffer is a build
   setting sized for small devices (MQTT-8), and the same for both
   clients.

Neither option can hold back the local PUBACK until the cloud's:
- coreMQTT's `MQTT_ProcessLoop()` sends it when the callback returns, and
  a second `iotc_t` runs on it;
- so does libmosquitto 2.0.

Option C, below, can: it uses only coreMQTT's packet codec, so it sends
the PUBACK when it chooses to.

### Our own client on coreMQTT's codec (option C), in a prototype

The question "how hard would zero new dependencies have been?" deserved
the same evidence as libmosquitto, so option C got a prototype too.

[`leg/local_leg.c`](leg/local_leg.c) is a local MQTT 5 client written
for this, with no I/O of its own:
- the caller puts received bytes in, takes bytes to send out, and passes
  the time in;
- coreMQTT's codec encodes CONNECT, SUBSCRIBE, PUBACK, PINGREQ and
  DISCONNECT, and decodes CONNACK, SUBACK and PUBLISH;
- the leg's own code is the order of things: which packet is allowed
  when, Receive Maximum, keep-alive, and when to acknowledge.

It never acknowledges a QoS 1 message by itself. The forwarder calls
`ll_ack()` once the cloud has the message. Its CONNECT sets Receive
Maximum to the window, so the broker stops at `window` unacknowledged
messages and queues the rest itself.

[`leg/fwd_core.c`](leg/fwd_core.c) is the same forwarder as
`fwd_proto.c`, with this leg on its own non-blocking Unix socket in the
same `poll()`. On top of that:
- a message the cloud didn't take is published again;
- a message the cloud took while the local connection was down is
  acknowledged when the broker sends it again;
- after a reconnect, a message the forwarder still holds is matched by
  its packet ID, and isn't forwarded twice.

[`leg/test_local_leg.c`](leg/test_local_leg.c) has 16 unit tests on bytes
alone. [`leg/fuzz_local_leg.c`](leg/fuzz_local_leg.c) is a libFuzzer
target: what the broker sends, cut into reads, with acknowledgements and
time steered by the input.

`test_leg.py` now runs every scenario against both forwarders, and adds
three scenarios:
- **killed:** the cloud is held so the window fills. The forwarder is
  killed (SIGKILL), its unsent bytes are dropped, and it is started
  again.
- **queue-tight:** the cloud is held for 10 s. QoS 0 is 1.9 KB (the
  client publishes at most 2 KB, `IOTC_TX_QUEUE`). The local queue is
  2500, which is more than the QoS 1 backlog but less than QoS 1 and
  QoS 0 together.
- **queue-tight-q1-only:** the same without QoS 0.

The cloud broker in `leg/conftest.py` has no queue limit, as in
`compare_check.py`. Mosquitto's default of 1000 dropped the Python
recorder's QoS 1 in the burst after a held cloud. That cost about 150
messages to each forwarder in the first runs.

```sh
scripts/podman.sh sh -c 'cmake --build build/fwd-proto && build/fwd-proto/test-local-leg'
scripts/podman.sh sh -c 'apt-get update -qq && apt-get install -y -qq libclang-rt-19-dev &&
  CC=clang cmake -S poc/forwarding/leg -B build/fwd-fuzz -G Ninja -DLL_FUZZ=ON &&
  cmake --build build/fwd-fuzz && build/fwd-fuzz/fuzz-local-leg -max_total_time=180'
```

**Results** (window 16, 2000 QoS 1 and 2000 QoS 0 a run; "B" is
libmosquitto, "C" is our own leg):

| Scenario | QoS 1 arrived, B | QoS 1 arrived, C | QoS 0 arrived, B | QoS 0 arrived, C |
|---|---|---|---|---|
| steady | 2000, in order | 2000, in order | 2000 | 2000 |
| cloud held 5 s | 2000, in order | 2000, in order | 2000 | 2000 |
| killed (two runs) | **1985, 1984**: lost 15 and 16 | **2000, 2000**: 0 and 10 twice, those out of order | 1596, 1596 | 977, 975 |
| queue-tight | 2000, in order | 2000, in order | 2000 | 2000 |
| queue-tight, QoS 1 only | 2000, in order | 2000, in order | n/a | n/a |

| Cost | B: libmosquitto | C: our own leg |
|---|---|---|
| The leg's code | 104 KB, a shared library | 2.5 KB (`local_leg.c`: 301 lines of code, 70 of header) |
| The forwarder around it | 360 lines (`fwd_proto.c`) | 490 lines (`fwd_core.c`): its own socket, and messages kept across reconnects |
| The program's code | 270 KB | 272 KB |
| Shared libraries added to the process | libmosquitto, libssl (1.0 MB of code), libcrypto (6.0 MB), libz and libzstd (0.9 MB) | none |
| Heap | 1.7 KB for libmosquitto's client | none: the leg is 5.1 KB of static state, 4.5 KB of it the receive buffer |
| Connect | blocking (finding 32) | non-blocking: CONNECT is bytes in a buffer |
| Tests | libmosquitto's own | 16 unit tests; 6.8 million fuzz inputs in 3 min with ASan and UBSan, no findings |

### Findings

28. **libmosquitto fits the client's loop.** One `poll()` waits for the
    PAL's descriptors and libmosquitto's socket. The loop calls
    `mosquitto_loop_read()`, `mosquitto_loop_write()` and
    `mosquitto_loop_misc()` beside `iotc_step()`. All QoS 1 arrived, in
    order, through a 5 s cloud hold. The Linux PAL needs one hook: a way
    to add a descriptor to `pal_wait()`'s `poll()`, and get its events
    back. The prototype waits itself, with the PAL's fields and
    `resolver.h`.
29. **Stopping reading is exact.** libmosquitto delivered at most one
    message for each `mosquitto_loop_read()`. So the forwarder never
    reads a message it has no slot for, as long as it stops when the last
    slot is taken.
30. **The window must not exceed the client's QoS 1 slots, or messages
    are lost.** With 4 client slots and a window of 16, 798 of 2000 QoS 1
    messages were lost. That confirms FWD-35. The forwarder should refuse
    to start with a window larger than `IOTC_QOS1_SLOTS`, rather than
    lose messages at run time.
31. **QoS 0 needs buffers too.** `iotc_publish()` keeps a QoS 0 message by
    reference until it is sent (`IOTC_PUB_SENT`). So QoS 0 needs a small
    pool of its own, separate from the QoS 1 slots, so it still never
    takes one (FWD-16).
32. **libmosquitto 2.0's MQTT 5 connect blocks.** There is no
    asynchronous MQTT 5 connect, only `mosquitto_connect_bind_v5()`. To a
    Unix socket or loopback it returns at once, but it is a blocking call
    in the loop (EVT-2), which the design must accept for the local leg
    or avoid.
33. **The cost is mostly OpenSSL.** libmosquitto is 104 KB of code and a
    few KB of heap. But Debian's build links OpenSSL, about 7 MB of code
    in the process beside the client's own Mbed TLS. On a device that
    runs Mosquitto, those pages are shared with the broker. A libmosquitto
    built without TLS (`WITH_TLS=no`) would avoid it, at the cost of
    building it ourselves.
34. **A second `iotc_t` costs little memory and no code, but changes the
    core.** It needs a per-client transport with plain TCP in release
    builds (a change to TLS-4), an optional identity, a PAL for two
    clients with Unix sockets, and instance-aware log events. That is a
    lot of change to the constrained client, for a feature that only
    Linux needs.

35. **coreMQTT's codec is enough for the local leg, and with it the
    acknowledgement is ours.** Without `MQTT_ProcessLoop()`, nothing sends
    a PUBACK by itself. The leg uses 17 of coreMQTT's packet functions,
    which the client already links.
36. **A crash of the forwarder then loses nothing.** Killed while its
    window was full, the libmosquitto forwarder lost 15 and 16 QoS 1
    messages: its window, as finding 22 says. Our own leg lost none. The
    broker sent the unacknowledged messages again, and the cloud got up
    to 10 of them twice, after newer ones. **The crash window goes from
    the window to nothing, at the price of up to a window of
    duplicates.** That is still at-least-once, which the cloud side
    handles anyway.
37. **Libmosquitto can't be made to do it.** Neither 2.0.21 nor 2.1.x has
    a manual acknowledgement. Its Receive Maximum only limits what is
    unacknowledged before the callback returns. A request for delayed
    PUBACKs has been open since 2013 ([Launchpad
    1201370](https://bugs.launchpad.net/mosquitto/+bug/1201370)). 2.1.x
    has no non-blocking MQTT 5 connect either.
38. **Receive Maximum does the flow control.** The broker never had more
    than 16 messages unacknowledged, and there was no overrun. The leg
    reads its socket all the time, so there is no "stop reading" to get
    exactly right (finding 29). Whether this also makes the local
    disconnect in a long stall unnecessary is still open. queue-tight
    showed no QoS 0 crowding for either forwarder. Finding 3's crowding
    needed a flood of 10 KB QoS 0, more than the client can publish. A
    `stall_check.py` scenario that reads but doesn't acknowledge would
    settle it.
39. **How the socket is read matters for QoS 0.** Draining the socket at
    once handed the client more QoS 0 between two `iotc_step()` calls
    than its 4 buffers hold, and 4% of QoS 0 was dropped in a steady
    stream. Reading at most 512 bytes each turn of the loop dropped
    none. The module must size the QoS 0 pool and the read together.
40. **The QoS 0 policy is FWD-16's, exactly.** Our own leg keeps
    reading, so while the cloud is away it drops QoS 0, as FWD-16 says
    (killed: about 976 arrived). The libmosquitto forwarder stops reading,
    so the broker holds QoS 0 for it, and more arrived (1596). Both meet
    FWD-16. The libmosquitto forwarder's extra QoS 0 is the broker's
    choice, bounded by the broker's queue.
41. **It is small, and it can be tested.** The leg is 301 lines of code
    and 2.5 KB of machine code. Because it has no I/O, the unit tests
    and the fuzz target drive it with byte arrays. This is the project's
    first fuzz target (SEC-1), and it cost 60 lines. The leg takes no
    heap. The heap grew about 7 KB while forwarding in both programs, so
    that growth is the client's or the token's, not libmosquitto's. That
    corrects the first cost table.
42. **What the prototype leaves for the module:**
    - **The down direction:** QoS 1 publishes to the local broker, its
      own packet IDs, resending with DUP after a reconnect, and reading
      PUBACK. That is perhaps 150 to 250 more lines, with tests.
    - **What the broker says in CONNACK:** Server Keep Alive, and the
      broker's Maximum Packet Size and Receive Maximum.
    - **The MQTT 3.1.1 build** (`IOTC_MQTT_V311`). coreMQTT 2.3.1's
      codec has another API, and MQTT 3.1.1 has no Receive Maximum: the
      broker's `max_inflight_messages` would set the window. The forwarder
      could need the MQTT 5 build instead.
    - **Faults the prototype didn't meet:** a restart of the local
      broker, and a keep-alive timeout outside the unit tests.
    - **Maintenance:** the protocol code is then ours to keep correct,
      on the path that carries QoS 1.

### What this means for the design

**First reading (findings 28 to 34): libmosquitto for the local leg**
(option B in architecture section 11.2). It works in the client's loop
as designed, and it keeps the forwarder's needs out of the core. With it,
the design gets:
- **a PAL hook** for one more descriptor in `pal_wait()`, Linux only;
- **a start-up check** that the window is no larger than the client's
  QoS 1 slots (FWD-35);
- **a QoS 0 pool**, separate from the QoS 1 slots (FWD-16);
- **an accepted exception to EVT-2** for libmosquitto's blocking
  connect, to a Unix socket or loopback only;
- **a note in the integrator's guide** on OpenSSL in the process.

**With option C measured too (findings 35 to 42), the evidence favours
our own leg on coreMQTT's codec.** On 2026-12-11 the owner chose it as
the primary candidate, with libmosquitto as the fallback, for the
smallest footprint in dependencies and attack surface, and for limited
devices. Architecture section 11.2 gives the rationale.
- **Against libmosquitto:**
  - **The crash window.** Ours loses nothing, where libmosquitto loses
    its window (finding 36). No version of libmosquitto can close that
    gap (finding 37).
  - **The dependencies.** There are no new ones: no libmosquitto, no
    OpenSSL in the process, and no second MQTT stack to follow for
    security fixes.
  - **Exceptions.** None is left: no blocking connect, no heap, and the
    client's own log contract.
- **Against our own leg:**
  - **The code is ours.** About 300 lines now, and perhaps 500 to 550
    with the down direction, all on the QoS 1 path.
  - **The MQTT 3.1.1 build** needs a decision (finding 42).
- **The same either way:** the PAL hook, FWD-35's start-up check, and the
  QoS 0 pool.
