# Log events

**Status:** draft, growing with step 3 of the implementation
([api-design.md](api-design.md), section 12). It becomes version 1, and
stable, when step 3 is done.

The client reports what it does as **log events** (LOG-1, LOG-2): a stable
name, a level, the module, and typed fields. The PAL formats them: JSON
lines on Linux, compact records on a UART (architecture, D-10). This
document is the contract: the system tests assert on these events, so a
change to a name or a field is a change to the contract, and a new version.

On Linux, an event is one JSON line, such as:

```json
{"level":"info","module":"core","event":"conn.state","state":"resolving","reason":"none"}
```

## Rules

- **Names** are `area.what`, lower case, with `_` between words.
- **Fields** are added, never renamed or removed, within a version. A
  reader ignores fields it doesn't know.
- **Values** that name something, such as states and reasons, are the
  lower-case names below, never numbers.
- **Secrets** never appear: no PIN, no key, no payload (LOG-4).

## Vocabularies

**States** (`state`), as `iotc_conn_state_t`: `idle`, `resolving`,
`tcp_connecting`, `tls_handshake`, `mqtt_connecting`, `connected`,
`disconnecting`, `backoff`.

**Reasons** (`reason`), as `iotc_reason_t`: `none`, `resolve`, `tcp`,
`tls`, `tls_verify`, `tls_alert`, `identity`, `connack_refused`,
`connack_timeout`, `lost`, `ping_timeout`, `server_disconnect`, `refused`,
`app`.

## Events of the core (module `core`)

| Event | Level | Fields | When |
|---|---|---|---|
| `conn.state` | info | `state`, `reason` | The connection enters a state (CONN-5). `reason` is why: `none` on the way to connected. |
| `conn.failed` | warn | `state`: the state that failed; `reason`; `detail`: `timeout`, `error`, `start`, `socket`, `send`, `handshake`, `refused`, `pingresp`, `disconnect`, `puback_timeout`, `suback_timeout`, `unsuback_timeout`, or coreMQTT's status name; `error`: the transport's last error, 0 if none; `delay_ms`: the backoff before the next attempt | A connection attempt failed (CONN-3, CONN-4). `conn.state` with `backoff` follows. |
| `dns.resolved` | info | `host`, `ms` | The host name resolved. |
| `tcp.connected` | info | `ms` | The TCP connection is up. |
| `mqtt.connect_sent` | info | `bytes`, `clean_session` | CONNECT was handed to the transport. |
| `mqtt.connack` | info, or warn if refused | `status`: coreMQTT's status name; `reason_code`; `session_present`; `ms`; `bytes` | CONNACK was read in full. |
| `mqtt.dropped` | warn | `bytes`: the packet's whole length | A packet larger than the receive buffer was dropped (MQTT-8). |
| `mqtt.unmatched` | warn | `topic_len` | A message matched no subscription. The topic isn't logged: it may name the device's data. |

`ms` is the time spent in the state the event ends.
