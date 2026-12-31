# Log events

**Status:** version 1, stable since step 3 of the implementation was done
on 2026-12-08 ([api-design.md](api-design.md), section 12).

The client reports what it does as **log events** (LOG-1, LOG-2): an event
ID, a level and typed fields. This document is the contract: the system
tests assert on these events, so a change to an ID, a name or a field is a
change to the contract, and a new version.

## Numbers and names

The client logs **numbers only** (LOG-3, decided by the owner on
2026-12-08): the event's ID, each field's key, and values that name
something, such as a state. The numbers and their names are one list,
[`pal/include/iotc_log_ids.h`](../pal/include/iotc_log_ids.h), and the
tables below repeat it. Where the names go depends on the PAL:

- **On Linux** the PAL links `pal/common/iotc_log_names.c`, made from the
  list, and prints JSON lines with names:

  ```json
  {"level":"info","module":"core","event":"conn.state","state":"connected","reason":"none"}
  ```

- **On a UART** the PAL writes the **compact record**
  (`pal/common/iotc_log_compact.c`), which carries no text:

  ```text
  ~I 0102 2=5 3=0
  ```

  [`scripts/log_decode.py`](../scripts/log_decode.py) turns compact
  records into the same JSON lines, with the list from the same source
  tree, and passes any other line through:

  ```sh
  scripts/log_decode.py capture.txt
  picocom -b 115200 /dev/ttyUSB0 | scripts/log_decode.py
  ```

The first event after `iotc_init()` is `log.contract`, with the version
of this contract the device was built with. The decoder warns when it
differs from its own.

## For programs

