# Changelog

All notable changes are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). Before 1.0, a
minor release may change the public API. Every such change is listed under
"Breaking". [docs/maintaining.md](docs/maintaining.md), section 1, defines
the public API.

## [Unreleased]

### Fixed

- **The reference applications' health report counts a reading as done only if the
  client took it** (HLT-4). One that it refused, such as for the publish limit, counted as
  done too, so the report claimed more work than was sent. While the cloud holds the
  device, or hasn't answered its registration, no work is expected of it: its report has
  no `app` if it has done nothing before. The library doesn't change: an application of
  your own counts as [docs/health-report.md](docs/health-report.md), section 3, says.

## [0.12.0] - 2027-01-01

A server can no longer keep a device from finding a dead connection, messages too large
for a device no longer keep out the ones after them, and an update of the reference
firmware can drop a CA whose key was stolen.

### Breaking

- **`iotc_t` grows** by 8 bytes (under Fixed): rebuild code that allocates it.

### Added

- **The [cloud guide](docs/cloud-guide.md) asks for one more limit** (section 4): how
  many changes of the configuration each user and service can make, to all devices
  together. A device protects only itself, so a wrong change to the whole fleet is the
  cloud's to slow down. The client doesn't change.
- **The reference firmware can bring its CAs in its signed image** (TLS-7,
  [docs/api-design.md](docs/api-design.md), section 67): name them with the build's option
  `IOTC_FW_CAS`. An update can then drop a CA whose key was stolen, and the version says
  which CAs a device trusts. CAs in the settings count no more in such a build. Without
  the option nothing changes, and neither does the library.

### Changed

- **A server can't lengthen the device's keep-alive any more, or turn it off** (CONN-2).
  With MQTT 5 it could name 0 or 18 hours, and a device that sends little then found a
  dead connection late or never. The client now pings at least as often as its own
  keep-alive says, which MQTT 5 allows at any time. A shorter one of the server's is
  kept as before, and so is any if the application's own is 0. The same holds between
  the forwarder and its local broker.

### Fixed

- **Messages too large for the device no longer keep out the ones after them** (MQTT-8).
  The client dropped them without a PUBACK, so a server kept each, sent it again on each
  connection, and counted it among those under way. With Mosquitto and MQTT 3.1.1, 20 of
  them stopped everything at QoS 1, also after a restart of the device. They are now
  acknowledged: with MQTT 5 by the reason code 0x83, with MQTT 3.1.1 by its only PUBACK,
  so there the server believes that they arrived. With MQTT 5 the server
  discards them itself, and Mosquitto and EMQX then have the same fault, which no client
  can help: the cloud must keep to the device's `max_packet`
  ([docs/cloud-interop.md](docs/cloud-interop.md), section 2).

### Known limits

- **With MQTT 3.1.1 the server believes that a message too large for the device arrived,**
  as its PUBACK can't say otherwise. The device logs and counts it (`mqtt.dropped`).
- **With MQTT 5, 20 to 32 such messages at QoS 1 can still stop what comes after,** in
  Mosquitto 2.0.21 and EMQX 6.3.3 themselves (under Fixed).
- **The broker's address and the server's names stay in the reference firmware's
  settings,** also with its CAs in the image.
- **Memory and code:** 49,422 B of RAM with the 36 KiB pool as built (MEM-1, 52 KiB), 8 B
  more than 0.11.0, and 92,837 B of code for the whole client with TLS 1.2 (MEM-2,
  96 KiB), 262 B more. The core, coreMQTT and platform layer have 1,641 B left of their
  32 KiB.
- 0.11.0's other limits stand:
  - The simple configuration model has no limit on changes (CMD-4).
  - The device can't tell the cloud which change it dropped.
  - The site gateway's contract is still a draft, and no program sends `away` or
    `denied` yet.
  - The server's names can't be changed while the client runs, nor from the
    cloud (TLS-12).
  - The relay was tested on one computer, and not at a site or on a mobile
    network.
  - The publish limit is one for all topics (MQTT-12).
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record, unless built with
    `IOTC_TLS_SMALL_RECORDS`.
  - The signed update's boot loader has run only in QEMU.

## [0.11.0] - 2026-12-31

The device limits how often its configuration is changed, so that nobody who may send
changes can wear out its flash. And an updated device registers again after a power cut,
whatever its orders are called.

### Breaking

- **`iotc_recon_t` and `iotc_recon_config_t` grow** (CMD-4, under Added):
  rebuild code that allocates them. Set the whole configuration to zero before
  you fill it in: a `change_every_ms` that is left to chance shortens the limit,
  or makes `iotc_recon_init()` refuse it.
- **`recon_hooks_t` has a new last member, `may_change`,** for whoever uses
  `recon_device.h` without the client: NULL, for no limit.
- **`iotc_reg_t` grows** by 256 bytes (under Fixed): rebuild code that allocates it.

### Added

- **A limit on changes of the configuration** (CMD-4): the device takes 20 changes of
  a domain at once, and then one each 10 minutes, so that nobody who may send them
  wears out its flash. While another domain waits for its next change, it can be 21 at
  once. One too many is dropped, and taken when the cloud sends it again. The empty map,
  off, is always taken. The device's answers are limited too: 20 at once, then one each
  30 s, and none is lost. No message changes. The log has `recon.ignored` with the new
  reason `too_often`, and the health report the problem `config_waits`. It costs 40
  bytes of RAM and 0.6 KB of flash. `RECON_CHANGES`, `RECON_CHANGE_EVERY_S`,
  `RECON_ANSWERS` and `RECON_ANSWER_EVERY_S` set it, and a
  forwarder's build takes 100 changes, then one a minute. **Whoever runs a cloud:** see the
  [cloud guide](docs/cloud-guide.md), section 4, for what operators should see.

### Fixed

- **An updated device could be silent after a power cut,** or after a restart by the
  watchdog (since 0.5.0). The reference applications' registration names the last order
  and update. With an order's ID of 32 characters it had 514 bytes then, and its buffer
  had 512: it was never sent, and the device stayed connected without a word.
  `IOTC_REG_PAYLOAD_MAX` is now 768 by default, which holds the longest that they can
  write. **If you set it yourself,** or your own sections of the registration can grow,
  make sure that your longest fits.
  A device that is silent already takes no orders from the cloud: it needs a restart by
  its own software, or a firmware with the fix put in on site. Until your devices have
  the fix, give orders short IDs: the registration names the ID twice, so one of 8
  characters saves 48 bytes.

### Known limits

- **The simple configuration model has no limit on changes** (CMD-4). It is for learning only.
- **The device can't tell the cloud which change it dropped.** Its state shows that the
  change isn't there, and the health report's `config_waits` that some change waits.
- **Memory and code** are as in 0.10.0: 49,414 B of RAM with the 36 KiB pool as built
  (MEM-1, 52 KiB), and 92,575 B of code for the whole client with TLS 1.2 (MEM-2,
  96 KiB). The limit is in the configuration's module and the health report, which are
  counted beside them.
- 0.10.0's other limits stand:
  - The site gateway's contract is still a draft, and no program sends `away` or
    `denied` yet.
  - The server's names can't be changed while the client runs, nor from the
    cloud (TLS-12).
  - The relay was tested on one computer, and not at a site or on a mobile
    network.
  - The publish limit is one for all topics (MQTT-12).
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record, unless built with
    `IOTC_TLS_SMALL_RECORDS`.
  - The signed update's boot loader has run only in QEMU.

## [0.10.0] - 2026-12-31

The reference applications protect themselves from commands that come twice or
without end, with a guide for whoever writes a product's own, and the draft
for a site's gateway has what the first site was missing. The client itself
doesn't change.

### Added

- **A guide for whoever writes a device's commands:**
  [docs/command-guide.md](docs/command-guide.md): what a device obeys, and how it
  protects itself from a message that comes twice, late or without end.
  Requirements CMD-1 to CMD-4 are new. The [cloud guide](docs/cloud-guide.md),
  sections 1 and 7, asks the cloud to limit what each user and service can send.
- **The reference applications do each command once, and not too often** (CMD-2,
  CMD-3). A repeated command gets the first one's reply. The way to the safe state, the LED's
  `off`, is always obeyed. Orders to restart, and to update, are taken three at once, and
  then one an hour and one each 6 hours, across restarts. What is refused is a problem in
  the health report, `commands_refused` or `orders_refused`. At most two replies
  wait for their acknowledgement, so the telemetry keeps its places on a slow link too.
  `app/ref_limit.h` is new, for a product to copy. `iotc-ref --orders-every` is for tests.
- **The site's state says more** (the draft for a site's gateway, `api/schemas/site/`): `away`,
  the listed devices that aren't there, and `denied`, the messages that the local broker refused.
  Both are optional. A cloud must know them before a gateway sends them.

### Changed

- **The site contract, after the first site that runs it:** a device that isn't on the list may
  connect and subscribe, and gets nothing. Then it works within 5 minutes of its approval. The
  site's state is sent again until somebody has taken it
  ([docs/site-contract.md](docs/site-contract.md), sections 5.5 and 6).
- **The reference applications refuse a command without an `id`** as malformed, never do a
  retained one, and restart without storage only once they have run for 10 minutes. The client
  doesn't change.

### Fixed

- **The contract's example of a maintenance order had no `id`** (`api/asyncapi.yaml`).
  The reference applications refuse such an order.

### Known limits

- **The client applies and stores each change of the configuration,** however often
  they come (CMD-4).
- **Memory, code, the health report, and registration with its model** are as in
  0.9.0: 49,414 B of RAM with the 36 KiB pool as built (MEM-1, 52 KiB), and
  92,575 B of code for the whole client with TLS 1.2 (MEM-2, 96 KiB).
- **The site gateway's contract is still a draft.** The reference site in
  lean-iot-cloud-demo runs it without the store, so the batches of readings have
  been tried with a test program only. No program sends `away` or `denied` yet.
