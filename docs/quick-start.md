# Quick start: the tour

One command builds the client's reference application, runs it against an
MQTT broker, and shows what happened. You see a device:

1. connect over TLS with its factory identity;
2. register with the cloud, and send nothing until the cloud has stored
   the registration;
3. stay quiet until the cloud enables its telemetry, then send it;
4. take a new interval from the cloud;
5. answer a command, and switch an LED;
6. disconnect cleanly.

It takes a few seconds once the container is built.

## What you need

- Linux, with [Podman](https://podman.io/docs/installation) and git. The
  tour is tested on x86-64 Linux; macOS's `podman machine` should work but
  isn't tested.
- About 2.2 GB of disk for the container, which has the compilers, Mosquitto,
  SoftHSM2 and [tiny-test-harness](https://github.com/mmikki/tiny-test-harness).

## Run it

```sh
git clone https://github.com/mmikki/lean-c-iot-client.git
cd lean-c-iot-client
scripts/tour.sh
```

The first run builds the container and fetches the libraries, which
takes several minutes. Later runs take seconds.

It prints the tour's timeline and ends with:

```
The timeline is in build/tour/timeline.txt.
Open build/tour/tour.html in a browser for the sequence diagram.
```

## What runs

```
 iotc-ref ──TLS──> link ──> Mosquitto <── cloud
 (the device)    (TCP proxy)  (broker)    (the test, as the cloud)
```

- **The device** is `iotc-ref` ([app/iotc_ref.c](../app/iotc_ref.c)),
  the client as a product would use it on Linux. Its identity is an
  IDevID: a factory-issued certificate for serial number `SN-0001`, its
  private key in a SoftHSM2 token, reached through PKCS#11. The key never
  leaves the token.
- **The broker** is Mosquitto. It accepts only certificates from the
  manufacturer's CA. Its access rules let the device write only
  `d2c/SN-0001/#` and read only `c2d/SN-0001/#`.
- **The cloud** is the test itself,
  [tests/system/test_tour.py](../tests/system/test_tour.py). It plays the
  cloud's side of registration, and runs the configuration
  reconciliation's cloud from the proof of concept
  ([poc/config-reconciliation/](../poc/config-reconciliation/)). It
  checks each message both ways against the interface's schemas in
  [api/](../api/).
- **tiny-test-harness** starts them all and records everything into one
  timeline: the device's log, the broker's log, the TLS handshake, and
  every MQTT message the cloud sees.

## Read the timeline

Each line is one record:

```
  #42   +  0.515s <- cloud      mqtt.publish           topic=d2c/SN-0001/register qos=0 ...
   │       │      │  │          │                      │
   │       │      │  │          │                      └ what the record holds
   │       │      │  │          └ what happened
   │       │      │  └ who: device, broker, cloud, link (the TCP proxy), token
   │       │      └ <- came in through it (here, a message the cloud received);
   │       │        -> went out through it (a message the cloud sent); blank: the harness's own
   │       └ seconds since the test started
   └ the record's number
```

`log.event` lines are the device's own log, one JSON line each. The
event names are listed in [log-events.md](log-events.md). `expect.passed`
lines are the test's checks, each pointing at the record that passed it.

Here is the tour, shortened (your run's times and IDs differ).

**Connecting.** The device opens its identity, resolves the broker, and
connects: TCP, the TLS handshake (TLS 1.3 here), then MQTT 5.

```
  #22   +  0.420s <- device     log.event   ... event=identity.opened key_bits=256 certs=2 bytes=919 limit=2048
  #31   +  0.422s <- link-1     tls.client_hello  versions=['TLS 1.3', 'TLS 1.2'] ... server_name=localhost
  #36   +  0.514s <- device     log.event   ... event=mqtt.connack status=MQTTSuccess reason_code=0 ...
  #37   +  0.514s <- device     log.event   ... event=conn.state state=connected reason=none
```

**Registering.** The device starts with its configuration as the
factory left it: each domain empty (`recon.applied ... bytes=1`, the
empty CBOR map). Once connected, the registration module subscribes to
the cloud's answers, then sends the registration: the serial number, the
client's and the application's versions, and in `"config"` the
configuration model the device uses, with its limits:
`"model": "recon", "domains": 16, "domain_bytes": 512, ...`.

Until the cloud has stored the registration, the **gate** is shut both
ways: it refuses everything the device would send, at once
(`IOTC_E_GATED`), and drops what arrives on the application's topics,
such as an old command the broker kept for the device. The test shows
it with a ping sent too early, valid as it is: the device acknowledges it and drops
it (`mqtt.gated`), so the application never sees it and nothing comes
back to the cloud.

```
  #50   +  0.537s <- cloud      mqtt.publish topic=d2c/SN-0001/register ... {"v":1,"req":"30c7c205","serial":"SN-0001",...
  #56   +  0.540s -> cloud      mqtt.publish topic=c2d/SN-0001/cmd qos=1 ... body=b'{"do": "ping", "id": 1}'
  #58   +  0.577s <- device     log.event   ... event=mqtt.gated topic_len=15 qos=1 retain=False
  #60   +  1.078s    device     expect.passed expected=no log event app.command
  #61   +  1.578s    cloud      expect.passed expected=no message on d2c/SN-0001/reply
  #62   +  1.580s -> cloud      mqtt.publish topic=c2d/SN-0001/register/ack ... {"v": 1, "req": "30c7c205", "result": "stored", ...}
  #65   +  1.580s <- device     log.event   ... event=app.registered
```

**The device reports what it has.** With the registration stored, the
device sends its full state: for each domain, the number of the last
change it applied and its content's hash, here none and the empty map.
The client's own `debug` and `mqtt` are there beside the application's
`telemetry`. These messages are deterministic CBOR, so the timeline
shows their bytes.

```
  #69   +  1.522s <- cloud      mqtt.publish topic=d2c/SN-0001/cfg/state qos=0 ... body=b'\xa4av\x01cseq...dfull\xf5gdomains\xa3...
  #71   +  1.526s -> cloud      mqtt.publish topic=c2d/SN-0001/cfg/state/ack qos=0 ...
```

**The cloud decides what runs.** The gate is open, but the device still
sends no telemetry: the test checks 1.5 s of silence. Telemetry is a
*capability*, something that sends data or acts, and the device starts
with its capabilities off. The cloud is authoritative: it enables what
it wants by sending the domain's whole content. So the empty map means
off, and the cloud never needs to know a firmware's defaults. The
client's own `mqtt` and `debug` domains are settings, not capabilities:
what they leave out is the client's built-in value.

The cloud sends a change: the domain, the state it expects the device
to have, and the new content, `{"enabled": true, "interval_s": 1}`. The
device checks the content, applies it, keeps it, and reports its new
state, which the cloud compares with what it wanted.

```
  #73   +  3.026s    cloud      expect.passed expected=no message on d2c/SN-0001/telemetry
  #74   +  3.031s -> cloud      mqtt.publish topic=c2d/SN-0001/cfg/change qos=0 ... body=b'...itelemetry...genabled\xf5jinterval_s\x01'
  #76   +  3.032s <- device     log.event   ... event=recon.applied domain=telemetry schema=1 bytes=22
  #77   +  3.032s <- device     log.event   ... event=app.recon_applied domain=telemetry every_ms=1000
  #78   +  3.032s <- cloud      mqtt.publish topic=d2c/SN-0001/cfg/state qos=0 ...
  #84   +  3.034s <- cloud      mqtt.publish topic=d2c/SN-0001/telemetry qos=1 ... body=b'{"seq":0,"temp_mc":20000,"supply_mv":3300}'
```

The device keeps what it was given across reconnects and restarts, in
its state directory (`--state-dir`). After a restart it applies what it
kept before it connects, and its report tells the cloud what it has: the
cloud sends a change only if it wants something else.
[config-reconciliation.md](config-reconciliation.md) has the whole
model, local edits and conflicts included.

**Telemetry and a new interval.** The telemetry is a counter and simulated
readings, a temperature in thousandths of a degree and a supply voltage in
millivolts (see [where the telemetry comes from](#where-the-telemetry-comes-from)).
The cloud then wants it every 2 s: a second change. The message already
scheduled still goes 1 s after the last; the new interval counts from
there.

```
  #87   +  3.036s -> cloud      mqtt.publish topic=c2d/SN-0001/cfg/change qos=0 ... body=b'...genabled\xf5jinterval_s\x02'
  #91   +  3.076s <- device     log.event   ... event=app.recon_applied domain=telemetry every_ms=2000
  #93   +  3.077s <- cloud      mqtt.publish topic=d2c/SN-0001/cfg/state qos=0 ...
  #99   +  4.034s <- cloud      mqtt.publish topic=d2c/SN-0001/telemetry qos=1 ... body=b'{"seq":1,"temp_mc":20250,"supply_mv":3300}'
```

**A command.** The cloud pings the device, `{"do": "ping", "id": 2}`, and
the application answers with the ping's ID and how long it has run,
`uptime_s`: the device is there, the round trip's time shows, and a
restart shows as an uptime that went down. A command it doesn't know it
refuses, `"error": "unknown"`, and one it can't read, `"error":
"malformed"` ([app/ref_commands.h](../app/ref_commands.h)).

```
  #103  +  4.043s -> cloud      mqtt.publish topic=c2d/SN-0001/cmd qos=1 ... body=b'{"do": "ping", "id": 2}'
  #104  +  4.043s <- device     log.event   ... event=app.command topic=c2d/SN-0001/cmd bytes=23 qos=1 dup=False command=ping
  #106  +  4.084s <- cloud      mqtt.publish topic=d2c/SN-0001/reply qos=1 ... body=b'{"do":"ping","id":2,"uptime_s":3}'
```

**An LED.** The cloud then sends `{"do": "led", "id": 3, "on": true}`. The
device switches its LED on, simulated too, and only then answers. It
is a command, as whatever acts on the world around the device is: a device
the cloud holds must not do it, and switches its LED off by itself
([cloud-guide.md](cloud-guide.md), section 7).

```
  #109  +  4.090s -> cloud      mqtt.publish topic=c2d/SN-0001/cmd qos=1 ... body=b'{"do": "led", "id": 3, "on": true}'
  #110  +  4.091s <- device     log.event   ... event=app.led on=True
  #113  +  4.131s <- cloud      mqtt.publish topic=d2c/SN-0001/reply qos=1 ... body=b'{"do":"led","id":3,"on":true}'
```

**Stopping.** On SIGTERM the device sends MQTT's DISCONNECT, closes TLS,
and exits 0.

## Where the telemetry comes from

`iotc-ref` has no sensors of its own. Its telemetry is a counter,
`{"seq":N}`, and with `--io sim`, as in the tour, simulated readings
([app/ref_io.h](../app/ref_io.h)). They stand for what a product would
measure: a table of functions, which a product fills with its own. It
shows the shape of a
product's code: the application owns the loop, and the client is one
call in it. Shortened from [app/iotc_ref.c](../app/iotc_ref.c):

```c
for (;;) {
    uint32_t now = pal_now_ms(&pal);

    if (every != 0 && now >= next_publish) {       /* as the telemetry domain says */
        size_t len = ref_telemetry(io, seq++, body, sizeof(body));   /* with a reading taken now */
        publish(telemetry_topic, body, len, qos);  /* iotc_publish(), to d2c/SN-0001/telemetry */
        next_publish = now + every;
    }
    iotc_step(&client, now, &next);                /* the client's work: never blocks */
    pal_wait(&pal, next, iotc_wait_for(&client));  /* sleep until a socket or a timer needs it */
}
```

- **The interval** comes from the cloud's `telemetry` domain; until the
  cloud enables it, `every` is 0 and nothing is sent. Without the registration
  module, a product with no cloud configuration, `--publish-every` sets
  it instead.
- **`seq` counts attempts,** not deliveries. `iotc_publish()` refuses a
  message at once while the gate is shut, for example on a reconnect
  before the new registration is stored; the application logs it
  (`app.not_published`), and the counter moves on. It also refuses more than
  the device's limit, 10 messages and 32 KB a second by default with a
  minute's worth at once (`IOTC_E_RATE`): set `iotc_config_t`'s `limit` if
  your product needs more.
- **QoS 1:** the broker acknowledges each message, and the client then
  tells the application: `app.published` with `result=1`
  (`IOTC_PUB_ACKNOWLEDGED`). The registration and the configuration's
  messages go at QoS 0, so their lines have `result=0`
  (`IOTC_PUB_SENT`: handed to TLS).
- **Commands come in** through a callback the application
  registered when subscribing to `c2d/SN-0001/cmd`. `iotc-ref` answers
  each on `d2c/SN-0001/reply`: a ping with its ID and uptime, any other
  with a refusal. For commands of your own, read
  [command-guide.md](command-guide.md) first: each must be done once, and
  not too often, and `iotc-ref` does neither yet.

A product fills the table with its own readings, and the topic with its
own under `d2c/{serial}/`. [api-design.md](api-design.md), section 4, has
the calls.

## The sequence diagram

`build/tour/tour.html` draws the same run as a sequence diagram between
the device, the broker and the cloud. Click a step to see its record.
`build/tour/tour.mmd` is the same diagram in Mermaid, for Markdown.

## Try something

The tour is an ordinary pytest test, so you can change it and run
`scripts/tour.sh` again:

- **Never store the registration.** Replace everything after
  `registration = handler.registration()` with
  `device.wait_for_log("reg.sent", attempt=2, timeout=15)`. The gate
  stays shut, and the device sends the same registration again after
  5 to 10 s, then waits twice as long before the next.
- **Refuse the registration.** Replace everything after it with
  `handler.ack(registration["req"], "refused", "unknown device")` and
  `device.wait_for_log("app.registration_refused")`.
- **Enable without an interval.** In step 3 of the test, desire
  `{"enabled": True}` with `bridge.desire(...)`, and check that
  `bridge.take("state")["rejected"] == 1`: nothing falls back to a
  default, so the device rejects the change, keeps what it had, and
  telemetry stays off. `device.wait_for_log("recon.refused",
  domain="telemetry")` finds it in the device's log.
- **Restart the device.** After step 3, `device.stop()`, then start it
  again with the same options and a new `Bridge`, a cloud that knows
  nothing. The device applies the 2 s interval before it connects
  (`app.recon_applied`), and its report lets the new cloud fetch the
  content it has.
- **Compare with the simple model.** `scripts/tour.sh --simple` runs the
  same day with the client's simple configuration model, kept for
  teaching: JSON domains, each sent whole with a version, and
  acknowledged ([tests/system/simple/test_simple_tour.py](../tests/system/simple/test_simple_tour.py)).

A changed test may fail its checks. The timeline and the diagram are
still written, and a failing run is often the most useful one to read.

## Where to go next

| To | Read |
|---|---|
| Use the client in a product | [api-design.md](api-design.md), section 4: the public API; `include/iotc/` |
| Build the cloud's side | [cloud-guide.md](cloud-guide.md), [config-reconciliation.md](config-reconciliation.md), [api/asyncapi.yaml](../api/asyncapi.yaml) and [api/asyncapi-recon.yaml](../api/asyncapi-recon.yaml) |
| Know what each log event means | [log-events.md](log-events.md) |
| See every check, as CI runs them | The README's "Building and checking"; `scripts/check.sh` |
| Understand the design | [requirements.md](requirements.md), then [architecture.md](architecture.md) |