[`log-events.toml`](log-events.toml) has the same events, levels, fields and
values as this document, for a program to read. It also says which fields an
event always has. It is a log contract of
[tiny-test-harness](https://github.com/mmikki/tiny-test-harness), and the
system tests, the firmware's and the Linux device's check every event against
it: an event, a field or a value that it doesn't have fails the test. The
harness checks a saved log too:

```sh
scripts/log_decode.py capture.txt > device.log   # only for compact records
python3 -m tiny_test_harness.check_log docs/log-events.toml device.log --plain-lines
```

A change to an event is a change to this document, to `log-events.toml` and
to `iotc_log_ids.h`. `scripts/check_log_contract.py`, in the step `decoder` of
`scripts/check.sh`, checks that the three agree.

## Rules

- **Event IDs** hold the module in their high byte. **Names** are
  `area.what`, lower case, with `_` between words.
- **Numbers** are never reused or changed within a version.
- **Fields** are added, never renamed or removed, within a version. A
  reader ignores fields it doesn't know.
- **Modules, events, keys and vocabulary values** may be added within a
  version, under new numbers. A reader that doesn't know one shows the
  number (see the compact record below).
- **Values** that name something are numbers of a vocabulary below, and
  their names in JSON.
- **Secrets** never appear: no PIN, no key, no payload (LOG-4).
- **Levels** are built in up to `IOTC_LOG_LEVEL` (`iotc_config.h`): a build
  with a lower one has none of the code of the events it leaves out
  (LOG-3). MEM-2 is measured with every event (owner, 2026-12-08).

## The compact record

```text
~W 0103 2=5 3=9 4=14 5=4 6=-1 7=1234 8=0 9=f
~I 0105 10="broker.example.com" 11=12
~I 0109 14=t 15=1 +
```

`~`, the level's letter (`E`, `W`, `I`, `D`), the event ID in four
hexadecimal digits, then `key=value` for each field: a decimal number, `t`
or `f`, or a string in double quotes with `\"`, `\\` and `\xNN` escapes. A
record that doesn't fit the PAL's buffer ends with ` +` in place of the
fields left out, and the decoder adds `"truncated":true`. A number the
decoder doesn't know is shown as one: `"event":"0x01FF"`, `"k99":7`.

## Modules

| ID | Module |
|---|---|
| 1 | `core` |
| 2 | `identity` |
| 3 | `reg`: the registration module (REG-1), when the product has it |
| 4 | `fwd`: the forwarding module (FWD-1), when the product has it |
| 5 | `pal`: the platform layer, for what only it sees |
| 6 | `recon`: the configuration reconciliation module (RCN-1), when the product has it |
| 7 | `health`: the health report's module (HLT-2), when the product has it |

## Events of the core (module `core`)

| ID | Event | Level | Fields | When |
|---|---|---|---|---|
| 0x0101 | `log.contract` | info | `version` | `iotc_init()`: the contract the device was built with. |
| 0x0102 | `conn.state` | info | `state`, `reason` | The connection enters a state (CONN-5). `reason` is why: `none` on the way to connected. |
| 0x0103 | `conn.failed` | warn | `state`: the state that failed; `reason`; `detail`; `status`: coreMQTT's, when `detail` is `mqtt`, else `MQTTSuccess`; `error`: the transport's last error, 0 if none; `delay_ms`: the delay before the next attempt, the backoff's or the refused delay; `reason_code`: the server's, from CONNACK or DISCONNECT, 0 if none; `stable`: the connection had lasted the backoff's `stable_ms`, so the backoff started again; `refusals`: the refusals in a row, this one counted, whose number set the refused delay's limit; 0 if this wasn't a refusal | A connection attempt, or a connection, failed (CONN-3, CONN-4, CONN-9, CONN-10). `conn.state` with `backoff` follows. |
| 0x0104 | `conn.closed` | info | as `conn.failed`; `detail` is `disconnect` when DISCONNECT went out, `timeout` when it couldn't within `IOTC_DISCONNECT_TIMEOUT_MS`, or `app` when there was no connection yet | The application's `iotc_disconnect()` ended the connection or the attempt (CONN-6). `conn.state` with `idle` follows. |
| 0x0105 | `dns.resolved` | info | `host`, `ms` | The host name resolved. |
| 0x0106 | `tcp.connected` | info | `ms` | The TCP connection is up. |
| 0x0107 | `mqtt.connect_sent` | info | `bytes`, `clean_session` | CONNECT was handed to the transport. |
| 0x0108 | `mqtt.connack` | info, or warn if refused | `status`; `reason_code`; `session_present`; `ms`; `bytes` | CONNACK was read in full. |
| 0x0109 | `mqtt.session` | info | `session_present`; `resend`: QoS 1 publishes sent again with DUP and their packet IDs; `republish`: those published again as new | Connected: what the session sends again (MQTT-5), the application's once the registration is answered `stored` (REG-8). Subscriptions are made again when `session_present` is false (MQTT-6). |
| 0x010A | `mqtt.refused` | warn | `operation`; `reason_code` | The server refused an operation with a reason code of 0x80 or more (CONN-9). The reason string isn't logged: it may name the device's data. |
| 0x010B | `mqtt.dropped` | warn | `bytes`: the packet's whole length | A packet larger than the receive buffer was dropped (MQTT-8). |
| 0x010C | `mqtt.unmatched` | warn | `topic_len` | A message matched no subscription. The topic isn't logged: it may name the device's data. |
| 0x010D | `mqtt.resubscribed` | info | `subs`: the subscriptions the server granted again; `ms`: the time since the CONNACK | Once a connection that found the session lost, when every subscription made again has its answer (MQTT-6). Until then a message to one of them is lost: it is when commands can reach the device again (cloud-interop.md, question 10). A refusal is said apart, as `mqtt.refused` and the application's event. |
| 0x010E | `mqtt.gated` | warn | `topic_len`; `qos`; `retain` | A message arrived on the application's or the forwarder's subscription while the gate was shut: before the registration was answered `stored`, or while held or refused. Acknowledged and dropped (REG-15); a subscription marked `while_held` passes while held. The topic isn't logged: it may name the device's data. |
| 0x010F | `mqtt.server_reference` | warn | `reason_code`: the CONNACK's or DISCONNECT's | The server named another server to use (MQTT 5's Server Reference). Never followed: the device reconnects to its configured host after the normal backoff. The reference's text, the server's, isn't logged (CONN-11; cloud-interop.md, question 6). Many devices told at once point at a broker being evacuated, or one that shouldn't be trusted. |
| 0x0110 | `mqtt.over_limit` | warn | `limit`: messages a second; `bytes`: bytes a second; 4294967295 for none | The application publishes more than the device's limit (MQTT-12). `iotc_publish()` refuses the rest with `IOTC_E_RATE`. Once, not for each message. |
| 0x0111 | `mqtt.within_limit` | info | `count`: messages refused since it began | A minute without a refusal: it is over. |

`ms` is the time spent in the state the event ends.

## Events of the identity (module `identity`)

| ID | Name | Level | Fields | When |
|---|---|---|---|---|
| 0x0201 | `identity.opened` | info | `key_bits`: the IDevID key's size; `certs`: the IDevID and the CA certificates stored with it, `<key>-ca`, `<key>-ca-2` and on, up to `IOTC_ID_CA_MAX`; `bytes`: their TLS Certificate message; `limit`: the send buffer's size, `MBEDTLS_SSL_OUT_CONTENT_LEN` | `iotc_init()` opened the token and every check of architecture section 6.3 passed. |
| 0x0202 | `identity.failed` | error | `check`: the one that failed; `error`: the token's `CKR_` code, Mbed TLS's or PSA's error, 0 if none; and with `too_large`, `bytes` and `limit` as above | `iotc_init()` returns `IOTC_E_IDENTITY` (ID-12). Nothing is left open. `login` with 164 (`CKR_PIN_LOCKED`): the token is locked, by wrong PINs or, with a TPM, by power cuts ([maintenance-guide.md](maintenance-guide.md), section 2). |

## Events of the registration module (module `reg`)

| ID | Name | Level | Fields | When |
|---|---|---|---|---|
| 0x0301 | `reg.state` | info | `reg_state` | The module enters a state (api-design.md, section 5.2). |
| 0x0302 | `reg.sent` | info | `req`: the request ID; `attempt`: 1 for the first, then each resend; `bytes`: the registration's | A registration was handed to the transport (REG-4, REG-5). |
| 0x0303 | `reg.ack` | info, or warn if `hold` or `refused` | `result`; `attempt`: the registrations sent with the request ID; `ms`: since the first | The cloud's answer to this connection's request, when it changes the word (REG-6, REG-7, REG-13). The cloud's reason isn't logged: the application has it, in `IOTC_REG_EV_HELD` or `IOTC_REG_EV_REFUSED`. |
| 0x0304 | `reg.ignored` | warn | `why`: `other_request`, `repeated`, `invalid`, `not_registered`, `acks_full` or `too_large` | An acknowledgement that changes nothing: another request's, or the same word again (REG-7); a configuration domain before the registration was answered `stored` or `hold`, or without a name or a version to answer with (`invalid`); or a domain's acknowledgement that couldn't wait (`acks_full`) or go (`too_large`): the cloud sends the domain again. |
| 0x0305 | `reg.failed` | error | `why`; `section`, when one is to blame: a section's name, or `topic`; with `server_too_small`, `bytes` and `limit` | `iotc_reg_init()` or `iotc_cfg_simple_init()` refused its configuration (`config`), or a topic or the registration doesn't fit (`too_large`, REG-3); or, on a connection, the registration couldn't be written (`too_large`, `section`: REG-11), there were no random bytes for its request ID (`random`), or the server refused a subscription of the module's (`subscribe_refused`), which the module treats as a refusal; or the server's Maximum Packet Size is below the registration (`server_too_small`, CLOUD-8), once a connection: `bytes` is the registration's payload, `limit` the server's limit, which counts the topic and headers too, and nothing more is sent on that connection; or below a subscription of the module's or the simple model's (`server_too_small`, `section` `topic`, MQTT-11), or the server's CONNACK doesn't allow it (`not_allowed`, `section` `topic`), once a connection, and asked for again only on the next. |

| 0x0306 | `cfg.handled` | info, or warn if refused | `domain`; `cfg_result` | A configuration domain was handled (CFG-1, CFG-2): applied, applied from the next connection, or refused. Its acknowledgement follows. The settings and the reason aren't logged: the application has them, in the simple model's event (`iotc_cfg_event_t`). |
| 0x0307 | `cfg.restored` | info, or warn if refused | `domain`; `cfg_result`; `why`, when the record was damaged: `crc`, `invalid` or `too_large` | `iotc_cfg_simple_init()` read a domain the PAL kept (CFG-6) and applied it, or erased it: a damaged record (`why`), or one its handler refused (no `why`; the reason is in the simple model's event, `iotc_cfg_event_t`, with `restored`). A refused domain stays on its defaults, at version 0, until the cloud sends it. |
| 0x0308 | `cfg.store_failed` | warn | `domain`; `error`: the PAL's `iotc_status_t` | A domain applied couldn't be kept (CFG-6). It is applied all the same; after a restart it is at version 0, and the cloud sends it again. |

## Events of the forwarding module (module `fwd`)

Diagnostics are the forwarder's main value (FWD-21, FWD-22; architecture,
section 11.8). Its counters, which `iotc_fwd_stats()` and
`iotc_fwd_rule_stats()` give, count every message. The events say what
changed. Topics and payloads are never logged: they are the local
programs' data.

| ID | Name | Level | Fields | When |
|---|---|---|---|---|
| 0x0401 | `fwd.started` | info | `window`; `bytes`: the memory given; `limit`: the largest message | `iotc_fwd_init()` accepted its configuration. |
| 0x0402 | `fwd.failed` | error | `fwd_why`; `limit`, with `window`: the client's QoS 1 slots, with `message_size`: the client's buffer, with `memory`: the bytes needed | `iotc_fwd_init()` refused its configuration (FWD-35, FWD-10, FWD-20). |
| 0x0403 | `fwd.rules` | info, or warn if refused | `rule_set`: the version, `0` for the local file's, in a product without the registration module (FWD-31); `rules`: how many; `cfg_result`: `applied` or `refused`; if refused, `fwd_why` and `rule`, the first rule to blame, if one is | A rule set was checked whole (FWD-28) and applied between two messages (FWD-29), or refused, the old one staying. |
| 0x0404 | `fwd.local` | info, or warn when the connection ended with a `local_why` other than `none` | `local_state`; `local_why`; `session_present`, in `ready` | The local connection enters a state (FWD-21). |
| 0x0405 | `fwd.session_lost` | warn | none | CONNACK says the local broker has no session for the forwarder, after one it had: what the broker queued is gone, as a hint of its losses (FWD-21). The forwarder subscribes again. |
| 0x0406 | `fwd.stall` | info | `cause`: the one that began it; `ms`: its length; `held`: QoS 1 messages in the window at its end; `last_cause`: the one it ended under | Up forwarding stalled for longer than `stall_report_ms` and has gone on again (FWD-21). It counts once, in `stalls` under its first cause, and each cause's time within it goes to that cause's `stalled_ms` (cloud-interop.md, question 5). Shorter stalls are only counted (`window_full_ms`). |
| 0x0407 | `fwd.dropped` | debug | `dir`; `fwd_drop`; `rule`: the rule's name, empty for `no_rule`; `bytes`: the payload's | A message was dropped (FWD-21). Debug, as a stall can drop thousands: the counters count them all. |
| 0x0408 | `fwd.window` | warn | `window`; `limit`: the cloud's Receive Maximum | The cloud allows fewer QoS 1 messages in flight than the window, which then can't be used in full (FWD-35). |
| 0x0409 | `fwd.cloud_limits` | warn | `max_qos`: the cloud's Maximum QoS, 0 or 1; `retain`: whether it keeps retained messages | Once a connection, when the cloud takes no QoS 1 or no retained messages: QoS 1 up then waits for a connection that takes it (stall cause `qos`); retained QoS 1 up waits for one that keeps it, counted in `iotc_fwd_stats_t`'s `no_retain`, and retained QoS 0 is dropped (cloud-interop.md, question 4). |
| 0x040A | `fwd.over_server` | warn | `rule`; `bytes`: the payload's; `limit`: the server's Maximum Packet Size | Once a connection, for the first up message within the profile's limit but over this server's: it waits for the next connection while later ones on other cloud topics pass it, and `iotc_fwd_stats_t`'s `over_server` counts each (FWD-20; cloud-interop.md, question 2). |
| 0x040B | `fwd.too_large` | error | `rule`; `bytes`: the payload's; `limit`: 0 | Once a connection, for the first up message over the profile's limit or the client's buffer: dropped and acknowledged locally, as no connection takes it; `up.dropped[too_large]` counts each (FWD-20). A sender doesn't know the product's limit. |

## Events of the reconciliation module (module `recon`)

What the module sees of the model (RCN-18;
[config-reconciliation.md](config-reconciliation.md)): what arrives and
what goes, what is applied or refused, and local edits. Contents and
licences are never logged: a domain's name, its schema version and the
content's size say which one. What a message means to the model, such as
whether a change was for the state the device has, is in the message
itself, which the cloud keeps.

| ID | Name | Level | Fields | When |
|---|---|---|---|---|
| 0x0601 | `recon.started` | info; warn if `damaged` | `domains`: how many the device keeps; `block`: this start's block of report numbers (RCN-7); `damaged`: records storage held damaged, dropped (RCN-14) | `iotc_recon_init()` started, or a later try after `recon.failed` with `storage`: each domain is applied (`recon.applied` before this). A damaged domain starts again from its initial content, and the cloud sends it again; damaged counters start a new life; a damaged audit event is counted as lost. |
| 0x0602 | `recon.failed` | error | `recon_why`: `config`, `too_large`, `storage`, `initial`, `no_wildcards`, `server_too_small` or `not_allowed`; with `server_too_small`, `bytes` and `limit` | On a connection to a server that takes no wildcard subscriptions (`no_wildcards`), once: the module can't subscribe to `cfg/#`, and has no configuration on that connection. On a connection to a server whose Maximum Packet Size is below a message the module sends (`server_too_small`, CLOUD-8), once: `bytes` is the message's payload, `limit` the server's limit, which counts the topic and headers too; the message is lost and tried at the resend time. Below the module's subscription to `cfg/#` (`server_too_small`, without `bytes` and `limit`, MQTT-11), or the server's CONNACK doesn't allow it (`not_allowed`), once: no configuration on that connection, and the next asks again. With `storage`, at the start and at each later try: storage refused the start's writes, full or failing. The device runs with the configuration storage has, but reports nothing and takes no change until `recon.started` (RCN-14). Otherwise `iotc_recon_init()` refused to start: its configuration (`config`), a topic or a limit beyond the client's (`too_large`, RCN-5), or an initial content the application finds invalid (`initial`, after its `recon.refused`). |
| 0x0603 | `recon.state` | info | `recon_state` | The module enters a state: `subscribing` once connected, `online` with the registration answered `stored` or `hold` (RCN-4, REG-13) and its subscription granted, as the full report goes, `offline` when the connection ends. |
| 0x0604 | `recon.received` | info | `msg`; `bytes`: the payload's | A message from the cloud, checked (RCN-3), goes to the device. |
| 0x0605 | `recon.sent` | info | `msg`; `bytes`; `queued`: false if the client couldn't take it | A message was handed to the client (RCN-11). Not queued for want of room, it stays owed and is tried again; for another reason, such as a connection that ended, it is lost, as QoS 0 allows, and the resend covers it. |
| 0x0606 | `recon.applied` | info | `domain`; `schema`; `bytes`: the content's | The application was given a content to apply: at start, after a change, or after a local edit (RCN-8, RCN-12). |
| 0x0607 | `recon.refused` | warn | `domain`; `schema`; `bytes`; `recon_why`: `too_large`, `invalid`, `app` or `no_domain` | A content was refused: larger than a domain may be (`too_large`, RCN-17), not deterministic CBOR (`invalid`, RCN-3), invalid for the application (`app`), or of a domain the firmware no longer has (`no_domain`, RCN-13). A change is answered as rejected, and a local edit refused. |
| 0x0608 | `recon.ignored` | warn | `recon_why`: `not_online`, `type`, `invalid` or `too_often`; with `too_often`, `domain` | A message from the cloud was dropped: before the full report (`not_online`), which the cloud sends again; of a type this firmware doesn't know (`type`); not deterministic CBOR of the subset (`invalid`, RCN-3); or a change more than its domain takes (`too_often`, CMD-4), which the cloud sends again too. That one is said at most once a minute, with the domain of the change dropped then. Look for who sends them: the health report has the problem `config_waits`. |
| 0x0609 | `recon.edit` | info, or warn if refused | `domain`; `recon_result` | A local edit was taken, or refused with its reason (RCN-15). |
| 0x060A | `recon.fallback` | error | `domain`: `mqtt`; `fallback`: `before` or `initial`; `rejected`: the change taken back; `failures`: the attempts counted; `reason`: the last one's ending; `ms`: from the first one's end to the last's | `IOTC_MQTT_FALLBACK_TRIES` attempts got through the TLS handshake but their CONNECT wasn't accepted, spread over at least `IOTC_MQTT_FALLBACK_SPAN_MS`, so the domain's content was taken back: to the content before the change on trial (`before`), or, from the cloud's content that had passed, to the initial content at `n` 0 (`initial`). Applied at once, for the next attempt, and named as `rejected` in each report of the domain until the next change (RCN-22). The device's own content is never taken back, so nothing is logged then. A server can cause each ending counted: many devices falling back on one broker at once point at the broker (issue #8). |

## Events of the health report's module (module `health`)

The report itself says how the device is
([health-report.md](health-report.md)). These say what became of it.

| ID | Name | Level | Fields | When |
|---|---|---|---|---|
| 0x0701 | `health.sent` | debug | `health_why`: `start`, `regular`, `problem` or `again`; `bytes`: the payload's | A report went (HLT-5). That it arrived isn't said: only if it didn't. |
| 0x0702 | `health.failed` | warn | `health_why`: `refused`, `unanswered`, `no_qos1` or `too_large`; `delay_ms`: until the next, 0 with `no_qos1` | A report didn't arrive, or can't go. The next waits 5 minutes, then twice as long each time, up to a day. To a server without QoS 1 none goes on this connection. |
| 0x0703 | `health.left_out` | warn | `section`: the part's name, or `problems` for one or more of them | A part didn't fit in the report, or its function failed: the report went without it (HLT-7). |

## Events of the platform layer (module `pal`)

Written by a PAL straight to its log, at every runtime level: the PAL
doesn't see the core's level, and its events are rare.

| ID | Name | Level | Fields | When |
|---|---|---|---|---|
| 0x0501 | `proxy.reply` | info if 200, else warn | `http_status`: the proxy's, 0 if the reply wasn't HTTP or didn't fit `IOTC_PAL_PROXY_BUF` | The HTTP CONNECT proxy answered (CONN-8). Anything but 200 fails the attempt in `tcp_connecting`. The credentials are never logged. |
| 0x0502 | `sock.send_error` | warn | `error`: the network stack's, as it gave it | The FreeRTOS PAL's send failed with an error other than "try again" or "closed", which fails the connection; the core logs only `reason=tcp` or `tls`. |
| 0x0503 | `sock.recv_error` | warn | `error`, as for `sock.send_error` | The same for a receive: in a TLS handshake, the core's `conn.failed` then has `error=-76`, Mbed TLS's `MBEDTLS_ERR_NET_RECV_FAILED`. |
| 0x0504 | `store.formatted` | info | `bytes`: the store's size | The FreeRTOS PAL found no file system on its store's flash at start-up, and made one, empty (CFG-6, RCN-14): a new device's, or one a fault lost. Only then: a device that logs it at every start loses what it stores. |
| 0x0505 | `store.failed` | error | `error`: LittleFS's | The FreeRTOS PAL couldn't mount its store, or the flash failed: it runs without records until the next start, and leaves the flash as it is. |

## Field keys

| Key | Name | Type |
|---|---|---|
| 1 | `version` | number |
| 2 | `state` | a state |
| 3 | `reason` | a reason |
| 4 | `detail` | a detail |
| 5 | `status` | a coreMQTT status |
| 6 | `error` | signed number |
| 7 | `delay_ms` | number |
| 8 | `reason_code` | number |
| 9 | `stable` | boolean |
| 10 | `host` | string |
| 11 | `ms` | number |
| 12 | `bytes` | number |
| 13 | `clean_session` | boolean |
| 14 | `session_present` | boolean |
| 15 | `resend` | number |
| 16 | `republish` | number |
| 17 | `operation` | an operation |
| 18 | `topic_len` | number |
| 19 | `check` | an identity check |
| 20 | `key_bits` | number |
| 21 | `certs` | number |
| 22 | `limit` | number |
| 23 | `reg_state` | a registration state |
| 24 | `req` | string |
| 25 | `attempt` | number |
| 26 | `result` | a registration result |
| 27 | `why` | a registration reason |
| 28 | `section` | string |
| 29 | `domain` | string |
| 30 | `cfg_result` | a configuration result |
| 31 | `window` | number |
| 32 | `rules` | number |
| 33 | `rule_set` | string |
| 34 | `rule` | string |
| 35 | `fwd_why` | a forwarder reason |
| 36 | `local_state` | a local connection state |
| 37 | `local_why` | a local connection reason |
| 38 | `cause` | a stall cause |
| 39 | `held` | number |
| 40 | `dir` | a direction |
| 41 | `fwd_drop` | a drop reason |
| 42 | `http_status` | number |
| 43 | `domains` | number |
| 44 | `block` | number |
| 45 | `recon_state` | a reconciliation state |
| 46 | `msg` | a reconciliation message type |
| 47 | `schema` | number |
| 48 | `recon_why` | a reconciliation reason |
| 49 | `recon_result` | a reconciliation result |
| 50 | `queued` | boolean |
| 51 | `damaged` | number |
| 52 | `max_qos` | number |
| 53 | `retain` | boolean |
| 54 | `subs` | number |
| 55 | `refusals` | number |
| 56 | `fallback` | a fallback level |
| 57 | `rejected` | number |
| 58 | `qos` | number |
| 59 | `failures` | number |
| 60 | `last_cause` | a stall cause |
| 61 | `health_why` | a health report's reason |
| 62 | `count` | number |

## Vocabularies

**States**, as `iotc_conn_state_t`: 0 `idle`, 1 `resolving`,
2 `tcp_connecting`, 3 `tls_handshake`, 4 `mqtt_connecting`, 5 `connected`,
6 `disconnecting`, 7 `backoff`.

**Reasons**, as `iotc_reason_t`: 0 `none`, 1 `resolve`, 2 `tcp`, 3 `tls`,
4 `tls_verify`, 5 `tls_alert`, 6 `identity`, 7 `connack_refused`,
8 `connack_timeout`, 9 `lost`, 10 `ping_timeout`, 11 `server_disconnect`,
12 `refused`, 13 `app`, 14 `tls_refused`, 15 `tls_memory`, 16 `tls_record`. `tls_verify` is the server's certificate refused: its chain, name or
dates, or a certificate that isn't for a TLS server. `tls_refused` is a
fatal alert from the server that refuses the device's certificate or
access (`handshake_failure`, `bad_certificate`, `unsupported_certificate`,
`certificate_revoked`, `certificate_expired`, `certificate_unknown`,
`unknown_ca`, `access_denied`, `certificate_required`), a refusal that
waits the refused delay (CONN-10); `tls_alert` is any other. With both,
`error` is the alert's number, as in RFC 8446, section 6. `tls_memory`:
the TLS pool (`IOTC_TLS_POOL`) ran out, so the connection could not be made
or kept. Usually the certificates are larger than the pool was sized for. A
hostile server can also cause it with very large certificates, so it
doesn't prove that the server is genuine. A certificate that is expired, or
has the wrong name, is `tls_verify` even if the pool also ran out.
`resolve`: no address for the server's name. On FreeRTOS, that is also
what a name without a dot gives, such as `broker`, or one that ends in
`.local`: FreeRTOS-Plus-TCP never asks the DNS server for those, so use a
full name or an address.
`tls_record`: the server sent a TLS record, or a handshake message such as
its certificates, larger than the TLS receive buffer. With
`IOTC_TLS_SMALL_RECORDS`, the server most likely ignored the request for
small records: build without the option for that server. Records' lengths
aren't authenticated until the whole record has arrived, so someone on the
network can cause it too.

**Details**, why an attempt or a connection ended: 0 `none`, 1 `timeout`,
2 `error`, 3 `start`, 4 `socket`, 5 `send`, 6 `handshake`, 7 `refused`,
8 `pingresp`, 9 `disconnect`, 10 `puback_timeout`, 11 `suback_timeout`,
12 `unsuback_timeout`, 13 `app`, 14 `mqtt`: coreMQTT failed, and `status`
says how; 15 `early_close`: MQTT 3.1.1 only, the server closed the
connection within `IOTC_EARLY_CLOSE_MS` of CONNACK, `IOTC_EARLY_CLOSES`
times in a row, so the attempt counts as refused and `delay_ms` is the
refused delay (architecture, R-17).

**Operations**, as `iotc_operation_t`: 0 `publish`, 1 `subscribe`,
2 `unsubscribe`.

**Identity checks**, as `iotc_id_check_t`, in the order `iotc_init()`
makes them: 0 `ok`, 1 `token_library`: the PAL found no PKCS#11 library at
`module_path`; 2 `token`: no token with the label, or it couldn't be
opened; 3 `login`: no PIN, or a wrong one; 4 `key`: no private key with
the key label; 5 `certificate`: no IDevID with the key's label, or the token couldn't
read a certificate; 6 `parse`: a certificate isn't X.509;
7 `key_type`: not ECDSA on P-256, or P-384 in a build with it (ID-5);
8 `key_mismatch`: the token's key didn't sign for the IDevID's public key;
9 `too_large`: the Certificate message doesn't fit the send buffer
(ID-12); 10 `serial`: the IDevID's subject has no serialNumber, or not one
of 1 to 64 of `A-Z a-z 0-9 . _ : -` (ID-7, ID-10); 11 `client_id`: the
serialNumber, as the client ID, is longer than the profile allows
(MQTT-10); 12 `crypto`: PSA didn't start.

**Registration states**, as `iotc_reg_state_t`: 0 `offline`,
1 `subscribing`, 2 `registering`, 3 `registered`, 4 `refused`, 5 `held`.

**Registration results**, the acknowledgement's `result`: 0 `stored`,
1 `refused`, 2 `hold`.

**Registration reasons**, as `iotc_reg_why_t`: 0 `other_request`: an
acknowledgement of another request ID; 1 `repeated`: a second
acknowledgement of this connection's; 2 `invalid`: not one as the contract
has it; 3 `too_large`; 4 `section`: a section's function failed;
5 `random`: the PAL gave no random bytes; 6 `subscribe_refused`;
7 `not_registered`: a configuration domain before the registration was
stored; 8 `config`: `iotc_reg_init()`'s configuration; 9 `acks_full`: a
domain's acknowledgement found its queue (`IOTC_CFG_SIMPLE_ACK_QUEUE`) full;
10 `crc`: a kept domain's record fails its CRC, as after a write cut
short (CFG-6); 11 `no_wildcards`: the server takes no wildcard
subscriptions, so the simple model's `config/+` can't be had on this
connection, a refusal (logged once a connection); 12 `server_too_small`:
the server's Maximum Packet Size is below the registration or a
subscription (CLOUD-8, MQTT-11); 13 `not_allowed`: the server's CONNACK
doesn't allow a subscription (MQTT-11).

**Configuration results**, as `iotc_cfg_result_t`: 0 `applied`,
1 `applied_next_connection`, 2 `refused`.

**Forwarder reasons**, as `iotc_fwd_why_t`: 0 `invalid`: not as the
schema has it; 1 `filter`; 2 `template`; 3 `placeholder`: a placeholder's
level isn't in every topic the filter matches; 4 `overlap`: two rules of a
direction can match one topic; 5 `too_long`: a target exceeds the
profile's limit; 6 `too_many`: more than `max_rules`; 7 `duplicate`: two
rules with one name; 8 `namespace`: a namespace isn't valid, or the local
two overlap; 9 `window`: larger than the client's QoS 1 slots;
10 `memory`: less memory than `iotc_fwd_memory()`; 11 `message_size`:
`max_message` exceeds the client's buffers; 12 `build`: not the client's
MQTT 5 build; 13 `publish_limit`: `iotc_config_t`'s `limit` isn't set
(FWD-36).

**Local connection states**, as `iotc_fwd_local_state_t`: 0 `idle`,
1 `connecting`, 2 `subscribing`, 3 `ready`.

**Local connection reasons**, as `iotc_fwd_local_why_t`: 0 `none`,
1 `closed`: by the broker; 2 `socket`; 3 `protocol`: a packet malformed or
not allowed then; 4 `refused`: CONNACK or SUBACK; 5 `too_large`;
6 `overrun`: more unacknowledged than Receive Maximum; 7 `timeout`: no
CONNACK, SUBACK or PINGRESP in time; 8 `server`: the broker's DISCONNECT;
9 `limits`: the broker's limits leave the forwarder nothing, as a Maximum
QoS of 0.

**Stall causes**, as `iotc_fwd_stall_t`: 0 `slots_full`, 1 `gated`,
2 `disconnected`, 3 `rate`, 4 `qos`: the cloud takes no QoS 1 on this
connection (its Maximum QoS), so QoS 1 waits and QoS 0 goes.

**Directions**, as `iotc_fwd_dir_t`: 0 `up`, 1 `down`.

**Drop reasons**, as `iotc_fwd_drop_t`: 0 `qos0_stall`, 1 `buffer_full`,
2 `no_rule`, 3 `bad_target`, 4 `too_large`, 5 `refused`, 6 `expired`.

**Reconciliation states**, as `iotc_recon_state_t`: 0 `offline`,
1 `subscribing`, 2 `online`.

**Reconciliation message types**, as `recon_type_t`, the topic's last
part: 0 `state`, 1 `state_ack`, 2 `audit`, 3 `audit_ack`, 4 `change`,
5 `fetch`, 6 `content`.

**Reconciliation reasons**, as `iotc_recon_why_t`: 0 `config`,
1 `too_large`, 2 `storage`, 3 `initial`, 4 `not_online`, 5 `type`,
6 `invalid`, 7 `app`, 8 `no_domain`, 9 `no_wildcards`, 10 `server_too_small`, 11 `not_allowed`, 12 `too_often`, as `recon.failed`, `recon.ignored`
and `recon.refused` describe them.

**Reconciliation results**, as `recon_result_t`: 0 `ok`, 1 `not_allowed`:
a build without local edits, or no verifier; 2 `clock`: the clock went
back past the last time trusted; 3 `domain`: no such domain, or the
licence doesn't list it; 4 `signature`: the licence isn't the licensing
server's; 5 `device`: the licence is another device's; 6 `expired`;
7 `licence_id`: longer than the audit keeps, or not UTF-8 text; 8
`invalid`: not deterministic CBOR, too large, or not valid in its
schema; 9 `full`: no room for another domain; 10 `storage`: storage
refused a write, and nothing changed.

**Fallback levels**, as `recon_fallback_t`: 0 `none`, 1 `before`,
2 `initial`, as `recon.fallback` describes them.

**Health report's reasons**, as `iotc_health_why_t`: why it went, 0 `start`:
the first since the device's start, 1 `regular`, 2 `problem`: one began or
ended, 3 `again`: the last didn't arrive; and why it didn't arrive, or
can't go, 4 `refused`: by the server's PUBACK, 5 `unanswered`: the
connection ended first, 6 `no_qos1`: the server takes none, 7 `too_large`:
over the server's or the profile's limit.

**coreMQTT statuses**, as coreMQTT 5.0.2's `MQTTStatus_t`, by its own names:
0 `MQTTSuccess`, 1 `MQTTBadParameter`, 2 `MQTTNoMemory`, 3 `MQTTSendFailed`,
4 `MQTTRecvFailed`, 5 `MQTTBadResponse`, 6 `MQTTServerRefused`,
7 `MQTTNoDataAvailable`, 8 `MQTTIllegalState`, 9 `MQTTStateCollision`,
10 `MQTTKeepAliveTimeout`, 11 `MQTTNeedMoreBytes`, 12 `MQTTEndOfProperties`,
13 `MQTTStatusConnected`, 14 `MQTTStatusNotConnected`,
15 `MQTTStatusDisconnectPending`, 16 `MQTTPublishStoreFailed`,
17 `MQTTPublishRetrieveFailed`, 18 `MQTTEventCallbackFailed`. The MQTT
3.1.1 build's coreMQTT 2.3.1 has the first twelve, 0 to 11, numbered the
same.

**Reason codes in the MQTT 3.1.1 build** are MQTT 5's for the same
refusal, so a log reads the same from either build: CONNACK's return codes
1 to 5 are 0x84, 0x85, 0x88, 0x86 and 0x87, and any other 0x80; a refused
SUBSCRIBE is 0x80, MQTT 3.1.1's only failure. PUBACK and UNSUBACK carry
none, and a server can't send DISCONNECT.

The unit tests (`tests/unit/test_log.c`) check every vocabulary against
the enum it names, and the compact record against the decoder's sample
(`tests/log/`).