- 0.9.0's other limits stand:
  - The server's names can't be changed while the client runs, nor from the
    cloud (TLS-12).
  - The relay was tested on one computer, and not at a site or on a mobile
    network.
  - The publish limit is one for all topics (MQTT-12).
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record, unless built with
    `IOTC_TLS_SMALL_RECORDS`.
  - The signed update's boot loader has run only in QEMU.

## [0.9.0] - 2026-12-30

A device can accept either of two gateways behind one address, and the first
parts for a site whose devices reach the cloud through one Linux device: a
relay with a guide and tested files, and a gateway's contract as a draft.

### Breaking

- **`iotc_trust_t`, `iotc_config_t` and `iotc_t` grow** (TLS-12, under Added):
  rebuild code that allocates them. Set the whole configuration to zero before
  you fill it in, as the examples do: a `n_names` that is left to chance makes
  `iotc_init()` read names that aren't there.

### Added

- **More than one name for the server** (TLS-12): `iotc_trust_t` has `names`
  and `n_names`. With them, the server's certificate must have one of these DNS
  names, and the host's name no longer counts. For two gateways behind one
  address, each with its own certificate. Without them nothing changes.
  `iotc-ref` has `--server-name`.
- **A guide for a site behind one Linux device:** [docs/relay-guide.md](docs/relay-guide.md),
  with its files in `app/site/`: a relay in a WireGuard tunnel, for devices whose
  firmware doesn't change. A system test runs the same files.
- **A draft of the contract for a site gateway:** [docs/site-contract.md](docs/site-contract.md)
  and `api/asyncapi-site.yaml`: readings in batches, thrifty or
  live, the list of approved devices, and the site's state. It may change. The
  designs behind it are in [docs/site-connectivity.md](docs/site-connectivity.md)
  and [docs/site-gateway.md](docs/site-gateway.md).
- **`iotc-ref --site-dir DIR`** takes two configuration domains of that draft,
  `site` and `readings`, checks them, and leaves them in files for the
  gateway's other programs.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 52 KiB): 49,414 B with the 36 KiB
  pool as built, 3,834 B within, and 24 B more than 0.8.0: 16 B for the
  server's names, and 8 B of stack. At the pool's highest use, with certificates
  as large as a cloud's, it is 45,634 B. The network stack beside it is 13,228 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 92,575 B for the whole client
  with TLS 1.2 and the FreeRTOS platform layer, within 96 KiB, and 104,242 B
  with TLS 1.3 too. The core, coreMQTT and platform layer are 30,865 B,
  within their 32 KiB by 1,903 B. All are 196 B more than 0.8.0, for the
  server's names.
- **The health report, and registration with its model,** are as in 0.8.0.
- **The server's names can't be changed while the client runs,** nor from the
  cloud (TLS-12).
- **The relay was tested on one computer,** in network namespaces, and not at a
  site or on a mobile network. [relay-guide.md](docs/relay-guide.md), section 9,
  lists what the test can't show.
- **No program carries out the site gateway's contract** but for the two
  domains that `iotc-ref` leaves in files.
- 0.8.0's other limits stand:
  - The publish limit is one for all topics (MQTT-12).
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record, unless built with
    `IOTC_TLS_SMALL_RECORDS`.
  - The signed update's boot loader has run only in QEMU.

## [0.8.0] - 2026-12-29

A device that was held while it was away no longer loses its last messages, or
its connection, and a fault that publishes without end stops at a limit in the
device itself.

### Breaking

- **A QoS 1 message's result can take longer** (REG-8, under Fixed): with the
  registration module and a persistent session, one kept over a lost
  connection now has its `IOTC_EV_PUBLISHED` only after the answer `stored`.
  While the device is held, its place and its buffer stay taken. Code that
  frees or reuses the buffer at the event needs no change. Give a message an
  expiry if it is worth nothing later.
- **`IOTC_QOS1_SLOTS` is at most 254,** not 255 (under Changed). `iotc_t`
  grows: rebuild code that allocates it.
- **What the application may publish has a limit** (MQTT-12, under Added), on by
  default: 10 messages and 32 KB a second, and a minute's worth at once. An
  application that sends more gets `IOTC_E_RATE` from `iotc_publish()`. Set
  `iotc_config_t`'s new `limit`, or `IOTC_NO_LIMIT` in it, if yours needs more.
- **The forwarder doesn't start without a limit** (FWD-36): set both rates of
  `limit`, as no default is right for a device that forwards for others.
  [forwarder-guide.md](docs/forwarder-guide.md), section 5, says how to choose
  them.
- **`iotc_config_t`, `iotc_stats_t` and `iotc_health_t` have new fields,** at the
  end of the first two: `limit` and `over_limit`. Rebuild code that uses them.
  Code that sets `iotc_config_t` to zero first gets the defaults.

### Fixed

- **A device that was held while it was away no longer loses its last
  messages, or its connection** (REG-8). A QoS 1 message without its PUBACK
  went again before the cloud had answered the new registration. If the cloud
  had held the device in the meantime, its server refused the message, or
  acknowledged and dropped it, or closed the connection each time. Now it
  waits for `stored`, and then goes before anything new.
  [api-design.md](docs/api-design.md), section 53, has the details, and the
  [cloud guide](docs/cloud-guide.md), section 3, what to expect of older
  devices. 92 B of flash and 52 B of RAM.

### Changed

- **The modules have a QoS 1 place of their own,** beside the application's
  `IOTC_QOS1_SLOTS`. A health report no longer waits when the application has
  used all of its own.

### Added

- **A limit on what the application publishes** (MQTT-12): a fault that
  publishes without end no longer fills the connection, or a server's
  storage. Registration, configuration, health and maintenance aren't limited,
  so such a device can still be seen and repaired. The log says when it begins
  and ends (`mqtt.over_limit`, `mqtt.within_limit`), the health report has the
  problem `publish_limit`, and `iotc_stats_t`'s `over_limit` counts. The
  server's own limits stay necessary: this stops faults, not attackers.
  [api-design.md](docs/api-design.md), section 54, has the reasons. 608 B of flash and 48 B of
  RAM, and 63 B of flash in the health report.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 52 KiB): 49,390 B with the 36 KiB
  pool as built, 3,858 B within, and 116 B more than 0.7.0: 100 B for the two
  changes, and 16 B of stack. At the pool's highest use, with certificates as
  large as a cloud's, it is 45,610 B. The network stack beside it is 13,228 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 92,379 B for the whole client
  with TLS 1.2 and the FreeRTOS platform layer, within 96 KiB, and 104,046 B
  with TLS 1.3 too. The core, coreMQTT and platform layer are 30,669 B,
  within their 32 KiB by 2,099 B. All are 700 B more than 0.7.0.
- **The health report**, beside MEM-2: 5,287 B of flash and 1,584 B of RAM
  with what it needs of the core, and 8,355 B and 1,820 B with the part about
  a modem. That part has been tried with a simulated modem only.
- **Registration and its model**, beside MEM-2 (REG-1): 20,758 B of flash
  and 5,496 B of RAM with the reconciled model, 12,460 B and 2,920 B with
  the simple one, as in 0.7.0.
- **The publish limit is one for all topics** (MQTT-12). A large Linux device
  that forwards for many machines needs great care when it is set:
  [forwarder-guide.md](docs/forwarder-guide.md), section 5.
- 0.7.0's other limits stand:
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record, unless built with
    `IOTC_TLS_SMALL_RECORDS`.
  - The signed update's boot loader has run only in QEMU.

## [0.7.0] - 2026-12-28

A device can now tell the cloud how it is: an optional health report says
whether it does its work, what is wrong, and why its connection or its modem
fails. The client counts why connections end, takes 2.2 KB less flash, and is
checked against MISRA C.

### Breaking

- **`iotc_stats_t` has new fields, `not_published` and `ended`,** at its end
  (under Added): it grows from 40 to 112 bytes. Rebuild code that uses it
  against the new header; nothing in it has to change. A task that keeps one on
  its stack needs 72 B more.
- **`iotc_json_writer_t` grows by 4 bytes,** for lists. Rebuild code that
  writes a section of the registration; nothing in it has to change.

### Added

- **The health report** (HLT-2, HLT-4, HLT-5, HLT-7): an optional module,
  `iotc/iotc_health.h`, that tells the cloud every hour how the device is, and
  at once when a problem begins or ends, also while the device is held. The
  application gives its work and its problems; the client adds its own counts.
  It takes the place of a keep-alive ping where it can. The cloud can set the
  interval in the new reconciled domain `health`
  (`iotc/iotc_health_recon.h`). About 4.4 KB of flash and 1.5 KB of RAM, only
  in a product that links it; `iotc-ref --health` shows it. A platform layer
  of your own then needs `pal_health()`: one that writes nothing and returns
  `IOTC_OK` will do.
- **The connection and the modem in the health report** (HLT-6, HLT-9): what
  the device is connected with, how often and how long that was lost, and how
  many TCP segments were sent again; with a modem also its signal, why the
  network or the operator refused or ended a connection, and the last loss,
  from the radio to the data connection. The modem's driver says what the
  modem said (`iotc/iotc_health_modem.h`), and the module counts. Only a
  product with a modem pays for its part, 3.0 KB of flash and 0.3 KB of RAM.
  `iotc-ref --health --modem DEVICE` has an example driver for a Quectel
  BG95, tried with a simulated modem only. A platform layer of your own
  needs `pal_segments()` too, with the health report: one that returns
  `IOTC_E_NOT_FOUND` will do. On FreeRTOS, add the trace macro of
  `pal/freertos/segments.h` to your `FreeRTOSIPConfig.h`, or the segments
  stay unknown. With it the FreeRTOS platform layer takes 0.2 KB more flash
  ([docs/health-report.md](docs/health-report.md), sections 3 and 5).
- **The health report in the reference firmware,** off by default:
  `TAG_HEALTH` turns it on. It shows the work, a sensor that fails, the
  Ethernet cable and the least memory that was free
  ([docs/api-design.md](docs/api-design.md), section 50).
