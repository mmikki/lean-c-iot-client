# Quick start: the tour

One command builds the client's reference application, runs it against an
MQTT broker, and shows what happened. You see a device:

1. connect over TLS with its factory identity;
2. register with the cloud, and send nothing until the cloud has stored
   the registration;
3. stay quiet until the cloud enables its telemetry, then send it;
4. take a new interval from the cloud;
5. answer a command;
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
  cloud's side of registration and configuration, and checks each
  message against the interface's JSON Schemas in [api/](../api/).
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

**Registering.** The registration module subscribes to the cloud's
answers, then sends the registration: the serial number, the client's
and the application's versions, and the version of each configuration
domain it holds: `"config": {"debug": "0", "mqtt": "0", "telemetry": "0"}`.
`"0"` means it has nothing of that domain from the cloud yet.

Until the cloud has stored the registration, the **gate** refuses
everything the device would send, at once (`IOTC_E_GATED`). The test
shows it with a command sent too early: the device receives it, but its
reply is refused, and nothing reaches the cloud.

```
  #42   +  0.515s <- cloud      mqtt.publish topic=d2c/SN-0001/register ... {"v":1,"req":"f573c40f","serial":"SN-0001",...
  #50   +  0.517s -> cloud      mqtt.publish topic=c2d/SN-0001/cmd qos=1 ... body=b'{"do": "early"}'
  #52   +  0.555s <- device     log.event   ... event=app.not_published topic=d2c/SN-0001/reply why=IOTC_E_GATED
  #54   +  1.556s    cloud      expect.passed expected=no message on d2c/SN-0001/reply
  #55   +  1.557s -> cloud      mqtt.publish topic=c2d/SN-0001/register/ack ... {"v": 1, "req": "f573c40f", "result": "stored", ...}
  #58   +  1.557s <- device     log.event   ... event=app.registered
```

**The cloud decides what runs.** With the registration stored, the gate
is open, but the device still sends no telemetry: the test checks 1.5 s
of silence. Telemetry is a *capability*, something that sends data or
acts, and the device starts with its capabilities off. The cloud is
authoritative: it enables what it wants by sending the domain, complete.
So `"telemetry": "0"` means off, and the cloud never needs to know a
firmware's defaults. The client's own `mqtt` and `debug` domains are
settings, not capabilities, and start at built-in values
([cloud-guide.md](cloud-guide.md), section 4).

```
  #60   +  3.058s    cloud      expect.passed expected=no message on d2c/SN-0001/telemetry
  #61   +  3.061s -> cloud      mqtt.publish topic=c2d/SN-0001/config/telemetry ... {"enabled": true, "interval_s": 1}}
  #62   +  3.062s <- device     log.event   ... event=cfg.handled domain=telemetry cfg_result=applied
  #66   +  3.062s <- cloud      mqtt.publish topic=d2c/SN-0001/config/telemetry/ack ... {"v":1,"version":"1","result":"applied"}
  #68   +  3.064s <- cloud      mqtt.publish topic=d2c/SN-0001/telemetry qos=1 ... body=b'{"seq":0}'
```

The device keeps what it was given across reconnects, and, where it has
storage, across a restart: its next registration reports the version it
has (`"telemetry": "2"` by the end of the tour), and the cloud sends that
domain again only if it wants something else.

