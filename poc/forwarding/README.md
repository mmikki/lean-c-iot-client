# PoC-3: forwarding

Status, 2026-12-11: **question 1 answered** (feasibility, Mosquitto in a
stall). Questions 2 to 5 are still open. PoC-3 is planned in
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