- **For modules of your own:** `iotc_module_may_tell()`,
  `iotc_module_traffic()`, `iotc_module_give_up()` and `iotc_module_name_ok()`,
  and lists and signed numbers in the JSON writer (`iotc_json_arr()`,
  `iotc_json_i32()`).
- **Link-time optimisation, a build option:** `-DIOTC_LTO=ON`, with GCC,
  takes about 3.5 KB less flash, for about 200 B more of the client task's
  stack. It covers the client and coreMQTT, not Mbed TLS. Off by default:
  test your product with it before you ship it
  ([docs/memory.md](docs/memory.md), section 2).
- **A warning for devices with a TPM:** a few power cuts can lock the key, and
  the device out. [docs/maintenance-guide.md](docs/maintenance-guide.md),
  section 2, says how to set the TPM up in the factory. The emulated Linux
  device's tests now show it, with the key in a TPM through the kernel.
- **The health report's contract:** what a device will tell of its own
  condition on `d2c/{serial}/health`, every hour and at once with a problem:
  its connection, its work, its problems and its modem
  ([docs/health-report.md](docs/health-report.md),
  `api/schemas/health.schema.json`). **Allow the topic in your limited policy
  before a device sends it** ([docs/cloud-guide.md](docs/cloud-guide.md),
  section 2): refused, a held device's report is lost, and some servers end the
  connection too.
- **Why connections end, and how long answers take** (HLT-3, LOG-5).
  `iotc_stats_t` has two new counters: `ended`, for each reason, and
  `not_published`, the messages given up. `iotc_peaks_take()` gives the
  shortest and longest round trip of a ping, the longest wait for a PUBACK and
  the longest step since it was last called. The health report sends them.
  They take 206 B of flash and 88 B of RAM.
- **The library is guided by MISRA C:2012** (CODE-2): the check runs on every
  change, and `scripts/misra/exceptions.txt` says which rules are left out, and
  why. It isn't a claim of compliance.

### Fixed

- **The time connected is right while a disconnect is reported.** An
  application that called `iotc_stats()` in `IOTC_EV_DISCONNECTED` got the
  ended connection's time counted twice in `connected_s`. After the event it
  was right. Every release so far has this.
- **A server that takes packets of at most 1 or 2 bytes no longer costs the
  connection after it.** With MQTT 5, the first connection after losing one
  to such a server, which only a broken or hostile one is, failed with
  `lost`, and the next worked.
- **The reference applications register an update's result once.** If the
  result came just before they registered, they connected and registered
  again for nothing, and an order sent in between was dropped. On FreeRTOS
  only a download given up while the device was away did this.
- **The emulated Linux device waits 30 s for its partitions, not 5.** On a
  slow machine it often started without its storage
  ([docs/maintenance-guide.md](docs/maintenance-guide.md), section 10).

### Changed

- **The reference board's TCP keep-alive is off.** MQTT's alone finds a dead
  connection, so on an idle device that takes up to 305 s with the default
  300 s, in place of about 87 s, and the device sends about 9 MB a month
  less. If you copied `boards/mps2-an386/FreeRTOSIPConfig.h`, look at your
  own: on a mobile connection the 20 s cost more than all of MQTT's pings. If
  you set MQTT's keep-alive to 0, leave TCP's on.
- **The reference applications' keep-alive is 300 s, not 60 s,** which saves
  80 % of the pings' data on a mobile connection. A dead connection is found
  after up to 5 minutes. A broker that allows less refuses the connection with
  MQTT 3.1.1: use `--keep-alive`. The library's own default hasn't changed: it
  has none. On FreeRTOS, the network stack's own keep-alive may still send every
  20 s ([docs/health-report.md](docs/health-report.md), section 7).
- **2.7 KB less flash with MQTT 5:** the client finishes connecting without
  coreMQTT's `MQTT_Connect()`, which built and checked everything a second
  time (D-14). coreMQTT still makes the CONNECT and parses the CONNACK. A
  build with another coreMQTT than 5.0.2 stops, as this must be reviewed
  for it. Nothing changes for an application.
- **The reference firmware sleeps when it is idle** (FreeRTOS's tickless
  idle): in QEMU, an idle board takes about 2 % of a processor core and not
  all of it. Its clock then runs about 1 % slow in QEMU.
- **`scripts/fetch.sh` takes the libraries by commit, not by tag,** as a tag
  can be moved. They are the same releases, file for file. A download that
  fails is tried again, and one cut short leaves nothing behind.
- **The documents say which server names FreeRTOS-Plus-TCP never looks up:**
  those without a dot, such as `broker`, and those that end in `.local`. The
  connection fails with the reason `resolve`
  ([docs/log-events.md](docs/log-events.md)).

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 52 KiB): 49,274 B with the 36 KiB
  pool as built, 3,974 B within, and 184 B more than 0.6.0: 84 B for the new
  counters, and 100 B of stack. At the pool's highest use, with certificates
  as large as a cloud's, it is 45,498 B. The network stack beside it is
  13,228 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 91,679 B for the whole client
  with TLS 1.2 and the FreeRTOS platform layer, within 96 KiB, and 103,346 B
  with TLS 1.3 too. The core, coreMQTT and platform layer are 29,969 B,
  within their 32 KiB by 2,799 B. All are 2,172 B less than 0.6.0.
- **The health report**, beside MEM-2: 5,224 B of flash and 1,584 B of RAM
  with what it needs of the core, and 8,292 B and 1,820 B with the part about
  a modem. That part has been tried with a simulated modem only.
- **Registration and its model**, beside MEM-2 (REG-1): 20,758 B of flash
  and 5,496 B of RAM with the reconciled model, 12,460 B and 2,920 B with
  the simple one.
- 0.6.0's other limits stand:
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record, unless built with
    `IOTC_TLS_SMALL_RECORDS`.
  - The signed update's boot loader has run only in QEMU.

## [0.6.0] - 2026-12-25

Two fixes for devices in the field, soon after 0.5.0: a refused device
hears the refusal however soon the server closes, and backs off for hours
as intended; and a 64-bit Linux device connects with certificates as large
as a cloud's. The log now says when the TLS memory ran out or a TLS record
didn't fit, and a device whose server keeps to small records can use
12 KiB less RAM.

### Breaking

- **Some failed connections have a new reason.** `iotc_reason_t` and the
  log's `reason` gain `tls_memory` (15) and `tls_record` (16), under Added.
  They were `tls_verify`, `tls` or `lost`: monitoring that counts those
  should count the new ones too, and a `switch` over every reason needs two
  cases. The other reasons keep their numbers.

### Added

- **A reason of its own for running out of the TLS pool:** `tls_memory`,
  number 15, `IOTC_REASON_TLS_MEMORY`. It was `tls_verify`, as if the
  server's certificate weren't trusted, or `tls`. A hostile server can cause
  it with very large certificates, so it doesn't prove that the server is
  genuine. The device refuses and retries as before. A `switch` over every
  `iotc_reason_t` needs a case for it. It takes 193 B of flash.
- **Small TLS records, a build option:** `-DIOTC_TLS_SMALL_RECORDS=ON` takes
  12 KiB less RAM. The client then asks the server for records of at most
  2 KiB and has a 4 KiB receive buffer. It is off by default: use it only
  with a server known to honour the request, as Mosquitto and EMQX do. AWS
  IoT Core isn't tested. TLS 1.2 only, as Mbed TLS refuses a TLS 1.3
  server's answer ([docs/memory.md](docs/memory.md), section 3).
- **A reason of its own for a TLS record that doesn't fit:** `tls_record`,
  number 16, `IOTC_REASON_TLS_RECORD`, in every build. It was `lost`, or
  `tls` in the handshake. A `switch` over every `iotc_reason_t` needs a case
  for it. It takes 193 B of flash.

### Fixed

- **On 64-bit Linux, large certificates no longer run out of memory:** the
  default `IOTC_TLS_POOL` there is 44 KiB, not 38. With a server's
  certificates as large as AWS IoT Core's, the device's own near their
  limit and two trusted roots, a device never connected, and logged
  `tls_verify` as if the server's certificate weren't trusted. With 0.5.0,
  build with `-DIOTC_TLS_POOL=45056`. 32-bit devices aren't affected.
- **A device hears why the server refused it, however soon the server
  closes.** A server that refuses the device's certificate and closes while
  the device still signs made sending fail, and the client gave up without
  reading the refusal. It then logged `tls` or `lost`, not `tls_refused`,
  and tried again up to every minute, not after 10 minutes to 6 hours
  (CONN-10). The emulated firmware, straight to the server, missed every
  refusal; Linux missed 4%. The server's last word is now also read when a
  publish finds the connection closed.
- **Weeks are counted right:** a publish kept for over 24.9 days while the
  connection was down expires, rather than being sent as if it were new;
  `connected_s` no longer loses 49.7 days in a longer connection; and such a
  connection is always stable when it ends.
- **In the reference applications, a new telemetry interval counts from the
  last publish.** On Linux a shorter one waited for the old one to end; the
  firmware published at once at every change.

### Changed

- **A revoked device is tested** against Mosquitto, with tiny-test-harness
  0.19.1: its open connection stays, the next is refused with the alert
  `certificate_revoked`, the refused delay grows (CONN-10), and it connects
  again once it is off the list. The client itself didn't change.
- **The cloud guide covers the server's own certificate:** short-lived,
  with a new key at each renewal, as the client doesn't check whether it
  is revoked (TLS-11), and what to do if its key or its CA's is stolen.
- **The cloud guide says to keep the back end's client IDs apart from the
  devices':** a client ID is one session in the whole broker, so a device
  whose certificate has the back end's name could push it off.
- **Mbed TLS's elliptic-curve tables are half as large**
  (`MBEDTLS_ECP_WINDOW_SIZE` 3, not 4): its pool's highest use is 1,756 B
  less, for a handshake that computes 2 to 3% longer and 12 B of flash. The
  pool keeps its size.
- **MEM-1's budget is 52 KiB, not 48** (owner, 2026-12-24), which
  `scripts/memory.sh firmware` now enforces. The client didn't grow.