**Telemetry and a new interval.** The telemetry is a stand-in, a counter
(see [where the telemetry comes from](#where-the-telemetry-comes-from)).
The cloud then sends version `"2"` of the domain, every 2 s. The message
already scheduled still goes 1 s after the last; the new interval counts
from there.

```
  #70   +  3.067s -> cloud      mqtt.publish topic=c2d/SN-0001/config/telemetry ... {"enabled": true, "interval_s": 2}}
  #73   +  3.107s <- cloud      mqtt.publish topic=d2c/SN-0001/config/telemetry/ack ... {"v":1,"version":"2","result":"applied"}
  #77   +  4.062s <- cloud      mqtt.publish topic=d2c/SN-0001/telemetry qos=1 ... body=b'{"seq":1}'
```

**A command.** The cloud sends `{"do": "ping"}`, and the application
answers with the same payload.

```
  #80   +  4.063s -> cloud      mqtt.publish topic=c2d/SN-0001/cmd qos=1 ... body=b'{"do": "ping"}'
  #81   +  4.105s <- device     log.event   ... event=app.command topic=c2d/SN-0001/cmd bytes=14 qos=1 dup=False
  #83   +  4.144s <- cloud      mqtt.publish topic=d2c/SN-0001/reply qos=1 ... body=b'{"do": "ping"}'
```

**Stopping.** On SIGTERM the device sends MQTT's DISCONNECT, closes TLS,
and exits 0.

## Where the telemetry comes from

`iotc-ref` has no sensors. Its telemetry is a counter, `{"seq":N}`, that
stands for what a product would measure. It shows the shape of a
product's code: the application owns the loop, and the client is one
call in it. Shortened from [app/iotc_ref.c](../app/iotc_ref.c):

```c
for (;;) {
    uint32_t now = pal_now_ms(&pal);

    if (every != 0 && now >= next_publish) {       /* as the telemetry domain says */
        int len = snprintf(body, sizeof(body), "{\"seq\":%u}", seq++);
        publish(telemetry_topic, body, len, qos);  /* iotc_publish(), to d2c/SN-0001/telemetry */
        next_publish = now + every;
    }
    iotc_step(&client, now, &next);                /* the client's work: never blocks */
    pal_wait(&pal, next, iotc_wait_for(&client));  /* sleep until a socket or a timer needs it */
}
```

- **The interval** comes from the cloud's `telemetry` domain; until it
  arrives, `every` is 0 and nothing is sent. Without the registration
  module, a product with no cloud configuration, `--publish-every` sets
  it instead.
- **`seq` counts attempts,** not deliveries. `iotc_publish()` refuses a
  message at once while the gate is shut, for example on a reconnect
  before the new registration is stored; the application logs it
  (`app.not_published`), and the counter moves on.
- **QoS 1:** the broker acknowledges each message, and the client then
  tells the application: `app.published` with `result=1`
  (`IOTC_PUB_ACKNOWLEDGED`). The registration and the configuration's
  acknowledgements go at QoS 0, so their lines have `result=0`
  (`IOTC_PUB_SENT`: handed to TLS).
- **Commands come in** through a callback the application
  registered when subscribing to `c2d/SN-0001/cmd`. `iotc-ref` answers
  each with its payload on `d2c/SN-0001/reply`.

A product replaces the counter with its readings, and the topic with its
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
- **Enable without an interval.** In step 3 of the test, send
  `{"enabled": true}` with `handler.configure(...)`, and check that
  `handler.config_ack("telemetry")["result"] == "refused"`: nothing
  falls back to a default, so the device refuses it, and telemetry stays
  off.
- **A configuration the device can't take.** In step 3 of the test, send
  `{"interval_s": "fast"}`, with `valid=False` so the test's own schema
  check lets it through, and check
  `handler.config_ack("telemetry")["result"] == "refused"`. The
  acknowledgement in the timeline gives the reason.

A changed test may fail its checks. The timeline and the diagram are
still written, and a failing run is often the most useful one to read.

## Where to go next

| To | Read |
|---|---|
| Use the client in a product | [api-design.md](api-design.md), section 4: the public API; `include/iotc/` |
| Build the cloud's side | [cloud-guide.md](cloud-guide.md), and [api/asyncapi.yaml](../api/asyncapi.yaml) |
| Know what each log event means | [log-events.md](log-events.md) |
| See every check, as CI runs them | The README's "Building and checking"; `scripts/check.sh` |
| Understand the design | [requirements.md](requirements.md), then [architecture.md](architecture.md) |