- **The pool is tested with a real cloud's certificate sizes,** the
  device's own at their limit and two trusted roots: 33,088 of the
  firmware's 36,864 B, measured on QEMU's Cortex-M4, and 38,952 of 45,056 B
  on 64-bit Linux. `scripts/check.sh memory` checks Linux's on every change.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 52 KiB): 49,090 B with the 36 KiB
  pool as built, 4,158 B within, and 1 B more than 0.5.0. At the pool's
  highest use, with certificates as large as a cloud's, it is 45,310 B. The
  network stack beside it is 13,244 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 93,851 B for the whole client
  with TLS 1.2 and the FreeRTOS platform layer, within 96 KiB, and 105,518 B
  with TLS 1.3 too. The core, coreMQTT and platform layer are 32,141 B,
  within their 32 KiB by 627 B, and 564 B more than 0.5.0, for the two new
  reasons and the fixes.
- **Registration and its model**, beside MEM-2 (REG-1): 20,717 B of flash
  and 5,496 B of RAM with the reconciled model, 12,407 B and 2,920 B with
  the simple one, as in 0.5.0.
- 0.5.0's other limits stand:
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record, unless built with
    `IOTC_TLS_SMALL_RECORDS`.
  - The signed update's boot loader has run only in QEMU.

## [0.5.0] - 2026-12-24

A device that can be maintained from afar without being locked out: the
reference applications restart, update with signed images and go back by
themselves, and a full disk no longer stops a start. Every change is
tested against a hostile or broken server, and messages keep their order
through reconnects and a server's limits.

### Breaking

- **`iotc_fwd_stats_t` has new fields, `over_server` and `no_retain`,**
  at its end (under Added and Changed): the struct grows. Code that only reads it through
  `iotc_fwd_stats()` needs a rebuild against the new header.
- **`iotc_event_t`'s `published` and `subscription` have a new field,
  `why`** (under Added). It sits in what was padding: no field moves and
  the event keeps its size on 32 and 64 bits, so an application built
  before reads the same. Code that builds these events itself, such as
  a test double, should set it. `IOTC_PUB_FAILED` keeps its value.
- **`iotc_recon_config_t` has a new field, `fallback_span_ms`,** at its
  end (under Added): the struct grows. Code that sets it to zero, with
  `memset()` or an initializer, keeps the default; rebuild against the
  new header.
- **`iotc_recon_init()` no longer fails when storage does** (under Fixed):
  code that took `IOTC_E_INTERNAL` for a storage fault should look for
  `recon.failed` with `storage` instead. `iotc_recon_config_t` grows by
  `storage_retry_ms`, at its end; 0 keeps the default.
- **Rebuild everything against the new headers:** the client's, the
  modules' and both platform layers' own structs have new fields too. No
  code changes for these.

### Added

- **The log contract for programs,** `docs/log-events.toml`: every event the
  client logs, with its ID, level, fields and values, and which fields it
  always has. The system, firmware and Linux device tests check every event
  against it, with tiny-test-harness 0.18.0, which checks a saved log too.
  `scripts/check.sh decoder` checks that it, `docs/log-events.md` and
  `iotc_log_ids.h` agree. No event changes.
- **Sensors, a button and an LED in the reference application,**
  simulated: `iotc-ref --io sim`, and the firmware's setting `io`. The
  telemetry then has a temperature and a supply voltage, `null` when a
  reading fails; a press goes to `d2c/{serial}/event`, at most one a
  second, counted, and one made while held is told when the hold ends; and `{"do":"led","on":true}` switches the LED. A device
  that is held or refused switches it off by itself
  (docs/api-design.md, section 34). The client doesn't change.
- **A planned restart in the reference applications,** as an example:
  `{"op":"restart","id":"r-17"}` on `c2d/{serial}/maint`, also while held, is
  done once. The next registration has the order, `last_order`, and the
  reason. On Linux `iotc-ref` ends with exit code 3, on which the new example unit,
  `app/linux/iotc-ref.service`, reboots the system, and feeds systemd's
  watchdog. The unit's command line is in `/etc/iotc-ref/options`, so the
  file is used unchanged. The firmware resets its board, and always runs its
  hardware watchdog (docs/api-design.md, section 35).
- **The Linux device, emulated:** `scripts/check.sh linux`, in CI's job
  `device`, runs a whole small Debian in QEMU with systemd, the shipped unit
  and `iotc-ref`. Its tests order a reboot, hang and crash the program and the
  kernel, cut the power, fill the disk and bring the network up late
  (docs/api-design.md, section 36; docs/test-strategy.md, level 4).
- **A signed update in the Linux reference application,** as an example:
  `{"op":"update","id":"u-42","version":"1.3.0"}` on `c2d/{serial}/maint` installs
  that version of the system with RAUC, if its maker signed it, and keeps
  it only once it has registered and can be updated again. Otherwise the
  old version comes back by itself. `iotc-ref --update-socket` hands the
  order to a small root program, `iotc-update`; the registration has what became
  of it, `update` (docs/api-design.md, section 38). The emulated Linux
  device has two read-only system partitions, UEFI and GRUB for it. A damaged
  state of the boot loader is repaired, and GRUB never stops at its prompt.
- **A signed update in the FreeRTOS reference firmware,** as an example, on the same
  order: `{"op":"update","id":"u-42","version":"1.3.0"}`. The firmware reads the
  image over its MQTT connection, one piece at a time (`d2c/{serial}/fw/get`,
  `c2d/{serial}/fw/...`), into the flash that doesn't run, checks its signature, model
  and counter, and restarts into it on trial. A version that can't be updated again goes back by
  itself. The boot loader is MCUboot, pinned, with two public keys; the
  firmware without one runs as before (docs/api-design.md, section 40;
  docs/maintenance-guide.md, section 10). A limited device needs two more access
  rules for it (docs/cloud-guide.md, section 2). The client doesn't change.
- **A system monitor in the reference applications,** as an example, off by
  default: the device asks the cloud twice a day whether it still hears it,
  `d2c/{serial}/check`, and after days without any answer connects again,
  restarts the services (Linux), and then the device, each time later than
  the last. `iotc-ref --monitor-check` with the new small program
  `iotc-monitor` and its timer; the firmware's setting `monitor_check`
  (docs/api-design.md, section 39; docs/maintenance-guide.md, section 5).
- **The guide to maintenance** compares when a signature still counts, and
  whether going back is allowed (docs/maintenance-guide.md, section 6).
- **The reason for the last start** can be given to both platform layers,
  `iotc_pal_linux_set_boot_reason()` and
  `iotc_pal_freertos_set_boot_reason()`, for the registration.
- **What the reference applications read is fuzzed too:**
  `tests/fuzz/fuzz_ref.c`, for their orders, commands, pieces of an update,
  settings and stored records. Every kept corpus has what longer runs found
  before this release.
- **What makes a message a command, configuration or maintenance**
  (docs/cloud-guide.md, section 7), and a guide to updating and restarting
  a device so that it can't be locked out (docs/maintenance-guide.md).
- **The sanitizers on every change:** `scripts/check.sh sanitizers`, and
  CI's job `sanitizers` beside `check` and `emqx`, build with the
  address, leak and undefined behaviour sanitizers (presets `asan`,
  `asan311`, `asan-fwd`), and run every unit test and the system tests,
  for both MQTT versions and the forwarder, on those builds. A report
  about the device fails the test that ran it (docs/test-strategy.md,
  section 6).
- **A hostile server's tests** (`tests/system/test_hostile_server.py`):
  42 packets a server mustn't send, injected in a live session, 11
  hostile CONNACKs, and a server that breaks every connection. Each
  case says whether the device keeps the connection, with nothing
  malformed reaching the application, or closes it and backs off; then
  it answers a ping and exits cleanly. On the sanitizer build, the leak
  sanitizer checks that exit (docs/test-strategy.md, section 6).
- **A hostile server at random, and a slow one** (tiny-test-harness
  0.13.0's MQTT-16): the proxy mutates a third of the server's packets
  for 6 s of a live session, from a seed that replays a failure; four
  seeds run on every change, and `scripts/check.sh hostile` runs many
  more, as the new workflow `nightly` does each night from a new base. A
  server that trickles one byte at a time is still served, and one that
  stalls in the TLS handshake, or partway through a CONNACK or a packet, is timed out.
- **The hostile server against the firmware**
  (`tests/firmware/test_hostile.py`): the same packets and CONNACKs,
  two random seeds, and a server that trickles or stalls, on the
  Cortex-M4 build in QEMU. `scripts/memory.sh firmware` runs them too,
  and checks that they leave no memory behind.
- **The test strategy** ([docs/test-strategy.md](docs/test-strategy.md)):
  five levels, each defined by what it proves, from the build to the
  hardware bench, with every check at the lowest level that can prove it,
  so the whole application is tested without hardware on every change.
  Its section 6 sets out the evidence that the client stays safe under
  pressure: a hostile server, a forged peer, malformed data and years of
  running. Planned with it: a hostile-server suite and the sanitizers
  under the system tests, the system tests on arm64, Linux in a QEMU
  aarch64 virtual machine, and the reference application's sensor
  interface.
- **A watcher for the rules on GitHub:** `.github/workflows/settings.yml`
  compares the repository's settings and rulesets with
  `.github/settings-expected.json` every hour, and opens an issue for the
  owner when they differ. The comparison is dev-process's, pinned to a
  commit.
- **The evidence pack:** `.github/workflows/evidence.yml` posts on each
  pull request what it touches, the gates it weakens and the public API's
  delta, and asks for the owner's acknowledgement of a weakened gate or a
  breaking change (docs/maintaining.md, section 3). It is dev-process's,
  pinned to a commit.
- **A server too small for the device's own messages is said once a
  connection** (CLOUD-8, cloud-interop.md question 7): `reg.failed` or
  `recon.failed` with the new reason `server_too_small`, the message's
  `bytes` and the server's `limit`. Registration sends nothing more on
  that connection, rather than trying at every backoff; nothing is cut
  down to fit, and nothing of the limit outlives its connection.
- **`iotc_module_over_server()`** says whether a publish fits the client
  but not the server, and gives the server's limit.
- **A failed publish or subscription says why** (MQTT-11,
  cloud-interop.md question 1): `IOTC_EV_PUBLISHED`'s and
  `IOTC_EV_SUBSCRIBED`'s new `why`, an `iotc_fail_t`: gated,
  disconnected, the send failed, the session lost with it in flight,
  too large for the server, or not allowed by its CONNACK. The
  reference applications log it. Registration, the simple model and the
  reconciled model now ask for a subscription over the server's limit,
  or not allowed by its CONNACK, only on the next connection, said once
  as `server_too_small` or `not_allowed`, instead of after a while on
  the same one.
- **`iotc_recon_config_t`'s `fallback_span_ms`** shortens the `mqtt`
  domain's fallback span, for tests (0: `IOTC_MQTT_FALLBACK_SPAN_MS`,
  30 minutes); the reference application's `--fallback-span-ms`.
- **`fwd.over_server` and `fwd.too_large`,** two log events, and
  `iotc_fwd_stats_t`'s `over_server` counter (FWD-20, cloud-interop.md
  question 2): said once a connection, for an up message that waits for
  a larger server, and, at error level, for one over the profile's
  limit that no connection takes.

### Changed

- **CI's checks run in parallel:** the job `check` ran every default step
  in turn, and had grown to over 30 minutes. Its steps are now three jobs
  at the same time: `check` (the contract, builds, unit tests, coverage,
  fuzzing, size and static analysis), `system` and `device` (`tpm` and
  `firmware`). A guard in `check` fails if a default step of
  `scripts/check.sh` runs in none of them.
- **The tour is easier to follow,** with tiny-test-harness 0.12.0: its
  sequence diagram opens on the messages, with the device's log events
  behind a checkbox, "Device log events", and shows CBOR bodies, such as
  the state reports and configuration changes, decoded, with the bytes as
  sent below them.
- **The reference applications answer commands as a device would**
  (`app/ref_commands.h`), on Linux and FreeRTOS alike: `{"do":"ping",
  "id":...}` gets the ID back with the device's `uptime_s`; a command they
  don't know gets `"error":"unknown"`, and one they can't read
  `"error":"malformed"`, rather than an echo of what was sent. Names and
  string IDs are 1 to 32 characters of `[A-Za-z0-9._:-]`. `app.command`
  gains `command`: `ping`, `unknown` or `malformed`. The tours ping the
  device, and a ping sent too early shows the gate.
- **MEM-2's code budget for the core, coreMQTT and PAL is 32 KiB,** up
  from 24 KiB, which the core had passed by 6.7 KB (R-11). Both of
  MEM-2's budgets are now checked by every change: `scripts/size.sh
  tls12` fails over either, and `scripts/check.sh` runs it as the new
  step `size`. The FreeRTOS PAL's measured code, 1,884 B, is counted in both.
- **A server can't move the device** (CONN-11, cloud-interop.md
  question 6): a Server Reference in a CONNACK or DISCONNECT is never
  followed, as before, now by decision. The device reconnects to its
  configured host and logs the new `mqtt.server_reference` (0x010F),
  with the reason code but not the reference's text. Any support for
  following one needs a security design of its own first.
- **A stall that changes cause keeps each cause's time** (FWD-21,
  cloud-interop.md question 5): each cause's time within a stall goes
  to its own `stalled_ms`, rather than all of it to the last cause. The
  stall counts once, in `stalls` under the cause that began it, and
  `fwd.stall`'s `cause` is that one, with the new key `last_cause` (60)
  for the one it ended under.
- **A retained message waits for a cloud that keeps it** (FWD-12,
  cloud-interop.md question 4): on a connection whose server keeps no
  retained messages, the forwarder holds a retained QoS 1 message for
  the next connection, rather than send it without its flag, which
  left the cloud's older retained value standing for new subscribers.
  Later messages on other topics pass it; a retained QoS 0 is dropped
  as `qos0_stall`. `iotc_fwd_stats_t`'s new `no_retain` counts each,
  and the reference application's `app.fwd_stats` gives it.
- **The forwarder keeps order per cloud topic** (FWD-16,
  cloud-interop.md question 3): nothing overtakes an older message on
  its own topic. A later QoS 1 waits behind one held back, by a server
  of Maximum QoS 0 or by one server's packet limit, and a later QoS 0 on
  that topic is dropped and counted as `qos0_stall`; other topics pass.
  So a topic's latest message, and the cloud's retained message on it,
  is always its newest: a server that advertised a small limit could
  otherwise have left a stale retained value. Before, a QoS 0 message
  could pass a waiting QoS 1 on its own topic.
- **The forwarder no longer drops an up message over one server's
  Maximum Packet Size** (FWD-20, cloud-interop.md question 2): within
  the cloud profile's limit, it waits in its window slot for the next
  connection while later messages on other topics pass it. Dropped and acknowledged to
  the local broker, it was lost for good to a server set up wrong, or in
  an attacker's hands for a while, that advertised a small limit. Only
  a message over the profile's limit is dropped. The forwarder guide
  asks for the local broker's `max_packet_size` at the profile's limit,
  so a program that sends more is told when it publishes.
- **A server can no longer make the `mqtt` domain take a change back
  in a minute or two** (RCN-22, issue #8): only an attempt whose
  CONNECT wasn't accepted counts toward the fallback, not a connection
  accepted and lost after, and the three must span at least
  `IOTC_MQTT_FALLBACK_SPAN_MS`, 30 minutes. A broker in an attacker's
  hands for a while, or a flaky network, could end three connections
  and roll back a good change for good. `recon.fallback` is now at
  error level, with the attempts counted (`failures`, a new key), the
  last one's ending and the span. A bad keep-alive now keeps a device
  offline up to 30 minutes longer before it goes back.
- **The system tests use tiny-test-harness 0.11.0,** whose
  `Mosquitto.reload()` changes the broker's access rules while it runs;
  the tests' `Policy` used to send SIGHUP to the harness's broker
  process itself.
- **The harness's proxies,** since tiny-test-harness 0.10.1, no
  longer drop a device's last bytes when the server is still sending as
  the device closes. Two system tests failed so now and then in CI: the
  DISCONNECT was lost in the harness, and EMQX published the will. The
  client wasn't at fault.
- **Changes go through pull requests,** approved by the owner from
  evidence ([release-process.md](https://github.com/mmikki/dev-process/blob/main/docs/release-process.md), now in
  [dev-process](https://github.com/mmikki/dev-process), with the tools
  the two projects share).
  [CONTRIBUTING.md](CONTRIBUTING.md) says what a pull request needs,
  docs/maintaining.md, section 3, how a change reaches main, and
  `CLAUDE.md` holds the rules for the agent's sessions.

### Fixed

- **A signal no longer costs a log line on Linux:** while the log waited for
  a slow reader, a signal ended the wait, and the line was dropped without a
  word. The PAL and `iotc-ref` now write it again. A line that the log's
  descriptor refuses, such as a full pipe set not to wait, is still lost, and
  the new `iotc_pal_linux_log_lost()` counts it.
- **QoS 1 publishes sent again after a reconnect keep their order,** as
  MQTT asks. They went in the order of the client's slots, so a newer one
  could go before an older one, and a cloud that keeps the latest value to
  arrive was left with the old one. A new publish made as soon as the
  connection was back could overtake them in the same way, and now waits.
- **A publish is no longer sent twice** when it takes the place of one that
  was dropped after a reconnect, because it had expired or was too large
  for the server.
- **QoS 0 through the forwarder on a device that has run for weeks.** From
  24.9 to 49.7 days after the device's start, and again in each such period
  after, the forwarder dropped every QoS 0 message to the cloud, unless its
  window had been full within the last 24.9 days. They were counted as
  `up.dropped[qos0_stall]`. In every release since 0.1.0. The time it
  compared had grown older than half of the 32-bit millisecond clock.
- **The delay after a refusal, weeks later.** A connection lost 25 to 50 days
  after a refusal waited the refused delay, minutes rather than seconds. The
  same cause.
- **Telemetry of `iotc-ref`** switched on again, or connected again, after
  over 24.9 days could stay silent for as long again. The same cause.
- **A full or failing storage no longer locks a device out:** with the
  reconciled model, a start whose write storage refused failed, and
  `iotc-ref` exited, for good. The device now starts with the configuration
  storage has, connects, registers and takes maintenance. It reports
  nothing and takes no change, as it could keep neither, and goes on by
  itself once storage takes the write, which it tries after a minute, then
  less often, up to an hour apart (RCN-14; docs/api-design.md, section 37).
- **Mbed TLS's pool is aligned for 64-bit devices,** such as the
  Raspberry Pi: Mbed TLS's default alignment, 4 bytes, fits a 32-bit
  device only, and on a 64-bit one its block headers and blocks could be
  4 bytes off, undefined behaviour that x86-64 and AArch64 happened to
  accept. Found by the sanitizers; 32-bit devices are unchanged
  (upstream-issues.md, UP-16).
- **The Linux PAL calls the token's `C_GetFunctionList` through
  PKCS#11's own type,** not a look-alike: calling a function through
  another type is undefined behaviour, which the sanitizers refuse.
- **A kept QoS 1 publish dropped at its resend no longer costs a place
  for the rest of the session** (issue #7): when a resumed session's
  publish couldn't go again, because it expired, was too large for the
  new server or wasn't allowed by it, coreMQTT kept its record. Each
  one left a QoS 1 place taken until the session ended, and the last
  publish in the slots failed as `not allowed`. Four connections to a
  server with a small Maximum Packet Size were enough to stop every
  QoS 1 publish, past the time it was in an attacker's hands. The
  record is now freed with the slot.
- **The reference application's log lines can't be cut short:** each goes
  to stderr in one write, as the PAL's own lines do. stdio wrote a line
  longer than 128 bytes in several pieces, so a device killed between
  them left half a line, which breaks the log contract. It showed in CI
  once `app.subscribed` grew past 128 bytes with `why`
  (`test_reference_app.py`).

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 48 KiB): 49,089 B with the
  36 KiB pool as built, within 48 KiB by 63 B; 88 B more than 0.4.0, for
  the client's own state and a deeper stack. At the pool's peak (TLS 1.3,
  an intermediate CA) it is at most 43,789 B. The network stack beside it is
  13,228 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 93,255 B for the whole client
  with TLS 1.2 and the FreeRTOS platform layer, within 96 KiB, and 104,922 B
  with TLS 1.3 too. The core, coreMQTT and platform layer are 31,577 B,
  within their 32 KiB by 1,191 B. 0.4.0's figures were given without the
  platform layer, 1,884 B: without it, this release is 368 B larger, for
  the reasons a publish fails, the server's limits and the order of what is
  sent again.
- **Registration and its model**, beside MEM-2 (REG-1): 20,717 B of flash
  and 5,496 B of RAM with the reconciled model, 774 B and 24 B more than
  0.4.0, for the server's limits, the fallback's span and storage that
  refuses. With the simple model they are 12,407 B and 2,920 B, 194 B of
  flash more.
- The rest of 0.1.0's limits stand:
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers. What the cloud
    guide says of AWS IoT Core's policies comes from its documentation.
  - The receive buffer holds a full 16 KiB TLS record.
- **The signed update's boot loader** has run only in QEMU. What it needs from
  a chip, hidden pages and a closed debug port, is designed but not built
  (docs/api-design.md, section 41).

## [0.4.0] - 2026-12-19

The registration is the cloud's checkpoint: the cloud can hold a
device, which then takes only configuration and maintenance, nothing
reaches the application before the cloud has stored the registration,
a lost device backs off for hours, the `mqtt` domain takes back a change
that cuts the device off, and the cloud guide keeps every device
limited at the broker until the cloud releases it.

### Breaking

- **With registration, nothing reaches the application before
  `stored`** (REG-15): a message on its subscriptions, or the
  forwarder's, that arrives before the registration is answered
  `stored`, or while held or refused, is acknowledged and dropped,
  logged as `mqtt.gated` and counted in `iotc_stats_t`'s new `gated`.
  A retained message reaches the application only if it subscribes
  after the device is registered. `iotc_sub_t` gains `while_held`, for
  maintenance that passes while held, and a private field;
  `iotc_module_t` a private field: an initializer that lists every
  field needs them. A module's own subscription goes through the new
  `iotc_module_subscribe()`, to pass the gate, and a module that holds
  says so with `iotc_module_hold()`.

- **Records written by an earlier build read as damaged** (record
  format 3): a domain's header keeps a trial and a change taken back,
  and a domain may have a trial record, `recon_t<slot>`, beside it. No
  code changes; as with format 2, a device updated starts its reconciled
  domains from their initial content once, logs `recon.started` with
  `damaged` at warn, starts a new life, and the cloud configures it
  again (RCN-14). In `recon_device.h`, `recon_head_t` changes with the
  format, and `recon_domain_t` gains `trial`, last: an initializer that
  lists every field needs it. A store of the device's own that keeps
  records by number needs room for every number below the new
  `RECON_RECORDS`.

- **`iotc_reg_model_t` gains `answered`,** last: registration tells the
  configuration model that the cloud answered `stored` or `hold`. Both
  models now report and take configuration once answered, held too,
  rather than once the gate is open (REG-13, RCN-4). A model of the
  application's own may leave it NULL.
- **The reconciled model's announcement gains `state`,** 43 bytes more
  in the registration: a build near `IOTC_REG_PAYLOAD_MAX` fails at
  start, as REG-3 asks. `iotc_recon_announce()` needs the module started
  before registration, as documented.
- **The registration's `hold`** (REG-13): `iotc_reg_state_t` gains
  `IOTC_REG_HELD` and `iotc_reg_event_type_t` gains `IOTC_REG_EV_HELD`,
  each last: a `switch` over either needs one more case. Held, the gate
  is shut; the event's `reason` is the cloud's, or NULL.
- **A refused registration no longer stops the device** (REG-6): it
  keeps its gate shut, stays connected and asks again, with the same
  request, until `stored`, and waits no refused delay. Only a server's
  refusal of a subscription still does. The acknowledgement is the
  cloud's current word: `hold` or `refused` after `stored` shuts the gate
  again, and `IOTC_REG_EV_REGISTERED` can come more than once on a
  connection (REG-7, REG-14).
- **A refused certificate is now `IOTC_REASON_TLS_REFUSED`,** not
  `IOTC_REASON_TLS_ALERT`, and `iotc_reason_t` has that one more value:
  a `switch` over the reasons needs one more case.
- **A fatal TLS alert's `tls_error`** (and the log's `error`) is now the
  alert's number, for `tls_alert` and `tls_refused` alike, rather than
  Mbed TLS's `MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE`.
- **`iotc_backoff_t` gains `refused_max_ms`,** so it is larger: code
  that uses it needs a rebuild. `iotc_init()` and the `mqtt` domains now
  refuse a `refused_ms` over a day (`IOTC_REFUSED_CAP_MS`), and a
  `refused_max_ms` under `refused_ms` or over a day.
- **The refused delay is drawn** between half its limit and its limit,
  so the first refusal waits 5 to 10 minutes by default, not exactly 10.

### Added

- **A licence:** the client is licensed under the Apache License,
  Version 2.0 (`LICENSE`); the README says which licences the libraries
  it uses keep.
- [docs/cloud-guide.md](docs/cloud-guide.md), sections 2 and 5: every
  device is **limited at the broker until the cloud releases it**: it
  may register and take its configuration and maintenance, and nothing
  else; releasing a hold widens its policy to its own namespace
  (CLOUD-7). With the policies for AWS IoT Core (a thing group for
  released devices) and Mosquitto (a pattern for every device, a block
  for each released one); a hold and a quarantine are one measure;
  deauthorize rather than revoke; how each broker applies a change to
  a connection already up; the gate is no access control. The simple
  model's `config` topics aren't in the limited policy. System tests on
  Mosquitto and EMQX, both builds (`test_authorization.py`): a device
  limited, released and limited again on one connection; a kick retried
  at once; a device deauthorized while connected.
- **`mqtt.resubscribed`** (0x010D), an info log event. After a lost
  session, the client subscribes again by itself, and until the server
  has the subscriptions back a message to the device is lost. The event
  says when every subscription made again has its answer: `subs`, the
  number granted, and `ms`, the time since the CONNACK. New log key 54,
  `subs` (cloud-interop.md, question 10).
- [docs/cloud-guide.md](docs/cloud-guide.md), section 7: messages to
  the device after a reconnect. A command expects a reply and is sent
  again without one; state goes as configuration, or retained.
- [docs/cloud-guide.md](docs/cloud-guide.md), section 8: nothing done
  remotely may be irreversible, or end remote access for good. Section 5
  now says to deauthorize a device at the first component that meets its
  identity, rather than revoke its certificate. The guide's testing
  section is now 9.
- **`IOTC_REASON_TLS_REFUSED`** (`tls_refused`, 14): a fatal TLS alert
  from the server that refuses the device's certificate or access, such
  as `unknown_ca`, `certificate_revoked` or `access_denied`. It is a
  refusal: the device waits the refused delay, as after a refused
  CONNACK, rather than retrying up to every minute (CONN-10).
- **The refused delay grows** (CONN-10): its limit doubles with each
  refusal in a row, from `refused_ms` (10 minutes) up to
  `refused_max_ms` (`IOTC_REFUSED_MAX_MS`, 6 hours), and never past a
  day, whatever the integrator or the cloud sets. The delay is drawn
  between half the limit and the limit, so devices refused together
  don't retry together. A connection that stays up `stable_ms`, or a
  restart, starts the run again. Both `mqtt` domains take
  `backoff.refused_max_ms`. `conn.failed` gains `refusals`, the
  refusals in a row (log key 55).
- **`iotc-ref --backoff-refused-max MS`,** the refused delay's largest
  limit.
- **The registration's `hold`, in the contract** (REG-13, REG-14;
  cloud-interop.md, question 11, option A): the acknowledgement becomes
  the cloud's current word, `stored`, `hold` or `refused`, and a later
  word replaces an earlier one; the device asks again until `stored`. A
  held device stays connected and configurable with its gate shut. The
  reconciled model's announcement gains `state`, a digest of the
  domains, for the cloud to compare. `refused` no longer sends a device
  away: only the broker or TLS does. Built in step 18 (api-design.md,
  section 29; see Breaking).
- **The `mqtt` domain's fallback, in the contract and the PoC** (RCN-22,
  api-design.md, section 30): a domain's entry in a state report may
  name a change the device took back, `rejected`, after its `mqtt`
  content kept it from being answered. The cloud holds the domain and
  never sends that change again by itself.
- **The `mqtt` domain falls back** (RCN-22, api-design.md, 30.12): the
  cloud's new `mqtt` content is on trial until a connection with it is
  answered, `stored` or `hold` (without the registration module, until
  a connection is established). After `IOTC_MQTT_FALLBACK_TRIES` (3)
  attempts in a row that got through the TLS handshake but weren't
  answered, the device takes the change back, to the content before; from
  content that had passed, to the initial content at `n` 0. Logged as
  `recon.fallback`, with the keys `fallback` and `rejected`. The device's
  API gains `recon_trial()`, `recon_answered()` and `recon_fall_back()`.
  System tests refuse the keep-alive on Mosquitto and EMQX, with
  Mosquitto's own `max_keepalive` too (api-design.md, 30.13); the cloud
  guide, section 8, describes it.
- **Nothing reaches the application before `stored`, in the contract**
  (REG-15, api-design.md, section 31): until the registration is
  answered `stored`, and while held or refused, the device drops what
  arrives on the application's and the forwarder's topics, as a kept
  session's queued commands. A new `maintenance` channel,
  `c2d/{serial}/maint`, passes once held, for a software update or a
  restart. The cloud guide, sections 3, 6, 7 and 8: send commands after
  `stored`, each with an expiry. Built in the client (see Breaking), with
  system tests on Mosquitto and EMQX (api-design.md, 31.11).
- **`reg.state` `held`** (5) and **`reg.ack` `result` `hold`** (2), at
  warn; the reference applications log `app.registration_held`.
- [docs/cloud-guide.md](docs/cloud-guide.md), section 2: refuse with a
  reason code or a TLS alert, never by just closing the connection, as a
  rule in the cloud's must-do table.

### Changed

- **A kick is retried at the normal backoff** (CONN-9): a DISCONNECT
  for an administrative action (0x98), as EMQX's kick sends, is no
  longer a refusal. The cloud kicks a device to apply a hold or a
  release (cloud guide, section 5); one it deauthorized is refused at
  its next CONNACK, and waits the refused delay from there.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 48 KiB): 49,001 B with the
  36 KiB pool as built, within 48 KiB by 151 B; 36 B more than 0.3.0,
  for the client's own state (`iotc_t`). At the pool's peak (TLS 1.3,
  an intermediate CA) it is at most 43,713 B. The network stack beside
  it is 13,220 B, as before.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 91,003 B for the whole
  client with TLS 1.2, within 96 KiB, and 102,670 B with TLS 1.3 too.
  The core and coreMQTT are 29,325 B, 630 B more than 0.3.0, for the
  receive gate, the refused delay that grows, the TLS refusals and
  the module hold. That is 5.3 KB over their 24 KiB (R-11, accepted at
  4.1 KB over; it grows with each release).
- **Registration and its model**, beside MEM-2 (REG-1): 19,943 B of
  flash and 5,472 B of RAM with the reconciled model, 1,733 B and
  524 B more than 0.3.0, for the `hold`, the state's digest and the
  `mqtt` fallback's trial. With the simple model they are 12,213 B and
  2,920 B, 450 B and 16 B more.
- The rest of 0.1.0's limits stand:
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers. What the cloud
    guide says of AWS IoT Core's policies comes from its documentation.
  - The receive buffer holds a full 16 KiB TLS record.

## [0.3.0] - 2026-12-16

The client keeps to each server's limits, and only for its connection,
and is tested against EMQX as well as Mosquitto.

### Breaking

- **`IOTC_FWD_STALLS` is 5:** the forwarder has a new stall cause, `qos`
  (`IOTC_FWD_STALL_QOS`), so `iotc_fwd_stats_t`'s `stalls` and
  `stalled_ms` have one more entry. Rebuild code that uses
  `iotc_fwd_stats_t`. Code that sizes its own arrays by
  `IOTC_FWD_STALLS` needs only that rebuild. A `switch` over
  `iotc_fwd_stall_cause_t` needs a case for `IOTC_FWD_STALL_QOS`.
- **`iotc_conn_info_t` is larger:** it has three new fields (under
  Added). Rebuild modules that call `iotc_module_conn_info()`.

### Fixed

- **A server's limits outlived its connection.** coreMQTT keeps the
  limits of the last CONNACK that set them, and its count of QoS 1
  records once lowered to a server's Receive Maximum: the next server,
  which set none, was held to them. The core now sets them back to
  MQTT's defaults before each CONNACK is read (upstream-issues.md,
  UP-15).
- **The forwarder tried again at once a message the cloud forbids:** QoS
  1 to a server of Maximum QoS 0, or retained to one without retained
  messages, a loop on that connection. QoS 1 now waits for a connection
  that takes it (stall cause `qos`) while QoS 0 goes past it, and
  retained messages go without the flag; `fwd.cloud_limits` says so once
  a connection.
- **Without wildcard subscriptions the configuration models waited
  silently,** asking again for good, and registration with the simple
  model never completed. They now say so once a connection (`reg.failed`
  or `recon.failed`, `no_wildcards`) and don't subscribe; for the simple
  model it is a refusal, as the server's own would be.

### Added

- `iotc_conn_info_t` has what the server allows on this connection:
  `server_max_qos`, `server_retain` and `server_wildcards`.
- Unit tests of every limit a server's CONNACK sets, for the core and
  each module, and the fake broker's `fake_broker_connack_props()`.
- [docs/cloud-interop.md](docs/cloud-interop.md): what the client does
  with each server's limits, what the tests found, and the questions
  still open.
- EMQX 6.3.3 in the dev image, and `IOTC_BROKER=emqx`, which runs the
  system tests marked `emqx` against it instead of Mosquitto
  (`tests/system/emqx.py`): 13 tests of connecting, messages, the
  access rules and reconciliation (api-design.md, section 27).
- System tests of a publish and a subscription to another device's
  topic, and of commands after the server restarts.
- CI runs the EMQX tests as a job of its own, `emqx`, beside `check`;
  `scripts/check.sh emqx` runs them locally, and the release checklist
  asks for them. CLOUD-1's tests now use Mosquitto and EMQX.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 48 KiB): 48,965 B with the
  36 KiB pool as built, within 48 KiB, as in 0.2.1. At the pool's peak
  (TLS 1.3, an intermediate CA) it is at most 43,673 B. The network
  stack beside it is 13,220 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 90,351 B for the whole
  client with TLS 1.2, within 96 KiB, and 102,018 B with TLS 1.3 too.
  The core and coreMQTT are 28,695 B, 48 B more than 0.2.1 for setting
  each server's limits back to MQTT's defaults. That is over their
  24 KiB (R-11, accepted).
- **Registration and its model**, beside MEM-2 (REG-1): 18,210 B of
  flash and 4,948 B of RAM with the reconciled model, 34 B more than
  0.2.1. With the simple model they are 11,763 B and 2,904 B, 52 B
  more. Both added code for a server without wildcard subscriptions.
- The rest of 0.1.0's limits stand:
  - PSA's buffer copies are off.
  - The client is not yet tested on hardware, nor against a cloud
    service; EMQX and Mosquitto are self-hosted servers.
  - The receive buffer holds a full 16 KiB TLS record.

## [0.2.1] - 2026-12-16

The reconciled device checksums what it stores, the client no longer
loops on a subscription it can't send, and the tests reach further:
storage damaged under the fuzzer, the cloud's JSON fuzzed, and a build
beyond its limits.

### Breaking

- **Records written by 0.2.0 read as damaged** (record format 2). No
  code changes; a device updated from 0.2.0 starts its reconciled
  domains from their initial content once, logs `recon.started` with
  `damaged` at warn, and the cloud configures it again. Its audit
  starts a new life, and each local edit 0.2.0 stored in the audit
  counts in its `lost`, acknowledged or not: the new life can't tell.
  0.2.0 has no deployed devices that this would reach.

### Changed

- **The reconciled device's records carry a CRC-32** (record format 2),
  and a start checks every record: the CRC, the fields' limits, and a
  domain's content against its hash. A record with a bit flipped in
  flash is treated as lost, as one cut short already was (RCN-14): the
  domain starts again from its initial content and the cloud sends it
  again; damaged counters start a new life; an audit event damaged, or
  of a domain damaged, counts in the audit's `lost`. `recon.started`
  gives the number of damaged records, and is a warning if any. Records
  written by 0.2.0 read as damaged: a device updated from it starts
  anew, and the cloud configures it again. 8 bytes more RAM.

### Fixed

- A bit flipped in a stored domain's content went unseen: the device
  ran the flipped content while reporting the hash of the one it had,
  a drift nothing repaired. Found by the new storage faults in
  `fuzz_recon`.
- Registration, and the simple model, asked again at once for a
  subscription the client couldn't send, as when it is larger than the
  server's Maximum Packet Size: the client woke itself in a loop on that
  connection. They now ask again after their retry time, 100 ms, as for
  a full command queue.

### Added

- **Fuzz targets:** `fuzz_licence`, the example licence verifier, apart
  from `fuzz_recon`, which runs about six times faster for it;
  `fuzz_reg`, registration and the simple model's configuration, JSON
  from the cloud, on the whole client; and `fuzz_recon` damages and
  flips bits in storage before a restart.
- The unit tests' `settle()` takes a wake (`pal_wake()`) as work, as
  the PALs do, so a test sees a command a module queues in its step.
- The release checklist keeps the fuzz corpora.
- Tests of a build beyond its limits (RCN-5, `test_recon_limits.c`)
  and of the simple model's subscription asked for again.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 48 KiB): 48,965 B with the
  36 KiB pool as built, within 48 KiB; at most 43,677 B at the pool's
  peak (TLS 1.3, an intermediate CA), as in 0.2.0. The network stack
  beside it, 13,220 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 90,303 B for the whole
  client with TLS 1.2, within 96 KiB; 101,970 B with TLS 1.3 too. The
  core and coreMQTT are 28,647 B, over their 24 KiB (R-11, accepted).
- **Registration and its model**, beside MEM-2 (REG-1): 18,176 B of
  flash and 4,948 B of RAM with the reconciled model, 730 B and 8 B
  more than 0.2.0 for the records' CRC; 11,711 B and 2,904 B with the
  simple one.
- The rest of 0.1.0's limits stand: PSA's buffer copies are off, the
  client is not yet tested on hardware nor against a cloud service, and
  the receive buffer holds a full 16 KiB TLS record.

## [0.2.0] - 2026-12-15

Configuration reconciliation becomes the client's configuration model,
the first model is kept apart for teaching, and FreeRTOS keeps
configuration on flash.

### Breaking

- **Registration no longer holds configuration.** `iotc_reg_config_t`
  takes a configuration model (`iotc_reg_model_t`: `iotc_recon_model()`
  or `iotc_cfg_simple_model()`) instead of domains. The model's init comes
  between `iotc_init()` and `iotc_reg_init()`. `IOTC_REG_EV_CONFIG` is
  gone: each model reports what it handled itself.
- **The first configuration model is its own module**
  (`iotc_cfg_simple.h`, `src/cfg_simple/`): `iotc_cfg_domain_t` and its
  events moved there, and the settings `IOTC_REG_DOMAINS_MAX`,
  `IOTC_REG_ACK_QUEUE` and `IOTC_REG_VERSION_MAX` became
  `IOTC_CFG_SIMPLE_DOMAINS_MAX`, `IOTC_CFG_SIMPLE_ACK_QUEUE` and
  `IOTC_CFG_SIMPLE_VERSION_MAX`.
- **The forwarder is reconciled only:** `iotc_fwd_domain()` is replaced
  by `iotc_fwd_recon_domain()`, and its rule set's version is the
  content's hash.
- **The contract is three documents:** [api/asyncapi.yaml](api/asyncapi.yaml)
  keeps what every device shares, registration;
  [api/asyncapi-recon.yaml](api/asyncapi-recon.yaml) has the reconciled
  model, and [api/asyncapi-simple.yaml](api/asyncapi-simple.yaml) the
  simple one. The simple model's schemas moved to `api/schemas/simple/`,
  and the forwarder's rules to `api/schemas/fwd-rules.schema.json`. The
  registration's `config` section names its model.
- **`iotc-ref` and the reference firmware use the reconciled model.**
  `iotc-ref-simple` runs the simple one; the firmware has only the
  reconciled one.

### Added

- **Configuration reconciliation** (`iotc_recon.h`, `src/recon/`): each
  domain's content in deterministic CBOR, named by its hash. The device
  reports its state and the cloud judges by it: a change names the state
  and schema it expects, so conflicts and drift are found and resolved,
  and a technician's local edits, allowed by a licence the integrator's
  verifier checks, are reported in an audit. The client's own `debug` and `mqtt`
  domains and the forwarder's `fwd` are reconciled domains. The design is
  [docs/config-reconciliation.md](docs/config-reconciliation.md), proven
  first in a Python simulation and a C spike
  ([poc/config-reconciliation/](poc/config-reconciliation/)); the cloud's
  side is in [docs/cloud-guide.md](docs/cloud-guide.md).
- **Storage on FreeRTOS:** the PAL's store on LittleFS on the board's
  flash (`iotc_store_lfs.h`), each write whole or not at all, tested
  with power cuts on a simulated flash and in QEMU.
- **The device's life** in every reconciled report and audit message,
  and in their acknowledgements: a random number the device takes when
  it starts without its counters, so a device whose storage was wiped or
  reset is configured again. The cloud keeps each device's factory base,
  so a domain back at `n = 0` is in step at once. Both found by the new
  system tests before the release.
- **The reconciled model's system tests:** registration's gate on every
  connection, lost reports and resent changes, changes for another
  state, schema or domain, contents over the limits, the empty content as
  off, and storage damaged or wiped, all against the PoC's cloud.
- **The two models compared:**
  [docs/configuration-models.md](docs/configuration-models.md), with the
  simple one described in [docs/config-simple.md](docs/config-simple.md).
- **The tour** runs the reconciled model; `scripts/tour.sh --simple`
  runs the simple one.
- `pal_store_read_at()` in the PAL, and `iotc_module_gate_open()` in the
  module interface.
- `recon.refused` says why (`recon_why`: `too_large`, `invalid`, `app`
  or `no_domain`), so a change rejected for its size or encoding is
  logged too.
- `scripts/size.sh` measures registration with each model, as its own
  line (REG-1).
- **A licence ID must be UTF-8 text:** the device refuses a local edit
  whose ID, from the integrator's verifier, isn't
  (`RECON_E_LICENCE_ID`), as the audit sends it as text. The new fuzz
  target found it.
- **Tests of the reconciled model on their own:** unit tests of the
  device (`test_recon_device.c`), of its CBOR and the example licence
  verifier (`test_recon_cbor.c`), and of the module's connection,
  subscription and send queue; a fuzz target, `fuzz_recon`, for what
  the cloud and a technician's tool give the device. The PoC's suite
  runs in `scripts/check.sh` and CI as the `poc` step, on the Python and
  the C device. The coverage floors of both models are raised.
- **The release checklist**, in
  [docs/maintaining.md](docs/maintaining.md), section 2.

### Changed

- **The reference firmware's TLS pool is 36 KiB** (`IOTC_TLS_POOL`), not
  38: with the store's buffers in the PAL, 38 KiB would take the client
  over MEM-1's 48 KiB. The library's default stays 38 KiB, which Linux
  needs.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 48 KiB): 48,965 B with the
  36 KiB pool as built, within 48 KiB; at most 43,677 B at the pool's
  peak (TLS 1.3, an intermediate CA). The network stack beside it,
  13,220 B.
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 90,303 B for the whole
  client with TLS 1.2, within 96 KiB; 101,970 B with TLS 1.3 too. The
  core and coreMQTT are 28,647 B, over their 24 KiB (R-11, accepted).
- **Registration and its model**, beside MEM-2 (REG-1): 17,446 B of
  flash and 4,940 B of RAM with the reconciled model, 11,709 B and
  2,904 B with the simple one.
- The rest of 0.1.0's limits stand: PSA's buffer copies are off, the
  client is not yet tested on hardware nor against a cloud service, and
  the receive buffer holds a full 16 KiB TLS record.

## [0.1.0] - 2026-12-12

The first release: the client, its registration and forwarding modules,
on Linux and on FreeRTOS in QEMU. It is tested on emulated hardware only;
the hardware reference devices come next.

### Added

- **The client** (`include/iotc/iotc.h`): MQTT 5 on coreMQTT 5.0.2, or
  MQTT 3.1.1 on coreMQTT 2.3.1 (`IOTC_MQTT_V311`), over TLS 1.2 and 1.3
  on Mbed TLS 4.1.2. One non-blocking step function in the application's
  own loop, no dynamic allocation, and every buffer sized at build time
  (`include/iotc/iotc_config.h`). Connecting, keep-alive, reconnecting
  with backoff, sessions, QoS 0 and 1, subscriptions, and MQTT 5's content
  type, payload format and message expiry.
- **Device identity:** the IEEE 802.1AR IDevID's key behind PKCS#11, used
  through a PSA driver: SoftHSM2 in tests, a TPM 2.0 through tpm2-pkcs11
  on Linux, and a software token on FreeRTOS.
- **Platform layers** for Linux, with an HTTP CONNECT proxy and an
  asynchronous resolver, and for FreeRTOS with FreeRTOS-Plus-TCP.
- **Cloud profiles:** generic, and AWS IoT Core.
- **The registration and configuration module** (`iotc_reg.h`): the
  device registers, and sends nothing else until the cloud has stored the
  registration. It takes its configuration from the cloud by domain,
  kept across reconnects, and across a restart on Linux (FreeRTOS's
  storage waits for the hardware). The cloud is authoritative (CFG-10):
  capabilities, such as telemetry and the forwarder's rules, are off
  until the cloud enables them with a complete domain; the client's own
  settings start at built-in values. The interface is
  [api/asyncapi.yaml](api/asyncapi.yaml); its cloud side is in
  [docs/cloud-guide.md](docs/cloud-guide.md).
- **The forwarding module** (`iotc_fwd.h`, Linux and MQTT 5 only): a
  local broker's topics to the cloud and back, by rules from the cloud
  (or from a local file, without the registration module), with a
  window, a down buffer, rate limits and MQTT 5 properties carried both
  ways. [docs/forwarder-guide.md](docs/forwarder-guide.md) is for the
  integrator.
- **Logs:** JSON lines on Linux, a compact numbered form for a UART
  (`scripts/log_decode.py`); [docs/log-events.md](docs/log-events.md) is
  the contract.
- **Reference application and firmware:** `iotc-ref` on Linux, and
  firmware for QEMU's mps2-an386 (Cortex-M4).
- **The tour** ([docs/quick-start.md](docs/quick-start.md),
  `scripts/tour.sh`): one command runs a device through registration,
  the cloud enabling its telemetry, a new interval and a command, and
  shows the timeline and a sequence diagram.
- **Checks** (`scripts/check.sh`, in CI): gcc and clang builds, unit
  tests with a coverage floor per file, fuzzing, cppcheck and clang-tidy,
  and system tests with tiny-test-harness 0.10.0 on Linux, with a
  software TPM, and on the firmware in QEMU.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 48 KiB): the client needs at
  most 40,233 B, and 47,573 B with Mbed TLS's pool as built (38 KiB).
  The network stack is apart: 13,220 B, or 19,652 B while a reconnect
  holds two sockets (architecture, R-19).
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 90,299 B for the whole
  client with TLS 1.2, within 96 KiB; 101,970 B with TLS 1.3 too. The
  core and coreMQTT are 28,643 B, over their 24 KiB (R-11, accepted).
- **PSA's buffer copies are off** (`MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS`;
  architecture, R-18): with them, a full 16 KiB TLS record doesn't fit
  the pool. A build where PSA calls cross a trust boundary, such as with
  TF-M, must turn them back on and size its pool for two more records.
- **Not yet tested on hardware** (TEST-3), nor against a cloud service:
  AWS IoT Core with JITR (CLOUD-5) is postponed.
- The receive buffer holds a full 16 KiB TLS record: asking the server
  for smaller records (TLS-9) is postponed.

[Unreleased]: https://github.com/mmikki/lean-c-iot-client/compare/v0.12.0...HEAD
[0.12.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.11.0...v0.12.0
[0.11.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.10.0...v0.11.0
[0.10.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.9.0...v0.10.0
[0.9.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.8.0...v0.9.0
[0.8.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.7.0...v0.8.0
[0.7.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.6.0...v0.7.0
[0.6.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.5.0...v0.6.0
[0.5.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.4.0...v0.5.0
[0.4.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.2.1...v0.3.0
[0.2.1]: https://github.com/mmikki/lean-c-iot-client/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/mmikki/lean-c-iot-client/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/mmikki/lean-c-iot-client/releases/tag/v0.1.0
