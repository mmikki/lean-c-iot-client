# Public API and modules

Status: **decided** by the owner on 2026-12-08, with every choice in
section 11, and Unity as the unit test framework. It designs the client's
public API and its modules (client-plan.md, section 10, step 2), from the
requirements and the architecture.

## 1. Contracts first

Implementation and tests go fastest when every boundary has one written
contract, which both sides are checked against. The client has four:

| Boundary | Contract | Checked by |
|---|---|---|
| Application and client | The C headers in `include/iotc/`, with the rules in section 4 | Unit tests on the host, and the reference application |
| Device and cloud | [api/asyncapi.yaml](../api/asyncapi.yaml), shared, with [api/asyncapi-recon.yaml](../api/asyncapi-recon.yaml) or [api/asyncapi-simple.yaml](../api/asyncapi-simple.yaml) for the configuration model, and the JSON Schemas in [api/schemas/](../api/schemas/) (section 7) | `api/check_api.py`; the system tests validate every message both ways |
| Client and platform | `pal/include/iotc_pal.h` (architecture, section 7) | The fake PAL in unit tests, and each real PAL in system tests |
| Client and tests | The log events (LOG-2) | The system tests, through tiny-test-harness |

A contract changes first, and the code follows. A change to a payload is a
change to its schema, with an example, in the same commit as the code.

## 2. Modules

```mermaid
flowchart TB
    App["Application"]

    subgraph Optional["Optional modules (REG-1, CLOUD-4)"]
        Recon["Configuration, reconciled (the default)<br/>iotc_recon.h, src/recon/"]
        Simple["Configuration, simple (for teaching)<br/>iotc_cfg_simple.h, src/cfg_simple/"]
        Reg["Registration<br/>iotc_reg.h, src/reg/"]
        Fwd["Forwarding, Linux<br/>iotc_fwd.h, src/fwd/"]
        Later["Later: shadow, ..."]
    end

    subgraph Client["The client"]
        API["Public API<br/>iotc.h"]
        ModIf["Module interface<br/>iotc_module.h"]
        Core["Core<br/>src/core/: state machine, session,<br/>command queue, events"]
        Prof["Cloud profiles<br/>src/profiles/"]
        JSON["JSON<br/>iotc_json.h, src/json/:<br/>writer, and reader on coreJSON"]
        TLS["TLS transport<br/>src/tls/"]
        ID["Identity<br/>src/identity/"]
    end

    subgraph Third["Third-party, pinned"]
        CM["coreMQTT"]
        CJ["coreJSON"]
        MB["Mbed TLS 4.1"]
    end

    PAL["PAL<br/>iotc_pal.h: pal/linux/, pal/freertos/"]

    App --> API
    App --> Reg
    App --> Recon
    App -.->|"or"| Simple
    App --> Fwd
    Recon -->|"model hook"| Reg
    Simple -->|"model hook"| Reg
    Fwd -->|"the fwd domain"| Recon
    Reg --> API
    Reg --> ModIf
    Reg --> JSON
    Recon --> ModIf
    Simple --> ModIf
    Simple --> JSON
    Fwd --> API
    Later --> ModIf
    API --> Core
    ModIf --> Core
    Core --> Prof
    Core --> CM
    Core --> TLS
    JSON --> CJ
    TLS --> MB
    TLS --> ID
    ID --> MB
    Core --> PAL
    TLS --> PAL
    Reg -.->|"platform section"| PAL
```

Dependencies point down only. Registration and the configuration models
use the public API and the module interface, never the core's internals,
so they can be left out (REG-1) and tested on their own with a fake
client (section 9). Registration knows no model: a product links one, the
reconciled one by default, which gives registration its config section
and says when it can register (section 5, and 25.7).

| Module | Header | Source | Optional | Requirements |
|---|---|---|---|---|
| Public API | `include/iotc/iotc.h` | `src/core/client.c` | no | API-1 to API-5, CONN-5, CONN-9, EVT-6 |
| Module interface | `include/iotc/iotc_module.h` | `src/core/modules.c` | no | CLOUD-4, REG-8 |
| Core | (internal) | `src/core/` | no | CONN-1 to CONN-6, MQTT-1 to MQTT-10, EVT-1 to EVT-9 |
| Build settings | `include/iotc/iotc_config.h` | | no | MEM-3 |
| Cloud profiles | `include/iotc/iotc_profile.h` | `src/profiles/` | each one | CLOUD-1 to CLOUD-3 |
| TLS transport | (internal) | `src/tls/` | no | TLS-1 to TLS-10 |
| Identity | (internal) | `src/identity/` | no | ID-1 to ID-12 |
| JSON | `include/iotc/iotc_json.h` | `src/json/` | with registration | REG-11, REG-12 |
| Registration | `include/iotc/iotc_reg.h` | `src/reg/` | yes | REG-1 to REG-12 |
| Forwarding (section 18) | `include/iotc/iotc_fwd.h` | `src/fwd/` | yes, Linux only | FWD-1 to FWD-35 |
| Configuration reconciliation, the default model (sections 23, 25) | `include/iotc/iotc_recon.h`, `include/iotc/recon/` | `src/recon/` | yes, with registration | RCN-1 to RCN-21 |
| Simple configuration, for teaching (section 25) | `include/iotc/iotc_cfg_simple.h` | `src/cfg_simple/` | yes, with registration | CFG-1 to CFG-10 |
| PAL | `pal/include/iotc_pal.h` | `pal/linux/`, `pal/freertos/` | one per platform | PAL-1 to PAL-6 |

## 3. Who calls what, and from where

The rules of the loop (architecture, section 4.2) decide where each call
may come from:

| Calls | From | How |
|---|---|---|
| `iotc_init()`, `iotc_attach()`, the model's init (`iotc_recon_init()` or `iotc_cfg_simple_init()`), then `iotc_reg_init()` | the client's task, before the first step | directly |
| `iotc_step()` | the client's task only | directly, from the platform loop |
| `iotc_peaks_take()` | the client's task only, one caller | directly: it starts the peaks again |
| `iotc_connect()`, `iotc_disconnect()`, `iotc_publish()`, `iotc_subscribe()`, `iotc_unsubscribe()` | any task, and callbacks | checked at once, then queued; the loop does the work (API-2) |
| `iotc_state()`, `iotc_stats()` | any task | a copy, taken without a lock: from another task than the client's, the numbers may be from two steps (section 47.6) |
| `iotc_module_publish()`, `iotc_module_gate()` | modules, in the loop | directly |
| Callbacks: events, received messages, module hooks, registration sections, configuration handlers | run in the loop | must return quickly and not block (EVT-6) |

## 4. The public API: `iotc.h`

### 4.1 Conventions

- **Prefix** `iotc_` for functions and types, `IOTC_` for constants.
- **Status codes.** Every function that can fail returns `iotc_status_t`
  (API-3):

  | Code | Meaning |
  |---|---|
  | `IOTC_OK` | done, or queued |
  | `IOTC_E_ARG` | an argument is wrong: a null pointer, a topic against MQTT's or the profile's rules (MQTT-10) |
  | `IOTC_E_STATE` | not possible in this state, such as publishing while not connected |
  | `IOTC_E_FULL` | the command queue or the QoS 1 slots are full (MQTT-5) |
  | `IOTC_E_RATE` | the application publishes more than its limit (MQTT-12) |
  | `IOTC_E_TOO_LARGE` | the message doesn't fit the buffers |
  | `IOTC_E_GATED` | a module holds the application's publishes, such as before registration (REG-8) |
  | `IOTC_E_IDENTITY` | the identity can't work: the token, the key or the certificates (ID-12, section 6.3 of the architecture) |
  | `IOTC_E_NOT_FOUND` | no such value, such as a JSON path, or a time the platform doesn't know |
  | `IOTC_E_FORMAT` | received data doesn't parse, or has the wrong type |
  | `IOTC_E_INTERNAL` | a bug; logged with its place |

- **No allocation.** The application provides all storage. `iotc_t` is a
  complete type so it can be static, but its fields are private, and its
  size follows the build settings in `iotc_config.h` (MEM-3).
- **Buffers** (API-5). The client never copies a payload. A buffer given to
  `iotc_publish()` stays the application's, unchanged, until its
  `IOTC_EV_PUBLISHED` event. A `iotc_sub_t` given to `iotc_subscribe()`
  stays valid until unsubscribed. Data passed to a callback is valid only
  during the call.
- **Times** are 32-bit milliseconds from the PAL's clock, compared
  wrap-safe (architecture, section 4.1).

### 4.2 Configuration and lifecycle

```c
typedef struct {
    const char *host;                   /* CONN-1 */
    uint16_t    port;
    const iotc_profile_t *profile;      /* iotc_profile_aws_iot(), iotc_profile_generic() */
    const char *client_id;              /* NULL: the IDevID's serialNumber (ID-10) */
    iotc_identity_config_t identity;    /* token library, labels, PIN source (ID-9, Q-9) */
    iotc_trust_t trust;                 /* trust anchors, several (TLS-7), and names for the server (TLS-12) */
    uint16_t    keep_alive_s;           /* CONN-2; the mqtt domain can change it (CFG-8) */
    bool        clean_session;          /* MQTT-7 */
    uint32_t    session_expiry_s;       /* MQTT 5 */
    iotc_backoff_t backoff;             /* base, max, stable and refused delays (CONN-3, CONN-9, CONN-10) */
    const iotc_will_t *will;            /* MQTT-9, or NULL */
    iotc_event_fn on_event;             /* section 4.4 */
    void       *event_ctx;
} iotc_config_t;

/* In the client's task. Opens the identity and checks it (ID-12), so a
 * certificate chain that can't work fails here, not at every connection. */
iotc_status_t iotc_init(iotc_t *c, const iotc_config_t *cfg, iotc_pal_t *pal);

/* From any task. connect: connect, and keep connected, reconnecting with
 * backoff, until disconnect: send DISCONNECT and stop (CONN-3, CONN-6). */
iotc_status_t iotc_connect(iotc_t *c);
iotc_status_t iotc_disconnect(iotc_t *c);

/* The client's task only: do what is due, return the next deadline. */
iotc_status_t iotc_step(iotc_t *c, uint32_t now_ms, uint32_t *next_ms);
/* The client's task only: what the loop's wait waits for, besides the
 * deadline: the socket readable, writable, or both (added in step 3a). */
unsigned int  iotc_wait_for(const iotc_t *c);

/* Any task. */
iotc_conn_state_t iotc_state(const iotc_t *c);
void              iotc_stats(const iotc_t *c, iotc_stats_t *out);   /* LOG-5, EVT-8 */
const char       *iotc_serial(const iotc_t *c);  /* the IDevID's serialNumber (ID-10) */

/* The client's task only. */
void              iotc_peaks_take(iotc_t *c, iotc_peaks_t *out);    /* HLT-3 (section 47) */
```

### 4.3 Publish and subscribe

```c
/* MQTT 5's publish properties the client knows (FWD-13, section 20). */
typedef struct {
    const char *content_type;  uint16_t content_type_len;   /* NULL: none */
    uint8_t     payload_format;                             /* 0 bytes, 1 UTF-8 */
    uint32_t    expiry_s;                                   /* 0: none */
} iotc_props_t;

typedef struct {
    const char    *topic;
    uint16_t       topic_len;
    const uint8_t *payload;
    size_t         payload_len;
    uint8_t        qos;                 /* 0 or 1 (MQTT-3) */
    bool           retain;
    const iotc_props_t *props;          /* NULL: none */
} iotc_msg_t;

/* Any task. Checks at once and queues; the result comes as an
 * IOTC_EV_PUBLISHED event with *id (API-4). */
iotc_status_t iotc_publish(iotc_t *c, const iotc_msg_t *m, uint32_t *id);

typedef struct {
    const uint8_t *topic;   uint16_t topic_len;
    const uint8_t *payload; size_t   payload_len;
    uint8_t qos; bool retain; bool dup;
    const iotc_props_t *props;          /* NULL when it has none */
} iotc_rx_msg_t;

typedef void (*iotc_msg_fn)(void *ctx, const iotc_rx_msg_t *m);

typedef struct iotc_sub {
    const char *filter;                 /* wildcards allowed (MQTT-4) */
    uint8_t     qos;
    iotc_msg_fn on_message;
    void       *ctx;
    uint8_t     retain_handling;        /* MQTT 5's Retain Handling: 0 at each SUBSCRIBE */
    bool        retain_as_published;    /* MQTT 5's Retain As Published */
    struct iotc_sub *next_;             /* the client's */
} iotc_sub_t;

/* Any task. The client keeps the pointer, and subscribes again after a
 * lost session (MQTT-6). The result comes as IOTC_EV_SUBSCRIBED. */
iotc_status_t iotc_subscribe(iotc_t *c, iotc_sub_t *s);
iotc_status_t iotc_unsubscribe(iotc_t *c, iotc_sub_t *s);
```

A received message goes to the handler of the first subscription whose
filter matches, in the order they were subscribed. Handing subscriptions
over as structs the application keeps means the client stores no topic
strings, and the subscription table costs one pointer each.

The properties are a pointer, so code that knows none is unchanged, and
the 3.1.1 build refuses them. A publish's expiry counts down from
`iotc_publish()`: each PUBLISH, a resend too, carries what is left, and
one that runs out before it goes ends as `IOTC_PUB_EXPIRED`, unsent.

The retain options are zero by default, which is MQTT's default and
MQTT 3.1.1's only behaviour; the 3.1.1 build refuses any other value. The
forwarder asks for Retain Handling 1, so a reconnect with its session
kept doesn't send retained messages again (FWD-12, section 18.3).

### 4.4 Events

One callback, in the loop, for everything that isn't a received message:

```c
typedef void (*iotc_event_fn)(void *ctx, const iotc_event_t *e);
```

| Event | Fields | Requirement |
|---|---|---|
| `IOTC_EV_STATE` | the new state, and the reason for it | CONN-5 |
| `IOTC_EV_CONNECTED` | session present, the server's limits (MQTT 5): Maximum Packet Size and Receive Maximum | CONN-5, MQTT-6 |
| `IOTC_EV_DISCONNECTED` | reason, reason code and string from the server, the delay before the next attempt | CONN-5, MQTT-1 |
| `IOTC_EV_PUBLISHED` | id, result: sent (QoS 0), acknowledged (QoS 1), refused with reason code, or failed, with why (`iotc_fail_t`, MQTT-11) | API-4 |
| `IOTC_EV_SUBSCRIBED`, `IOTC_EV_UNSUBSCRIBED` | the `iotc_sub_t`, granted QoS or reason code | MQTT-4 |
| `IOTC_EV_REFUSED` | what was refused, reason code and string; the client backs off | CONN-9 |
| `IOTC_EV_DROPPED` | a received message too large for the buffer | MQTT-8 |

**Reasons** are one enum for every failure, so the application, the logs
and the tests share one vocabulary: name resolution, TCP, TLS (with the
verification result or the alert), identity, a refused connection (with the
CONNACK code), a lost connection, no PINGRESP, a disconnect from the server
(with its code), a refused operation, or the application's own disconnect.

### 4.5 The module interface: `iotc_module.h`

Optional modules sit on the public API (CLOUD-4), plus three things the
public API doesn't give the application:

```c
typedef struct iotc_module {
    const char *name;
    void     (*on_connected)(struct iotc_module *m, bool session_present);
    void     (*on_disconnected)(struct iotc_module *m);
    void     (*on_event)(struct iotc_module *m, const iotc_event_t *e);
    uint32_t (*on_step)(struct iotc_module *m, uint32_t now_ms);  /* its next deadline */
    struct iotc_module *next_;
} iotc_module_t;

/* Before the first step. Modules are called in the order attached. */
iotc_status_t iotc_attach(iotc_t *c, iotc_module_t *m);

/* In the loop. A module's publish passes the gate. */
iotc_status_t iotc_module_publish(iotc_t *c, const iotc_module_t *m,
                                  const iotc_msg_t *msg, uint32_t *id);

/* In the loop. Closed: the application's iotc_publish() fails at once with
 * IOTC_E_GATED, and anything already queued fails when its turn comes. */
void iotc_module_gate(iotc_t *c, iotc_module_t *m, bool open);
```

- **Hooks** let a module act on connection changes, and keep its own
  deadlines inside the loop's (EVT-3).
- **The gate** is how a module keeps the device's states apart (REG-8).
  The registration module closes it when it is initialised and at every
  disconnect, so every connection starts gated, and opens it when the
  registration is acknowledged. While it is closed, the application's
  publishes fail at once, and one already queued when it closed fails when
  its turn comes, so nothing slips through. With several modules, the gate
  is open only when every module that closed it has opened it.
- **Module publishes** pass the gate. They are made in the loop, so they
  don't queue.
- **For the client's own sections and domains** (step 6a, section 15), in
  the loop:
    - `iotc_module_log_level()` sets a log module's level at run time
      (CFG-8);
    - `iotc_module_set_mqtt()` sets the keep-alive and the backoff for the
      next connection;
    - `iotc_module_conn_info()` gives the MQTT version, the TLS version
      agreed, and the largest packet the client receives (REG-10).
- **For a module's own work** (step 6b):
    - `iotc_module_subscribed()` says whether a subscription is in place
      on this connection: its SUBACK has come and, after a lost session,
      it has been made again. Those come without an event (MQTT-6), so a
      module that must wait for its subscriptions asks here.
    - `iotc_module_topic_ok()` and `iotc_module_check_publish()` make
      `iotc_publish()`'s checks in any state, for REG-3's checks at start.
      `iotc_module_props_ok()` makes its checks of a publish's properties
      alone, so the forwarder can drop the ones the cloud can't take and
      keep the message (FWD-13, section 20).
    - `iotc_module_pal()` and `iotc_module_now()`: the PAL, for random
      bytes and the device's information, and the step's time.
    - `iotc_module_publish_rate()`: the cloud profile's publishes a
      second on one connection, both ways, or 0 for no limit. The
      forwarder's `publish_per_s` defaults to it (FWD-18; AWS IoT Core
      100, the generic profile none).
    - `iotc_log()`, `IOTC_LOG_ON()` and the field macros, which were the
      core's, so a module's events follow the run-time levels too.

The core knows nothing of registration. A shadow or a forwarding module
later uses the same interface.

## 5. The registration module: `iotc_reg.h`

Registration is the gate before anything else is sent, and is shared by
both configuration models. Each model is a module of its own, and fills
registration's `config` section through a hook: the reconciled model
(`iotc_recon.h`, section 23, and
[config-reconciliation.md](config-reconciliation.md)), the default, or the
simple one (`iotc_cfg_simple.h`, [config-simple.md](config-simple.md)),
kept for teaching. [configuration-models.md](configuration-models.md)
compares them. Until step 15 registration held the simple model's domains
itself (section 25 has the split).

### 5.1 API

```c
/* A section of the registration (REG-10): write one JSON object's members. */
typedef iotc_status_t (*iotc_reg_section_fn)(iotc_json_writer_t *w, void *ctx);

typedef struct {
    const char         *name;           /* "app", or another the application owns */
    iotc_reg_section_fn write;
    void               *ctx;
} iotc_reg_section_t;

/* The configuration model's place in registration: iotc_recon_model() or
 * iotc_cfg_simple_model(). */
typedef enum {
    IOTC_REG_MODEL_WAIT,        /* not yet: register later */
    IOTC_REG_MODEL_READY,       /* register now */
    IOTC_REG_MODEL_REFUSED      /* the server won't let the model read: the server's refusal */
} iotc_reg_model_state_t;

typedef struct {
    iotc_reg_section_fn config;                  /* the config section (CFG-4, RCN-4) */
    iotc_reg_model_state_t (*ready)(void *ctx);  /* NULL: ready */
    void *ctx;
    void (*answered)(void *ctx);                 /* stored or hold on this connection; NULL: none */
} iotc_reg_model_t;

typedef struct {
    const iotc_reg_section_t *sections;  size_t n_sections;   /* the application's */
    iotc_reg_model_t model;             /* the configuration model's */
    uint32_t ack_timeout_ms;            /* then ask again, with backoff (REG-5, REG-14) */
    iotc_reg_event_fn on_event;         /* registered, held, refused, unregistered */
    void    *event_ctx;
} iotc_reg_config_t;

/* After iotc_init() and the model's init, before the first step. Attaches
 * itself as a module, closes the gate, adds the client's own sections
 * (client, and platform through the PAL), and checks that topics and
 * payloads fit (REG-3). */
iotc_status_t iotc_reg_init(iotc_reg_t *r, iotc_t *c, const iotc_reg_config_t *cfg);

iotc_reg_state_t iotc_reg_state(const iotc_reg_t *r);   /* any task */
```

Registration events: `IOTC_REG_EV_REGISTERED` (`stored`: the gate is
open), `IOTC_REG_EV_HELD` (`hold`, with the cloud's reason if it gave
one: the gate is shut, configuration goes on; REG-13),
`IOTC_REG_EV_REFUSED` (`refused`, or the server's refusal of a
subscription, with the reason) and `IOTC_REG_EV_UNREGISTERED` (the
connection ended while registered). The acknowledgement is the cloud's
current word: a later one replaces an earlier one, so the events can
follow each other in any order on a connection (REG-7).
What the cloud configures is the model's to report: the reconciled
model's domains and their events are in `iotc_recon.h`, the simple
model's handlers (`iotc_cfg_domain_t`, check and apply) and its events in
`iotc_cfg_simple.h`.

### 5.2 States

```mermaid
stateDiagram-v2
    [*] --> Offline
    Offline --> Subscribing: connected
    Subscribing --> Registering: SUBACK for register/ack, and the model ready
    Subscribing --> Refused: the server refuses a subscription
    Registering --> Registering: no answer in time, ask again with backoff
    Registering --> Registered: stored, open the gate
    Registering --> Held: hold
    Registering --> Refused: refused
    Registered --> Held: hold, shut the gate
    Registered --> Refused: refused, shut the gate
    Held --> Registered: stored, open the gate
    Held --> Refused: refused
    Refused --> Registered: stored, open the gate
    Refused --> Held: hold
    Registered --> Offline: disconnected, close the gate
    Held --> Offline: disconnected
    Refused --> Offline: disconnected
    Subscribing --> Offline: disconnected
    Registering --> Offline: disconnected
    note right of Held
        asks again with the same req,
        with one backoff, until stored (REG-14)
    end note
    note right of Refused
        the cloud's: asks again too (REG-6).
        The server's: nothing more on the
        connection, and no registration
        until the refused delay is over
    end note
```

The model says when it is ready. The simple model waits for its own
subscription, `c2d/{serial}/config/+`, as a domain the cloud sends once
it has the registration must not be lost; a domain that comes before the
answer is dropped and logged, and the cloud sends it again. The
reconciled model is ready at once: it subscribes to `c2d/{serial}/cfg/#`,
and sends its full report once the registration is answered, so the
cloud has the registration, with the device's limits and state's digest,
before the report (RCN-4). Registration tells the model through
`answered`, at `stored` or `hold`: held, the gate shut, the model still
reports and takes what the cloud sends (REG-13). Without registration,
the model goes on once the gate is open.

### 5.3 Its memory

All fixed by build settings: one registration buffer
(`IOTC_REG_PAYLOAD_MAX`, 768 bytes by default), its two topics, and the
cloud's reason for a refusal, 1,204 bytes in all on a Cortex-M4. The buffer must
hold the longest that the application's sections can ever write (section 65). Each model's memory is
its own (its header). Registration and its model are measured as one line
beside MEM-1 and MEM-2 (REG-1, `scripts/size.sh`): with the reconciled
model 21,280 bytes of flash and 5,792 of RAM, with the simple one 12,462
and 3,176 (Cortex-M4, `-Os`, with one domain, in 0.12.0).

## 6. JSON: `iotc_json.h`

**Writing** (REG-11): a small writer, with no `snprintf`.

```c
typedef struct { char *buf; size_t cap, len; uint8_t depth; bool failed; /* ... */ } iotc_json_writer_t;

void iotc_json_begin(iotc_json_writer_t *w, char *buf, size_t cap);
void iotc_json_obj(iotc_json_writer_t *w, const char *key);      /* opens {"key": { */
void iotc_json_end(iotc_json_writer_t *w);                      /* closes } */
void iotc_json_str(iotc_json_writer_t *w, const char *key, const char *value);
void iotc_json_u32(iotc_json_writer_t *w, const char *key, uint32_t value);
void iotc_json_bool(iotc_json_writer_t *w, const char *key, bool value);
iotc_status_t iotc_json_finish(iotc_json_writer_t *w, size_t *len);   /* IOTC_E_TOO_LARGE if it failed */
```

It escapes strings, adds commas, and stops at the first overflow: later
calls do nothing, and `iotc_json_finish()` reports it. A section can't
corrupt the message, and needs no checks of its own.

**Reading** (REG-12): a thin layer on coreJSON, which validates the
message once, then finds values in place by a dotted path, such as
`settings.level.reg`. No copies, no allocation.

```c
typedef struct { const char *buf; size_t len; } iotc_json_t;

iotc_status_t iotc_json_parse(iotc_json_t *j, const char *buf, size_t len);
iotc_status_t iotc_json_get_str(const iotc_json_t *j, const char *path,
                                const char **value, size_t *len);
iotc_status_t iotc_json_get_u32(const iotc_json_t *j, const char *path, uint32_t *value);
iotc_status_t iotc_json_get_obj(const iotc_json_t *j, const char *path, iotc_json_t *out);
iotc_status_t iotc_json_each(const iotc_json_t *j, iotc_json_member_fn fn, void *ctx);
```

`iotc_json_each()` walks an object's members, so a handler can refuse a
setting it doesn't know (CFG-2) without listing every possible key.
Strings are returned as they are in the message, with JSON escapes not
decoded: the schemas' patterns keep escapes out of every value the device
acts on.

**Size,** measured on 2026-12-08 for a Cortex-M4 at `-Os` (GCC 14.2):
coreJSON 3,375 bytes, the writer 661 and the reader 438, about 4.5 KB in
all. It belongs to the registration module's own line beside MEM-2
(REG-1): the core doesn't link it.

## 7. The device–cloud interface

The contract between the device and the cloud is four AsyncAPI 3.0
documents: their topics, who sends what, QoS, the security scheme, and
which message answers which.
- [api/asyncapi.yaml](../api/asyncapi.yaml): what every device has,
  registration;
- [api/asyncapi-recon.yaml](../api/asyncapi-recon.yaml): the reconciled
  configuration model, the default;
- [api/asyncapi-simple.yaml](../api/asyncapi-simple.yaml): the simple one;
- [api/asyncapi-site.yaml](../api/asyncapi-site.yaml): a site's gateway, a
  draft ([site-contract.md](site-contract.md)).

A device uses the shared document and its model's. The payloads are JSON
Schemas in [api/schemas/](../api/schemas/), in draft-07, the newest
version AsyncAPI's parser reads:

| Schema | Message | Topic |
|---|---|---|
| `register.schema.json`, with `sections/client` and `sections/platform` | registration | `d2c/{serial}/register` |
| `register-ack.schema.json` | its acknowledgement | `c2d/{serial}/register/ack` |
| `recon/state`, `recon/state-ack` | the reconciled model's report, and its acknowledgement | `d2c/{serial}/cfg/state`, `c2d/{serial}/cfg/state/ack` |
| `recon/change`, `recon/fetch`, `recon/content` | a change, a fetch, and a domain's content sent back | `c2d/{serial}/cfg/change`, `c2d/{serial}/cfg/fetch`, `d2c/{serial}/cfg/content` |
| `recon/audit`, `recon/audit-ack` | local edits, and their acknowledgement | `d2c/{serial}/cfg/audit`, `c2d/{serial}/cfg/audit/ack` |
| `recon/domains/debug`, `mqtt`, `fwd` | the reconciled domains' contents (CBOR, described as JSON) | |
| `simple/config-domain`, with `simple/domains/debug` and `mqtt` | a simple configuration domain | `c2d/{serial}/config/{domain}` |
| `simple/config-ack` | its acknowledgement | `d2c/{serial}/config/{domain}/ack` |
| `fwd-rules.schema.json` | the forwarder's rules, shared by the local file and both models | |
| `common.schema.json` | shared types: serial, request ID, versions | |

The bullets below were decided with the simple model, in step 2; the
reconciled model's choices are in section 23 and the design.

**What the schemas fix that the plan left open:**
- **Every string has a maximum length,** so the device can read it into a
  fixed buffer.
- **Domain versions are strings,** opaque to the device (CFG-4), so they
  can become hashes (CFG-7). `"0"` means none.
- **A domain's settings sit under `settings`,** so the envelope is the
  same for every domain and the cloud's code can handle it generically.
- **The serial number may not contain `/`, `+`, `#` or spaces,** because it
  is a topic level.
- **The cloud's time** has exactly one form, `YYYY-MM-DDThh:mm:ssZ`, so
  the device's parser stays small.

**The application's own messages** are not in this document. An
application describes them in its own AsyncAPI document, with the same
layout and conventions, and its own `app` section and domains.

**Checking.** `api/check_api.py` checks, in all three documents, that every
schema is valid, every example passes its schema, every reference
resolves, and every channel's parameters are declared; with `--asyncapi-schema`, it also validates the
document against AsyncAPI's own JSON Schema for 3.0.0. All pass today.
CI, set up in step 1 of section 10, runs it, and AsyncAPI's own CLI
(`asyncapi validate`, which also renders HTML documentation) beside it.

## 8. Sequences

### 8.1 Start, register and configure

With the reconciled model, the default; the simple model's exchange is in
[config-simple.md](config-simple.md), and the reconciled one in full in
[config-reconciliation.md](config-reconciliation.md).

```mermaid
sequenceDiagram
    participant App as Application
    participant Rcn as Reconciliation module
    participant Reg as Registration module
    participant Core as Core
    participant Srv as MQTT server
    participant Cloud as Cloud handler
    App->>Core: iotc_init()
    App->>Rcn: iotc_recon_init(): attach, read the kept state
    App->>Reg: iotc_reg_init(iotc_recon_model()): attach, close the gate
    App->>Core: iotc_connect()
    Core->>Srv: TCP, TLS with the IDevID, CONNECT
    Srv-->>Core: CONNACK
    Core->>Reg: on_connected()
    Reg->>Core: iotc_subscribe(c2d/{serial}/register/ack)
    Core->>Rcn: on_connected()
    Rcn->>Core: iotc_subscribe(c2d/{serial}/cfg/#)
    Core->>Srv: SUBSCRIBE
    Srv-->>Core: SUBACK
    Reg->>Core: iotc_module_publish(d2c/{serial}/register)
    Core->>Srv: PUBLISH, QoS 0
    Srv->>Cloud: registration, with the model's limits
    Cloud->>Srv: register/ack: stored
    Srv->>Core: PUBLISH
    Core->>Reg: on_message()
    Reg->>Core: iotc_module_gate(open)
    Reg->>App: IOTC_REG_EV_REGISTERED
    Rcn->>Core: iotc_module_publish(d2c/{serial}/cfg/state): the full report
    Cloud->>Srv: cfg/state/ack, then cfg/change for a domain behind
    Srv->>Core: PUBLISH
    Core->>Rcn: on_message()
    Rcn->>App: the domain's check, then apply
    Rcn->>Core: iotc_module_publish(d2c/{serial}/cfg/state): the new state
```

### 8.2 A publish from another task, before and after registration

```mermaid
sequenceDiagram
    participant T as Sensor task
    participant Q as Command queue
    participant Core as Core, in the loop
    T->>Core: iotc_publish()
    Core-->>T: IOTC_E_GATED, at once
    Note over Core: registration acknowledged: the gate opens
    T->>Q: iotc_publish(): checked, queued, pal_wake()
    Q-->>T: IOTC_OK, id
    Core->>Q: next step: take the command
    Core->>Core: PUBLISH, QoS 1
    Note over Core: PUBACK
    Core->>T: IOTC_EV_PUBLISHED(id, acknowledged), in the loop
```

### 8.3 A refused operation

```mermaid
sequenceDiagram
    participant App as Application
    participant Core as Core
    participant Srv as MQTT server
    App->>Core: iotc_subscribe(d2c/other/#)
    Core->>Srv: SUBSCRIBE
    Srv-->>Core: SUBACK 0x87, or DISCONNECT (AWS)
    Core->>App: IOTC_EV_REFUSED(subscribe, 0x87)
    Note over Core: if disconnected: the refused delay,<br/>not the normal backoff (CONN-9)
```

## 9. Testing

Each layer is tested at the cheapest level that can show it works, and
each contract from section 1 is checked from both sides.

```mermaid
flowchart LR
    subgraph Host["Unit tests on the host: fast, every commit"]
        U1["Core, with a fake PAL<br/>and a fake transport"]
        U2["JSON writer and reader"]
        U3["Registration module,<br/>with a fake client"]
    end
    subgraph Contract["Contract tests"]
        C1["api/check_api.py"]
        C2["The schemas' examples<br/>as C test vectors"]
    end
    subgraph System["System tests: tiny-test-harness"]
        S1["Linux build, SoftHSM2,<br/>Mosquitto with ACLs"]
        S2["FreeRTOS build in QEMU"]
    end
    C2 --> U2
    C2 --> U3
    C1 --> S1
```

- **Unit tests** (TEST-1). The core is deterministic (EVT-7): a fake PAL
  with a fake clock and a scripted transport replays any sequence of bytes
  and times. The registration module is tested against a fake client that
  implements `iotc.h` and `iotc_module.h` and records calls, so no MQTT is
  needed to test it.
- **One set of examples, both sides.** The schemas' examples are generated
  into test vectors for the C unit tests: the device's parser must accept
  each example the cloud may send, and what the device writes must
  validate against the schema. A change to the contract shows up in both
  test suites at once.
- **System tests** (TEST-2):
  - **Server:** Mosquitto with the ACL patterns from the AsyncAPI document's
    `test-broker`.
  - **Devices:** tokens set up as a factory leaves them, with
    `SoftToken.provision_idevid()` (harness 0.4.0).
  - **Cloud:** a pytest fixture that acts as the cloud handler. It
    validates every message the device sends with
    `check_api.payload_validator()`, and validates its own replies too, so
    the tests can't drift from the contract.
  - **Cases:** client-plan.md, section 8.
- **Log events** (LOG-2) are the tests' view of the client's state, so a
  system test asserts on events, not on timing.

## 10. Implementation order

Each step ends with its tests green, and each builds on the one before:

1. ~~**Skeleton:**~~ done on 2026-12-08: CMake with GCC and Clang
   presets (CODE-3), the headers in this document and the PAL's, the fake
   PAL, Unity, and `scripts/check.sh` with every check: the contract, the
   AsyncAPI CLI, both compilers at `-Werror`, the unit tests, cppcheck and
   clang-tidy (CODE-1, D-17).
2. ~~**JSON:**~~ done on 2026-12-08: the writer and the reader on
   coreJSON 3.3.1, with unit tests, and the AsyncAPI document's examples
   generated into C test vectors (`api/gen_test_vectors.py`): the device
   writes each message it sends byte for byte as the example, and reads
   each one it receives. About 4.5 KB of code (section 6).
3. ~~**Core:**~~ done: the state machine, session and command queue,
   the module interface and the gate (section 12).
4. ~~**TLS and identity:**~~ done, with ID-12 at `iotc_init()`
   (section 13).
5. ~~**Linux PAL and the reference application,**~~ done, with the first
   system tests (section 14).
6. ~~**Registration module,**~~ done, with the configuration and the
   cloud handler fixture (section 15); the security tests after it
   (section 16).
7. ~~**FreeRTOS PAL in QEMU**~~ done (section 17).
8. ~~**The forwarding module**~~ done (section 18).
9. ~~**Configuration kept across a restart**~~ done (section 19).
10. ~~**MQTT 5 properties,** and the forwarder passing them on~~ done
    (section 20).
11. ~~**The forwarder's tests,** and a coverage step~~ done (section 21).
12. ~~**Capabilities off until the cloud enables them**~~ done
    (section 22).
13. ~~**The configuration reconciliation module**~~ done (section 23).
14. ~~**Storage on FreeRTOS**~~ done (section 24).
15. ~~**The reconciled model as the default**~~ done (section 25), and
    the test gaps after 0.2.0 closed (section 26).
16. ~~**A second broker, EMQX**~~ done (section 27).
17. ~~**A refusal backs off for longer**~~ done: cloud-interop,
    question 11, option C (section 28).
18. ~~**The registration as checkpoint**~~ done: option A (section 29).
19. ~~**The `mqtt` domain falls back**~~ done (section 30).
20. ~~**No message before the checkpoint**~~ done: option B (section 31).
21. ~~**Limited until released**~~ done: option D (section 32).

22. ~~**What a server can make the `mqtt` domain take back**~~ done
    (section 33).
23. **Sensors, a button and an LED in the reference application:** done,
    simulated (section 34). The boards' own wait for the boards.
24. ~~**A planned restart**~~ done (section 35).
25. ~~**The Linux device, emulated**~~ done (section 36). Its TPM is
    section 45.
26. ~~**A start with storage that takes no writes**~~ done (section 37).
27. ~~**A signed update on Linux**~~ done (section 38). The Raspberry Pi's
    boot loader waits for the bench.
28. ~~**A system monitor**~~ done (section 39).
29. ~~**A signed update on FreeRTOS**~~ done, for QEMU's board
    (section 40).
30. **The Nucleo's part of the signed update:** designed, and built as far
    as QEMU can show it (section 41). The rest waits for the boards.
31. **Release 0.5.0:** done (section 42).
32. **Release 0.6.0:** done (section 43).
33. **Less flash:** connecting without `MQTT_Connect()`, and link-time
    optimisation as an option (section 44).
34. ~~**The emulated Linux device's TPM**~~ done (section 45).
35. ~~**The Linux client on arm64**~~ done (section 46).
36. ~~**The missing counters**~~ for the health report: done (section 47).
37. ~~**The health report's module**~~ and its `health` domain: done (section 48).
38. ~~**Old messages wait for the registration**~~ done (section 53).
39. ~~**A limit on what the application publishes**~~ done (section 54).

Each step is planned, and recorded as built, in its own section; the
list above is the index. A new step is added here when it is planned.

### 10.1 Open work

The one list of what is left to do, last checked on 2026-12-29. Each line
says what waits, and the details stay where the last column points. The
order within a table isn't a priority: the owner decides that.

**Keep it current:** the pull request that finishes, starts or postpones
something here changes its line too, and a new idea gets a line when it
comes up.

**Can start now**

| Item | What it gives | Details |
|---|---|---|
| The CAs in the signed image, in lean-iot-cloud-demo: its releases name them, and its page shows which devices still trust a CA that was dropped. Once the demo runs release 0.12.0 | A stolen CA can be removed from afar, and one sees from whom | Section 67 |
| Other ways to save memory | Listed with what each saves and costs | [memory.md](memory.md), section 3 |

**Waits for the boards**

| Item | Details |
|---|---|
| The Nucleo's board port, with its flash driver, Ethernet and memory areas | [architecture.md](architecture.md), 10.3 and 10.4 |
| The signed update's protections on the Nucleo: hidden pages, write protection, the jump, the watchdog (41b) | 41.8, 41.11 |
| Closing a chip in production, by hand on a second Nucleo (41c) | 41.5, 41.8 |
| The limits of the Pi's TPM: how many power cuts lock it, before and after its setup | 45.3 |
| The firmware tests whose flash is a host file (`host-flash`), on the board's own flash where that shows something new | [architecture.md](architecture.md), 10.3 |
| Whether the bench's tests run in the container, which has no USB device, probe-rs or uhubctl yet | [architecture.md](architecture.md), 10.3 |
| The Raspberry Pi bench and its runner; RAUC with the Pi's boot loader | [architecture.md](architecture.md), 10.3; 38.9 |
| The boards' sensors, button and LED (34c) | 34.7 |
| Numbers or checksums on log lines | [Issue #47](https://github.com/mmikki/lean-c-iot-client/issues/47) |
| Timings and tests on hardware: EVT-4, PERF-1, TEST-3; a secure element: ID-11 | [requirements.md](requirements.md) |

**Waits for the owner**

| Item | What is needed | Details |
|---|---|---|
| AWS IoT Core, milestone 3: ID-6, CLOUD-5, TLS-9, and the limits its profile assumes | A test account with JITR | [architecture.md](architecture.md), 10.2; [cloud-interop.md](cloud-interop.md), question 8 |
| The health report's pilot with real modems. The report itself is released in 0.7.0 (sections 47 to 50), its modem part tried with a simulated modem only | Modems and SIM cards, and places with a bad signal | [health-report.md](health-report.md), section 9 |

**Waits for others**

| Item | Details |
|---|---|
| Answers on UP-1, UP-3, UP-6, UP-10 and UP-20 (coreMQTT), UP-4 (corePKCS11), UP-7 (c-ares), UP-8 (TF-PSA-Crypto), UP-11, UP-12 and UP-18 (FreeRTOS-Plus-TCP), UP-16 (Mbed TLS, by email) and UP-17 (MCUboot). UP-3, UP-6, UP-10, UP-11, UP-12 and UP-15 have fixes by others, none merged by 2026-12-28 | [upstream-issues.md](upstream-issues.md) |
| CLOUD-3, Azure IoT Hub: its MQTT 5 profile generally available | [cloud-interop.md](cloud-interop.md), question 9 |
| Small TLS records with TLS 1.3 (TLS-9): Mbed TLS refuses the server's answer, reported on 2026-12-24. A fix by someone else is open | [upstream-issues.md](upstream-issues.md), UP-19 |
| TLS-10, session resumption: a cloud that supports it, and reconnect times from hardware | [requirements.md](requirements.md) |

**Known limits, and ideas not yet agreed**

| Item | Details |
|---|---|
| Refused `mqtt` settings can't be taken back while storage is full | 37.6 |
| Large Linux devices that forward many topics: one publish limit for all of them needs great care from the integrator. Limits or priorities for each rule may be needed | 54.5 |
| A site behind one Linux device: a simple reference of the gateway, in lean-iot-cloud-demo. The relay is done (section 57), the contract is drafted (sections 58 and 63), and the site runs without its store | [site-gateway.md](site-gateway.md), section 13 |
| Changing the server's names while the client runs, or from the cloud, with a trial and a way back | 56.3; [site-gateway.md](site-gateway.md), section 6.2 |
| Signed commands in two steps, first in the reference firmware | [site-gateway.md](site-gateway.md), section 7 |
| Several pairs of namespaces in the forwarder | [site-connectivity.md](site-connectivity.md), 4.1 |
| A held device's health report waits while as many old messages wait as the server's Receive Maximum allows | 53.3 |
| Local edits have no licence verifier in the reference applications, which refuse every one | `app/ref_recon.c` |
| The reconciled model's default limits | [config-reconciliation.md](config-reconciliation.md), section 4 |
| Whether the forwarder adds a summary of its own to the health report | [Issue #14](https://github.com/mmikki/lean-c-iot-client/issues/14); [architecture.md](architecture.md), 11.8 |
| The reconciled configuration wakes the device each 10 s while it is connected (`resend_ms`), also when nothing waits for the cloud's acknowledgement. It then sends nothing, but a device on a battery pays for it. Without that timer it is once a minute, the core's longest wait, which a watchdog needs. Measured in a unit test on 2026-12-31: 169 wake-ups in 28 minutes, and 28 without it | Idea: the timer only while something waits; `on_step()` in `src/recon/recon.c` |
| A lower bound for the Server Keep Alive a server may impose | Idea |
| Mosquitto and EMQX count QoS 1 messages over the device's Maximum Packet Size as under way, though they discard them, and then stop sending. To be reported to both, once it is tried without this client | [cloud-interop.md](cloud-interop.md), section 2 |
| Setting the clock from the registration's answer | Idea |
| Letting the integrator choose the protocol's name on port 443 (ALPN, CONN-7). Only the AWS profile has one. With the generic profile, a load balancer that shares the port with a website can tell the devices only by the server's name (SNI), which the client always sends | Idea, for when somebody needs it |
| Skipping CI's long jobs for a pull request that changes only documents | Idea; it changes what the gate checks |
| PAL-5, a third platform, and ID-8, a second identity | When there is a need: [requirements.md](requirements.md) |

**The other projects keep their own:** tiny-test-harness in its
[roadmap](https://github.com/mmikki/tiny-test-harness/blob/main/docs/maintaining.md)
and issues, tls-handshake-lab in the statuses of its
[requirements](https://github.com/mmikki/tls-handshake-lab/blob/main/docs/requirements.md),
lean-iot-gateway in the tables of its
[compatibility.md](https://github.com/mmikki/lean-iot-gateway/blob/main/docs/compatibility.md),
and lean-iot-cloud-demo in the lines "Not done" of its
[duties.md](https://github.com/mmikki/lean-iot-cloud-demo/blob/main/docs/duties.md).

## 11. Decisions

The owner accepted these on 2026-12-08:

1. **The contracts in section 1,** with AsyncAPI 3.0 and JSON Schema
   draft-07 for the device–cloud interface, and the rule that a contract
   changes first (architecture, D-17).
2. **One event callback** (section 4.4).
3. **The module interface and its gate** (section 4.5), as the one way
   optional modules hook into the client (architecture, D-18).
4. **Subscriptions as structs the application keeps** (section 4.3).
5. **The schemas' choices** listed in section 7: string versions,
   `settings`, the serial number's characters, the time's form.
6. **Unity** (ThrowTheSwitch, MIT) as the unit test framework, pinned like
   the other dependencies (CODE-3).

## 12. Step 3: the core

Planned on 2026-12-08, with the owner's decisions below.

**Scope:** everything in `iotc.h` and `iotc_module.h`, and the generic and
AWS IoT Core profiles, unit tested on the host. Not TLS or PKCS#11 (step
4), the Linux PAL (step 5) or registration (step 6).

**An internal transport interface,** `src/core/transport.h`: connect and
poll it, one handshake step, coreMQTT's send, writev and recv, flush, room
in the send queue, data held, shutdown, close and the last error. The TLS
transport (step 4) implements it from the spike's; a **plain transport**
over the PAL's socket implements it for tests only. TLS-4 forbids a release
build without certificate checks, so the build links the plain transport
only into tests. Unit tests script a broker's bytes on the fake PAL's
socket, built by a **fake broker** helper with coreMQTT's own serializer.

| File | What | From |
|---|---|---|
| `src/core/client.c` | `iotc_t`, `iotc_init()`, `iotc_step()`, deadlines, stats | the spike's `client.c` |
| `src/core/conn.c` | the connection state machine, backoff, the refused delay | the spike |
| `src/core/mqtt_conn.c` | CONNECT and CONNACK as steps (D-14) | PoC-2 |
| `src/core/session.c` | subscriptions, QoS 1 slots, resend and resubscribe | the spike, generalized |
| `src/core/queue.c` | the command queue and the gate | new |
| `src/core/events.c` | events to the application and modules, log events | new |
| `src/core/transport.h`, `transport_plain.c` | the transport interface; the test transport | new |
| `src/profiles/` | topic and client ID limits (MQTT-10, CLOUD-2) | new |
| `docs/log-events.md` | the log contract (LOG-2) | new |

**Sub-steps,** one commit each, every check passing:
- **3a. Connecting:** coreMQTT 5.0.2 and backoffAlgorithm 1.4.2; the
  transport interface, plain transport and fake broker; the state machine
  from idle to connected, with every state's time limit and CONNACK
  refusals; `IOTC_EV_STATE` and `IOTC_EV_CONNECTED`. **Done** on 2026-12-08:
  - 24 unit tests in `tests/unit/test_connect.c`, and every check passes.
  - **Added to the API:** `iotc_wait_for()`. The loop's `pal_wait()` needs
    to know whether to wait for the socket to be readable or writable, and
    only the core knows.
  - **The fake broker** writes the broker's packets byte by byte from the
    MQTT 5 specification: coreMQTT has serializers for a client's packets
    only.
  - **Until step 4:** `client_id` must be given; NULL will mean the
    IDevID's serialNumber.
  - **Until 3b:** `iotc_connect()` sets a flag under the PAL's lock, which
    the command queue replaces.
  - **Size** on a Cortex-M4, linked with unused functions dropped: the
    core 4.1 KB, of which 1.3 KB is log text (LOG-3 can remove it);
    coreMQTT 7.7 KB so far, as only connecting is used yet (the spike,
    with publish and subscribe: 13.4 KB); backoffAlgorithm 70 bytes.
- **3b. Messages:** the command queue, failing at once when full;
  publishing at QoS 0 and 1 with result events; subscribing and
  unsubscribing; keep-alive; messages too large dropped and reported
  (MQTT-8); packets per step bounded (EVT-3). **Done** on 2026-12-08:
  - 32 unit tests in `tests/unit/test_session.c`, and every check passes.
  - **Reads are bounded by the room to send.** One `MQTT_ProcessLoop()`
    handles every packet it reads, and answers each QoS 1 PUBLISH with a
    PUBACK. coreMQTT's recv reads at most twice the free send room, so
    the PUBACKs always fit (`src/core/core.h`).
  - **Too large messages:** coreMQTT 5.0.2 ends the connection on a packet
    larger than its buffer. The core drops the packet itself, reports
    `IOTC_EV_DROPPED`, and stays connected.
  - **Keep-alive** (decided by the owner on 2026-12-08): coreMQTT pings
    after 30 s without sending or receiving, whatever the keep-alive says,
    because `PACKET_TX_TIMEOUT_MS` and `PACKET_RX_TIMEOUT_MS` are fixed at
    build time. They are set to the keep-alive's maximum, so coreMQTT pings
    when nothing was sent for `keep_alive_s`. The core adds the other rule
    with the keep-alive known at run time: it pings when nothing was
    received for `keep_alive_s`. A device that only publishes QoS 0 then
    finds a connection that died silently within the keep-alive and
    PINGRESP's 5 s, and a device talking both ways never pings.
  - **UP-9:** after a reconnect, coreMQTT may send a needless PINGREQ at
    once; the core works around it (docs/upstream-issues.md).
  - **Acknowledgements' time limit:** `IOTC_ACK_TIMEOUT_MS`, 30 s. A missing
    PUBACK, SUBACK or UNSUBACK ends the connection (CONN-4).
  - **Until 3c:** publishing, subscribing and unsubscribing need a
    connection (`IOTC_E_STATE`), and a lost connection fails whatever is in
    flight or queued.
  - **Size** on a Cortex-M4: the core 7.7 KB (6.2 KB code, 1.5 KB constant
    data, most of it log text), coreMQTT 15.2 KB with publish, subscribe and
    unsubscribe used, backoffAlgorithm 70 bytes: 22.9 KB. With the spike's
    PAL, 1.9 KB, that is 24.8 KB, over MEM-2's 24 KiB by about 0.2 KB,
    before 3c and 3d. The plan's next measure is to remove log text at build
    time (LOG-3), in 3d. `iotc_t` is 4.0 KB of RAM, of which 2 KB is the
    send queue and 1 KB the receive buffer.

- **3c. Losing and resuming:** backoff with jitter, reset only after a
  stable connection; QoS 1 resent on a resumed session; subscribing again
  after a lost one; refusals and the refused delay (CONN-9);
  `iotc_disconnect()`; the server's DISCONNECT and reason strings (MQTT-1).
  **Done** on 2026-12-08:
  - 28 unit tests in `tests/unit/test_resume.c`, and every check passes.
    The tests share a connected client fixture, `tests/unit/fixture.c`.
  - **Every end goes one way:** a failure, the server's DISCONNECT and
    `iotc_disconnect()` all close, tell the session, emit
    `IOTC_EV_DISCONNECTED` with the reason, the server's reason code and
    string, and `retry_in_ms`, and log `conn.failed` or `conn.closed`.
  - **Refusals** (CONN-9): a refused CONNACK, the server's DISCONNECT, or a
    refused PUBACK, SUBACK or UNSUBACK sets the refused delay for the next
    reconnect, if it comes within `stable_ms` of the refusal. Refused
    operations emit `IOTC_EV_REFUSED`; the connection stays up, as the
    server decides. Codes where retrying soon may help (0x80, 0x88, 0x89,
    0x8B, 0x8D, 0x9C, 0x9D) take the normal backoff.
  - **Backoff:** full jitter between 0 and a doubling limit; it starts
    again after a connection lasted `stable_ms`, and after
    `iotc_disconnect()`.
  - **Persistent sessions:** QoS 1 publishes are kept over a loss. With
    the session resumed, those the server hasn't acknowledged go again
    with DUP and their packet IDs, as coreMQTT's records say; the rest,
    and all of them on a new session, are published again as new: at least
    once (MQTT-5). They go in the order they were first sent in, as MQTT
    asks (MQTT-4.6.0-1), and a new QoS 1 publish waits until they have
    gone. Subscriptions are made again when the server has no
    session (MQTT-6), as places for SUBACKs allow; one the server refuses,
    or too large for the new server's Maximum Packet Size, is reported
    and forgotten. A clean session fails what was in flight.
  - **Unanswered at a loss:** a SUBSCRIBE fails and is forgotten. An
    UNSUBSCRIBE is done if the session was clean; with a persistent
    session the server may still hold the subscription, so it fails and
    the subscription stays.
  - **`iotc_disconnect()`** sends DISCONNECT and closes within
    `IOTC_DISCONNECT_TIMEOUT_MS`, 1 s, then stays idle until
    `iotc_connect()`. During a connection attempt or the backoff, it stops
    at once.
  - **Size** on a Cortex-M4: the core 9.5 KB, coreMQTT 15.2 KB,
    backoffAlgorithm 70 bytes: 24.7 KB. With the spike's PAL, 1.9 KB, that
    is 26.6 KB, over MEM-2's 24 KiB by 2.0 KB. 3c added 1.8 KB, most of it
    in the connection's end and the session's resume. The measures in
    order are below; LOG-3 is next, in 3d.
- **3d. Modules and profiles,** in two commits:
  - **3d-1. The log contract:** log events as numbers, and the build-time
    log level (LOG-3). **Done** on 2026-12-08:
    - **Decided by the owner on 2026-12-08:** the client logs numbers only:
      event IDs, field keys, and values that name something. MEM-2 is
      measured with every event. Reading a device's compact log needs the
      decoder: a tooling cost, accepted.
    - **One list,** `pal/include/iotc_log_ids.h`, gives the numbers their
      names. The Linux PAL links the names (`iotc_log_names.c`); a UART PAL
      writes the compact record (`iotc_log_compact.c`), which
      `scripts/log_decode.py` turns into the same JSON lines. The core has
      no log text in any build, so there is only one to test.
    - **`IOTC_LOG_LEVEL`** leaves out the events above it, with the code
      that builds their fields. `scripts/check.sh` compiles the core at
      every level, and runs the decoder on `tests/log/`.
    - **`log.contract`**, the first event, gives the contract's version, so
      the decoder can warn when its table differs.
    - **A failure's detail** is now a vocabulary; coreMQTT's failures are
      `mqtt`, with its status in a field of its own.
    - **Fixed on the way:** a missing SUBACK for a subscription made again
      was logged as `unsuback_timeout`; `IOTC_EV_STATE` and
      `IOTC_EV_CONNECTED` carried uninitialised bytes, which broke the
      determinism test (EVT-7) once the stack changed.
    - 6 tests in `tests/unit/test_log.c` and 3 more in `test_resume.c`;
      every check passes.
    - **Size** on a Cortex-M4: the core 7.6 KB (was 9.5 KB), coreMQTT
      14.7 KB (was 15.2 KB: its status text is no longer linked),
      backoffAlgorithm 70 bytes, the compact writer 0.6 KB. With the
      spike's PAL, 1.9 KB, that is 25.0 KB, over MEM-2's 24 KiB by 0.4 KB;
      without the compact writer, 0.2 KB under.
  - **3d-2. Modules and profiles:** the module hooks and the gate; the
    profiles' topic checks. **Done** on 2026-12-08:
    - **Hooks:** modules see every event before the application, hear of
      a connection before `IOTC_EV_CONNECTED` and of its loss before
      `IOTC_EV_DISCONNECTED` (not of a failed attempt), and their
      deadlines join the loop's.
    - **The gate** counts the modules holding it, under the PAL's lock.
      `iotc_publish()` fails at once with `IOTC_E_GATED`; an application
      publish queued before the gate closed fails in its turn. A module's
      own publish goes at once, past the gate, or fails with
      `IOTC_E_FULL` for the module to try again; its result comes as
      `IOTC_EV_PUBLISHED`, which the application also sees, with an id it
      didn't get. `iotc_module_publish()` takes a `const iotc_module_t *`.
    - **Profiles** hold a topic's length and levels, the client ID's
      length, the keep-alive's range, the payload's size and the ALPN name
      for step 4. AWS IoT Core's are from its published quotas (read
      2026-12-08), as `src/profiles/aws_iot.c` lists: 256 bytes and 7
      slashes in a topic, a 128-byte client ID, 128 KB (taken as 128,000
      bytes) of payload. Its keep-alive is applied as AWS applies it:
      under 30 s becomes 30 s, 0 or over 1200 s becomes 1200 s, so the
      client pings as the server expects. Not checked: 50 subscriptions
      per connection, which an account can raise. Without a profile, the
      generic one applies MQTT's limits only.
    - 12 tests in `tests/unit/test_modules.c`, 6 in `test_profile.c`;
      every check passes.
    - **Size** on a Cortex-M4, with the AWS profile and every module call
      linked: the core 8.3 KB (modules 0.3 KB, profiles 0.1 KB), coreMQTT
      14.7 KB, backoffAlgorithm 70 bytes, the compact writer 0.6 KB. With
      the spike's PAL, 1.9 KB, that is 25.7 KB, over MEM-2's 24 KiB by
      1.1 KB. The AWS profile is 72 bytes, so making it an option, the
      plan's next measure, saves nothing worth having.
  - **A size pass after 3d** (2026-12-08):
    - **Log fields built in place,** in an array's initializer, not by a
      call each: the core 8.0 KB (was 8.3 KB). The total is 25.3 KB, over
      MEM-2 by 0.7 KB.
    - **A leaner compact writer** saved 29 bytes: not worth replacing a
      tested one.
    - **Link-time optimisation** (`-Os -flto`), measured for the owner's
      decision, with the size program's stand-in PAL built without it so
      its constant results can't remove code: the core, coreMQTT,
      backoffAlgorithm and the compact writer are 19.0 KB, against 23.4 KB
      without. With the spike's PAL, 20.9 KB: 3.6 KB within MEM-2.
    - **Decided by the owner on 2026-12-08:** the 0.7 KB over MEM-2 at
      `-Os` is accepted for now, and looked into again if it becomes a
      real problem. Link-time optimisation stays an option, not the
      measure.
- **3e. MQTT 3.1.1 and size:** the 3.1.1 build (MQTT-2) on coreMQTT 2.3.1,
  with the unit tests run for both; the code measured against MEM-2.
  **Done** on 2026-12-08:
    - **One core for both:** CMake's `IOTC_MQTT_V311` picks coreMQTT 2.3.1,
      fetched beside 5.0.2, and sets the macro. coreMQTT's calls that
      differ, by properties and the server's limits, are in
      `src/core/mqtt_api.h`; CONNECT and coreMQTT's callback have a version
      each. With 3.1.1 there are no properties: `session_expiry_s` isn't
      sent, and the server's limit is MQTT's own, 268,435,460 bytes, the
      number coreMQTT 5.0.2 gives when CONNACK sets none.
    - **Reason codes as MQTT 5's,** so events and logs read the same from
      either build: CONNACK's return codes 1 to 5 are 0x84, 0x85, 0x88,
      0x86 and 0x87, any other 0x80, and SUBACK's failure is 0x80.
      PUBACK and UNSUBACK carry none, and there is no server DISCONNECT
      and no Reason String.
    - **Two differences in coreMQTT 2.3.1's reading:**
        - It handles one packet a call, where 5.0.2 handles all it read,
          so the step goes on while coreMQTT's buffer holds bytes. The
          same rule holds for 5.0.2.
        - It drops a packet too large for its buffer itself, but in one
          call, and ends the connection if the rest hasn't arrived
          (R-2). The core's recv answers those reads at once, and the
          transport drops the bytes as they arrive, as with 5.0.2
          (MQTT-8).
    - **Tests:** the fake broker speaks 3.1.1 in that build. 136 unit
      tests run for MQTT 5 and 127 for 3.1.1: 10 check what only MQTT 5
      has (the server's limits, refused publishes, a server's DISCONNECT)
      and one what only 3.1.1 has (an unknown return code); a few others
      expect each version's own bytes or codes.
      `scripts/check.sh` runs the builds, the tests, every log level and
      the static analysis for both.
    - **Size** on a Cortex-M4 at `-Os`, as in 3d: the MQTT 5 build is
      unchanged, 25.3 KB with the spike's PAL. The 3.1.1 build: the core
      7.7 KB, coreMQTT 2.3.1 5.6 KB, backoffAlgorithm and the compact
      writer 0.7 KB; with the spike's PAL, 15.9 KB, 8.7 KB within MEM-2.
      With link-time optimisation, 14.6 KB.

**Tests** are named after the behaviour they check, and cover CONN-1 to
CONN-6 and CONN-9, MQTT-1 and MQTT-3 to MQTT-10, API-2 to API-5, EVT-3 and
EVT-6 to EVT-8, and REG-8's gate. One test runs a script twice and expects
byte-identical output and events (EVT-7); timing tests run again with the
clock just before its wrap.

**Size** is the risk: MEM-2's 24 KiB for the core, coreMQTT and PAL had
2.8 KB left after the spike (R-11). It is measured at every sub-step. If it
doesn't fit, in order: the linker's dropping of unused coreMQTT functions,
log text removed at build time (LOG-3), the AWS profile as an option; then
back to the owner with the numbers.

**Decided by the owner on 2026-12-08:**
1. `iotc.h` includes a private header with the complete `iotc_t`, so the
   application can allocate it; applications get coreMQTT's headers on
   their include path, which CMake adds.
2. One client per loop task: coreMQTT's time function has no context, so
   the core passes each step's time through one static variable. The
   limit is documented.
3. The MQTT 3.1.1 build comes in step 3 (3e), so the API doesn't come to
   depend on MQTT 5.
4. The log contract starts now, in `docs/log-events.md`, because the
   system tests (step 5) assert on its events.

## 13. Step 4: TLS and identity

Planned on 2026-12-08, with the owner's decisions at the end.

**Scope:** the TLS transport and the identity, from the spike's
`transport.c`, `identity.c` and `p11.c` and PoC-1's PSA driver, as
architecture sections 5 and 6 describe them. `iotc_init()` opens the
identity and checks it (ID-12); a NULL `client_id` becomes the IDevID's
serialNumber (ID-10). Not the Linux PAL or the reference application
(step 5), and nothing that needs AWS IoT Core (spike milestone 3,
postponed): smaller records (TLS-9, R-3) and an RSA server chain (R-14).

| File | What | From |
|---|---|---|
| `src/tls/transport_tls.c` | `transport.h` on Mbed TLS over the PAL's socket: the handshake in steps, SNI, ALPN, the time policy | the spike's `transport.c` |
| `src/tls/config/` | Mbed TLS's and TF-PSA-Crypto's settings: D-15's `trim`, and a fixed pool (MEM-3) | the spike's `config/trim` |
| `src/identity/identity.c` | open the token, read and check the certificates, build the TLS configuration | the spike's `identity.c` |
| `src/identity/p11.c` | PKCS#11: a read-only session, find by label, `C_Sign` | the spike's `p11.c` |
| `src/identity/iotc_p11_driver.c` | the PSA opaque driver over `p11.c` (D-5) | PoC-1 |
| `patches/` | TF-PSA-Crypto's dispatch patch (UP-5), applied by `scripts/fetch.sh` | PoC-1 |

**Sub-steps,** one commit each, every check passing:
- **4a. Mbed TLS in the build:** Mbed TLS 4.1.2 with TF-PSA-Crypto,
  fetched and patched like the other libraries, built with `src/tls/config`.
  The container gains SoftHSM2, OpenSC's `pkcs11-tool`, OpenSSL for the
  test PKI, and Python's Jinja2 for the driver wrappers. **Done** on
  2026-12-08:
    - **Two configurations:** `trim`, the spike's, the default (D-15),
      with Mbed TLS's memory from a fixed pool (MEM-3); and `test`, the
      default with a TLS server, which a build with the unit tests takes.
      The preset `release` builds the core and Mbed TLS with `trim`, and
      `scripts/check.sh` builds it too.
    - **The built-in key setting** (`MBEDTLS_PSA_CRYPTO_BUILTIN_KEYS`)
      comes in 4b with the driver, which provides the function it needs.
    - 4 tests in `tests/unit/test_tls_config.c`: the version, the records'
      sizes, the two cipher suites, and PSA starting on the pool.
    - cppcheck reads a copy of the compile database without Mbed TLS,
      whose generated files are in the build directory.
- **4b. The identity:** open the token read-only, log in if it needs a PIN
  (Q-9), find the key and certificates by label (ID-9), and check at
  `iotc_init()` what architecture section 6.3 lists: a supported key type
  (ID-5), the key matching the certificate, the 802.1AR fields (ID-7), and
  the Certificate message fitting the send buffer (ID-12). Each failure is
  `IOTC_E_IDENTITY`, with a log event that names it. The client ID from the
  subject's serialNumber, checked against the profile (ID-10, MQTT-10).
  Tests on SoftHSM2 tokens made for each test, as a factory leaves them.
  **Done** on 2026-12-08:
    - **The PAL** gained `pal_pkcs11()` (decision 1). The fake PAL loads
      the library with `dlopen()`, as the Linux PAL will.
    - **Inside:** `src/core/identity.h` is the core's view,
      `iotc_identity_open()`. The core's own tests link a fake identity, as
      they link the plain transport; `src/identity/identity.c` is the real
      one. One identity per program, in statics: opening again closes the
      one before, so `iotc_init()` called again holds no more of the pool.
    - **The order:** the token, then the Certificate message's size against
      `MBEDTLS_SSL_OUT_CONTENT_LEN` (TLS 1.3: 8 bytes, and 5 per
      certificate), PSA, the certificates, the key type, the key against the
      certificate (the token signs a random hash, verified with the IDevID's
      public key), the serialNumber, the client ID. Each failure is
      `identity.failed` with the check's name (`docs/log-events.md`); success
      is `identity.opened`.
    - **The serialNumber is always required,** with a client ID of the
      application's own too: the registry's topics name it (REG-2). It is
      1 to 64 of `A-Z a-z 0-9 . _ : -`, so a topic level as it is.
      `iotc_serial()` gives it.
    - **The token's layout** is tiny-test-harness's `provision_idevid()`:
      the key and the IDevID share the label and `CKA_ID`; the CA
      certificates are `<key>-ca`, `<key>-ca-2` and on, up to
      `IOTC_ID_CA_MAX` (3); the root isn't stored.
    - **A P-384 IDevID** in a build without P-384 fails as `key_type`,
      not `parse`: Mbed TLS refuses its key while parsing it.
    - **The pool** (`src/tls/pool.c`, `IOTC_TLS_POOL`, 40 KiB; 38 KiB since 7e) starts once,
      before the identity; the test build's is 128 KiB, for the TLS server
      in 4c.
    - 17 tests in `tests/unit/test_identity.c`, on 9 SoftHSM2 tokens that
      `tests/identity/make_tokens.py` makes before the tests (a ctest
      fixture): as a factory leaves them, with two CAs or none, and one
      each with a P-384 key, another key's IDevID, no serialNumber, one
      with a `/`, and certificates that fit the send buffer exactly and by
      one byte too many.
    - The log contract gained the module `identity`, its two events, four
      keys and a vocabulary, under a new rule: these may be added within a
      version, under new numbers (`docs/log-events.md`, Rules).
- **4c. The TLS transport:** the handshake one Mbed TLS state a step
  (EVT-4) with its 10 s limit; records Mbed TLS holds (`rx_pending`); the
  send queue as now; SNI (TLS-5); the profile's ALPN on port 443 (CONN-7);
  TLS 1.2 and 1.3 (TLS-2, TLS-3); several trust anchors (TLS-7); the time
  policy, the build time as the earliest time until the PAL knows the time
  (TLS-8); `IOTC_REASON_TLS`, `TLS_VERIFY` and `TLS_ALERT` with Mbed TLS's
  code, and a fatal alert while waiting for CONNACK reported as a refused
  certificate (spike, finding 2). The plain transport stays, for the core's
  unit tests only. **Done** on 2026-12-08:
    - **`src/tls/transport_tls.c`**, the library `iotc_tls`, which a
      product links with the core; the release preset builds it with
      `trim`. Mbed TLS's context and configuration are static, like the
      identity's: one TLS connection per program. `iotc_init()` builds
      them after the identity, and each connection resets the context.
      Closing the identity frees them first, as their keys are PSA's.
    - **`transport.h`** changed: `iotc_transport_init()` takes the
      configuration and returns `IOTC_E_ARG` without a trust anchor that
      parses (TLS-4); `iotc_transport_reason()` tells `TLS_VERIFY`,
      `TLS_ALERT`, other TLS failures and the socket's apart. A fatal
      alert reported while connected or waiting for CONNACK is
      `TLS_ALERT`, not `lost`. Since 2026-12-24 it also tells
      `TLS_MEMORY`, the pool running out, which Mbed TLS hides while it
      checks a certificate: `src/tls/pool_watch.c` watches the allocator.
    - **Time** (TLS-8): `MBEDTLS_PLATFORM_TIME_ALT`, with the PAL's wall
      clock, or the build time (`SOURCE_DATE_EPOCH`, or when CMake runs)
      while it has none or one earlier than the build. With the build time,
      a certificate not valid yet is accepted: only expiry can be known.
    - **ALPN** only on port 443 (CONN-7). The anchors are parsed in place,
      not copied: the application keeps them, as `iotc.h` says.
    - 21 tests in `tests/unit/test_tls.c` against a server in the same
      process (`tests/unit/tls_server.c`) on the fake socket, with the "ok"
      token: TLS 1.3 and 1.2, the IDevID's chain, SNI, one byte at a time,
      the time limit, another name, another root, two anchors, none, the
      four time cases, ALPN on 443 and 8883, a refused IDevID with each
      version, a publish, close_notify, and a second connection.
      `make_tokens.py` makes the server's certificates.
    - **Found:** Mbed TLS 4.1.2's TLS 1.3 server sends the alert that
      refuses a client's certificate under its handshake keys, after its
      Finished, so the client reads a bad MAC, not the alert. The test
      server refuses after the handshake instead, as AWS IoT Core does
      (spike, finding 2). A candidate for the upstream list, unreported.
    - **For step 5, on FreeRTOS:** PSA's entropy and `mbedtls_ms_time()`
      come from the platform there; on Linux Mbed TLS's own are used.
- **4d. Size:** MEM-2 and the whole client measured on a Cortex-M4.
  **Measured** on 2026-12-08, for the owner's decision (decision 3):
    - **How:** `scripts/size.sh` builds `tests/size` with GCC 14.2 for a
      Cortex-M4 at `-Os`, in the spike's container, which has the
      compiler: the root project as a device builds it, Mbed TLS with
      `trim` and a device's entropy and millisecond clock
      (`tests/size/config/tls13`), or without TLS 1.3, MEM-2's
      configuration (`tls12`). The PAL is stubs; the spike's FreeRTOS PAL,
      about 1.9 KB, is added by hand, as before. The AWS profile, a module,
      publish, subscribe and the compact log writer are used.
    - **Bytes of flash, TLS 1.2:** the core 8,073; the TLS transport,
      identity and pool 2,203; the token bridge 1,479; the compact writer
      626; coreMQTT 14,728; backoffAlgorithm 70: **27,179**. With the PAL,
      **about 29,100, over MEM-2's 24 KiB by about 4.5 KB** (estimated
      28.5). Mbed TLS 62,079: **everything about 91,200, 7.1 KB within 96
      KiB.**
    - **With TLS 1.3 too:** Mbed TLS 73,821, everything **about 102,900,
      4.6 KB over 96 KiB** (estimated 102), reported beside MEM-2.
    - **Link-time optimisation** of our code (Mbed TLS as it is) saves
      6.0 KB: ours about 21,100, with the PAL about 23,000, 1.5 KB within
      MEM-2.
    - **RAM, static:** the client's `iotc_t` 4,545, Mbed TLS's pool 40,960
      (`IOTC_TLS_POOL`; MEM-1's budget has 35 KiB for it, from the spike's
      measured peak), and 0.9 KB more. The pool is sized from a measured
      peak in step 5, on the device (R-15).
    - **The build** gained what a device needs: `iotc`, one archive of the
      core, the TLS transport and the identity, which call each other, for
      products (the release preset builds it); TF-PSA-Crypto linking the
      PSA driver it calls, in place of a whole-archive link, which CMake
      has no way to do for a bare-metal toolchain; and
      `IOTC_TLS_CONFIG_DIR` for a device's own Mbed TLS settings.
    - **Decided by the owner on 2026-12-08:** the 4.5 KB over MEM-2 is
      accepted for now, and looked at again in step 5 with the real PAL.
      The whole client's 96 KiB holds, with 7.1 KB to spare.

**Size, estimated:** the spike's TLS transport, identity and token bridge
were 3.2 KB, which MEM-2 counts as part of the core. With them the core,
coreMQTT and PAL would be about 28.5 KB, 4 KB over MEM-2's 24 KiB, and
the whole client about 102 KB, over its 96 KiB by about 3.5 KB. 4d
measures both and brings the numbers to the owner.

**Decided by the owner on 2026-12-08:**
1. The core reaches the token's PKCS#11 library through a new PAL function
   that returns its function list: on Linux `dlopen()` of `module_path`, on
   FreeRTOS the linked library. The PAL's contract changes first (D-17).
2. The TLS transport is unit tested against an Mbed TLS server in the same
   process, on the fake PAL's socket with the fake clock. The test build's
   Mbed TLS has server code; products keep D-15's configuration. Step 5's
   system tests come on top.
3. Size: build 4a to 4c, measure in 4d, and bring the numbers and the
   options to the owner before deciding anything.

## 14. Step 5: the Linux PAL, the reference application, system tests

Planned on 2026-12-08; the owner's decisions come at the end.

**Scope:** the Linux PAL (architecture, section 7), a reference
application on it, and the first system tests, against Mosquitto through
tiny-test-harness 0.4.0 (TEST-2, CLOUD-1). From the spike's `main.c`,
`resolver.c` and `tests/`. Not registration (step 6), FreeRTOS (step 7), or
anything that needs AWS IoT Core (postponed).

| File | What | From |
|---|---|---|
| `pal/linux/iotc_pal_linux.c`, `.h` | `iotc_pal.h` on Linux: non-blocking BSD sockets with `TCP_NODELAY`; `poll()` on the socket, c-ares's sockets and an `eventfd`; `CLOCK_MONOTONIC` and `CLOCK_REALTIME`; `getrandom()`; `dlopen()` of the token's library; a mutex; the log as JSON lines on stderr, through the contract's names. Under 500 lines (PAL-6). | the spike's `main.c`, `platform.h` |
| `pal/linux/resolver.c` | Name resolution with c-ares, driven by the loop: no thread (EVT-5, D-13); the DNS servers from the configuration if given | the spike's `resolver.c` |
| `app/iotc_ref.c` | The reference application: options on the command line, the PIN from a file, never on the command line (LOG-4) | the spike's `main.c` |
| `tests/system/` | pytest suites with tiny-test-harness: Mosquitto, `MqttProxy` and `TcpProxy` for faults, `pki` and `SoftToken.provision_idevid()` for the IDevID | the spike's `tests/` |

**The reference application** connects with the IDevID, subscribes to
`c2d/{serial}/cmd`, publishes a small telemetry message every
`--publish-every` ms to `d2c/{serial}/telemetry` at QoS 1, answers a
command message with the same payload on `d2c/{serial}/reply`, and stops
cleanly on SIGTERM: `iotc_disconnect()`, then the loop until idle. Its own
events (`app.message`, `app.stopped`) are JSON lines like the client's. It
shows how a product uses the API, and it is what the tests start.

**Sub-steps,** one commit each, every check passing:
- **5a. The Linux PAL,** with unit tests of its own over loopback (the
  socket, the wait and the wake, the log's JSON), and c-ares fetched like
  the other libraries. **Done** on 2026-12-08:
    - **`pal/linux`:** 463 lines of code with its header and the resolver,
      514 with comments: within PAL-6's 500. `iotc_pal_linux_init()` takes
      the DNS servers, the model for `pal_device_info()`, and the log's
      file descriptor. The PAL's state is in the header, so the
      application holds it, as it holds `iotc_t`.
    - **c-ares is Debian's** (`libc-ares-dev`), as a Linux device's would
      be, found with pkg-config, not fetched. A name's first IPv4 address
      is taken, or else its first IPv6 one.
    - **The JSON line** moved to `pal/common/iotc_log_json.c`, beside the
      compact record, for any PAL that prints names: a FreeRTOS PAL in QEMU
      too. `test_log` checks each sample event's line against the
      decoder's (`tests/log/decoded.jsonl`), so the two read the same. A
      line that doesn't fit leaves fields out whole and ends
      `"truncated":true`, as the decoder writes it.
    - **`pal_wall_time()`** always answers on Linux; a clock before the
      build counts as none in the TLS transport (TLS-8).
    - 14 tests in `tests/unit/test_pal_linux.c`: bytes both ways over
      loopback, a refused connection, no socket, the deadline, a past one,
      a wake from another thread and one before the wait, addresses and
      `localhost` through c-ares, random bytes, the wall clock, the token's
      library, the log line, and the device's model.
- **5b. The reference application,** run by hand against Mosquitto in the
  container. **Done** on 2026-12-08:
    - **`app/iotc_ref.c`,** 301 lines of code, builds as `iotc-ref` on
      Linux. Its events are `app.started`, `app.subscribed`,
      `app.published`, `app.command`, `app.not_published`,
      `app.not_subscribed`, `app.config_error`, `app.init_failed` and
      `app.stopped`, each a JSON line on stderr. It holds eight messages'
      payloads, each freed on its `IOTC_EV_PUBLISHED` (API-5). It exits 0
      after SIGTERM or SIGINT, 2 for a wrong configuration, and 1 when
      `iotc_init()` refuses it. Keep-alive is 300 s (60 s until 2026-12-27;
      [health-report.md](health-report.md), section 7) unless `--keep-alive`
      says otherwise: the generic profile takes 0 as off.
    - **It subscribes on `IOTC_EV_CONNECTED`.** `iotc_subscribe()` is
      refused before a connection (`IOTC_E_STATE`). The first draft
      called it before `iotc_connect()`, ignored the status, and never
      subscribed. A subscription the client already holds it makes again
      itself on a new session (MQTT-6); the call then says
      `IOTC_E_STATE`.
    - **EVT-8 was missing from step 3.** `longest_step_us` was declared
      but never set. `iotc_step()` now times itself with `pal_now_ms()`,
      to the millisecond, into `longest_step_us` and a new
      `last_step_us`. A test makes the fake PAL's clock move on each
      `recv`. The counters' comments now say that `connects` counts
      attempts.
    - **Mosquitto** is in the `Containerfile`, also as `mosquitto-test`,
      the name tiny-test-harness starts.
    - **The run by hand:** the TLS handshake with the IDevID from a
      SoftHSM token, CONNACK after 42 ms, and SUBACK granting QoS 1. Six
      telemetry messages were acknowledged, and a command came back on
      `d2c/{serial}/reply`. SIGTERM sent DISCONNECT, and the process
      exited 0. The longest step took 6 ms (the handshake). With no
      broker, the backoff's delays grew as configured.
- **5c. System tests:** connect over TLS 1.2 and 1.3 with the IDevID from a
  token as a factory leaves it; publish and subscribe both ways; a QoS 1
  message resent with DUP after a lost PUBACK and a new connection (MQTT-6);
  a lost PINGRESP; the broker gone and back, with the backoff's delays; a
  server the device doesn't trust, and a device the cloud doesn't trust
  (`tls_verify`, `tls_alert`); a refused CONNACK and SUBACK; a name looked
  up at the device's own DNS server; SIGTERM's DISCONNECT. The MQTT 3.1.1
  build runs the same suite, less what only MQTT 5 has.
  `scripts/check.sh` gains a `system` step. **Done** on 2026-12-08:
    - **13 tests,** in `tests/system/test_connection.py` and
      `test_messages.py`, pass against both builds, in about 23 s each.
      The 3.1.1 build runs every one: none needs only MQTT 5. Its refusals
      are reported with MQTT 5's codes, as `docs/log-events.md` says.
    - **The setup** (`conftest.py`):
        - `pki` plays the manufacturer, with a root and an IDevID CA.
          `SoftToken.provision_idevid()` leaves the token as a factory
          does.
        - trustme issues the servers' certificates, for `localhost` and
          `broker.test`. The device gets that root as DER.
        - The device reaches the broker through a `TcpProxy`. When a test
          asks for packets, an `MqttProxy` sits in between: it checks the
          device's chain against the manufacturer's root, and connects
          upstream in the device's name.
        - `IOTC_REF` and `IOTC_MQTT_V311` choose the build.
    - **The device's own DNS server** is `tests/system/dns_server.py`, 88
      lines. It answers A queries for the names it knows, and records each
      query.
    - **The container** has the harness in a virtualenv at `/opt/venv`,
      from its v0.4.0 tag, with python-pkcs11. pytest, paho-mqtt, trustme
      and h11 come from Debian.
    - **What the tests found:**
        - The reference application started its publish timer at 0. With
          the clock past 2^31 ms (25 days' uptime), the first message
          would have waited as long again. It now starts from the clock.
        - A lost PINGRESP needs a keep-alive of 5 s or more. Mosquitto
          closes a client that has been silent for 1.5 times the
          keep-alive; coreMQTT waits 5 s for PINGRESP. With 1 s, the
          broker gives up first.
        - Nothing in the client itself.
    - **The PUBACK test** drops the PUBACK, then the connection, since
      `IOTC_ACK_TIMEOUT_MS` is 30 s. The PUBLISH comes again on the
      resumed session, with DUP set and its packet ID.
- **5d. Memory on Linux:** Mbed TLS's pool peak over a TLS 1.2 and a 1.3
  connection, and the stack used, as a first figure for MEM-1 and
  `IOTC_TLS_POOL` (section 13, 4d). x86-64's pointers are twice a
  Cortex-M4's, so the device's own figures come in step 7, in QEMU.
  **Done** on 2026-12-08:
    - **The measurement build:** the `measure` preset (`IOTC_MEASURE`,
      `src/tls/config/measure`) is the device's configuration with
      `MBEDTLS_MEMORY_DEBUG`. The setting only counts: the blocks' headers
      are unchanged, so the pool fills as a product's does.
    - **What the build reports:** `iotc-ref` paints 128 KiB of stack
      below `main()`, before `iotc_init()` and again after it. At exit it
      logs `app.memory`: the pool's peak, its most blocks at once, and the
      deepest stack use in each part.
    - **How to run it:** `scripts/memory.sh` builds it and runs
      `tests/system/test_memory.py` over TLS 1.2 and 1.3, through the MQTT
      proxy. Each run connects, publishes five messages, answers a
      command, and stops. The `gcc` step of `scripts/check.sh` builds the
      preset too.
    - **The figures**, over five runs (bytes, x86-64, `-Os`):

      | | Pool peak | Blocks | Peak + headers (64 B each) | Stack: `iotc_init()` | Stack: the loop |
      |---|---|---|---|---|---|
      | TLS 1.2 | 30,112 | 84 | 35,488 | 5,968 | 4,576 to 5,680 |
      | TLS 1.3 | 30,240 | 87 | 35,808 | 5,968 | 4,400 to 5,760 |

    - **The pool:**
        - The peak matches the spike's 30.0 KB. The 16 KiB receive buffer
          is most of it.
        - With the headers, it fits the 40,960-byte `IOTC_TLS_POOL` with
          5.0 KB to spare.
        - On a Cortex-M4 a header is 32 B, so the same blocks would need
          about 33.0 KB. That is within 35 KiB, an estimate until step 7
          measures it.
        - The server's chain here is a single certificate signed by its
          root. A cloud service's longer chain, with RSA, will need more.
          Step 7 measures one.
    - **The stack:**
        - `iotc_init()`'s figure includes SoftHSM, which runs on this
          stack; on a device the token's library is the secure element's
          driver.
        - The loop's figure includes the TLS handshake, the token's
          signature through PKCS#11, c-ares and glibc, so it varies
          between runs.
        - `IOTC_TLS_POOL` stays as it is until step 7.

**Decided by the owner on 2026-12-08:**
1. Name resolution with c-ares, driven by the loop (D-13). On Linux its
   128 KiB per lookup (UP-7) comes from the C heap.
2. The system tests' tools go into this repository's `Containerfile`:
   Mosquitto, c-ares, and tiny-test-harness 0.4.0 with its Python packages
   in a virtualenv. `scripts/check.sh` gains a `system` step.
3. The ARM compiler joins the container in step 7, with QEMU. Until then
   `scripts/size.sh` runs in the spike's image.
4. The reference application as above.

## 15. Step 6: registration and configuration

Planned on 2026-12-08, with the owner's decisions at the end.

**Scope:** the optional module of section 5 (REG-1 to REG-12, CFG-1 to
CFG-5, CFG-8, CFG-9), on the module interface and the gate from step 3
and the JSON writer and reader from step 2. It also covers what the core
needs for the client's own sections and domains, the reference
application's use of the module, and system tests with a cloud handler,
the cases in client-plan.md, section 8. Not stored configuration (CFG-6)
or hashes (CFG-7), and nothing that needs AWS IoT Core.

| File | What |
|---|---|
| `include/iotc/iotc_reg.h` | the module's complete type, `struct iotc_reg`, as `iotc_private.h` gives the client's |
| `src/reg/reg.c` | the states of section 5.2: subscribe, register, resend with backoff, the acknowledgement, the gate, the refused delay, events |
| `src/reg/sections.c` | the registration: `v`, `req`, `serial`, and the sections `client`, `config`, `platform` (`pal_device_info()`) and the application's |
| `src/reg/config.c` | received domains: find the handler, check, apply, acknowledge; unknown domains refused |
| `src/reg/domains.c` | the client's domains: `debug` and `mqtt` (CFG-8) |
| `docs/log-events.md` | a module `reg` (3) and its events |

**What the core gains,** in `iotc_module.h`, for the client's own sections
and domains:
- **Log levels at run time** (`debug`, CFG-8): a level for each log
  module, checked after the build's own (LOG-3). The core keeps one byte
  for each module.
- **MQTT settings for the next connection** (`mqtt`, CFG-3): the
  keep-alive and the backoff's limits, checked as `iotc_init()` checks
  them, and taken at the next connection.
- **The connection's TLS version and the largest packet it can
  receive,** for the `client` section (REG-10).

**Sub-steps,** one commit each, every check passing:
- **6a. The core's side:** the three additions above, with unit tests.
  **Done** on 2026-12-08:
    - **In `iotc_module.h`:**
        - `iotc_module_log_level()` and `iotc_module_get_log_level()`: one
          byte for each of 8 log modules, checked in `iotc_log()` after the
          build's level, so a level the build left out logs what it kept.
          `IOTC_LOG_LEVEL_OFF` logs nothing; module 0 sets them all.
        - `iotc_module_mqtt_settings()` and `iotc_module_set_mqtt()`: the
          settings are checked whole, as `iotc_init()` checks them and
          against the profile's keep-alive limits, and taken when the next
          connection starts, the backoff then starting again from its
          base.
        - `iotc_module_conn_info()`; the transport gains
          `iotc_transport_tls_version()`, 0 before a handshake.
    - **The core's own backoff** (decided by the owner on 2026-12-08):
        - backoffAlgorithm's delays are 16-bit milliseconds, at most 65 s,
          short of the `mqtt` domain's limit and its own example of
          300,000 ms.
        - The core now computes the same full jitter in 32 bits: a random
          delay up to a limit that starts at the base and doubles, to the
          maximum.
        - The maximum may be up to 2^31 ms, as for the other deadlines.
        - backoffAlgorithm leaves the build and `scripts/fetch.sh`
          (architecture, D-3).
    - **Tests:**
        - 5 in `tests/unit/test_modules.c`: levels by module, off and their
          limits; settings at the next connection, and checked whole; the
          connection's information.
        - `test_connect.c`: a backoff that reaches minutes.
        - `test_tls.c`: the TLS version agreed, 1.2 and 1.3, and 0 after
          the connection ends.
    - **Size** on a Cortex-M4 (MEM-2's configuration, TLS 1.2):
        - The core and coreMQTT are 27,227 bytes, 48 more than at 4d: the
          core's own jitter, without backoffAlgorithm's 70.
        - The new functions aren't linked until the module calls them, in
          6b.
        - `iotc_t` grows by 20 bytes, from 4,545 to 4,565.
- **6b. Registering:**
  - the module's states;
  - the registration's sections, and REG-3's checks at `iotc_reg_init()`;
  - the request ID: 32 random bits, new for each connection;
  - resending with backoff until an acknowledgement;
  - `stored`, `refused` and the refused delay;
  - an acknowledgement with another request ID, or a second one, changing
    nothing;
  - the gate: closed until `stored`, and closed again on every new
    connection.

  Unit tests, and the schemas' examples as test vectors: the device
  writes `register.schema.json`'s example byte for byte.
  **Done** on 2026-12-08:
    - **The module,** `src/reg/reg.c` and `src/reg/sections.c`, a library
      of its own, `iotc_reg`, on the public API and the module interface
      only (REG-1). `struct iotc_reg` is complete in `iotc_reg.h`, so the
      application allocates it.
    - **Its states,** as section 5.2:
        - On connecting, it subscribes to `register/ack` and `config/+`.
          It registers once `iotc_module_subscribed()` says both are in
          place, so after a lost session it waits for the subscriptions
          the core makes again, and with a kept one it registers at once.
        - The request ID is 32 bits from `pal_random()`, new for each
          connection, kept for its resends.
        - It resends after a wait from half a limit to the limit; the
          limit starts at `ack_timeout_ms`, 10 s by default, and doubles
          to `IOTC_REG_RESEND_MAX_MS`, 5 minutes.
        - `stored` opens the gate and reports `IOTC_REG_EV_REGISTERED`.
          `refused` reports the cloud's reason, and nothing more is sent
          on that connection. On a later one, the module subscribes but
          waits in `REFUSED` until the refused delay is over. The delay is
          the core's `refused_ms`, which the `mqtt` domain sets.
        - A refused SUBSCRIBE for its own topics is a refusal too, with
          the reason "subscription refused".
        - Every disconnect closes the gate, and reports
          `IOTC_REG_EV_UNREGISTERED` if it was registered.
    - **REG-7:** an acknowledgement for another request ID, a second one,
      or one not as the contract has it changes nothing, and is logged
      as `reg.ignored`.
        - A configuration domain before the acknowledgement is dropped
          and logged the same way. 6c handles domains once registered.
    - **The registration** (REG-9, REG-10):
        - Its members are `v`, `req`, `serial`, then the sections
          `client`, `platform`, the application's, and `config`, in the
          order of the contract's example.
        - The PAL's `platform` section is left out when it writes
          nothing, as its schema says. The JSON writer gains
          `iotc_json_status()` and `iotc_json_empty()` for this, and a
          copy of the writer is a point to go back to.
        - `client.version` is `IOTC_VERSION`, in `iotc.h`; CMake checks it
          against `project()`'s.
        - A section that doesn't fit, or fails, is logged as `reg.failed`
          with the section's name (REG-11).
    - **REG-3 at `iotc_reg_init()`:**
        - section and domain names as the contract has them: none
          twice, none the client's, at most 16 members in all;
        - the module's topics within the profile's limits;
        - an acknowledgement within the receive buffer;
        - the registration written once, to check that it fits, and
          then checked as a publish.
    - **The log contract** gains the module `reg` (3) and its events,
      `reg.state`, `reg.sent`, `reg.ack`, `reg.ignored` and `reg.failed`
      (docs/log-events.md).
    - **Tests:**
        - 21 in `tests/unit/test_reg.c`, on the real core. One writes the
          contract's example byte for byte, with the PAL's platform
          section and random bytes set as the example has them. The MQTT
          3.1.1 build checks only `"mqtt":"3.1.1"` in it.
        - 2 in `test_modules.c`, for `iotc_module_subscribed()` and the
          checks; 2 in `test_json_writer.c`; and the registration's
          vocabularies against their enums in `test_log.c`.
        - For the tests, the plain transport's TLS version can be set,
          and the fake PAL takes random bytes and a platform section.
- **6c. Configuration:**
  - domains handled only while registered;
  - each domain checked whole, then applied, now or from the next
    connection;
  - a domain no handler owns refused as unknown;
  - each acknowledgement sent with the version applied, or the reason;
  - the `config` section reporting each domain's version, `"0"` at
    start (CFG-5);
  - the `debug` and `mqtt` domains.
  **Done** on 2026-12-08:
    - **`src/reg/config.c`:** a domain is handled only while registered.
      Its name is the topic's last level, and its version must be one as
      the contract has it; without either, there is nothing to answer
      with, so it is dropped and logged.
        - Otherwise the handler that owns the name checks the whole of
          `settings`, then applies it. The version is kept for the next
          registration's `config` section (CFG-4), and the application
          hears of it as `IOTC_REG_EV_CONFIG`.
        - A domain no handler owns is refused as "unknown domain"; one
          that isn't a domain, as "not a configuration domain".
    - **Acknowledgements wait.** A domain arrives inside the client's
      read, where nothing can be sent, and its payload is valid only
      there. So it is checked and applied at once, and its
      acknowledgement waits in a queue of `IOTC_REG_ACK_QUEUE` (4) for the
      module's step.
        - One that finds the queue full is logged, and the cloud sends
          the domain again (CFG-1).
        - They are written in the registration's buffer, free once it is
          stored, so `IOTC_REG_ACK_MAX`'s 128 bytes are gone (section 5.3).
    - **`src/reg/domains.c`:** the client's two domains (CFG-8). Each is
      the whole of its settings: what it leaves out goes back to the
      default.
        - `debug`: a level for `default` and for each module of the log
          contract. Any other name refuses the domain (decided by the
          owner on 2026-12-08). The contract's example, which named a
          `tls` module the contract doesn't have, now names `reg`.
        - `mqtt`: the keep-alive and the backoff, within the schema's
          limits and the profile's, from the next connection (CFG-3). The
          core gains `iotc_module_check_mqtt()`, `iotc_module_set_mqtt()`'s
          checks alone, for `check()`.
    - **The log contract** gains `cfg.handled`, and `acks_full` among
      `reg.ignored`'s reasons.
    - **Tests:** 8 more in `tests/unit/test_reg.c`, 29 in all. The
      contract's `debug` and `mqtt` examples are acknowledged with its
      `configAck` examples, byte for byte, and its unknown-domain example
      as an unknown domain.
- **6d. The reference application and system tests:**
  - **The application:** `iotc-ref --register` adds the module, an
    application section, and one domain of its own, `telemetry`, with the
    interval. It publishes only once registered.
  - **The cloud handler:** a pytest fixture that answers as each test
    decides, and validates every message both ways against the schemas
    (`check_api.payload_validator()`).
  - **The broker:** Mosquitto with the ACL of the AsyncAPI document's
    `test-broker`, through tiny-test-harness 0.5.0's ACL option (decision
    3).
  - **The tests:** the cases in client-plan.md, section 8.
  - **Size:** the module's own line beside MEM-2 and MEM-1 (REG-1).
  **Done** on 2026-12-08:
    - **`app/iotc_ref.c`:** `--register` adds the module, with an `app`
      section, `{"version": "1.0.0"}`, and a domain of its own,
      `telemetry`: `enabled` and `interval_s` (1 to 86400), the whole of
      its settings, so what it leaves out goes back to
      `--publish-every`. Before the registration is stored, each
      telemetry publish fails at once with `IOTC_E_GATED` and is logged
      as `app.not_published`. The module's events are logged as
      `app.registered`, `app.registration_refused`, `app.config` and
      `app.unregistered`.
        - `--reg-ack-timeout` shortens the wait for the acknowledgement,
          for tests.
        - `--telemetry-serial` publishes under another device's serial
          number, to test the broker's access rules.
    - **The broker** has the AsyncAPI document's `test-broker` rules,
      through tiny-test-harness 0.5.0's `acl` option (MQTT-13 there). The
      `Containerfile` and `conftest.py` move to v0.5.0. The 5c tests pass
      under the rules unchanged.
    - **The cloud handler** (`conftest.py`, `handler`) reads the
      registrations and acknowledgements, answers as the test says, and
      checks every message both ways against the contract's schemas;
      `valid=False` sends a wrong one on purpose.
    - **Tests:** 9 in `tests/system/test_registration.py`, the cases of
      client-plan.md, section 8, in both builds:
        - registration, then the `telemetry`, `debug` and `mqtt` domains
          and their acknowledgements;
        - resends with the same request ID, each wait within the
          backoff's limits;
        - an acknowledgement of another request, and a second one,
          ignored;
        - publishes gated until each connection's acknowledgement, with
          the new registration reporting the applied version;
        - domains refused whole, and an unknown domain;
        - a domain larger than `max_packet`: with MQTT 5 Mosquitto drops
          it itself, from the CONNECT's Maximum Packet Size, so only the
          3.1.1 build sees and logs it (`mqtt.dropped`). Neither answers,
          and the next domain is taken;
        - a refused registration: none more on that connection, and the
          next connection's waits the refused delay;
        - a publish to another device's topic: with MQTT 5 the PUBACK
          refuses it (0x87); with 3.1.1 the broker drops it unseen.
    - **Found: QoS 1 resends pass the gate.** A QoS 1
      message published while registered, and not acknowledged when the
      connection drops, is sent again as soon as the session resumes,
      before the new registration is stored (MQTT itself: a session
      resends what it holds). The gate holds only new publishes (REG-8).
      The gated-reconnect test uses QoS 0. **Decided by the owner on
      2026-12-08:** allowed, and recorded as a risk (architecture, R-16);
      REG-8 now says so. Changed on 2026-12-29: they wait (section 53).
    - **Size,** on a Cortex-M4 at `-Os` with TLS 1.2, as in 4d
      (`scripts/size.sh tls12+reg`, which `tests/size/size_reg.c` gives
      an application section and a domain):
        - **The module's line: 10,017 bytes of flash and 1,900 of RAM.**
          The module 6,313; the JSON writer and reader 1,036; coreJSON
          2,361; the application's use 307. The RAM is the module's
          `iotc_reg_t`, its 512-byte buffer among it (section 5.3).
        - **The core grows by 392 bytes when the module is linked:** the
          module calls (`iotc_module_subscribed()`,
          `iotc_module_check_mqtt()` and the rest) and the transport's
          TLS version. A product without the module doesn't link them;
          MEM-2's core line is unchanged without it (27,219).
        - The C library grows by 738 bytes (`strchr`, `memmove`), not
          counted (Q-11).
        - **With the module, the whole client is about 100.4 KB,** over
          MEM-2's 96 KiB, which doesn't count it (REG-1).
        - The container has no Arm compiler: the numbers come from it
          with `gcc-arm-none-eabi` and `libnewlib-arm-none-eabi` added,
          as the spike's has.

**Unit tests:** on the real core, over the fake PAL and the fake broker
from step 3, rather than the fake client section 9 planned (decision 2).
They are as deterministic (EVT-7), and need no second implementation of
`iotc.h` to keep in step.

**Decided by the owner on 2026-12-08:**
1. **The module's subscriptions:** the module subscribes to exactly what
   it reads, `c2d/{serial}/register/ack` and `c2d/{serial}/config/+`, and
   waits for both SUBACKs. REG-4 now says so.
    - **Why:** a received message goes to the first subscription that
      matches (section 4.3), so `c2d/{serial}/#` would overlap the
      application's topics. A server may also send a message once for
      each matching filter.
    - **Recorded as technical debt** (architecture, D-19): exact filters
      don't scale to many modules or topics. The better design is one
      wildcard subscription, with the modules and the application
      registering handlers by topic.
2. **The unit tests:** on the real core, over the fake PAL and the fake
   broker, instead of a fake client.
3. **Mosquitto's ACL:** an option in tiny-test-harness first.
    - `Mosquitto` gains an ACL option, in a pull request there that the
      owner reviews and merges, then release 0.5.0.
    - This repository's `Containerfile` then moves to v0.5.0.
    - 6d waits for the release; 6a to 6c don't need it.
4. **The reference application:** it registers only with `--register`. The
   5c tests stay as they are, and it shows a product without the module
   (REG-1).

## 16. Security tests, before step 7

Asked by the owner on 2026-12-08: are authentication and authorization
tested to their corner cases? A review against TLS-2 to TLS-8, ID-1 to
ID-12, CONN-9, REG-2, REG-4, REG-6 and CLOUD-6 found eleven gaps; the
owner approved closing them, and refusing a subject with two serial
numbers. **Done** on 2026-12-09:

- **The server's certificate** (`tests/unit/test_tls.c`, with new
  certificates from `tests/identity/make_tokens.py`; the test server sends
  a chain when given `leaf+ca`):
    - a chain through an intermediate CA is taken, and refused without the
      intermediate;
    - a certificate issued by one that isn't a CA is refused: a valid
      certificate for another name can't sign one for this name;
    - a root with the trusted root's name but another key is refused;
    - a wildcard matches one label only;
    - an expired certificate is refused with the time known too.
- **A certificate not for a TLS server** (`tests/system/test_security.py`):
  for TLS clients only, or a key that may not sign. Mbed TLS's own server
  won't present either, so Mosquitto (OpenSSL) does. **Fixed:** the client
  reported these as a plain `tls` failure. Mbed TLS refuses them with
  `MBEDTLS_ERR_SSL_BAD_CERTIFICATE`, which now counts as `tls_verify`.
- **The ClientHello** offers only TLS 1.2 and 1.3, and only ECDHE with
  AES-GCM or ChaCha20-Poly1305 (TLS-2, TLS-6), seen on the wire.
- **The token** (ID-3, ID-4): `tests/unit/p11_watch.c` wraps SoftHSM's
  function list. Through a whole handshake, with TLS 1.3 and 1.2, the
  token is opened read-only and logged in to as its user, the key signs
  twice in it (the identity's key check, then the handshake), and nothing
  is written to it or read of a key. Calls that would change the token or
  export a key are refused as well as counted.
- **Two serialNumbers** in the IDevID's subject are refused as `serial`
  (decided by the owner on 2026-12-08; REG-2): which names the device is
  a cloud policy's own choice.
- **Every refusal code** (`tests/unit/test_resume.c`): one table for
  CONNACK, in both builds (3.1.1's return codes raw), and one for
  DISCONNECT, written out rather than derived from the code under test.
  Each code waits the refused delay or the normal backoff as its cause
  needs (CONN-9). 0x8E, session taken over, waits the refused delay: two
  devices with the same identity don't take the session from each other
  in a fast loop. With MQTT 3.1.1 there is no code, and they do
  (architecture, R-17).
- **Found: coreMQTT 5.0.2 refuses DISCONNECT 0x9F**, connection rate
  exceeded, as a bad packet, so a server that limits how often the device
  connects would be retried at the normal backoff (upstream-issues.md,
  UP-10). **Decided by the owner on 2026-12-09:** carried as
  `patches/coremqtt-5.0.2.patch`, which `scripts/fetch.sh` applies, as
  Mbed TLS's (UP-5). The DISCONNECT table expects the refused delay for
  0x9F.
- **Authorization end to end** (`tests/system/test_security.py`):
    - another device, SN-0002 with its own IDevID, can't answer for the
      cloud: a forged `stored` acknowledgement, even with the right request
      ID, and a forged domain never reach SN-0001, and it reads none of
      SN-0001's topics (`other_device` in `conftest.py`);
    - a refused subscription of `c2d/{serial}/config/+` refuses the
      registration, and nothing is registered.
- **Not with Mosquitto:** its file-based access rules grant a SUBSCRIBE
  they don't allow and then deliver nothing, so a broker's refused SUBACK
  comes from the MQTT proxy, as in step 5's test of the application's own
  subscription. The planned real-broker refusal of another device's
  command topic (item 9) was dropped for that reason.
- **The reference application** gains `--command-serial`, as
  `--telemetry-serial`.


## 17. Step 7: the FreeRTOS PAL in QEMU

Planned on 2026-12-09, with the owner's decisions at the end.

**Scope:** the client on FreeRTOS (PAL-1, PAL-4), in QEMU, with
FreeRTOS-Plus-TCP and a PKCS#11 software token of our own on PSA (Q-2),
a reference firmware, firmware tests against Mosquitto through
tiny-test-harness, and the device's own figures: MEM-1, MEM-6, MEM-2 with
the real PAL, and `IOTC_TLS_POOL` from a measured peak (R-15). It is
architecture section 10.1, item 3. From the spike's `freertos/` and
PoC-1's token stub. Not hardware (item 4), and nothing that needs AWS IoT
Core (postponed).

| File | What | From |
|---|---|---|
| `pal/freertos/iotc_pal_freertos.c`, `.h` | `iotc_pal.h` on FreeRTOS: non-blocking Plus-TCP sockets; `pal_wait()` as `FreeRTOS_select()` on the socket with the deadline, and `pal_wake()` as `FreeRTOS_SignalSocket()`, so another task can wake the loop; the tick count; a mutex; the platform's entropy; the compact log on the board's UART. Under 500 lines (PAL-6). | the spike's `sockets.c`, `fw_platform.c` |
| `pal/freertos/resolver.c` | Name lookup in the loop with `FreeRTOS_gethostbyname_a()` and its callback (EVT-5): the spike took IPv4 addresses only | new |
| `pal/freertos/token/` | The PKCS#11 software token on PSA (Q-2): the calls the client makes (`src/identity/p11.c`), its objects read from a provisioning area, the key as a PSA key that can't be exported (ID-3), and nothing writable (ID-4). Linked in: `pal_pkcs11()` returns its function list. | PoC-1's stub, the spike's `psa_token.c` |
| `boards/mps2-an386/` | Start-up, linker script, the UART, exit through semihosting, and FreeRTOS's and Plus-TCP's configurations | the spike's `freertos/board`, `FreeRTOSConfig.h`, `FreeRTOSIPConfig.h` |
| `app/freertos/` | The reference firmware: what `iotc-ref` does, telemetry, commands and `--register`, with its settings from a configuration area that QEMU loads | the spike's `fw_main.c` |
| `tests/firmware/` | pytest suites that run the firmware in QEMU as the device, with the system tests' fixtures | the spike's `tests/test_freertos.py` |

**The board:** QEMU's mps2-an386, a Cortex-M4 (decision 1). MEM-1 and
MEM-2 are stated for a Cortex-M4. The spike used the mps2-an385, a
Cortex-M3; QEMU gives both the same LAN9118 Ethernet, which Plus-TCP's
`MPS2_AN385` driver serves.

**What a test gives the firmware** (decision 2): QEMU loads two areas into
the board's memory before it starts, as the spike's blob:
- **the token's**, as a factory leaves it: the IDevID key, its
  certificate and CA, and the PIN. The test makes the key on the host,
  where SoftHSM makes it on Linux: the token has no flash that survives a
  run;
- **the firmware's settings:** the broker's name or address and port, the
  trust anchors, the options `iotc-ref` takes, and a seed for entropy.
  **Test only:** QEMU's board has no random number generator, so a PRNG
  stretches the test's seed, as in the spike. A product's PAL reads its
  TRNG (SEC-2), and the PAL says so where it takes entropy.

**The log:** the compact writer (LOG-3) on the UART. The tests pipe it
through the decoder (`tests/log`) into the JSON lines tiny-test-harness
reads, so the firmware's events are checked as `iotc-ref`'s are.

**Name lookup in QEMU:** user networking puts the host at 10.0.2.2. The
firmware asks the tests' own DNS server there, which the container lets
listen on port 53, for `broker.test`.

**Sub-steps,** one commit each, every check passing:
- **7a. The toolchain and an empty firmware.** The `Containerfile` gains
  `gcc-arm-none-eabi`, newlib and `qemu-system-arm` (step 5, decision 3);
  `scripts/fetch.sh` FreeRTOS-Kernel V11.3.3 and FreeRTOS-Plus-TCP V4.4.2,
  the spike's. A `fw` preset builds the client's libraries for the board
  with the device's Mbed TLS configuration, and a firmware that starts
  FreeRTOS, writes `log.contract` and exits through semihosting.
  `scripts/check.sh` gains a `firmware` step, and `scripts/size.sh` runs
  in this container.
  **Done** on 2026-12-09:
    - **The container** has `gcc-arm-none-eabi` 14.2 with newlib and
      `qemu-system-arm`; `scripts/size.sh` runs in it, and the spike's
      image is no longer needed.
    - **A project, not a preset:** a preset can't point at another source
      directory, so `firmware/` is its own CMake project, as `tests/size`
      is, and `scripts/firmware.sh` builds it into `build/fw`. It adds the
      root project as a device builds it: no unit tests, and
      `firmware/config`, the `trim` configuration with the platform's
      entropy and millisecond clock. Every client library builds for the
      board.
    - **The board** (`boards/mps2-an386/`), written for this project
      rather than copied from FreeRTOS's demo:
        - the start-up turns on the FPU before any code runs;
        - each fault, a failed `configASSERT`, a full heap and a stack
          overflow print `board: ...` on UART0 and end the run with a code
          of its own (90 to 97), so a test fails at once instead of at its
          time limit;
        - `board_exit()` uses semihosting's `SYS_EXIT_EXTENDED`, so QEMU
          exits with the firmware's own code;
        - there is no C heap: `_sbrk()` fails, so a hidden `malloc()` shows
          at once. FreeRTOS has heap_4, 64 KiB for now.
    - **The tests:** `tests/firmware/qemu_run.py` runs QEMU and decodes
      the UART's compact records into the JSON lines tiny-test-harness
      reads; the board's own lines stay text. The harness runs it as the
      DUT that `boards/mps2-an386/dut.toml` describes, and the tests
      flash the firmware and its areas to it. `test_boot.py` checks that
      FreeRTOS starts, `log.contract` comes first, and the run exits 0.
    - `scripts/check.sh` has a `firmware` step: the build and
      `tests/firmware`.
- **7b. The FreeRTOS PAL:** sockets, the wait and the wake, the lookup,
  clock, lock, entropy, log and device information. Tested in QEMU by a
  firmware of Unity tests, as `test_pal_linux.c` tests the Linux PAL over
  loopback: here over QEMU's network to a listener in the test.
  **Done** on 2026-12-09:
    - **`pal/freertos`:** 435 lines of code with its header, the resolver
      and Mbed TLS's hooks; 616 with comments and blank lines. Within
      PAL-6's 500, as the Linux PAL was measured.
      `iotc_pal_freertos_init()` is called from a task once the network
      is up, with the log's writer, the token's `C_GetFunctionList()`,
      the model and firmware version for `pal_device_info()`, and the
      lookup's timeout and tries.
    - **The wait and the wake:** `pal_wait()` is `FreeRTOS_select()` on a
      set that holds the client's socket and a UDP socket that is never
      bound, there only so that `pal_wake()` can signal the set
      (`FreeRTOS_SignalSocket()`) with or without a connection. A wake
      before the wait isn't lost: the set's signal bit stays set. The
      socket's place in the set changes only when the wait's mask does,
      since each change is a message to the IP task.
    - **Connecting:** Plus-TCP counts a connecting socket as writable, so
      the spike polled every 5 ms. The PAL doesn't: the socket's connect
      handler (`ipconfigUSE_CALLBACKS`), which Plus-TCP calls when the
      connection opens or fails, signals the set. The socket is in the set
      before it connects; otherwise a quick connection's signal was lost,
      which a test caught.
    - **Closing:** shutdown, then the socket is released when its state
      shows the peer has acknowledged our FIN (FIN_WAIT_2, TIME_WAIT or
      CLOSED), or after 2 s. The spike released it as soon as `recv()`
      failed, which it does as soon as the shutdown begins, so what was
      still unsent could be dropped; a test caught that too.
      `iotc_pal_freertos_closing()` tells a firmware that is about to stop
      whether to wait.
    - **Name lookup:** `FreeRTOS_gethostbyname_a()` with a callback from
      the IP task, which wakes the loop. IPv4 only, as the PAL; Plus-TCP's
      DNS cache is off, since it refuses a name longer than its entries.
      Plus-TCP loses an answer that comes before its query's socket is
      closed, and doesn't ask again (`docs/upstream-issues.md`, UP-11):
      the PAL tries again itself, 3 tries of 2 s by default, as c-ares
      does for the Linux PAL. A name the server doesn't know fails only at
      the last try's timeout (UP-12).
    - **The clock** counts the tick count's overflows, so
      `mbedtls_ms_time()` doesn't wrap; `pal_now_ms()` wraps after 49
      days, as the contract says. **The wall clock** is unknown until the
      firmware sets it (`iotc_pal_freertos_set_time()`, from SNTP or a
      real-time clock); until then the TLS transport takes the build's
      time (TLS-8).
    - **Entropy:** the firmware gives `iotc_pal_freertos_entropy()`, its
      TRNG (SEC-2); `pal_random()`, Mbed TLS and Plus-TCP's random
      numbers draw on it. `pal/freertos/test_entropy.c` is QEMU's
      stand-in, a PRNG stretching the test's seed, marked as for tests
      only.
    - **The board** has the network (`board_net.c`: Plus-TCP's MPS2
      driver, a static address) as a library of its own, and the spike's
      small Plus-TCP configuration with select, signals and the callbacks.
      The RAM's last MiB holds the two areas QEMU loads;
      `firmware/area.c` reads them and `tests/firmware/area.py` writes
      them.
    - **The tests:** `firmware/test_pal.c`, 21 Unity tests in QEMU: the
      Linux PAL's, and some for what differs here. The connection itself
      ends the wait; a close still sends what was queued, then FIN; a wake
      ends a wait on the socket; and there are lookups of a long name, an
      unknown name, and one that replaces another under way.
      `tests/firmware/test_pal.py` gives them a peer, a closed port and
      the system tests' DNS server on port 53, and checks what the peer
      and the server saw. It passed 10 runs out of 10.
    - **Static analysis** of the firmware's own code: cppcheck and
      clang-tidy read `build/fw`'s compile commands
      (`scripts/firmware.sh --configure`). The board's `.clang-tidy`
      allows the reserved names that the C library and the linker need.
      clang-tidy's check for C11's bounds-checked functions is off for
      the firmware: newlib declares them and glibc doesn't.
- **7c. The token:** the software token, with unit tests on Linux, where
  `test_identity.c`'s cases and the PKCS#11 watch (`p11_watch.c`) run
  against it as they run against SoftHSM: what the client sees from both
  is the same.
  **Done** on 2026-12-09:
    - **`pal/freertos/token/`:** `token.c`, 573 lines of code, and
      `function_list.c`, PKCS#11's list with a stub for each call the
      token doesn't make, 324 lines that are almost all the list. The
      token is outside PAL-6's count: it isn't the PAL, and a device with
      a secure element links that element's PKCS#11 library instead.
    - **What it does:** the calls `src/identity/p11.c` makes and no more.
      Each slot is a provisioning area (`iotc_token_add()`): a label, the
      PIN, the key and the certificates, read in place. Objects are read
      only: a read-write session, and every call that would change the
      token, are refused (ID-4). The private key is shown only after the
      login, and its value never. The PIN is compared in constant time;
      the security officer can't log in. The key becomes a PSA key, which
      can't be exported, at the first `C_SignInit()` (ID-3), and signs a
      hash only: the client's TLS signs inside PSA through it (R-9).
    - **The areas:** `area.c` moved from `firmware/` to `pal/freertos/`,
      since the token reads them too. The linker's names for the two
      areas are `iotc_settings_area` and `iotc_token_area`, not reserved
      names.
    - **On Linux:** the token builds as a library that `dlopen()` loads,
      reading its areas from the directory `IOTC_TOKEN_AREAS` names
      (`IOTC_TOKEN_FILES`, for tests only). `tests/identity/make_tokens.py`
      makes each token twice, in SoftHSM and as an area, with the same
      certificates; the area's key is made on the host, as a factory's
      would be. `test_identity` and `test_tls`, with its PKCS#11 watch,
      run a second time against the token (`test_identity_token`,
      `test_tls_token`) and pass unchanged.
    - **`tests/unit/test_token.c`:** 13 tests of what the client's tests
      don't reach: the refusals, the hidden key, the PSA key that can't
      be exported, the signature's size asked first, a hash only, the
      whole PIN only, the login ending with the last session, and a wrong
      area.
    - **In the firmware build** the token is a library of its own,
      compiled and analysed; the reference firmware (7d) links it.
- **7d. The reference firmware and its tests** (`tests/firmware/`):
    - connects with the IDevID over TLS 1.2 and 1.3; the broker sees the
      chain;
    - publishes telemetry and answers a command;
    - looks the broker up by name;
    - refuses a broker it doesn't trust; is refused by a broker that
      doesn't trust it;
    - reconnects with backoff after a dropped connection, resending an
      unacknowledged QoS 1 message;
    - registers, and takes the `telemetry` and `debug` domains;
    - another task's publish wakes the loop at once;
    - stops cleanly: DISCONNECT, then QEMU exits 0.
  **Done** on 2026-12-09:
    - **`app/freertos/iotc_ref_fw.c`:** 465 lines of code. It does what
      `iotc-ref` does, with its settings from the settings area in place
      of the command line: the same names and defaults, a tag each. The
      trust anchors are read in place, and the token's objects come from
      the token area, as a factory leaves them. The telemetry, commands,
      `app` section and `telemetry` domain are `iotc-ref`'s, copied: the
      two applications share no code, so that each reads as an example
      on its own.
    - **Tasks:** the client's loop; a telemetry task that publishes with
      `iotc_publish()` from outside the loop, as a device's sensors
      would; and a console task that reads UART0. The telemetry task runs
      above the client's, so a slot's message ID is stored before the
      client's task can report that message as published. The client's
      task has a 32 KiB static stack, for 7e to measure.
    - **Stopping:** on SIGTERM, `tests/firmware/qemu_run.py` sends a byte
      to UART0, the firmware's SIGTERM: DISCONNECT, then the PAL sends
      what the socket holds, then exit 0. QEMU is stopped if that takes
      more than 5 s.
    - **The board:**
        - UART0 reads as well as writes.
        - A failed `assert()` prints its file and line before exiting
          98; newlib's own would print with `fprintf()` to no file.
        - FreeRTOS's static allocation is on, so the task stacks stay out
          of FreeRTOS's heap, which holds Plus-TCP's (MEM-6).
    - **Mbed TLS's `gmtime_r()`:** newlib's `gmtime()` takes its result
      from the C heap, which the firmware hasn't, so the first
      certificate date aborted. `MBEDTLS_PLATFORM_GMTIME_R_ALT` with
      newlib's `gmtime_r()` (`pal/freertos/mbedtls_hooks.c`) avoids that.
    - **The tests:** `tests/firmware/test_ref.py`, 11 tests. They use the
      system tests' fixtures as they are: the broker, cloud, MQTT proxy,
      link and cloud handler. Only the device differs.
        - The key is made on the host, the manufacturer's CA issues the
          IDevID, and both go into the token area.
        - The device finds `broker.test`, the name in the broker's
          certificate, at the tests' DNS server on port 53. Every test
          therefore looks the broker up. The first try takes 2 s
          (UP-11), and the PAL's retry answers it.
        - The wake test publishes at QoS 0 with a long keep-alive, so
          only `pal_wake()` can send each message at once. Without the
          wake in `iotc_publish()` it fails.
        - The full firmware suite passed 4 runs out of 4.
    - **Size:** 165 KB of code and 162 KB of static RAM in QEMU's
      `MinSizeRel` build, before 7e breaks it down. Linking still gives
      newlib's warnings for `_write`, `_read` and the other stubs. They
      come from `exit()` and from Mbed TLS's default `time()` pointer,
      which the TLS transport replaces; nothing calls them at run time.
- **7e. The device's figures,** in QEMU, for the owner (decision 4):
    - **MEM-1:** the client's state, Mbed TLS's pool peak with the
      Cortex-M4's block headers, static data, and the client task's stack
      high-water mark, over TLS 1.2 and 1.3, with the registration module
      on its own line (REG-1);
    - **the pool with a longer chain:** a server that sends an
      intermediate CA, as a cloud service does;
    - **MEM-4:** 1,000 reconnects, with the pool's peak and the heap the
      same after them as after the first;
    - **MEM-6:** Plus-TCP's static and dynamic RAM in the small
      configuration;
    - **MEM-2** with the FreeRTOS PAL in place of the 1.9 KB estimate;
    - `IOTC_TLS_POOL` set from the peak, with a margin the owner chooses.
  **Done** on 2026-12-09, with `scripts/memory.sh firmware`:
    - **How:** a measurement firmware (`IOTC_FW_MEASURE`, in
      `build/fw-measure`) logs `app.memory` at each connection and at the
      stop. It reports Mbed TLS's pool (`MBEDTLS_MEMORY_DEBUG`, which
      changes no block header), the tasks' stacks, FreeRTOS's heap and
      the network buffers. `tests/firmware/test_memory.py` runs it.
      `tests/firmware/memory_report.py` adds the static RAM from the
      linker map (`tests/firmware/mapram.py`, with `mapsize.py`'s
      reading).
    - **MEM-1, the client's RAM:** at most 42,053 B (41.1 KiB) of 48 KiB,
      over TLS 1.3 with a server that sends an intermediate CA. That is:
        - static data 1,593 B;
        - `iotc_t` 4,232 B and `iotc_pal_t` 96 B;
        - the pool's peak with its 32-byte block headers, 33,496 B;
        - the client task's stack at its deepest, 2,636 B.

      Over TLS 1.2 it is 40,317 B with the server CA's root and 41,493 B
      with an intermediate. With the pool as built, 38 KiB, the client is
      46.4 KiB. The software token's own 661 B are left out: it stands
      in for a secure element.
    - **The pool:** the TLS context is set up once and reset for each
      connection, so between connections the pool holds about 25 KB,
      its 16 KiB and 2 KiB record buffers among them. **The owner chose
      38 KiB** (38,912 B; 2026-12-09): 5.4 KB (16%) over the worst
      peak, and above Linux's 35.8 KB, so one default serves both.
    - **The registration module,** beside MEM-1: `iotc_reg_t` 1,868 B,
      28 B of static data, and no deeper stack.
    - **MEM-5, the client task's stack:** at most 2,636 B, with
      registration and a domain applied. **The owner chose 6 KiB** for
      the reference firmware, leaving room for the application's
      callbacks, which run on this task. The telemetry task uses 1,728
      of its 4 KiB.
    - **MEM-6, the network stack:** 13,220 B (12.9 KiB): Plus-TCP's
      static data, 2,956 B, and FreeRTOS's heap at its peak, 10,264 B,
      where Plus-TCP keeps its buffers, sockets and receive task. At
      least 7 of the 8 network buffers stayed free. The IP task used
      1,144 B of its 1,280; **the owner chose 1,792 B**. Client plus
      network stack: at most 55,273 B (54.0 KiB); 60,689 B (59.3 KiB)
      with the pool as built.
    - **MEM-4:** after 1,000 reconnects, with telemetry, the pool's use,
      its block count and peak, and FreeRTOS's heap and its peak were
      the same as after the second connection (since 2026-12-12, the
      heap's peak may be one socket higher, R-19). The first connection
      also imports the token's key into PSA, which stays.
    - **MEM-2:** the FreeRTOS PAL is 1,609 B of code, with Mbed TLS's
      hooks, in place of the 1.9 KB estimate. With it, `tests/size`'s
      figures become:
        - core, coreMQTT and PAL: 28,850 B, against 24 KiB. The overrun
          the owner accepted (R-11) has grown with the core since
          step 3;
        - all of the client, TLS 1.2: about 91.6 KB of 96 KiB;
        - all of the client, TLS 1.3, reported beside it: about
          103.4 KB.
    - **Slow reconnects in QEMU:** about 1 drop in 100 (33 in 3,000), the
      close from QEMU's user network doesn't reach the device. That
      happens when it crosses the QoS 1 messages the client resends at
      once on a resumed session. Plus-TCP's own keep-alive
      (`ipconfigTCP_KEEP_ALIVE_INTERVAL`, 20 s) then finds the dead
      connection, and the client reconnects about 20.5 s after the
      drop. Once, the client's own 30 s SUBACK timeout found it first.
      Every one recovered. Why the close is lost (QEMU's network or
      Plus-TCP) isn't known yet. One early run also saw publishes end
      FAILED during such a gap, and that didn't come back in 3,000
      drops: left open. `test_memory.py` waits up to 45 s for each
      reconnect. Since 2026-12-28 Plus-TCP's keep-alive is off, and the
      client finds such a connection by itself (50.4).

QEMU doesn't run at a real board's speed, so the longest step (EVT-4,
R-8) waits for the hardware (architecture, section 10.1, item 5).

**Decided by the owner on 2026-12-09:**
1. **The board:** QEMU's mps2-an386, a Cortex-M4.
2. **The token's objects and the settings** from areas QEMU loads, with
   the key made by the test on the host and entropy from a test-only
   seed, as above.
3. **The firmware tests** as their own suite, `tests/firmware/`, sharing
   the system tests' fixtures.
4. **The pool's margin** is decided in 7e, from the figures.

## 18. Step 8: the forwarding module

Planned on 2026-12-11, with the owner's decisions at the end. It plans
architecture section 11 (requirements, section 4.11: FWD-1 to FWD-35), on
what PoC-3 measured ([poc/forwarding](../poc/forwarding/README.md)).

**Scope:**
- the optional module of architecture section 11 on Linux (FWD-1): both
  directions, rules and their checks, the remote domain `fwd`, the local
  configuration file, diagnostics;
- our own local leg on coreMQTT's codec (architecture, section 11.2);
- what the client and the Linux PAL must gain for it;
- the reference program, and system tests against a real Mosquitto
  (FWD-23).

Not in this step:
- MQTT 5 properties passed on (FWD-13, a "should");
- configuration kept across a restart (CFG-6, FWD-31).

### 18.1 Layers

The module is built so that what can be portable is, as the owner asked:
a high-end FreeRTOS device should be able to use it one day. Only the
bottom layer knows Linux.

```mermaid
flowchart TB
    App["Reference program or application"]
    subgraph Fwd["Forwarding module, src/fwd/"]
        API["iotc_fwd.h: init, attach, rules, stats"]
        Core["fwd.c: up slots, QoS 0 pool, down buffer,<br/>ack after the cloud's, rate, stalls"]
        Rules["rules.c: filters, templates, overlap,<br/>namespaces; the fwd domain"]
        Leg["local_leg.c: local MQTT 5 client,<br/>no I/O, coreMQTT's codec"]
        Linux["fwd_linux.c: the local socket,<br/>the PAL hook, the configuration file"]
    end
    Client["The client: iotc.h, iotc_module.h"]
    Reg["Registration: iotc_reg.h, domain fwd"]
    PAL["Linux PAL: pal_wait() with one more descriptor"]
    App --> API
    API --> Core
    Core --> Rules
    Core --> Leg
    Core --> Client
    Rules --> Reg
    Linux --> Leg
    Linux --> PAL
    App --> Linux
```

| File | What | Portable |
|---|---|---|
| `include/iotc/iotc_fwd.h` | the module's API and its complete type, as `iotc_reg.h` gives registration's | yes |
| `src/fwd/local_leg.c` | from PoC-3's `local_leg.c`: CONNECT, SUBSCRIBE, PUBLISH both ways, PUBACK both ways, keep-alive, Receive Maximum, the broker's CONNACK limits | yes |
| `src/fwd/rules.c` | rules from JSON: filters, templates `{n}` and `{#}`, overlap, namespaces, loops (FWD-5 to FWD-10, FWD-28); building a target topic | yes |
| `src/fwd/fwd.c` | the module on `iotc_module.h`: up (slots, acknowledgement after the cloud's, QoS 0 pool, rate, gate), down (bounded buffer, drops), stalls, counters, log events | yes |
| `src/fwd/fwd_linux.c` | the local socket (Unix or loopback TCP, non-blocking), the PAL hook, reading the local configuration file | Linux |
| `docs/log-events.md` | a log module `fwd` and its events | |
| `api/schemas/` | the `fwd` domain, and the local file (FWD-33) | |
| `api/asyncapi.yaml` | `d2c/{serial}/fwd/#` and `c2d/{serial}/fwd/#`, as opaque payloads | |

### 18.2 The API

Written in step 8a: `include/iotc/iotc_fwd.h` and
`include/iotc/iotc_fwd_linux.h`. In short:

```c
typedef struct {
    const char *broker;              /* "unix:/run/mosquitto/mqtt.sock" or "127.0.0.1:1883" (FWD-4) */
    const char *client_id;           /* default "iotc-forwarder" */
    const char *username, *password; /* or NULL; never logged */
    uint16_t keep_alive_s;           /* default 60 */
    uint32_t session_expiry_s;       /* default 7 days (FWD-14) */
    iotc_fwd_namespaces_t ns;        /* FWD-7; defaults as in architecture 11.6 */
    uint16_t window;                 /* default 16; at most IOTC_QOS1_SLOTS (FWD-15, FWD-35) */
    uint32_t down_buffer;            /* default 256 KB (FWD-17) */
    uint32_t max_message;            /* default 16 KB; within the client's buffers (FWD-20) */
    uint16_t max_rules;              /* default 32 (FWD-26) */
    uint16_t publish_per_s;          /* FWD-18 */
    uint16_t app_reserved_slots;     /* default 1 (FR-6) */
    uint32_t stall_report_ms;        /* default 100 (FWD-21) */
} iotc_fwd_config_t;

/* Before the first step. The memory is the caller's, sized by
 * iotc_fwd_memory(): the module allocates nothing. Checks the
 * configuration whole, and refuses a window larger than the client's
 * QoS 1 slots (FWD-35). */
size_t iotc_fwd_memory(const iotc_fwd_config_t *cfg);
iotc_status_t iotc_fwd_init(iotc_fwd_t *f, iotc_t *c, const iotc_fwd_config_t *cfg,
                            void *mem, size_t mem_len);

/* The rules: the local file's, as version 0 (FWD-31), checked as the
 * remote domain is. */
iotc_status_t iotc_fwd_set_rules(iotc_fwd_t *f, const iotc_json_t *fwd,
                                 iotc_fwd_why_t *why, const char **rule);

/* The remote domain, for iotc_reg_config_t's domains (FWD-25). */
const iotc_cfg_domain_t *iotc_fwd_domain(const iotc_fwd_t *f);

/* The local leg's bytes go through a transport that the platform gives:
 * open, connected, send, recv, close, and watch, which tells the loop's
 * wait what to wait for. */
iotc_status_t iotc_fwd_start(iotc_fwd_t *f, const iotc_fwd_transport_t *t);

/* Any task: counters for each rule, and the stalls (FWD-21, FWD-22). */
void iotc_fwd_stats(const iotc_fwd_t *f, iotc_fwd_stats_t *out);
size_t iotc_fwd_rule_stats(const iotc_fwd_t *f, iotc_fwd_rule_stats_t *out, size_t n);

/* Linux (fwd_linux.c): the transport over a Unix or loopback socket that
 * the PAL's wait watches, and the local file read into a config and the
 * rules. */
iotc_status_t iotc_fwd_linux_transport(iotc_fwd_linux_t *l, iotc_pal_t *pal,
                                       const iotc_fwd_config_t *cfg, iotc_fwd_transport_t *out);
iotc_status_t iotc_fwd_linux_load(const char *path, char *buf, size_t len,
                                  iotc_fwd_config_t *cfg, iotc_json_t *fwd, iotc_fwd_why_t *why);
```

**Choices in it:**
- **Up publishes go through `iotc_publish()`, not
  `iotc_module_publish()`.** Registration's gate must hold the forwarder
  as it holds the application (FWD-19): `IOTC_E_GATED` is a stall, and
  the message stays in its slot. A module's publish would pass the gate.
- **Down, one `iotc_sub_t`** on `c2d/{serial}/fwd/#` (FWD-29). Its
  callback copies the message into the down buffer, as the client's
  receive buffer is valid only during the call.
- **The memory is the caller's.** The configuration decides the slots and
  the down buffer at start (architecture, section 11.3). The module gets
  one block and allocates nothing, as the core does (MEM-3). The reference
  program allocates that block once. On FreeRTOS it could be static.
- **The local leg has no I/O.** `fwd.c` drives it with bytes, and
  `fwd_linux.c` moves the bytes. A FreeRTOS port would replace only
  `fwd_linux.c`.
- **The transport is a table of functions,** not a Linux start call. The
  portable module calls only the table, so the unit tests give it a fake
  transport, and a port gives its own. Linux's is
  `iotc_fwd_linux_transport()`.
- **Refusals are an enum,** `iotc_fwd_why_t`, with the rule's name when
  one rule is at fault. The same values are the `fwd_why` vocabulary of
  the log (`log-events.md`).

### 18.3 What the client and the PAL gain

From architecture section 11.7, minus the properties (FWD-13). Step 8b
added the first three; the forwarder's build sizes come with the module:
- **Retain handling on `iotc_sub_t`** (FWD-12): a field for MQTT 5's
  Retain Handling and Retain As Published, defaulting to today's
  behaviour.
- **The server's Receive Maximum** in `IOTC_EV_CONNECTED` and
  `iotc_module_conn_info()`. The client already keeps to it; it now says
  what it is. The forwarder reports when it is smaller than its window
  (FWD-35).
- **The Linux PAL's extra descriptor:**
  `iotc_pal_linux_watch(pal, fd, want)`. `pal_wait()` adds it to its
  `poll()`, so the wait ends when the local socket is ready. The module's
  `on_step` then reads and writes without blocking. No events need to be
  handed back. One descriptor is enough. It is in `iotc_pal_linux.h`,
  not `iotc_pal.h`, as only Linux needs it.
- **A build for the forwarder:** a CMake option that builds `src/fwd/` on
  Linux and sets `IOTC_QOS1_SLOTS`, `IOTC_MQTT_BUFFER` and
  `IOTC_TX_QUEUE` for larger messages (FWD-32, FWD-35). The defaults for
  small devices stay as they are.

Each is a change to a public contract, so it comes first, with its tests
(D-17).

### 18.4 Sub-steps

One commit each, every check passing:
- **8a. Contracts:**
  - `iotc_fwd.h`;
  - the `fwd` domain's and the local file's JSON Schemas, with examples;
  - the AsyncAPI channels;
  - the `fwd` log events in `log-events.md`;
  - a CMake option `IOTC_FWD`, building nothing yet.
- **8b. The client and the PAL:** section 18.3, with unit tests:
  - retain handling;
  - Receive Maximum;
  - the PAL's watch, in `test_pal_linux.c`.
- **8c. The local leg:** PoC-3's `local_leg.c`, completed:
  - the down direction: QoS 0 and 1 publishes, packet IDs, resending with
    DUP after a reconnect, PUBACK read;
  - the broker's Server Keep Alive, Maximum Packet Size and Receive
    Maximum;
  - unit tests on bytes;
  - a fuzz target, run briefly by `scripts/check.sh` (SEC-1).

  Done in `src/fwd/local_leg.c`, with these choices:
  - **Its memory is the caller's:** the receive and send buffers and the
    down packet IDs. The receive buffer's size is the Maximum Packet Size
    the leg announces. The send buffer holds a whole down publish, which
    is copied into it, as coreMQTT's codec writes one packet at a time.
  - **Down QoS 1 publishes keep their IDs** until the broker's PUBACK.
    After a reconnect that kept the session, the forwarder sends them
    again, with DUP set, in the order first sent and before any new one;
    the leg refuses any other order. Without the session they are
    forgotten, and go again as new ones.
  - **The broker's limits are kept:** its Server Keep Alive replaces ours,
    if it is shorter;
    a publish larger than its Maximum Packet Size, or retained when it has
    no retain, is refused, for the forwarder to drop; its Receive Maximum
    holds QoS 1 back. A broker whose Maximum QoS is 0 is of no use: the
    connection ends with the new reason `limits`.
  - **The subscription asks for Retain Handling 1** (FWD-12) and Retain As
    Published, so a rule decides on the flag.
  - **The session's state is reported first,** as soon as CONNACK is read,
    before anything that may end the connection. The fuzz target found
    the bug this prevents: a new session whose SUBSCRIBE was too large for
    the broker ended the connection without saying that the down
    publishes in flight were forgotten.
  - **Fuzzing:** `tests/fuzz/fuzz_local_leg.c` checks the leg's packet IDs
    against what the forwarder would track, beyond the sanitizers. With
    the `fuzz` preset it runs under libFuzzer, ASan and UBSan; in the
    other builds it runs its seeds, `tests/fuzz/corpus/`, as a unit test.
    After the fix, 3.7 million inputs in two minutes found nothing.
- **8d. Rules:** parsing the rules from JSON and checking them (FWD-5 to
  FWD-10, FWD-28), and building target topics. Unit tests for each check
  and each refusal, and a fuzz target for the rule set. The JSON reader
  gains a walk over an array's members, which the `rules` array needs,
  with its own unit tests.

  Done in `src/fwd/rules.c`, with these choices:
  - **The JSON reader** gains `iotc_json_get_arr()` and
    `iotc_json_items()`, which walk an array's items as
    `iotc_json_each()` walks an object's members.
  - **A rule set is the caller's memory,** a table of `max_rules` rules
    with their strings copied in, about 560 bytes each. The forwarder
    keeps two, the one in use and the one being checked, and swaps them
    between two messages (FWD-29).
  - **Every refusal is one `iotc_fwd_why_t`,** with the rule's name when
    one rule is at fault, and the set is refused whole (FWD-28). A member
    the schema doesn't know, or one given twice, is refused, as proposed
    in architecture section 11.6, gap 1.
  - **Strings are taken as written.** The reader doesn't decode JSON
    escapes, so a string with a backslash or a control character is
    refused, and the schema's patterns now say so.
  - **The fixed part's check** (FWD-8) builds the template with each
    placeholder as one character, and the forwarder checks it below the
    target namespace, as a topic, against the cloud profile.
  - **`{n}` is the source topic's n-th level,** as FWD-6 has it, not the
    n-th wildcard. The examples had `telemetry/{1}` for
    `sensors/+/data`, which gives `telemetry/sensors`: they now have
    `{2}`.
  - **`{#}` may be no level,** as `#` matches its parent too: `stats/#`
    matches `stats`, and `stats/{#}` gives `stats/`. The forwarder checks
    each target as a topic, and drops one that isn't (FWD-8).
  - **Fuzzing:** `tests/fuzz/fuzz_rules.c` takes a rule set and topics,
    and checks that no topic matches two rules of a direction and that
    no target holds a wildcard. 15.8 million inputs in two minutes found
    nothing.
- **8e. The forwarder:**
  - up: slots, the acknowledgement after the cloud's, republishing after
    `IOTC_PUB_FAILED`, messages kept across a local reconnect, the QoS 0
    pool, the rate limit, the gate as a stall;
  - down: the buffer and its drops;
  - stalls, counters, log events, and the domain applied between two
    messages (FWD-29, FWD-30).

  Unit tests use the fake PAL and the fake broker for the cloud, and the
  leg's bytes for the local side.

  Done in `src/fwd/fwd.c`, with these choices:
  - **A slot holds its message.** `iotc_publish()` doesn't copy the
    payload (API-5), so each of the window's slots has `max_message`
    bytes, and so does each of the 4 QoS 0 buffers.
  - **A slot outlives a local reconnect.** When the cloud acknowledges a
    message that an earlier connection delivered, the slot waits for
    the broker to send the message again. The PUBACK then goes, and the
    message isn't forwarded twice. If the broker has lost the session,
    the slot belongs to the forwarder alone: it is still forwarded, and
    no PUBACK goes for it.
  - **Reads pause while the forwarder alone holds slots.** Until the
    cloud acknowledges them, a new session could fill a window that has
    fewer free slots. During a long cloud outage the local connection
    then times out, and is opened again, until the cloud is back. The
    broker keeps the session meanwhile, so nothing is lost. A QoS 1
    message that finds no free slot anyway ends the connection
    (`overrun`), and the broker sends it again later.
  - **Up is at least once.** A PUBACK queued when the local connection
    ends is lost with it, and the broker sends the message again.
  - **Stalls:** the window full, the gate (`IOTC_E_GATED`), the cloud
    disconnected, and the rate limit. `publish_per_s` is 0, no limit,
    by default, as the profile's limit isn't readable from the client.
  - **The down buffer is a compacting queue.** It drops the oldest QoS 0
    message not yet sent first, then the oldest such QoS 1, and refuses
    the new message only when nothing else can go (FWD-17).
  - **The down subscription is made on each connection,** as
    registration's is, since `iotc_subscribe()` needs one.
  - **The domain's check doesn't get the version,** so a set that the
    domain refuses logs `fwd.rules` with an empty `rule_set`.
  - **`fwd.local` logs every state.** A failure to open the socket is
    logged only when its cause changes, so a broker that is down
    doesn't fill the log.
  - **Configuration domains get the version:** `apply()` takes it as a
    third argument, so `fwd` can report the rule set's version (FWD-31).
- **8f. Linux:**
  - `fwd_linux.c`;
  - the local file (FWD-33);
  - the reference program, the `--forwarder FILE` option of `iotc-ref`
    (decision 3);
  - system tests from PoC-3's scenarios in `tests/system/`, against a real
    Mosquitto: templates, QoS policy, a held cloud, a killed forwarder,
    a restarted local broker, the flood, refused rule sets (FWD-23).

  Done, with these choices:
  - **The `fwd` preset** builds `iotc-ref` with the client's sizes for
    the forwarder's defaults: 17 QoS 1 slots, a 17 KiB MQTT buffer and a
    34 KiB send queue, in `config/iotc_fwd_config.h`, which CMake's new
    `IOTC_CONFIG_FILE` names. The `gcc` and `gcc311` builds keep the
    small device's sizes. Decided by the owner on 2026-12-11.
  - **The local file's 0s:** `app_reserved_slots` and `stall_report_ms`
    start at 1 in the schema, as 0 means the default in
    `iotc_fwd_config_t`. Decided by the owner on 2026-12-11.
  - **`src/fwd/fwd_linux.c`** has the local socket and the loader. The
    loader refuses what the schema refuses, a member it doesn't know or
    one given twice included, and `IOTC_FWD_WHY_INVALID` says why.
    Without `fwd` in the file, the forwarder starts with no rules, and
    forwards nothing until the cloud sends some. The password is the
    first line of `password_file`.
  - **`iotc-ref --forwarder FILE`** takes the memory with `malloc()`, as
    an application may, and stops with exit code 1 when the file, the
    configuration or its rules are refused. With `--register`, the cloud's
    `fwd` domain is one of its domains. As it stops, it logs
    `app.fwd_stats` with the counters.
  - **The system tests**, `tests/system/test_forwarder.py`, run on the
    `fwd` build, which `scripts/check.sh`'s `system` step adds. The local
    broker is the harness's Mosquitto with a plain listener and a Unix
    socket. The tests cover the templates both ways and a loopback TCP
    broker. They cover QoS 1 through a held cloud, with the QoS 0 drops
    and the stall reported, and a forwarder killed while the window is
    full. They cover a flood of 300 messages, in order, a restarted
    local broker, and messages queued while the forwarder was away.
    Refused rule sets are tested both from the file (overlap, and
    namespaces) and from the cloud, which keeps the old set.
- **8g. The integrator's guide and figures:**
  - the broker's settings (FWD-34) and the window's sizing (FWD-15);
  - the module's code and memory, measured as its own line, not in MEM-1
    or MEM-2 (FWD-1).

  Done in [forwarder-guide.md](forwarder-guide.md), with these choices:
  - **A guide of its own,** for the integrator who builds the forwarder
    in. The cloud's side (CLOUD-6) is
    [cloud-guide.md](cloud-guide.md).
  - **The memory figures** are `iotc_fwd_memory()`'s on x86-64, with
    the formula they follow, within a KiB. The `fwd` build's `iotc_t` is
    55,008 bytes, against 4,816.
  - **The code figures** come from `scripts/size.sh fwd`: the module's
    objects alone, the portable part on a Cortex-M4 at `-Os` (11,777
    bytes), and the Linux part on x86-64 (5,161 bytes). The coreMQTT
    functions the local leg calls aren't counted, as the client links
    most of them anyway.
  - **The broker's settings are checked** by the system tests, whose
    local broker has persistence and a queue limit. `stall_check.py`'s
    `noack` mode stays in `poc/forwarding/` as the measurement behind
    them.

**Tests carried over from PoC-3:** the leg's unit tests and fuzz target,
`test_leg.py`'s scenarios, and `stall_check.py`'s `noack` mode as a check
of the broker settings that the integrator's guide recommends.

### 18.5 Decisions

**Decided by the owner on 2026-12-11,** each as recommended:

1. **MQTT 5 only, for both legs.** The forwarder builds only with the
   client's MQTT 5 build. The local leg needs Receive Maximum, which MQTT
   3.1.1 doesn't have, and a 3.1.1 leg would need coreMQTT 2.3.1's other
   codec API (PoC-3, finding 42). Mosquitto has spoken MQTT 5 since 1.6
   (2019).
   - Decided: yes.
   - Not chosen: a 3.1.1 leg that relies on the broker's
     `max_inflight_messages` for its window.
2. **The memory is the caller's,** one block sized by
   `iotc_fwd_memory()` (section 18.2).
   - Decided: yes, so the library never allocates, and a FreeRTOS port
     can use a static block.
   - Not chosen: `malloc()` once in `iotc_fwd_init()`, which is simpler
     but Linux-minded.
3. **The reference program.** Architecture section 11.1 left open whether
   a forwarding program is part of what we deliver.
   - Decided: `iotc-ref` gains `--forwarder FILE`. It is the
     reference that integrators copy and that the system tests run, not a
     separate daemon to maintain.
4. **The largest message.** The forwarder's build sets the client's
   buffers. The local file's `max_message` must fit within them, and is
   refused at start if it doesn't.
   - Decided defaults for that build: 16 KB messages, a window of 16 and
     a 256 KB down buffer. In all, `iotc_fwd_memory()` gives 682,624 bytes,
     about 667 KiB, measured in step 8e: 320 KiB for the window's and the
     QoS 0 messages, 256 KiB of down buffer, 36 KiB for two sets of 32
     rules, and 48 KiB of the local leg's buffers. The first estimate,
     about 300 KB, was too low.
   - The small devices' build is unchanged.
5. **The order** of section 18.4: contracts first, then the client's
   additions, the leg, rules, the forwarder, and Linux last.

## 19. Step 9: configuration kept across a restart (CFG-6)

Planned on 2026-12-11, with the owner's decisions at the end.

**Scope:** the registration module keeps each configuration domain it
applies, and applies it again at the next start, checked as a received
domain is (CFG-6). This needs a storage interface in the PAL contract;
the Linux PAL implements it with files. FreeRTOS gets the interface but
not yet a store (decision 4). CFG-5's behaviour stays for a PAL without
storage, and for a device whose store holds nothing usable.

### 19.1 What is stored

A domain's message as received, behind a small header that the module
writes and checks:

| Bytes | What |
|---|---|
| 4 | magic `IOTC` |
| 1 | the record's format, 1 |
| 3 | reserved, 0 |
| 4 | the message's length, little-endian |
| 4 | CRC-32 (IEEE) of the message |
| n | the message: `{"v":1,"version":"…","settings":{…}}`, as it came from `c2d/{serial}/config/{domain}` |

One record per domain, named by the domain's name (at most 32 characters
from `[a-z0-9_-]`, common.schema.json), so a PAL can use the name as a
file name or a key. The version is inside the message, so the version
and the settings it names are always written together.

The CRC catches a write cut short by a power loss, which a PAL can then
leave as it is. The PAL doesn't have to make writes atomic, but Linux's
can, at no cost. The module's check catches the rest: a firmware
update that changed a domain's rules, or a handler that no longer
exists.

### 19.2 The PAL's interface

```c
/* --- Storage (CFG-6), optional ------------------------------------------- */

/* Read the record named name into buf. IOTC_E_NOT_FOUND if there is none,
 * or the PAL has no storage; IOTC_E_TOO_LARGE if it doesn't fit cap. */
iotc_status_t pal_store_read(iotc_pal_t *p, const char *name, uint8_t *buf, size_t cap, size_t *len);

/* Replace the record named name with the parts, in order. IOTC_E_NOT_FOUND
 * if the PAL has no storage. May block for as long as the medium takes. */
iotc_status_t pal_store_write(iotc_pal_t *p, const char *name, const iotc_blob_t *parts, size_t n);

/* Remove the record named name, if there is one. */
void pal_store_erase(iotc_pal_t *p, const char *name);
```

The record goes in as two parts, the header and the message, so neither
the module nor the PAL needs a buffer for the whole of it. A PAL without
storage implements the three functions in about six lines.

### 19.3 In the module

- **At start,** at the end of `iotc_reg_init()`, the module reads the
  record for each domain it has, the client's and the application's.
  The buffer is the client's MQTT receive buffer, unused before the
  first connection. A domain can't be larger than that buffer
  anyway (CFG-9), so this costs no RAM. A record that passes its CRC goes
  through the same code as a received domain: it is parsed, checked and
  applied. A domain that would apply from the next connection applies
  now, because no connection has started yet. Its version is reported
  in the registration (CFG-4).
- **A record that fails,** whether on its CRC, its format or its
  handler's check, is erased. The domain keeps its defaults and version
  0, and the cloud sends it again after the registration (CFG-6). The
  application's handlers must be ready to apply settings when
  `iotc_reg_init()` is called.
- **When a domain is applied,** inside the client's read, the module
  writes its record before it queues the acknowledgement. So "applied"
  means "kept", unless the write failed: the domain still applies, its
  failure is logged, and the next start reports version 0, so the cloud
  sends it again. A domain that arrives again with the version already
  stored, because an acknowledgement was lost, is applied without being
  written again. This spares the flash.
- **What the application sees:** the event `IOTC_REG_EV_CONFIG`, with a
  new field `restored`. It is true for a domain applied at start, and
  for a stored domain refused there, whose `reason` is the handler's.
- **Logs** (contract version 1, new numbers in module `reg`):
  `cfg.restored` (info, or warn if discarded) with `domain`, `cfg_result`
  and, when discarded, `why`: `crc`, `format` or the handler's refusal;
  and `cfg.store_failed` (warn) with `domain` and `error`.
- **Memory:** no new buffers. The header is 16 bytes on the stack, and
  the code is perhaps 150 lines in a new `src/reg/store.c`.

### 19.4 The Linux PAL

`iotc_pal_linux_config_t` gains `state_dir`. Each record is the file
`<state_dir>/<domain>.cfg`, written to a temporary file, flushed with
`fsync()`, renamed over the old one, and the directory flushed, so a
power loss leaves the old record or the new one. Without `state_dir`,
the PAL has no storage. `iotc-ref` gains `--state-dir DIR`. This is
about 50 lines, which as an optional feature fall outside PAL-6's count.

### 19.5 Tests

- **Unit,** with a store in the fake PAL:
  - a stored domain applied at start, and its version registered;
  - a record with a bad CRC, a record that doesn't parse, and a record
    the handler refuses: each is erased, its domain keeps its defaults
    and version 0, and the log says why;
  - the same version again is not written;
  - a failed write still applies the domain, logs the failure and
    acknowledges "applied";
  - a domain applied from the next connection applies at start;
  - a PAL without storage behaves as CFG-5 says.
- **System,** with `--state-dir`:
  - the cloud sets `mqtt`'s keep-alive, the device restarts, its
    registration reports the version, and its CONNECT carries the new
    keep-alive without the cloud sending the domain again;
  - a damaged file: the device starts on its defaults with version 0,
    and the domain sent again is kept.

### 19.6 Sub-steps

- **19a. The contract and the module:** the PAL interface, the fake
  PAL's store, `src/reg/store.c`, the log events, unit tests. The Linux
  and FreeRTOS PALs get no-storage stubs. **Done** on 2026-12-11:
    - **The module:** `src/reg/store.c`, 160 lines. `config.c`'s parsing,
      checking and applying became `iotc_reg_take()`, which a received
      domain and a kept one share. The core gains
      `iotc_module_scratch()`: the MQTT buffer, before the first step.
    - **The forwarder's `fwd` domain is kept too,** as FWD-31 foresaw:
      after a restart the cloud's rules apply at once, not the local
      file's. Its docs change with 19b, when Linux keeps it.
    - **Log events** `cfg.restored` (0x0307) and `cfg.store_failed`
      (0x0308), and the reason `crc` (10).
    - **Seven unit tests** in `test_reg.c`, over a store in the fake PAL
      that a test carries across a restart.
- **19b. The Linux PAL's files,** `iotc-ref --state-dir`, system tests,
  docs (CFG-6 Done, as far as Linux). **Done** on 2026-12-11:
    - **`pal/linux/store.c`,** 132 lines, apart from the PAL's own count
      (PAL-6). A name outside the contract's characters is refused, so
      it can't be a path.
    - **`iotc-ref --state-dir DIR`.** Found on the way: `iotc-ref` set the
      telemetry domain's default after `iotc_reg_init()`, so a kept
      domain without `interval_s` would have stopped telemetry. Now set
      before.
    - **Tests:** the store in `test_pal_linux.c`; in
      `test_registration.py`, the domains kept across a restart (the first
      CONNECT has the kept keep-alive, and the cloud sends nothing) and a
      damaged record; in `test_forwarder.py`, the cloud's rules kept.
    - **CFG-6 is Partial:** done on Linux, FreeRTOS's store to come.
- **19c. FreeRTOS's store,** with the Nucleo's flash layout (decision 4).

### 19.7 Decisions

1. **When the record is written.**
   - Decided: in the client's read, before the acknowledgement, as
     section 19.3 says. It's simple and needs no buffer. A flash write
     holds up the loop for as long as the medium takes, but a domain
     arrives rarely, and only when its version changed.
   - Not chosen: copy the domain and write it in the module's step. That
     means a second buffer the size of the largest domain, to save
     milliseconds in a rare event.
2. **Which domains are kept.**
   - Decided: every domain except the client's `debug`. A restart then
     stays the way out of a log level that floods a UART or a disk. The
     cloud sends `debug` again after the registration if it still wants
     it. An application domain can opt out the same way, with a new last
     field in `iotc_cfg_domain_t`: `bool not_kept`, false (kept) when
     left out. A table written positionally then needs the field, or
     `-Wextra` warns of it.
   - Not chosen: `debug` kept too, which would also keep a level that was
     set to debug a boot.
3. **Integrity.**
   - Decided: the module's header and CRC (section 19.1). The PAL's
     part then stays small on any medium.
   - Not chosen: a PAL contract that requires atomic writes, which each
     flash driver would have to provide.
   - Since section 23: reconciliation needs each record replaced whole,
     so the contract asks it of a PAL. The FreeRTOS PAL's store gets it
     from LittleFS, not from the flash driver (section 24).
4. **FreeRTOS.**
   - Decided: no-storage stubs until the Nucleo's board port, where
     the store's place in flash is decided along with the settings area
     (architecture, section 10.3, flash wear).
   - Not chosen: a store in QEMU now. Its memory doesn't survive a
     restart of QEMU, so it would test little that the unit tests don't.
   - Replaced by section 24 on 2026-12-15: LittleFS on the board's flash,
     and in QEMU a flash kept in a host file, which survives a restart.

## 20. Step 10: MQTT 5 properties, and the forwarder passing them on (FWD-13)

Planned on 2026-12-12, with the owner's decisions at the end.

**Scope:** three of MQTT 5's publish properties in the client's API, sent
and received: the content type, the payload format indicator and the
message expiry interval (architecture, section 11.7). Then the forwarder
passes them on, both ways (FWD-13). Other properties, such as user
properties, the response topic and correlation data, stay out of the API,
and the forwarder drops them, as FWD-13 says.

### 20.1 The API

```c
/* MQTT 5's publish properties the client knows (FWD-13). */
typedef struct {
    const char *content_type;   /* UTF-8, not terminated; NULL: none */
    uint16_t content_type_len;  /* at most IOTC_CONTENT_TYPE_MAX */
    uint8_t payload_format;     /* 0: bytes (none sent), 1: UTF-8 */
    uint32_t expiry_s;          /* 0: none */
} iotc_props_t;

typedef struct {
    ...                         /* as now */
    const iotc_props_t *props;  /* NULL: none. Kept as the payload is, until IOTC_EV_PUBLISHED */
} iotc_msg_t;

typedef struct {
    ...                         /* as now */
    const iotc_props_t *props;  /* NULL when the message has none; valid during the call */
} iotc_rx_msg_t;
```

A pointer keeps both structs as they are for code that knows no
properties, and a zeroed `iotc_msg_t` sends none. The caller's memory
lives as long as the payload's, so the client copies nothing, as it
copies no topic or payload.

- **Checks** in `iotc_publish()`: the content type is well-formed UTF-8
  without U+0000, as MQTT requires (MQTT 5, 1.5.4), and fits
  `IOTC_CONTENT_TYPE_MAX`. The payload format is 0 or 1. The payload of
  format 1 isn't checked: that is the sender's word, as MQTT has it.
  The properties count in every size check.
- **Sending:** the properties are built on the stack for each PUBLISH,
  including a resend, with coreMQTT's property builder.
- **Receiving:** the three are read from coreMQTT's deserialized
  PUBLISH. A message with none of them gives `props` NULL.
- **The expiry counts down** (decision 3): the client notes the time of
  `iotc_publish()`, and each PUBLISH it sends, a resend too, carries
  what is left. A publish that runs out before it goes ends with a new
  result, `IOTC_PUB_EXPIRED`, and is never sent.

### 20.2 The forwarder

- **Up:** the local leg reads the three properties from the local
  broker's PUBLISH. The window keeps them with the message: the content
  type in the slot, up to `IOTC_CONTENT_TYPE_MAX`. The forwarder gives
  them to `iotc_module_publish()`, with the expiry less the time the
  message waited in the window; a message whose expiry ran out there is
  dropped and counted (`up_expired`).
- **Down:** `iotc_rx_msg_t`'s properties go into the down buffer with
  the message. The local leg sends them with the PUBLISH, the expiry less
  the time the message waited in the buffer; one that ran out is
  dropped and counted (`down_expired`).
- **Anything else** the broker or the cloud adds is dropped, as now.
- **Memory:** `iotc_fwd_memory()` grows by `IOTC_CONTENT_TYPE_MAX` and
  8 bytes for each window slot. Down, the properties take room in the
  buffer only when a message has them.

### 20.3 Tests

- **Unit, client** (`test_session.c`, `test_resume.c`): the three
  properties in the PUBLISH's bytes, read by the fake broker; none when
  `props` is NULL; the expiry less the time waited, on a resend too; a
  publish that ran out fails with `IOTC_PUB_EXPIRED` unsent; checks
  refused (bad UTF-8, too long, format 2); received properties given,
  and `props` NULL without them; the MQTT 3.1.1 build (decision 2).
- **Unit, forwarder** (`test_local_leg.c`, `test_fwd.c`): properties
  read and sent by the leg, kept in the window and the down buffer, the
  expiry less the wait, expired messages dropped and counted.
- **System** (`test_forwarder.py`): a sensor publishes with the three
  properties and a user property; the cloud receives the three and not
  the user property; and the other way. This needs properties in the
  harness's `MqttClient` (decision 5).

### 20.4 Sub-steps

- **20a. The client:** the API, sending, receiving, the expiry, unit
  tests, docs (api-design.md, section 4.3, and a new requirement,
  MQTT-11, for the properties in the API, if the owner wants one).
  **Done** on 2026-12-12:
    - **The API** as section 20.1 has it, with `IOTC_PUB_EXPIRED` and
      `IOTC_CONTENT_TYPE_MAX`. The core gains a UTF-8 check
      (`iotc_utf8_ok()`); topic names still aren't checked for UTF-8,
      as before.
    - **coreMQTT's property builder** behind `mqtt_api.h`, so the MQTT
      3.1.1 build compiles none of it. A received PUBLISH's properties
      are read as `server_reason()` reads an acknowledgement's, with the
      same workaround (UP-3).
    - **Five unit tests** in `test_session.c`: four for MQTT 5, one for
      the refusal in the 3.1.1 build. The fake broker reads and writes
      the three properties; the fixture's `reconnect()` now moves the
      clock forward only.
    - **Found by the system tests:** both reference applications filled
      `iotc_msg_t` field by field, without zeroing it, so `props` held
      whatever the stack had, and their replies failed. Now zeroed. An
      integrator's code written that way breaks the same way when the
      struct grows: the release notes must say so, and the examples
      zero the struct.
    - **No MQTT-11:** FWD-13 covers why the API has them; the owner can
      still ask for one.
- **20b. The harness:** properties in `MqttClient`'s publish and in the
  messages it receives, in tiny-test-harness (decision 5). **Done** on
  2026-12-12: tiny-test-harness 0.10.0 (MQTT-14), pinned in the
  Containerfile.
- **20c. The forwarder:** both ways, unit and system tests, FWD-13 Done.
  **Done** on 2026-12-12:
    - **The local leg** reads the three properties from the broker's
      PUBLISH and skips the others, and sends them on a down publish
      (`iotc_leg_msg_t`'s `props`), within `IOTC_LEG_PROPS_MAX`. Its
      reader is its own, a copy of the client's in `session.c`, since the
      leg uses only coreMQTT's codec.
    - **Up,** the window's slot keeps the properties as published, as
      the client keeps a pointer to them until `IOTC_EV_PUBLISHED`. Each
      publish, a retry too, carries the expiry less the time waited; a
      second not yet over still counts, as a server counts it. A message
      that ran out in the window, or in the client's queue
      (`IOTC_PUB_EXPIRED`), is dropped, its local PUBACK sent.
    - **Down,** the content type follows the payload in the down buffer.
      A message that ran out there is dropped before it is sent; one in
      flight before a reconnect goes again with an expiry of 1 s at
      least, as the broker's session expects it.
    - **A new drop reason,** `expired` (6), so `up.dropped[expired]` and
      `down.dropped[expired]` count by rule; and two counters,
      `up_props_dropped` and `down_props_dropped`. Decision 4 named only
      the first: down, a content type from the cloud that the local
      broker can't take (longer than `IOTC_CONTENT_TYPE_MAX`, or not
      UTF-8) is dropped the same way, since Mosquitto would end the
      connection over it and the message would come again and again.
      `iotc_module_props_ok()` makes the checks for both.
    - **`IOTC_CONTENT_TYPE_MAX` is 128** in `config/iotc_fwd_config.h`.
      The receive buffer's allowance for the broker's properties grows
      by as much, and the send buffer and the size check of
      `max_message` by `IOTC_LEG_PROPS_MAX`.
    - **Memory:** a window slot grows by 160 bytes, to about 400 bytes
      besides its payload; with the defaults, `iotc_fwd_memory()` gives
      686,208 bytes, up from 682,624. Code: 12,611 bytes, up from 11,777.
    - **A payload format other than 0 or 1 from the local broker**
      fails coreMQTT's decoding, so the leg ends the connection as for
      any malformed packet. A broker that checks what it forwards, as
      Mosquitto does, never sends one.
    - **Tests:** four in `test_local_leg.c`, five in `test_fwd.c`, three
      in `test_forwarder.py`: the properties both ways and a user
      property dropped, and a message that runs out while the cloud is
      away, and while the local broker is.

### 20.5 Decisions

1. **The properties as a pointer to a struct.**
   - Decided: `const iotc_props_t *props` in both message structs, as
     section 20.1 shows.
   - Not chosen: the fields inline in `iotc_msg_t`. Simpler to fill in,
     but every message, and every QoS 1 slot, grows by 16 bytes for
     properties most products never use.
2. **The MQTT 3.1.1 build.**
   - Decided: `iotc_publish()` refuses properties with `IOTC_E_ARG`, as
     `iotc_subscribe()` refuses retain handling there. A product that
     sets them learns at once that they can't go.
   - Not chosen: ignore them, which makes the same code work in both
     builds but loses the content type and the expiry unseen.
3. **The expiry.**
   - Decided: counted down from `iotc_publish()`, as MQTT has a server
     do (MQTT 5, 3.3.2.3.3), and a publish that runs out before it
     goes fails with `IOTC_PUB_EXPIRED`. This is what "what is left of
     it" in FWD-13 needs, and it stops a reconnect from sending stale
     messages.
   - Not chosen: the expiry sent as given, on every send. Simpler, but a
     message held through a long disconnect claims more life than it
     has.
4. **The content type's limit.**
   - Decided: `IOTC_CONTENT_TYPE_MAX`, a build setting, 64 by default
     and 128 in the forwarder's build. Up, a longer content type from the
     local broker: the message goes without it, and is counted
     (`up_props_dropped`), rather than lost.
   - Not chosen: dropping the message, which loses data for a label.
5. **The harness.**
   - Decided: properties in tiny-test-harness's `MqttClient`, in a
     harness release (0.10.0), as other test needs went into it. Other
     projects testing MQTT 5 devices can use it too.
   - Not chosen: paho-mqtt directly in this repository's tests, beside
     the harness's client. Faster, but a second way to talk to the
     broker in the tests, with its own journaling.

## 21. Step 11: the forwarder's tests, and a coverage step

Planned and started on 2026-12-12, at the owner's request: the forwarder
carries much of a gateway's data, so the scenarios it meets on that path
should all be tested, and the unit tests' coverage measured from now on.

### 21.1 What was missing

Measured with gcc's `--coverage`, the unit tests ran 90% of `fwd.c`'s
lines, but only 72% of its branch outcomes, and those missing were mostly
on the message path:

- the cloud refusing an up publish, or the client's session expiring it;
- the local broker sending more than the window (the overrun);
- down backpressure: the broker's Receive Maximum, a full send buffer,
  and local PUBACKs waiting for room in it;
- down messages the broker can't take: too large, retained without
  Retain Available, or refused in its PUBACK;
- a down buffer full of messages in flight;
- a lost local session with down messages in flight, and a message in
  flight whose expiry ran out (20c's rule, untested);
- up messages too large, or with a target topic too long;
- the local socket's failures: a connect in progress that fails or times
  out, a failed send, a failed read, a malformed packet.

FWD-12's evidence named `test_fwd.c`, but no test there checked the
retain flag.

### 21.2 Sub-steps

- **21a. Unit tests, and the coverage step.** **Done** on 2026-12-12:
    - **The coverage step** (`scripts/check.sh coverage`): the `cov`
      preset, the unit tests, then `scripts/coverage.py`, which gives
      each source file's lines and branch outcomes taken and fails below
      the file's floor in `scripts/coverage_floors.txt`. A floor is
      raised by hand when tests are added. Only the MQTT 5 build is
      measured; the Linux PAL's network code, the HTTP proxy and the
      resolver are carried by the system tests, which the step doesn't
      measure.
    - **19 tests** in `test_fwd.c`, 3 in `test_local_leg.c`, and bad
      local files and broker addresses in `test_fwd_linux.c`, for every
      item in section 21.1, the retain flag both ways, and the API's
      argument checks. None found a bug in the forwarder.
    - **The figures,** lines and branch outcomes: `fwd.c` 98% and 87%
      (from 90% and 72%), `local_leg.c` 98% and 85% (from 97% and 81%),
      `fwd_linux.c` 94% and 81% (from 93% and 72%). What stays untaken
      is mostly defensive: coreMQTT's decoder refuses a malformed
      property before the leg's reader could, and a PUBLISH that
      coreMQTT sizes but can't encode.
- **21b. System tests.** **Done** on 2026-12-12: six in
  `tests/system/test_forwarder.py`: messages at `max_message` both ways
  and one over it; the cloud dropping its connection in a flood, without
  loss; the retain flag end to end; the publish rate (FWD-18); the down
  buffer filling while the local broker is away (FWD-17); two sensors at
  once, each in order.
    - **They found a bug,** not in the forwarder: a TLS record over
      about 3.5 KB broke the client's connection, because PSA's buffer
      copies took two more records from Mbed TLS's pool (architecture,
      R-18). **The owner chose** to turn the copies off in every build
      (`MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS`). The memory tests, on
      Linux and the Cortex-M4, and `test_messages.py` now send a full
      16 KiB record, too large for the client's buffer, through the MQTT
      proxy (a broker keeps to the device's Maximum Packet Size), and
      check that it is dropped on the same connection. The pool's peak
      with headers is now 31,572 B on the Cortex-M4 and 35,476 B on
      Linux; the 38 KiB pool stays.
    - **MEM-4's rerun** found the network stack's heap one socket higher
      after 1,000 reconnects, when a close was lost (R-19). The owner
      accepted it; the test allows one socket. With two sockets, the
      network stack's RAM (MEM-6) is 19,652 B, in place of 13,220 B;
      `memory_report.py` gives both.
    - **For the next release's notes:** the copies are off, and a build
      with TF-M must turn them back on and size its pool for them.
- **21c. Fuzzing.** **Done** on 2026-12-12:
    - **The target** (`tests/fuzz/fuzz_local_leg.c`) sends properties on
      every other publish down: a content type whose length goes round
      from none to one byte over `IOTC_CONTENT_TYPE_MAX`, UTF-8 and an
      expiry. It reads the properties of each up message, so the
      sanitizers check their bounds. The leg passes them on as read; the
      forwarder applies the limits (`keep_props()`).
    - **A seed** (`props`, in `seeds_local_leg.py`): down messages with
      each property the leg keeps, with those it passes over (a user
      property, correlation data), and content types of 64 and 65 bytes.
    - **The figures:** on the same corpus, the target reaches 612
      edges, from 583. 916,415 runs in `check.sh`'s fuzz step found
      nothing in the leg.

## 22. Step 12: capabilities off until the cloud enables them

Planned on 2026-12-12, from the owner's review of the tour, with the
owner's decisions at the end. Before release 0.1.0.

**Why:** the registration reports `"telemetry": "0"`, the device has no
configuration of that domain from the cloud, and it then ran on its
defaults: telemetry on, every `--publish-every` ms. A cloud that wants to
know what a device is doing would have to know each firmware's defaults.
The owner's model instead:

1. **The cloud is authoritative** for the configuration it gives.
2. **The device starts with its configurable capabilities off.** A
   capability is something that sends data or acts, such as the
   application's telemetry or the forwarder's rules.
3. **The cloud enables explicitly** what it wants, with a complete
   domain.
4. **The device keeps what it was given,** at least for as long as it
   runs: across reconnects (as now, CFG-4), and across a restart where it
   has storage (CFG-6).

So `"0"` for a capability domain means "off", with nothing the cloud must
look up. A device the cloud has forgotten, or has never configured, does
nothing it wasn't asked to. The cost: after a restart without storage, the
device's capabilities are off until it has registered and the cloud has
sent its domains again, as CFG-5 already makes the cloud do.

**Not covered:** the client's own domains, `mqtt` and `debug`, are
parameters, not capabilities: a keep-alive or a log level has no "off".
They keep their built-in values, which the cloud guide lists for each
client version. A device that reports its built-in configuration's
identity instead of `"0"`, so the cloud can tell its defaults apart
(CFG-7's direction), is for advanced devices later, with its own design.

### 22.1 What changes

- **The contract and the requirements:**
    - a new requirement, CFG-10: a capability domain's capabilities are
      off until the cloud enables them; `"0"` means off; the cloud sends
      each domain complete, and a setting left out is off, not a default;
    - CFG-5 and FWD-31 changed to match, and the `config` section's
      description in `register.schema.json` and `api/asyncapi.yaml`;
    - client-plan.md, section 6 (and 6.3, which still says nothing is
      kept across a restart), the cloud guide's section 4, the forwarder
      guide.
- **The reference applications,** `iotc-ref` and the firmware's:
    - with the registration module, telemetry is off until the
      `telemetry` domain enables it: `{"enabled": true, "interval_s": N}`.
      A domain without `enabled`, or with `false`, turns it off. One
      with `enabled` and no `interval_s` is refused (`interval_s is
      needed when enabled`): nothing falls back to a default;
    - without the module, a product with no cloud configuration,
      `--publish-every` (`TAG_PUBLISH_EVERY`) sets the telemetry, as now.
      With the module, `--publish-every` is refused at start (exit 2), so
      no test or integrator relies on it by mistake.
- **The forwarder** (decision 2): with the registration module, it
  forwards nothing until the cloud's `fwd` domain arrives, or a kept one
  is restored (CFG-6). Its local file gives the local broker and the
  memory, as now. Rules in the local file are for a product without the
  module; `iotc-ref --register --forwarder FILE` with rules in FILE is
  refused at start (exit 2), not quietly ignored. `iotc_fwd_set_rules()`
  stays as it is: it is the application's call, and the guide says when
  to make it.
- **The tests:**
    - the system and firmware tests that start with `--register` enable
      telemetry by configuration, where they need it, through a helper;
    - the gate's tests use a command's reply instead of telemetry: the
      device subscribes to commands before the gate opens, and the
      reply to one sent then is refused at once (`IOTC_E_GATED`);
    - new tests: no telemetry after registering until the cloud enables
      it; a domain without `enabled` turns it off; `enabled` without
      `interval_s` refused; still enabled after a reconnect; after a
      restart, still enabled with `--state-dir` and off without it;
      `--register --publish-every` and `--register` with local rules
      refused; the forwarder forwards nothing after registering until
      the `fwd` domain arrives.
- **The tour:** after storing the registration, the cloud enables
  telemetry (`telemetry` version `"1"`, every 1 s); then the telemetry,
  a new interval, the command and the stop, as now. The quick start
  explains the model where the registration's `config` appears.

### 22.2 Sub-steps

- **22a. The contract and the documents.** **Done** on 2026-12-12:
  CFG-10 (Open until 22c), CFG-5, CFG-6's fallback, FWD-31 (Partial until
  22c); the `config` description in `register.schema.json`, the
  configuration channel in `api/asyncapi.yaml`, the local file's `fwd`
  in `fwd-local.schema.json`; client-plan.md, section 6 (6.3 now says
  what CFG-6 built); the cloud guide's section 4, with the parameter
  domains' built-in values; the forwarder guide; architecture.md's
  section on applying rules; `fwd.rules` in log-events.md. No code
  changes: the reference applications and the tests still start
  telemetry and local rules as before, until 22b and 22c.
- **22b. The reference applications and their tests.** **Done** on
  2026-12-12:
    - `iotc-ref` and the firmware's application: a `telemetry` domain
      without `enabled` turns telemetry off; `enabled` without
      `interval_s` is refused (`interval_s is needed when enabled`);
      with registration, `--publish-every` (`TAG_PUBLISH_EVERY`) is
      refused at start, with exit 2. The default the domain fell back
      to (`every_default`) is gone.
    - The cloud handler's `enable_telemetry()`, for the tests that need
      telemetry after registering. The gate's test uses a command's
      reply on the first connection; on the second, the telemetry
      enabled on the first is gated, which shows it was kept across the
      reconnect.
    - New: telemetry off until enabled, and off again without
      `enabled`; `enabled` without an interval refused; off again after
      a restart without storage; `--publish-every` refused with
      registration, on Linux and on the firmware. The tour follows the
      model (22d).
    - The domain's interval is in whole seconds, at least 1, so tests
      that published every 100 to 500 ms now publish every second once
      enabled.
- **22c. The forwarder's start with registration.** **Done** on
  2026-12-12, in the same change as 22b, since `iotc-ref` loads the
  local file: it now reads it before `iotc_init()`, with the options,
  and with registration refuses a file whose `fwd` has rules (exit 2)
  and doesn't call `iotc_fwd_set_rules()`. The tests' local file can
  leave `fwd` out (`cloud_rules=True`). New: nothing forwarded before
  the cloud's rules (counted as `up_no_rule`); rules in the local file
  refused with registration. The guide changed in 22a.
- **22d. The tour and the quick start.** **Done** on 2026-12-12: the
  tour (`tests/system/test_tour.py`, `scripts/tour.sh`) shows the gate
  with a command sent too early, 1.5 s with no telemetry after the
  registration is stored, then the cloud enabling it; the quick start
  explains the model where the registration's `config` appears, with
  excerpts from a run. The CHANGELOG states the model. Then the release,
  with its checks and figures (maintaining.md, section 2).
- **22e. A failed first handshake on FreeRTOS.** **Fixed** on
  2026-12-12. The release's `memory.sh firmware` failed once: the
  first TLS handshake ended with `conn.failed error=-76`
  (`MBEDTLS_ERR_NET_RECV_FAILED`) after the server hello, and the device
  connected on its retry. The PAL didn't say which Plus-TCP error it
  had, so it now logs one it can't map before failing the connection:
  `sock.send_error` and `sock.recv_error` (0x0502, 0x0503; log-events).
  With them, 1 run in 40 of the case that failed showed `-EINTR`. The
  connect handler signals the socket to wake `FreeRTOS_select()`; when
  `pal_wait()` has the socket out of the set at that moment, Plus-TCP
  keeps the signal on the socket, and its next receive returns `-EINTR`
  once. `sock_error()` now takes `EINTR` as "try again": 40 runs after
  the fix had no socket error and no failed attempt. The FreeRTOS PAL
  has no unit tests, so the firmware's system tests are its tests.
  MEM-6's measurement (`test_pool_and_stack`) now checks that the
  16 KiB record leaves the connection up, rather than that no attempt
  ever failed. The same checks found a race in the forwarder's tests:
  `wait_ready()` returned at CONNACK, before the cloud leg's
  subscription was acknowledged, so a message published in between was
  lost. It now waits for the subscription too.

### 22.3 Decisions

Decided by the owner on 2026-12-12:

1. **Capabilities only.** Capability domains start off, and `"0"` means
   off. Parameter domains (`mqtt`, `debug`) keep safe built-in values,
   documented for each client version.
2. **The forwarder's local rules only without registration.** With the
   registration module, nothing is forwarded until the cloud's `fwd`
   domain arrives; the local file keeps the broker and memory. A product
   without the module uses the local file's rules.
3. **Before 0.1.0:** nobody has built against the contract yet.

Proposed with the plan, for the owner's review: refusing
`--register --publish-every`, and `--register` with local rules, at
start rather than ignoring them; and `enabled` without `interval_s`
refused rather than given a default.

## 23. Step 13: the configuration reconciliation module

Built on 2026-12-14, with the owner's decisions at the end. It moves the
C spike of [config-reconciliation.md](config-reconciliation.md) into the
client as a module (requirements, section 4.12: RCN-1 to RCN-19). The
PoC's README, "The module inside the client", has what was measured.

**Scope:**
- the device's side, from the spike, as an optional module on the module
  interface (RCN-1), with the application's domains;
- its records in the PAL's storage (RCN-14);
- the registration's announcement and gate (RCN-4);
- log events (RCN-18);
- the topics and messages, in an AsyncAPI document of their own;
- the reference application's `--recon`, and system tests against the
  PoC's cloud (RCN-19).

Not in this step:
- storage on FreeRTOS, whose PAL had none yet (section 19, decision 4):
  section 24 gave it one;
- local edits in the reference application, which has no verifier;
- the client's own `mqtt` and `debug` as reconciled domains.

### 23.1 Layers

The second configuration model, kept apart from section 15's (decision
1): its own files, its own requirements and its own log module. It shares
only the registration module's registration and gate, and the PAL's
storage.

```mermaid
flowchart TB
    App["Application: its domains, local edits"]
    subgraph Recon["Reconciliation module, src/recon/"]
        API["iotc_recon.h, recon.c: the module,<br/>topics, records, log events"]
        Dev["recon_device.c: the model's device side,<br/>no I/O, from the spike"]
        CBOR["recon_cbor.c: deterministic CBOR,<br/>checked without recursion"]
        PSA["recon_psa.c: SHA-256, and the example<br/>licence verifier, on PSA Crypto"]
    end
    Reg["Registration: iotc_reg.h,<br/>config section and gate"]
    Client["The client: iotc.h, iotc_module.h"]
    PAL["PAL: pal_store_read_at, pal_store_write"]
    App --> API
    App --> Reg
    API --> Dev
    Dev --> CBOR
    API --> PSA
    API --> Client
    Reg -.->|"iotc_recon_announce"| API
    API --> PAL
```

| File | What |
|---|---|
| `include/iotc/iotc_recon.h` | the module's API and its complete type |
| `include/iotc/recon/` | the device's side, its CBOR, its PSA hooks, and the build's limits (`recon_config.h`), which the PoC builds too |
| `src/recon/recon.c` | the module: topics, the device's hooks on the client and the PAL, the application's domains, log events |
| `src/recon/recon_device.c`, `recon_cbor.c`, `recon_psa.c` | from the spike, unchanged but for what section 23.3 says |
| `pal/include/iotc_pal.h` | `pal_store_read_at`, and records replaced whole |
| `include/iotc/iotc_reg.h` | the `config` section's writer, `config` and `config_ctx` |
| `pal/include/iotc_log_ids.h`, `docs/log-events.md` | the log module `recon` |
| `api/schemas/register.schema.json` | the announcement, beside the domains' versions |
| `api/asyncapi-recon.yaml`, `api/schemas/recon/` | the topics and messages, apart from `asyncapi.yaml`'s; CBOR described as JSON Schema can, a byte string as hex (`check_api.py`'s `cbor_as_json`) |

### 23.2 The API

```c
typedef struct {
    const char *name;           /* [a-z][a-z0-9_]*, at most RECON_NAME_BYTES */
    uint32_t schema;            /* the firmware's schema version, from 1 */
    bool (*valid)(void *ctx, uint32_t schema, const uint8_t *content, size_t len);
    void (*apply)(void *ctx, const uint8_t *content, size_t len);   /* can't fail */
    long (*convert)(void *ctx, uint32_t from, const uint8_t *in, size_t len,
                    uint8_t *out, size_t cap);                      /* or NULL */
    const uint8_t *initial;     /* NULL: the empty map */
    size_t initial_len;
    void *ctx;
} iotc_recon_domain_t;

typedef struct {
    const iotc_recon_domain_t *domains;     /* kept, not copied */
    size_t n_domains;                       /* at most RECON_MAX_DOMAINS */
    iotc_recon_verify_fn verify;            /* NULL: every local edit is refused */
    void *verify_ctx;
    uint32_t resend_ms;                     /* 0: 10 s */
} iotc_recon_config_t;

/* After iotc_init(), before the first step: applies every domain. */
iotc_status_t iotc_recon_init(iotc_recon_t *r, iotc_t *c, const iotc_recon_config_t *cfg);

/* The registration's config section (iotc_reg_config_t's config). */
iotc_status_t iotc_recon_announce(iotc_json_writer_t *w, void *ctx);

/* The loop's task: a technician's edit, under a licence. */
recon_result_t iotc_recon_local_edit(iotc_recon_t *r, const char *domain, const uint8_t *content,
                                     size_t len, const uint8_t *licence, size_t licence_len,
                                     uint64_t now, int32_t reason);

long iotc_recon_content(iotc_recon_t *r, const char *domain, uint8_t *buf, size_t cap);
iotc_recon_state_t iotc_recon_state(const iotc_recon_t *r);
```

**Choices in it:**
- **The registration module registers; this one configures** (decision
  2). With `iotc_reg_config_t`'s `config` set to `iotc_recon_announce`,
  the registration's `config` section is the module's announcement, and
  the registration module subscribes to its acknowledgement only, not to
  `config/+`. It refuses domains of its own beside it: one model at a
  time.
- **The full report waits for the gate** (REG-8), and for the module's
  subscription. The cloud then has the device's limits before the first
  report, and its answers can arrive.
- **Every message goes through `iotc_module_publish()`,** at QoS 0. The
  gate holds the application's publishes, not the module's. QoS 0 is
  serialised at once, so the device's one message buffer is free again
  when the call returns.
- **The application's domains are a table,** checked whole at start:
  names, no duplicates, an `apply` for each. A content the application
  can't apply has to fail `valid` first: `apply` can't fail.
- **`valid` and `apply` are callbacks of the loop** (EVT-6). For a
  change, they run inside the client's read, as a subscription's
  callback does, and the change's records are written there too, as the
  registration module writes a domain it applies. They must return
  quickly, and may use the public API as any callback may. Only the
  module's own messages wait for its step (section 23.3). For a local
  edit, they run in `iotc_recon_local_edit()`'s caller, the loop's task.
- **Its memory is the caller's struct,** 4,088 B on x86-64 with the
  defaults, of which 1,920 B is the message buffer
  (`RECON_MAX_PACKET`). It allocates nothing.

### 23.3 What changed from the spike

- **Messages are answered in the step that read them** (RCN-11). A
  message arrives inside the client's read, where nothing may be
  published. The device now marks what it owes (a full report, a
  domain's report, a rejection, a content, the audit), and
  `recon_flush()`, from the module's step, sends it in that order. A
  send the client can't take (`IOTC_E_FULL`) leaves the rest owed, and
  the step tries again 100 ms later.
- **The send hook returns whether the message went,** and the apply
  hook is new: the device calls it after a change or a local edit is
  stored.
- **The CBOR checker is a loop,** over an array of the open containers,
  `RECON_MAX_DEPTH` long, in place of a recursion (EVT-9, clang-tidy's
  `misc-no-recursion`). Its frame is 200 B on a Cortex-M4.
- **The client's defaults:** `RECON_DOMAIN_BYTES` 512, within the
  client's 1 KB receive buffer, and `RECON_MAX_PACKET` the send queue's
  2 KB less 128 B for the topic and the header.

### 23.4 Storage

Each record is replaced whole by the PAL, and a part of one can be read
(decision 3):

```c
/* Read up to len bytes of the record named name from offset; *got says
 * how many, 0 past its end. IOTC_E_NOT_FOUND if there is none. */
iotc_status_t pal_store_read_at(iotc_pal_t *p, const char *name, size_t offset,
                                uint8_t *buf, size_t len, size_t *got);
```

The records are `recon_c`, the counters; `recon_d<slot>`, a domain's
header and content; and `recon_e<n>`, an audit event. The device's
recovery needs each write to be all or nothing: an event is written
before its domain, and a start voids an event whose domain was never
written. Section 19's registration records have a CRC and don't need
that. Linux's writes were already atomic: a temporary file, renamed. The
partial read lets the device read a content, or an event's counts,
without its whole record in RAM.

### 23.5 Tests

| Where | What |
|---|---|
| `tests/unit/test_recon.c` | 16 tests on the fake PAL and broker: start from storage, from the initial content and through a conversion; reports and resends; changes, rejections, fetches; local edits and the audit; a restart; the gate and the announcement; log events |
| `tests/unit/test_log.c` | the `recon` vocabularies against their enums |
| `tests/unit/test_pal_linux.c` | `pal_store_read_at` |
| `tests/system/test_reconciliation.py` | `iotc-ref --register --recon` against the PoC's cloud over Mosquitto, MQTT 5 and 3.1.1, every message checked against its schema |
| `poc/config-reconciliation` | the PoC's tests and randomised runs, and the QEMU replay, on the same sources |

### 23.6 Decisions

Decided by the owner on 2026-12-14:

1. **Two models, kept apart.** The registration module's configuration
   and reconciliation stay separate in the repository: their own
   requirements, files and documents. Both are prototypes, so nothing
   migrates between them.
2. **The registration module registers; the reconciliation module
   configures,** through the registration's `config` section.
3. **Atomic records are the PAL's.** The PAL contract asks for a record
   replaced whole, and for a partial read, rather than the module
   building them on a simpler store.
4. **The module, then a system test:** the module and its unit tests
   first, then the reference application against the PoC's cloud over a
   broker, before the formal documents.


## 24. Step 14: storage on FreeRTOS

Planned on 2026-12-15 and done the same day. It gives the FreeRTOS PAL
the store that section 19 left as stubs (decision 4 there), for the
registration module's domains (CFG-6) and the reconciliation module's
records (RCN-14), which need each record replaced whole (section 23.4).

**Chosen by the owner on 2026-12-15:**
- **LittleFS** under the PAL's store, pinned by `scripts/fetch.sh` as the
  other third-party code is (CODE-3). It is copy-on-write and made for
  power loss. Our tests check our use of it, not a design of our own.
- **No hardware yet:** the store is built and proven on the host and in
  QEMU. The STM32C5's flash driver waits for the Nucleo's board port.

**Done:**
- a flash interface under LittleFS, and a store on it that any PAL
  without a file system can use;
- a simulated flash for the unit tests, which enforces the STM32C5's
  rules and cuts power at every program and erase;
- the FreeRTOS PAL's `pal_store_*` on that store;
- in QEMU, a flash kept in a file on the host through semihosting, so it
  outlives a restart of QEMU, which section 19's decision 4 found
  missing;
- the reference firmware with `recon`, and firmware tests against the
  PoC's cloud across restarts and power cuts.

Not done: the STM32C5's flash driver, which waits for the board.

### 24.1 The flash the store must live with

The STM32C5's main flash, from ST's material (to be checked against the
reference manual when the port is done):

| | |
|---|---|
| Erase | 8 KB pages, about 10,000 cycles each |
| Program | 128 bits (16 B) at a time, each row once per erase |
| ECC | 9 bits per 16 B row: a row whose program was cut may read back as an ECC error |
| Data flash (EDATA) | 16-bit programs; its page size is given as 2 KB in one place and 6 KB in another |

So the store never rewrites bytes in place: it commits by writing new
rows. LittleFS does exactly that, with `prog_size` 16 and `block_size`
8 KB. A row cut mid-program is the case to watch. On the chip, reading
it can raise an ECC fault, which the driver catches and reads as zeros
(decision 2).

### 24.2 Layers

| File | What |
|---|---|
| `third_party/littlefs/` | LittleFS v2.11.3, pinned by tag; no heap, no prints |
| `pal/include/iotc_flash.h` | The flash interface: its geometry, `read`, `prog` of whole 16 B rows, `erase` of a page; errors as LittleFS's; a row an ECC fault makes unreadable reads as zeros |
| `pal/include/iotc_store_lfs.h`, `pal/common/iotc_store_lfs.c` | The store on LittleFS: one file a record, named as the record; written to `<name>.t` and renamed over the record; mounted with any half-done rename finished and temporary files removed; formatted only when there is no file system; remounted after an error (section 24.6) |
| `pal/freertos/iotc_pal_freertos.c` | `pal_store_*` on the store, on the board's flash (`iotc_pal_freertos_config_t.flash`); logs `store.formatted` and `store.failed` |
| `boards/mps2-an386/flash_file.c` | QEMU's flash: a file on the host through semihosting, 32 pages of 8 KB; a test setting cuts power at the Nth program or erase, leaving a cut program's rows as zeros. TEST ONLY |
| `tests/unit/sim_flash.c` | The simulated flash: the STM32C5's rules, cuts at any operation |
| `app/freertos/iotc_ref_fw.c` | The reference firmware's `flash_file`, `flash_cut` and `recon` settings |

**The write, whole or not at all.** `iotc_store_lfs_write` writes the
parts to `/<name>.t`, closes it, and renames it over `/<name>`. LittleFS
commits the rename in one step: until then, the old record is what a
restart finds. A name has no `.`, so a temporary file is never a record.

**Who calls it.** Only the client's loop task, so the store needs no
lock of its own. A write holds up the loop for as long as the flash
takes: an 8 KB page erase is milliseconds, and happens only when
LittleFS compacts.

### 24.3 Tests

**On the host** (`tests/unit/test_store_lfs.c`), with the store and
LittleFS over the simulated flash. The simulated flash refuses what the
chip can't do: a program that isn't a whole, aligned 16 B row, or that
writes a row twice without an erase. It cuts power:
- before an operation, or after it;
- during a program: its rows left as they were, as written, or
  unreadable (an ECC error, read as zeros);
- during an erase: the page left as it was, erased, or unreadable.

A scenario writes records as the modules do: reconciliation's counters,
16 domains, 32 audit events and a registration domain, rewritten over 6
rounds, so LittleFS compacts and moves its metadata. Power is cut at
each of its operations in turn, in each of the 5 ways. After each cut
the store mounts again, and the test checks:
- every record reads back as its old or its new content, never a mix,
  and none is lost;
- the store takes further writes;
- no program or erase was one the chip would refuse.

Full, the store refuses a write with `IOTC_E_FULL` and keeps the old
record. The same test runs again under the address and undefined
behaviour sanitizers, with 3 rounds; it found a pointer LittleFS keeps
past our stack frame. The reconciliation's own recovery is already
proven given whole records (the PoC's `test_c_storage.py`), so these
tests check the property it relies on.

**In QEMU** (`tests/firmware/test_recon.py`), with the flash file:
- a new flash formatted once; the registration module's domains kept
  across a restart of QEMU, as `test_registration.py` does on Linux
  (CFG-6);
- the reference firmware with `recon` against the PoC's cloud, as
  `test_reconciliation.py` does, with a restart that keeps the state and
  a new cloud that fetches the content;
- power cut at each operation of a registration domain's write, and of
  reconciliation's start and change. After each cut the device has the
  old or the new content, takes the next, and with reconciliation it
  and the cloud agree again, with no format.

### 24.4 Sub-steps

All done on 2026-12-15:
- **24a.** LittleFS fetched, pinned by tag; built for the firmware and
  for the host tests.
- **24b.** The flash interface, and the simulated flash with its rules
  and cuts.
- **24c.** The store on LittleFS, and its host tests with a cut at every
  operation.
- **24d.** QEMU's flash file, the FreeRTOS PAL's store, and the firmware
  tests of the registration's domains across a restart.
- **24e.** The reference firmware's `recon`, its firmware tests against
  the PoC's cloud, and the power cuts in QEMU.
- **24f.** Sizes, and the documents.

**Measured** on 2026-12-15, on QEMU's Cortex-M4 (MinSizeRel):

| | |
|---|---|
| LittleFS's code | 14.7 KB |
| The store's code | 1.2 KB |
| The store's RAM, in the PAL | 3,408 B, of which LittleFS's three 1 KB buffers 3,072 B; the PAL is 3,512 B in all, 104 B without it |
| The client task's stack | 2,620 B of 6 KiB, as without the store: the TLS handshake still sets the peak |
| The defaults' records at their largest, each written three times | 12 of the store's 32 pages |
| A registration domain's write | 3 programs |

Records this small live inside LittleFS's metadata pairs, two 8 KB
pages each that hold a few KB of live records, so about 16 KB of
records take 96 KB of flash. A record over the cache's 1 KB would take
a page of its own.

### 24.5 Decisions

Approved by the owner as proposed, but for decision 1's size, which the
measurement changed:

1. **Where the store lives on the Nucleo.**
   - Decided: the last 32 pages (256 KB) of the main flash's 1 MB. The
     defaults' records at their largest take 12 of them, leaving room
     for copy-on-write and for wear.
   - Not chosen: 16 pages (128 KB), first proposed, which the defaults
     would fill to 12 of 16; nor smaller defaults to fit them.
   - Not chosen: the data flash (EDATA), whose finer programs LittleFS
     doesn't need, and whose page size isn't settled.
2. **A row cut mid-program.**
   - Decided: the driver reads with the ECC fault caught, and gives the
     row as zeros. LittleFS's checksums refuse it, and it falls back to
     the commit before. The host tests make such rows unreadable. On the
     board, a test cuts power by reset during writes.
   - Not chosen, though first approved: `LFS_ERR_CORRUPT`. The host tests
     showed that LittleFS fails its mount on an error from a read in a
     metadata log. A row cut in the root's log then cost the whole store,
     since the store formatted a flash it couldn't mount. The store now
     formats only on `LFS_ERR_CORRUPT` from the mount, which a blank
     flash gives; it leaves a flash that fails as it is.
   - The question for the board: whether a cut row reads as the model
     says. The host tests answer it for the model; the board for the
     chip.
3. **How full is full.** A write the store can't take fails with
   `IOTC_E_FULL`, the old record kept. The modules already treat a
   refused write as a write that didn't happen: the registration keeps
   the domain applied but unsaved (CFG-6), and reconciliation changes
   nothing (RCN-14). "Full" depends on where a name lands: one metadata
   pair can be full while another has room.

### 24.6 Found in LittleFS, to report upstream

Two bugs in v2.11.3, found by the host tests: UP-13 and UP-14 in
`docs/upstream-issues.md`. To report to littlefs-project/littlefs, with
the owner's go-ahead; drop the workarounds when a release fixes them.

**1. A failed commit leaves the program cache dirty.** When
`lfs_file_close` returns `LFS_ERR_NOSPC` (the store full), `lfs->pcache`
still holds the commit's unwritten row (`pcache.block` is a block, not
`LFS_BLOCK_NULL`). The next operation that programs fails the assert at
lfs.c:263 (`pcache->block == LFS_BLOCK_NULL`, in `lfs_bd_prog`). With
asserts off, as in firmware, it goes on with the stale cache: a row can
be lost, or mixed into another, with no error.

- How to see it: fill the store with 1000 B files on 16 blocks of 8 KB
  (`prog_size` 16, `cache_size` 1024) until close fails. Then
  `lfs_remove` the file that failed. `test_store_lfs.c`'s full-store
  test did it.
- What the store does: after any LittleFS error in a write, a rename or
  a remove, it unmounts and mounts again. A mount builds the caches from
  the flash, which copy-on-write keeps whole. The tests check that the
  old record is kept and the store goes on.

**2. A pending move hides the entry after the moved one.** A rename
whose old and new names are in different metadata pairs takes two
commits. The first, in the new name's pair, records a pending move in
the global state: the old pair and the old id. A power loss before the
second leaves the move pending on the flash, and it is right: it names
the old entry. But until a write completes it, lookups in the old pair
miss the entry after the moved one. As the trace reads, `lfs_dir_fetchmatch` gives a match
past the moved id the id one lower, and `lfs_dir_getslice` then takes
that id for the moved one and answers `LFS_ERR_NOENT`. The entry is on
the flash all the time.

- How to see it: `test_store_lfs.c`'s power-cut tests, 50 records on
  16 blocks of 8 KB. Writing `recon_d1` renames `/recon_d1.t` (pair 0/1,
  id 3) over `/recon_d1` (pair 6/7). A cut after the first commit hides
  `recon_d10` (pair 0/1, id 4) after the mount: `lfs_file_open` and
  `lfs_dir_read` miss it.
- What the store does: `lfs_fs_mkconsistent()` after each mount, before
  anything reads. It writes only when a move or an orphan is pending.

## 25. Step 15: the reconciled model as the default

Planned on 2026-12-15, and approved by the owner with the decisions in
25.4.

**Decided by the owner on 2026-12-15:**
- **Two models, named for what they are:** the *simple* model (the
  registration module's JSON domains, CFG-1 to CFG-10) and the
  *reconciled* model (docs/config-reconciliation.md, RCN-1 to RCN-20).
- **The reconciled model is the default:** in the client's build, in
  the reference application and firmware, in the tour, and on the
  reference devices.
- **The simple model is kept, for teaching:** students of IoT
  architecture can build it, run it and compare it with the reconciled
  one. It isn't deployed. It stays built and tested by
  `scripts/check.sh`, so it doesn't rot unseen.
- **The reference application is two builds:** `iotc-ref` with the
  reconciled model, and `iotc-ref-simple` with the simple one. There is
  no run-time switch.
- **The forwarder works in the reconciled model:** its rules become a
  reconciled domain.

### 25.1 Where the models part

Registration is shared: it is the gate before anything is sent
(REG-1), and the reconciled model already announces its limits through
it (section 23). What is the simple model's alone today:
- `src/reg/config.c`, `domains.c` and `store.c`: the JSON domains, the
  client's own `debug` and `mqtt`, and their records;
- `iotc_cfg_domain_t` and the domain fields of `iotc_reg_config_t`;
- the `config/{domain}` topics, `config-domain`, `config-ack` and
  `domains/*` schemas;
- the domains that exist only as simple ones: the client's `debug` and
  `mqtt`, the application's `telemetry`, and the forwarder's `fwd`
  (`iotc_fwd_domain()`).

So the reconciled model can't be the default until those four exist as
reconciled domains (25b, 25c). Then the code splits along the line
above (25d).

### 25.2 The layout after the step

| Part | Shared | Simple | Reconciled (default) |
|---|---|---|---|
| Code | `src/reg/`: registration and its sections | `src/cfg_simple/`: the JSON domains and their records | `src/recon/`, and its domains for `debug` and `mqtt` |
| Header | `iotc_reg.h`: registration, and the hook a model fills in the `config` section | `iotc_cfg_simple.h` | `iotc_recon.h` |
| Build | | `IOTC_CONFIG_MODEL=simple` | `IOTC_CONFIG_MODEL=recon`, the default; one model a build |
| Contract | `api/asyncapi.yaml`: registration, telemetry, commands | `api/asyncapi-simple.yaml`, `api/schemas/simple/` | `api/asyncapi-recon.yaml`, `api/schemas/recon/`, with the domains' contents in `api/schemas/recon/domains/` |
| Application | `app/iotc_ref.c`: what both share | `app/ref_simple.c`, giving `iotc-ref-simple` | `app/ref_recon.c`, giving `iotc-ref`; the firmware's only model |
| System tests | `test_connection.py` and the others | `tests/system/simple/`, against `iotc-ref-simple` | `test_reconciliation.py` and the tour |
| Requirements | REG | CFG, retitled "Simple configuration (teaching model)", with a line saying it isn't deployed | RCN, retitled "Configuration" |
| Documents | | `docs/config-simple.md`: the simple model, from client-plan and the cloud guide | `docs/config-reconciliation.md`; the cloud guide's configuration rewritten for it |

A new `docs/configuration-models.md` is for students. It sets the two
side by side:
- the same task in each: a new interval for telemetry, and a local
  edit;
- what each costs on a device: code, RAM, storage, messages;
- where the simple one stops: no local edits, a domain sent whole each
  time, no shared contents across a fleet.

The simple model keeps its CFG numbers and its tests: nothing it does
changes, only where it lives and what it is called.

### 25.3 Sub-steps

- **25a.** A tag on main before anything moves, so the simple model as
  it was stays findable (the owner's go-ahead for the tag).
- **25b.** The client's own reconciled domains, `debug` and `mqtt`, with
  their CBOR schemas: the same settings and rules as the simple ones
  (CFG-8, CFG-10), `mqtt` from the next connection. Unit tests, and
  system tests against the PoC's cloud.
- **25c.** The forwarder's `fwd` as a reconciled domain. The rules
  parser gets a reader for CBOR beside the one for JSON, sharing the
  checks; the local file (FWD-33) stays JSON. `test_forwarder.py` runs
  against the PoC's cloud.
- **25d.** The split: `src/cfg_simple/`, `iotc_cfg_simple.h`, the
  `IOTC_CONFIG_MODEL` setting, `iotc_reg.h` with only the shared parts;
  the two applications and their builds; the firmware reconciled only.
- **25e.** The tests: the simple model's in `tests/system/simple/`, run
  by `scripts/check.sh` against `iotc-ref-simple`; everything else
  against `iotc-ref`. The tour reconciled, with a second tour for the
  simple model (`scripts/tour.sh --simple`).
- **25f.** The contract and documents: the AsyncAPI documents and
  schemas as in 25.2, the requirements, the cloud guide, the quick
  start, `config-simple.md`, `configuration-models.md`, and the README.
- **25g.** A release, 0.2.0: the default model and the public headers
  change (maintaining.md). Tagged only with the owner's go-ahead.

Each sub-step ends with `scripts/check.sh` passing; 25b and 25c add to
the client without moving anything, so the default switches only in
25d.

### 25.4 Decisions

Decided by the owner on 2026-12-15:

1. **The forwarder's rules are larger than a domain.** Up to 64 rules of
   up to about 500 B each, against the reconciled model's 512 B a
   domain by default.
   - Decided: the forwarder's build raises `RECON_DOMAIN_BYTES` for its
     `fwd` domain, as the `fwd` preset already raises the client's
     buffers to 17 KB messages. One domain, one content, one hash. The
     forwarder is for a Linux device with room for it in any case.
   - Not chosen: the rules split over several domains (`fwd_0`, `fwd_1`,
     ...), which the model allows for large components. A rule would
     then live in one domain or another, and a change moving rules
     between them would no longer be atomic.
2. **The names in code.** Decided: `cfg_simple` and `iotc_cfg_simple_*`
   for the simple model; the reconciled model keeps `recon` and
   `iotc_recon_*`, which its code and log events already use. Not
   chosen: renaming `recon` to `reconciled` everywhere, which would
   change the log contract's module name.
3. **The simple model's requirements.** Decided: CFG keeps its numbers
   and stays in requirements.md, retitled. CFG-10, capabilities off
   until the cloud enables them, applies to both models, so it moves to
   a shared place or gets an RCN twin. Not chosen: a separate
   requirements document, which would split the traceability.

### 25.5 25b: the client's own reconciled domains

`src/recon/recon_own.c` has `debug` and `mqtt`, with the simple
model's settings and limits read from CBOR (RCN-20,
`api/schemas/recon/domains/`). How they differ from the simple ones,
and why:
- **Every device has them, first.** The module adds them before the
  application's domains, and they count in `RECON_MAX_DOMAINS`: an
  application has 14 of the default 16. Its domains may not take their
  names (`iotc_recon_init()` says `IOTC_E_ARG`). Their handlers take
  the module as their context, which keeps the client's settings from
  before the first `mqtt` content.
- **`debug` is kept.** The simple model doesn't keep it (CFG-6), so a
  restart ends a debugging session. The reconciled model keeps every
  domain, and a hash the cloud didn't expect after a restart would be
  a disagreement to reconcile. So the levels last until the cloud
  changes them back, which the cloud's desired state makes visible.
- **What a content leaves out is the client's built-in value**, as
  `iotc_init()` took it: the empty map is the build's levels and the
  application's MQTT settings. A built-in value outside the domain's
  limits, such as a keep-alive of an hour, stays in use until a
  content sets one; the limits are on what the cloud sends.
- **The same refusal for anything wrong:** an unknown key, a module or
  level that isn't one, a value out of range, `base_ms` over the
  `max_ms` it would have, or settings the broker's limits refuse
  (`iotc_module_check_mqtt()`). The device answers with its state, and
  the cloud marks the change rejected (RCN-8).

### 25.6 25c: the forwarder's rules reconciled

`iotc_fwd_recon_domain()` gives the forwarder's `fwd` as a reconciled
domain, beside `iotc_fwd_domain()`, the simple one (FWD-25). What
settled:
- **One set of checks, two readers.** `rules.c` reads each rule's
  members into one form and checks them once; `iotc_fwd_rules_parse()`
  reads JSON, for the local file and the simple model, and
  `iotc_fwd_rules_parse_cbor()` CBOR. `test_rules.c` runs every rule set
  through both and requires the same result, reason, rule at fault and
  rules; the fuzzer gives its input to the CBOR reader too.
- **The empty map is no rules.** It is the content of a domain the
  cloud hasn't configured, which FWD-31 already says forwards nothing.
  In JSON the rules stay required.
- **The rule set's version is the content's hash**, in hex, the one the
  cloud has: the diagnostics name the set in use (FWD-30), as the
  simple model's version did.
- **The CBOR reader takes the name first**, whatever the keys' order,
  so a refusal names its rule. Deterministic CBOR sorts `name` after
  `dir` and `from`.
- **Larger in the forwarder's build:** `RECON_DOMAIN_BYTES` is 16 KiB in
  `config/iotc_fwd_config.h`, within its 17 KB receive buffer
  (decision 1 of 25.4).
- **`iotc-ref --recon --forwarder`** gives the forwarder's domain to
  reconciliation, and refuses rules in the local file as with the simple
  model (FWD-31).
- **A bug the tests found:** `iotc-ref` formatted an event's fields in
  384 bytes, and `app.fwd_stats` with a long rule-set version, or large
  counters, was cut short and broke the log contract. The body is now
  1 KiB, and the build checks that `app.fwd_stats` at its longest fits;
  the simple model's test uses the longest version the schema allows.
- **The PoC's cloud holds a rejected domain** until someone decides
  (`resolve`): after a rejected rule set, the test replaces it as an
  operator would.

### 25.7 25d: the split

Decided by the owner on 2026-12-15, before the code moved:
- **The simple model is a module of its own**, beside registration as
  the reconciled one is. Registration knows no model: it writes its
  sections and asks the model, through `iotc_reg_config_t`'s `model`
  (`iotc_reg_model_t`), for the `config` section and whether it is
  ready to register. Not chosen: the simple model's code moved, but
  still called by registration, which would keep the domains in
  `iotc_reg.h`.
- **The forwarder is reconciled only.** `iotc_fwd_domain()` is gone,
  and with it the simple model's forwarder tests; the local file's
  rules (FWD-33) stay, for a product without registration.

What settled:
- **`iotc_cfg_simple_t`** (`iotc_cfg_simple.h`, `src/cfg_simple/`) has
  the JSON domains, their acknowledgements and their records, and its
  own subscription to `c2d/{serial}/config/+`. Its readiness is that
  subscription granted: registration waits for it, so nothing the
  cloud sends once it has stored the registration is lost (REG-8), and
  a subscription the server refuses is the registration's refusal, as
  before. It logs with the events it logged as part of registration,
  so the log contract doesn't change. Its application event,
  `iotc_cfg_event_t`, takes over from `IOTC_REG_EV_CONFIG`.
- **`iotc_recon_model()`** is the reconciled model's hook: its
  announcement, and ready at once, as the reconciled module waits for
  the registration itself.
- **No `IOTC_CONFIG_MODEL` setting**, a change from 25.2: both models
  are always built, each its own library, and an application chooses
  one by the library it links. `iotc-ref` (`app/ref_recon.c`) and
  `iotc-ref-simple` (`app/ref_simple.c`) are both built in every Linux
  build, from `app/iotc_ref.c` and one file each, so the check step
  builds and tests both without a second configuration. `--recon` is
  gone: `iotc-ref` with `--register` reconciles, and needs
  `--state-dir`.
- **The firmware is reconciled only**: `TAG_REGISTER` registers and
  reconciles, and needs the store (`TAG_FLASH_FILE`); `TAG_RECON` is
  gone. `tests/firmware/test_store.py` was the simple model's store in
  QEMU; `test_recon.py` already had its restart and its power cut at
  every flash operation, and took its checks of a new flash. The
  memory test's run with the simple model is gone; the registration
  line of the memory report takes the reconciled run's `iotc_reg_t`.
- **The code-size line (REG-1)** still measures registration with the
  simple model, so it compares with the figures before the step. A
  line for registration with the reconciled model is 25f's, with the
  documents.
- **The tests:** `test_reg.c` tests registration with a stub model;
  `test_cfg_simple.c` has the simple model's tests, through
  registration, with the helpers in `reg_fixture.c`. The system tests
  that need the simple model carry the `simple` marker, which runs
  them against `iotc-ref-simple`, until 25e moves them.

### 25.8 25e: the tests and the tour

- **`tests/system/simple/`** has the simple model's system tests:
  `test_registration.py`, the tour as it was (`test_simple_tour.py`),
  and the two access-rule tests that need its topics
  (`test_simple_security.py`). The device fixture runs
  `iotc-ref-simple` for a test in that directory, so the `simple`
  marker is gone, and `scripts/check.sh` runs them with the others. The
  files' names are their own: pytest imports test files by their bare
  names, and two `test_tour.py` would clash.
- **`test_security.py` keeps a reconciled twin** of the test where
  another device tries to answer for the cloud: it also tries a change
  on `c2d/{serial}/cfg/change`, which the broker's access rules drop.
- **The tour is reconciled** (`tests/system/test_tour.py`): the same day
  as before, with the PoC's cloud. The registration announces the model,
  the device reports each domain as the factory left it, and the cloud's
  two changes turn telemetry on, then change its interval. The device
  keeps its configuration in a state directory.
- **`scripts/tour.sh --simple`** runs the simple model's tour, for
  comparison. `docs/quick-start.md` follows the reconciled tour, and
  points to the simple one.

### 25.9 25f: the contract

The contract split as 25.2 has it, in two commits with the documents
after it:
- **`api/asyncapi.yaml`** is what every device shares: the registration,
  its acknowledgement, and the forwarder's traffic. Its registration's
  first example announces the reconciled model; the second is the simple
  model's, and the unit tests write both byte for byte.
- **`api/asyncapi-simple.yaml`** has the simple model: the
  `config/{domain}` channels, and the `debug`, `mqtt` and application
  domains. Its schemas are in `api/schemas/simple/`. The `fwd` domain is
  gone from it, as from the client (25.7).
- **`api/asyncapi-recon.yaml`** is unchanged but for its introduction.
- **The forwarder's rule schema** is shared by the local file and the
  reconciled `fwd` domain, so it is `api/schemas/fwd-rules.schema.json`,
  in neither model's directory.
- **`register.schema.json`** lists the reconciled model's `config`
  first.
- `check_api.py` checks the three documents, the asyncapi step validates
  them, and the C test vectors come from the shared and the simple
  documents, the JSON ones.

### 25.10 25f: the documents

- **`docs/config-simple.md`** has the simple model in one place: the
  model, running it, the device's side, and the cloud's side, which
  moved there from the cloud guide.
- **`docs/configuration-models.md`**, for students, sets the two side by
  side: the same new interval in each, a local edit that only the
  reconciled model can take, what each costs on a device, and where the
  simple one stops. Its figures are measured: the code sizes by
  `scripts/size.sh`, the messages from the two tours.
- **The cloud guide's configuration** is the reconciled model's: the
  report, the change judged by the state, conflicts and drift, fetches,
  the audit and the limits. The PoC's cloud is its reference.
- **The requirements:** section 4.10 is registration and the simple
  model, its CFG table under "Simple configuration (teaching model)",
  with a line saying it isn't deployed; section 4.12 is the
  configuration, the default. CFG-10 got a twin, RCN-21: the cloud is
  authoritative in both models, with the empty content as off in the
  reconciled one (decision 3 of 25.4). The section numbers stay, as
  other documents cite them.
- **`config-reconciliation.md`** is the design, decided and built, no
  longer a draft; its text is the design as decided.
- **The code-size line (REG-1)** has both models:
  `scripts/size.sh tls12+recon` and `tls12+reg`, with registration, each
  model and their state on their own lines (`tests/size/size_recon.c`).
  On 2026-12-15, at TLS 1.2: registration with the reconciled model
  17,116 B of flash and 4,932 B of RAM; with the simple one 11,709 B and
  2,904 B.
- The README, the architecture's forwarder configuration,
  `maintaining.md`'s public interface and `client-plan.md` say which
  model is which.

### 25.11 25g: release 0.2.0

**The documents checked against the code** before the release: the
overview sections written in step 2 (1, 2, 3, 5, 7 and 8.1 here) still
had registration and configuration as one module, one contract and the
simple model's topics; they now have registration with a model hook, the
reconciled model as the default, the three AsyncAPI documents and a
reconciled start. The forwarder guide's rules from the cloud are the
reconciled domain `fwd`; the architecture's source layout has the new
modules. The step sections stay as they were written.

**MEM-1, measured for the release** (`scripts/memory.sh firmware`): the
store on LittleFS (section 24) put 3,408 B of buffers in the PAL, so
with the 38 KiB pool as built the reference firmware took 51,013 B, over
48 KiB, though its peak was 43,677 B. **The owner chose (2026-12-15) a
36 KiB pool for the firmware** (36,864 B, `firmware/CMakeLists.txt`):
5.3 KB (17%) over the pool's worst peak, 31,576 B. `iotc_config.h`'s
default stays 38 KiB, which Linux, with a peak of 35.5 KB, needs.

**The reconciled model's system tests, before the release.** The
simple model had fifteen system tests of registration and configuration,
the reconciled one five. The owner asked for the default model to set the
example, so `test_reconciliation.py` gained ten, each through the PoC's
cloud on the broker, with every message checked against its schema:
- registration's gate on every connection, and a full report after a
  reconnect (REG-8, RCN-4, RCN-7);
- a report the cloud doesn't acknowledge, sent again until it does, then
  no more (RCN-7, RCN-10);
- a change sent again, answered again and applied once;
- a change made for another state or another schema, answered with the
  state and not applied (RCN-8);
- a change for a domain the device doesn't have, ignored;
- a content over `domain_bytes` rejected, and a change over `max_packet`
  never taken, the device still connected (RCN-17);
- the empty content turning telemetry off again (RCN-21);
- `--register` without `--state-dir` refused at start (RCN-14);
- a damaged domain record, and storage wiped whole (RCN-14).

REG-4, REG-6 and REG-8 cited `test_registration.py` and `test_security.py`
as if they ran the default model; they now name each model's tests.

**What they found** (shown to the owner before any fix):
1. **A wiped device was never configured again.** Report numbers are a
   block from storage and a count; a device that lost its storage
   started at block 1 again, below the numbers the cloud had applied, so
   the cloud took every report for a late copy and dropped it. Its view
   said telemetry was on; the device had it off.
2. **A damaged domain record waited for an operator.** The device did
   right: the domain started from its initial content at `n = 0`. But
   the PoC's cloud dropped its records older than the device's `n`, the
   factory's among them, so at 0 it found no base: "unknown base".
3. **A content rejected for its size or encoding wasn't logged:**
   `recon.refused` was the application's only.

**Decided by the owner (2026-12-15), all in 0.2.0:**
1. **The storage's life** (design, 2.3; RCN-7): a random 32-bit number,
   not 0, that the device takes whenever it starts without its counters
   (`pal_random()`, through a new `random` hook), keeps with them, and
   sends in every report and audit message. The cloud echoes it in its
   acknowledgements, and the device ignores those of another life. At a
   new life the cloud starts the device's numbers again, and drops a
   message of an old one. 10 bytes a message: a full report is 179 B, a
   domain's 82 B, an acknowledgement 23 B.
2. **The cloud keeps the factory's base** (design, 2.1): the PoC's cloud
   and the cloud guide.
3. **`recon.refused` has `recon_why`:** `too_large`, `invalid`, `app` or
   `no_domain`, the first two through a new, optional `rejected` hook of
   the device's.

The PoC's own suite, which runs the module's device code through ctypes,
follows: its hooks gain `random` and `rejected`, the trace for the
replay in QEMU records the random bytes, and three of its tests give
their hand-made reports the device's life or expect the factory's base
kept. It passes, 470 tests, with the Python device and with the C one.

**The code it costs:** the life and the `rejected` hook take the
reconciled module from 10,561 to 10,890 bytes; registration with it is
17,446 bytes of flash and 4,940 of RAM (`scripts/size.sh tls12+recon`),
the simple model's line unchanged.

**The unit tests, raised to the standard** (the owner's question, before
the release: was unit coverage checked too? It wasn't). The reconciled
device's own code had leaned on the PoC's suite, which CI didn't run:
`recon_device.c` was at 84% of lines and 65% of branch outcomes,
`recon_cbor.c` at 90% and 78%, `recon_psa.c` at 10%. Now:

- `tests/unit/test_recon_device.c`: the device on its hooks alone, with
  storage and sends that fail on cue. It covers the life, the
  counters, the domains' limits, a firmware's conversion, the report
  blocks, what is owed and resent, fetches, changes and rebases,
  local edits and each of their refusals, an edit cut short by power,
  and the audit's batches and losses.
- `tests/unit/test_recon_cbor.c`: the checker (shortest forms, strict
  UTF-8, map order, nesting, no floats or tags), the reader, the writer
  at each head size, SHA-256, and the example verifier against
  licences the test signs with a key of its own, for each verdict.
- `test_recon.c` gains the module's lost connection, a refused
  subscription asked for again, a report that waits for room in the
  send queue, the profile's limits at start, and a start without a
  random source.
- `tests/fuzz/fuzz_recon.c`: the device on an in-memory store, given
  a run of the cloud's messages, a technician's edits, restarts, and
  storage and sends that fail. It checks that every message sent is
  deterministic CBOR within a packet, every content applied is checked,
  every stored content is the one its hash names, and the life holds;
  each licence goes to the example verifier too. Seeds:
  `seeds_recon.py`.
- The PoC's suite is the `poc` step of `scripts/check.sh`, on both
  devices, so CI runs it.

The figures now: `recon_cbor.c` 100% and 99%, `recon_device.c` 99% and
87%, `recon.c` 98% and 83%, `recon_psa.c` 96% and 88%, and the floors
raised to them. The simple model's `cfg_simple.c` gains its start-time
cases (94% and 72%); what's left there, a SUBSCRIBE the client couldn't
send and its retry, is beyond the fake broker, as its floor says.

**What the fuzzer found** within a minute: a licence ID that isn't UTF-8
text. The device took the verifier's ID as it was and sent it in the
audit as a CBOR text string, so the audit message wasn't deterministic
CBOR. The cloud would refuse it, and since the audit is sent in order,
every later event would wait behind it for good. The example verifier
can't give such an ID, but an integrator's own could, from a binary
licence serial for example. Decided by the owner: the device refuses
the edit, `RECON_E_LICENCE_ID`, as for an ID too long, and nothing
changes. The check is the CBOR checker's own, on the ID written as text.
The case is a unit test, and the fuzzer's input a named seed.

**The release checklist.** What this release nearly missed is now a list
in [maintaining.md](maintaining.md), section 2: the documents read
against the code, system-test parity for the default product, unit
coverage with no floor leaning on a suite CI doesn't run, a fuzz target
for every parser of untrusted data, MEM-1 with the pool as built, the
requirements' evidence, the PoC suite, the version's places and the
CHANGELOG's Breaking section.

## 26. After 0.2.0: the test gaps closed

Planned on 2026-12-16 from the gaps the owner asked about after the
release, and done in the order agreed: the unit tests' fixture, the
reconciled fuzz target's speed, a fuzz target for the cloud's JSON, the
store damaged under the fuzzer, and the corpora at release.

### 26.1 The fixture sees wakes

`settle()` in `tests/unit/fixture.c` stepped the client until the next
deadline lay ahead of the fake clock. A module that queued a message
from inside a step called `pal_wake()`, which on both real PALs ends the
next `pal_wait()` at once, but the fixture didn't count it: the queued
message waited for a deadline the test never reached. The test of a
refused subscription asked again had to step by hand around it. Now
`settle()` stops only when the next deadline is ahead **and** no wake
came during the step, so the tests run the client as the PALs do. The
refused subscription's test is plain again. (Checked by taking the wake
out of the send queue: that test then fails.)

### 26.2 fuzz_recon made fast, the licence apart

Measured: `fuzz_recon` ran about 1,350 inputs a second, and 98% of the
time went to the example verifier's ECDSA on every technician's edit.
The signature check is fuzzed on its own now, `fuzz_licence`: a key the
target makes once, its public point given to the verifier, and any input
as a licence. It must always be refused, with no ID given. In
`fuzz_recon` the verifier is a stand-in, the first byte its verdict and
the rest the ID, so the fuzzer reaches every verdict and every ID,
UTF-8 or not, without a signature. From fresh seeds it runs about 7,000
inputs a second.

### 26.3 fuzz_reg: the cloud's JSON

The registration acks and the simple model's configuration documents are
JSON from the network with no fuzz target of their own. `fuzz_reg` runs
the whole client (core, registration, the simple model) on the fake PAL
and broker, given acks, configuration on each domain's topic, time
passing, and acks that carry the request ID the client sent, so the
fuzzer gets past the ID check. Every message the client publishes must
be valid JSON. Seeds: `seeds_reg.py`. Two minutes and 841,000 inputs
found nothing.

### 26.4 fuzz_recon starts from a damaged store

Two operations were added: one replaces or erases a stored record, one
flips bits in it. The checks that hold for an intact store are skipped
once the store is damaged, except that nothing may crash, read out of
bounds, or send anything but deterministic CBOR.

**What the fuzzer found:** a bit flipped in a domain's stored content,
`{"level":3}` to `{"level":7}`, was applied after a restart: the hash
in the header was checked when the domain was written, not when it was
read back. A flip in the header's hash or length gave a domain whose
state the device and the cloud no longer agreed on. Events and counters
had no check at all.

**Decided by the owner on 2026-12-16: a checksum on every record.**
- Every record, domain header, audit event and counters, carries a
  CRC-32 (IEEE, as zlib's), over its fixed part as written and, for a
  domain, its content. A small table (64 B of flash) keeps it cheap.
- At start the device checks each domain's CRC, its fields, its content
  as CBOR, and the content against the hash. A domain that fails is
  dropped: it starts again from its initial content, and the cloud's
  reconciliation sends it again (RCN-14).
- Damaged counters start a new life. A damaged audit event is rewritten
  as a void one, and counted in the audit's `lost` if it wasn't yet
  acknowledged; so are the events of a dropped domain.
- `recon.started` gains the field `damaged` (key 51), and is logged at
  warn when any was found.
- The record format is 2. Records written by 0.2.0 have no CRC and read
  as damaged: a device updated from 0.2.0 starts its domains from their
  initial content once, and the cloud sends them again. 0.2.0 isn't
  deployed, so there's no migration.
- The counters grow by 4 B and the device by 8 B of RAM, 3,672 B. The
  module's code grows from 10,890 B to 11,620 B on a Cortex-M4 at
  `-Os`, and registration with it from 17,446 B to 18,176 B
  (`scripts/size.sh`). MEM-1 is unchanged: the device is in the
  application's static data, not the pool.

The cases are unit tests in `test_recon_device.c` (any bit of a domain
record, content damaged after the start, counters, events, the events
of a dropped domain) and `test_recon.c` (the client's start), and the
fuzzer's inputs are named seeds in `seeds_recon.py`.

### 26.5 The corpora at release

What the fuzzers grow between releases is merged back into the seeds:
the release checklist in [maintaining.md](maintaining.md), section 2,
has the item and the `-merge=1` command for each target.

The unit tests' coverage of `recon_device.c` is now 99% of lines and
88% of branches, its floor raised to 87%: the field checks behind the
CRC have their cases, a field flipped where the CRC alone would pass.

### 26.6 The last two test gaps

**RCN-5, a build beyond its limits.** `recon_config.h` refuses at
compile time a domain larger than the send queue takes; the receive
buffer, the core's `IOTC_MQTT_BUFFER`, only the start can check.
`test_recon_limits.c` builds the module apart, with domains of 1,024
bytes, and its start must fail with `too_large`. RCN-5 is done.

**The simple model's subscription asked for again.** Two tests on the
fake broker: a module attached first fills the client's command queue,
and the model asks again after its retry time; and a connection lost
before the SUBACK, after which the next connection subscribes once.
`cfg_simple.c` is now at 99% and 79%, its floor raised and its note
gone.

**What the tests found:** registration and the simple model asked again
*at once* for a subscription the client couldn't send. A server whose
Maximum Packet Size is below the SUBSCRIBE makes that last: the module
queued it, the client failed it and woke, and so on, in a loop with no
time passing. Decided by the owner on 2026-12-16: they wait their retry
time, 100 ms, as for a full queue. Each has a test, a server that takes
20-byte packets, which fails without the fix ("the client never
settles"). The reconciled module already waited its resend time.

### 26.7 Release 0.2.1

Released on 2026-12-16 at the owner's request, checked against the
list in [maintaining.md](maintaining.md), section 2:

- **System tests:** the damaged-record test of the default model also
  flips one bit, which leaves valid CBOR that only the CRC catches, and
  checks `recon.started` reports it at warn.
- **Coverage:** every source file changed since 0.2.0 is at least 90%
  and 80%; `cfg_simple.c`'s name checks gained the cases at each edge
  of their character classes (83% of branches).
- **Fuzzing:** every target ran 5 minutes, then `fuzz_recon`,
  `fuzz_licence` and `fuzz_reg`, still finding, 15 more. `fuzz_licence`
  stopped finding; the other two found a handful of edges late. No
  crash. The merged corpora are 4,100 files, 1.4 MB.
- **Budgets:** MEM-1 as in 0.2.0, 48,965 B with the pool as built. The
  code grows by the records' CRC, 730 B with the reconciled model, and
  2 B with the simple one, for the retry wait.
- **Breaking:** records written by 0.2.0 read as damaged once.

## 27. Step 16: a second broker, EMQX

Planned on 2026-12-16, at the owner's request, and approved by the
owner with the decisions in 27.6.

### 27.1 Why

- **CLOUD-1 claims more than its evidence.** The client works "with
  any MQTT server that supports MQTT 5", but the only real server the
  tests run is Mosquitto; the rest is the fake broker, which behaves as
  we assumed a server would.
- **Servers differ where MQTT 5 lets them choose,** and those are the
  client's least-tried paths: the limits a CONNACK announces (Maximum
  Packet Size, Receive Maximum, Server Keep Alive, Maximum QoS, Retain
  Available, Topic Alias Maximum); how a server refuses (a reason code
  in SUBACK or PUBACK, or a DISCONNECT); what happens to a session when
  the same client ID connects again; which reason codes and strings it
  sends. Section 26.6's loop was in exactly this place, and only the
  fake broker could reach it: Mosquitto announces no small Maximum
  Packet Size.
- **EMQX** is widely deployed, implements MQTT 5 fully, and maps a
  device's certificate to its identity and permissions as this project
  needs (section 2 of [client-plan.md](client-plan.md)): the listener
  takes the certificate's CN as the user name
  (`peer_cert_as_username = cn`, with `verify = verify_peer` and
  `fail_if_no_peer_cert = true`), and a file of rules grants topics by
  `${username}`.

It doesn't replace milestone 3: AWS IoT Core is the product's target,
with limits of its own that no self-hosted server stands in for.

### 27.2 What runs against EMQX

A subset of the system tests, with MQTT 5 and with the 3.1.1 build:

| Suite | Cases |
|---|---|
| `test_connection.py` | mutual TLS with the IDevID; a server certificate refused; a session kept across a reconnect; the reconnect after the server goes away and comes back |
| `test_messages.py` | QoS 0 and 1 both ways; a subscription granted; one refused by the rules |
| `test_security.py` | a device can't read or write another device's topics |
| `test_reconciliation.py` | registration, a full report, a change from the cloud applied and acknowledged, a restart |

Not against EMQX: the forwarder (its local broker is a separate
question; NanoMQ is the likelier one there, later), memory, the tour,
the TPM and the simple model.

The one test that reads Mosquitto's own log (the certificate's CN as
the user name, `test_connection.py`) is made broker-neutral: it checks
the identity by its effect, the device allowed its own topics and no
other, which the rules in 27.3 give on both servers.

### 27.3 How

- **The fixture.** `IOTC_BROKER=emqx` selects EMQX in `conftest.py`'s
  `broker` fixture; Mosquitto stays the default. tiny-test-harness has
  only Mosquitto, so the project adds an `Emqx` class beside
  `connect_proxy.py` with what the tests use: `start()`, `stop()`, the
  port, and the server's log into the journal.
- **Its configuration,** written by the fixture: one TLS listener
  requiring a client certificate from the test CAs, the CN as the user
  name, file authorization with no match denied, and the rules
  Mosquitto's ACL has now:
  publish on `d2c/${username}/#`, subscribe on `c2d/${username}/#`, and
  the `cloud` user everything.
- **Where it runs.** EMQX is an Erlang release of its own, larger than
  Mosquitto, and slower to start. The tests start and stop their broker
  per test, and one restarts it. The first sub-step installs EMQX in
  the dev image (`Containerfile`), pinned, and measures its start: if a
  start per test is too slow, the broker becomes one per session, its
  state cleared between tests, and the restart test stays
  Mosquitto-only.
- **CI.** A job of its own in `check.yml`, beside the present one, so
  the run doesn't grow longer; and a `scripts/check.sh` step, `emqx`,
  run on demand and before a release.

### 27.4 Unit tests: every CONNACK limit

A real server announces few limits, and only the fake broker can try
every value. The fake broker gains a CONNACK with any of MQTT 5's
limits, and each module is tried against each: the core, registration,
both configuration models and the forwarder. Some are tested already
(the forwarder's Receive Maximum and Maximum Packet Size,
`test_fwd.c`); the first sub-step lists what is and isn't, and adds
the rest: Maximum QoS 0, Retain Available 0, Server Keep Alive shorter
and longer than ours, Topic Alias Maximum, and a Maximum Packet Size
just under each message each module sends.

### 27.5 Sub-steps

- **27a:** the CONNACK limits in unit tests (27.4). It needs no EMQX,
  and it is where a finding is likeliest.
- **27b:** EMQX in the image, the fixture and its configuration, and
  the first test, a connection with the IDevID, on both MQTT versions.
  Its start measured.
- **27c:** the subset (27.2), the CN test made broker-neutral.
- **27d:** the CI job and the `check.sh` step; CLOUD-1's text ("Tests
  use Mosquitto and EMQX") and evidence; the README, CHANGELOG and
  release checklist.

Each finding stops the step and is shown to the owner, as before.

### 27.6 Decisions

**Decided by the owner on 2026-12-16:**
- **The latest EMQX release,** pinned. Since 5.9.0 EMQX is under the
  Business Source License 1.1, source-available rather than open
  source (5.8 and earlier stay Apache 2.0). The owner judges it safe
  for the project's use: the licence restricts offering EMQX as a
  hosted service or embedding it in a product sold, and the project
  only runs it in its tests, neither distributing nor shipping it. The
  latest release is the behaviour devices meet on servers deployed
  today.
- **In the dev image,** as the tests start and stop their broker; one
  broker per session if a start per test proves too slow (27.3).
- **In CI on every push,** as a job of its own beside the present one.

### 27.7 27a: every CONNACK limit

Done on 2026-12-16. The fake broker sends a CONNACK with any of MQTT 5's
properties (`fake_broker_connack_props()`), and the fixture connects to
it (`connected_with_limits()`). What the client does with each limit is
in [cloud-interop.md](cloud-interop.md), section 1; the core passes on
three more of them in `iotc_conn_info_t`: `server_max_qos`,
`server_retain` and `server_wildcards`. Since CLOUD-8,
`iotc_module_over_server()` gives the Maximum Packet Size, for a publish
that is over it: a function rather than a field, so that
`iotc_conn_info_t` keeps its layout.

**The core** was right with each: a publish or subscription the server
forbids fails and the connection stays; the server's keep-alive is
used, longer, shorter or 0. (Since 2026-12-31 only a shorter one is:
cloud-interop.md, section 1.)

**What the tests found, and the owner's decisions (2026-12-16):**
- **The forwarder tried a message the cloud forbids again at once,**
  QoS 1 to a server of Maximum QoS 0 or retained to one without
  retained messages: a loop on that connection. Decided: QoS 1 waits,
  as a stall of its own cause, `qos`, for a connection that takes it,
  and QoS 0 goes past it; retained messages go without the flag;
  `fwd.cloud_limits` says so once a connection. Since 2026-12-21,
  retained QoS 1 waits for a connection that keeps it, and retained
  QoS 0 is dropped (cloud-interop.md, question 4).
- **Without wildcard subscriptions the configuration models waited
  silently for good.** Decided: they say so once a connection
  (`no_wildcards`) and don't subscribe; for the simple model it is a
  refusal registration takes as the server's.
- **A server's limits outlived its connection:** coreMQTT keeps the
  last CONNACK's limits, and its count of QoS 1 records once lowered to
  a Receive Maximum, for every later connection (UP-15). Decided: the
  core sets them back to MQTT's defaults before each CONNACK is read.

Each has a test that fails without its fix. A registration or a
reconciled report larger than the server takes doesn't loop: each is
tried after its backoff or resend time; whether they should say plainly
that the server is too small is an open question in cloud-interop.md.

### 27.8 27b: EMQX in the image, its fixture, the first test

Done on 2026-12-16.

- **The release.** EMQX 6.3.3, the latest release, a long-term support
  one, from its tarball for Debian 13 on amd64, pinned by version and
  SHA-256 in the `Containerfile` and unpacked in `/opt/emqx`. It is 212 MB
  in the image. Since 6.0 there is one edition, named Enterprise. It
  starts without a licence key under the EMQX Community License that
  comes with it: "free use of a single node in your internal
  environment", which is what the tests do (27.6).
- **The fixture.** `tests/system/emqx.py`'s `Emqx` has Mosquitto's
  interface: `start()`, `stop()`, `restart()`, `port`, `log_lines()` and
  `wait_for_log()`, and its log goes into the journal line by line. Each
  test's EMQX has its configuration, data and log in the test's own
  directory (`BASE_RUNNER_ROOT_DIR`), and the release stays read-only.
  The fixture's settings:
  - One TLS listener requires a certificate from the test CAs and takes
    its CN as the user name.
  - File authorization has Mosquitto's rules (`EMQX_RULES` in
    `conftest.py`). A request no rule allows is denied, and a denied
    publish is dropped while the connection stays.
  - Only the broker boots (`EMQX_FEATURES=ESSENTIAL`): no dashboard, no
    REST API.
- **Selecting it.** `IOTC_BROKER=emqx` runs the `broker` fixture as EMQX,
  and only the tests marked `@pytest.mark.emqx`; the others are skipped,
  saying so. Mosquitto stays the default.
- **The first test,**
  `test_connects_with_the_idevid_from_a_factory_token`, passes against
  EMQX on both MQTT versions. Its check of Mosquitto's log, which shows
  the CN as the user name, is now Mosquitto-only, for two reasons:
  - EMQX doesn't log a connection at the info level.
  - The telemetry arriving already shows the user name, as on either
    broker only SN-0001 may publish it. 27c makes this check
    broker-neutral, as planned.

**Measured:** EMQX starts in 4.0 to 4.3 s, and Mosquitto in well under
a second. With 27.2's subset of about 15 tests and both MQTT versions,
the starts take about 2 minutes, in a CI job of its own (27.3).

**Found, for the owner:**
- **The security profile.** EMQX 6.3 has a profile, `legacy` or
  `hardened`. 6.3.3 starts with `legacy`, and its emqx.env says
  `hardened` becomes the default in 7.0. (A comment in its acl.conf
  says `hardened` is already the default from 6.3; that comment is
  wrong.) With `hardened`, a client is refused when no authenticator
  is configured, even with a verified client certificate. The fixture
  sets `legacy`, so that it doesn't depend on the default: the
  certificate alone is the device's identity, as on Mosquitto. A server run with `hardened` needs an authenticator for
  certificate-only devices; that is the server's configuration, and the
  device does nothing different.
- **For 27c to check, not yet tried:**
  - A subscription to `#` from a device the rules restrict: Mosquitto
    grants it and filters what it delivers, and EMQX's rules decide on
    the filter itself (`other_device`, `test_security.py`).
  - Whether a session outlives a restart of EMQX: its sessions are kept
    in memory unless durable sessions are enabled.

### 27.9 27c: the subset against EMQX

Done on 2026-12-16. Thirteen system tests are marked `emqx`, and pass
against EMQX and against Mosquitto, with MQTT 5 and with the 3.1.1
build:

| Suite | Tests |
|---|---|
| `test_connection.py` | the IDevID from a factory token; a server it doesn't trust; the backoff while the broker is gone, and the reconnect when it is back |
| `test_messages.py` | telemetry and commands, QoS 0 and 1 both ways; a publish and a subscription to another device's topic (new); commands after the server restarts (new); a lost PUBACK, which is resent with DUP on the session kept; the will, and none after a clean stop |
| `test_security.py` | another device can neither answer for the cloud nor reconcile this one |
| `test_reconciliation.py` | registration, the full report and a change applied; a restart that applies what storage kept |

The run against EMQX takes about 90 s for each MQTT version, mostly
its starts.

**The CN as the user name**, which `test_connection.py` read from
Mosquitto's log, is now checked by its effect on both brokers:
- The device's telemetry arrives. The rules allow only SN-0001 to
  publish it.
- The new tests show that the rules keep the device from another
  device's topics.

**What the tests found:** no fault in the client. Where the two
servers differ, the client is right with both, as
[cloud-interop.md](cloud-interop.md), section 3, records:
- **A subscription the rules don't allow.** Mosquitto grants it and
  delivers nothing on it. EMQX refuses it in its SUBACK, and the client
  reports the refusal. The new subscription test therefore checks the
  effect, that nothing arrives, and checks the refusal only on EMQX.
- **A restart of the server.** Mosquitto keeps the session across it,
  and EMQX loses it. The device then subscribes again by itself.
- **The time before the new subscription is in place.** A command the
  cloud sends between the device's CONNACK and its new SUBACK is lost.
  The first version of the restart test failed on this about once in
  three runs. That is MQTT's behaviour, not the client's fault: the
  test now waits for the SUBACK, through the MQTT proxy. Neither the
  application nor the cloud can tell when commands reach the device
  again, as the client reports a subscription made again only if the
  server refuses it. That is open question 10 in cloud-interop.md.

### 27.10 27d: CI, the check step and the documents

Done on 2026-12-16. Step 16 is complete.

- **CI.** `check.yml`'s job is now a matrix of two jobs:
  - `check` runs `scripts/check.sh`'s default steps, as before.
  - `emqx` runs its step `emqx`.

  Neither cancels the other when it fails (`fail-fast: false`). Each
  keeps its own logs and journals, as `check-logs` and `emqx-logs`.
- **`scripts/check.sh emqx`** runs the system tests marked `emqx`
  against EMQX, for both MQTT versions: about 3 minutes, builds
  included. It isn't among the default steps, as CI runs it beside
  them. Run it locally with `scripts/check.sh emqx`.
- **The documents:**
  - CLOUD-1 says "Tests use Mosquitto and EMQX", with the EMQX subset
    as evidence.
  - The README's table of steps has `emqx`.
  - The release checklist (maintaining.md, section 2.1) has the second
    broker: `scripts/check.sh emqx` passes on the release commit. A new
    test about the server's behaviour is marked `emqx`, or says why
    not.

### 27.11 Release 0.3.0

Released on 2026-12-16 at the owner's request, and checked against the
list in [maintaining.md](maintaining.md), section 2:

- **The documents:** they match the code changed since 0.2.1, and every
  relative link and heading anchor resolves.
- **System tests:** the 13 tests marked `emqx` pass against EMQX and
  Mosquitto, for both MQTT versions, as `scripts/check.sh emqx`.
- **Coverage:**
  - Every floor is raised to its file's figure, rounded down.
  - `mqtt_conn.c` stays at 77% of branches, below the checklist's 80%.
    The branches its tests miss are guards: a CONNECT that coreMQTT
    can't size or that differs from the client's, a CONNACK cut short,
    and a send queue too full to read. None is new in this release, and
    the floors file now says so.
- **Fuzzing:**
  - Every target ran 5 minutes, then 3 more, with no crash.
  - A last minute on each found no new code edge, only new features.
  - The merge kept 161 files, 4 of them with a new edge. The corpora
    are now 4,309 files, 1.6 MB.
- **Budgets:**
  - MEM-1 is as in 0.2.1: 48,965 B with the pool as built.
  - The core and coreMQTT grow by 48 B, for the server's limits set
    back to MQTT's defaults.
  - The configuration models grow by 34 B (reconciled) and 52 B
    (simple), for a server without wildcard subscriptions.
  - MEM-2's figures in the requirements had been taken in 27a from the
    TLS 1.2 build with registration. They now come from MEM-2's own
    configuration, TLS 1.2 without registration.
- **Breaking:** `IOTC_FWD_STALLS` is 5, and `iotc_conn_info_t` is
  larger. Code that uses either needs a rebuild, and a `switch` over the
  stall causes needs one more case.

## 28. Step 17: a refusal backs off for longer (cloud-interop, question 11, option C)

Drafted on 2026-12-17, at the owner's request: the contract first, and
the scenarios it must cover (28.6), before any code. Approved by the
owner on 2026-12-17, with the decisions in 28.8.

### 28.1 Why

- **A device refused at the TLS layer retries every minute, for good**
  ([cloud-interop.md](cloud-interop.md), question 11, G5). The client
  counts a refused CONNACK as a refusal (CONN-9), but a certificate the
  server refuses in the handshake, or by a fatal alert just after it
  (TLS 1.3), is backed off as a lost connection: at most
  `IOTC_BACKOFF_MAX_MS`, 60 s, with a full handshake each time.
- **The owner's practice is to deauthorize at the first component that
  meets the identity,** such as the TLS terminator or the broker's
  authentication, rather than revoke the certificate. That is exactly
  the refusal the client doesn't recognise today.
- **A refusal waits a flat delay,** `refused_ms`, 10 minutes, without
  jitter and without growth. Tens of devices deauthorized together, as
  devices lost in the field are, retry in step, six times an hour each,
  for good.

The device–cloud messages don't change: this is the client's own
behaviour, and the cloud guide's rules about it.

### 28.2 What counts as a refusal

A refusal is the server saying no to this device, so that trying again
soon won't help. Today (CONN-9): a CONNACK with a reason code of 0x80 or
more that retrying doesn't help (`iotc_retry_helps()`); a refused
subscription or publish, and the disconnect that follows; with MQTT
3.1.1, `IOTC_EARLY_CLOSES` connections in a row closed soon after
CONNACK (R-17). Added:

- **A fatal TLS alert about the client's certificate or access,** in the
  handshake or before CONNACK: `handshake_failure` (40),
  `bad_certificate` (42), `unsupported_certificate` (43),
  `certificate_revoked` (44), `certificate_expired` (45),
  `certificate_unknown` (46), `unknown_ca` (48), `access_denied` (49)
  and `certificate_required` (116). mbedTLS 4 gives the alert received
  (`mbedtls_ssl_get_fatal_alert()`). `handshake_failure` is counted as
  well: servers send it for a missing certificate with TLS 1.2, and
  otherwise it means no common cipher suite, which retrying doesn't fix
  either.

Not refusals, and backed off as now:

- **A handshake the server ends without an alert:** a slow network or
  an overloaded server causes it too (question 2 in 28.8).
- **Other alerts,** such as `internal_error` (80): the server's own
  trouble, which passes.
- **The device refusing the server's certificate** (`tls_verify`): a
  clock not yet set, a captive portal, or an attacker in the path. It
  costs the server nothing, and it may pass.
- **Anything before TCP is up:** DNS, routes, the network itself.

### 28.3 How long a refused device waits

- **The delay grows.** The first refusal waits up to `refused_ms`, as
  now. Each refusal in a row doubles the limit, up to `refused_max_ms`.
- **With jitter:** a delay drawn between half the limit and the limit.
  The half keeps a refused device from retrying soon; the spread breaks
  up a batch refused together, and a fleet coming back after a mistake
  at the server is fixed.
- **Set back by an accepted connection:** one that stays up `stable_ms`
  with no refusal, the backoff's own rule (CONN-3). Registration
  refusals stay out of the series for now (question 4 in 28.8).
- **Not kept across a restart.** A power cycle starts the series again:
  a technician who has found the device gets it back at once.
- **Never longer than a day.** `refused_max_ms` is the integrator's, at
  build time (`IOTC_REFUSED_MAX_MS`) or in `iotc_config_t`, and the
  cloud's in the `mqtt` domain, always within `refused_ms` and 24 hours.
  Its default is 6 hours. The cap is the never-irreversible principle
  (cloud-guide.md, section 8) applied to the client: whatever the cloud
  or an attacker sets, a refused device tries again within a day, so a
  device let in again is never lost for good.

A lost device's day, with the defaults: attempts after about 10, 20,
40 and 80 minutes, then 2.7 and 5.3 hours, then every 3 to 6 hours.

### 28.4 What changes in the contract

- **CONN-10,** a new requirement (in requirements.md, as planned): the
  refusals of 28.2, the growth of 28.3, the cap, and the integrator's
  maximum.
- **CONN-9's** text points to CONN-10 for how long the device waits.
- **`iotc_backoff_t`** gains `refused_max_ms`; 0 takes
  `IOTC_REFUSED_MAX_MS`. `iotc_init()` and `iotc_module_set_mqtt()`
  refuse a value under `refused_ms` or over 24 hours.
- **The `mqtt` domain** gains `backoff.refused_max_ms`, within 60,000 ms
  and 24 hours (`api/schemas/recon/domains/mqtt.schema.json`), and the
  simple model's `mqtt` domain the same.
- **`conn.failed`** gains `refusals`: the refusals in a row, 0 for a
  failure that isn't one. A new reason, `tls_refused`, says a TLS
  refusal apart from other TLS failures; its `error` is the alert's
  number.
- **The cloud guide:** what each kind of refusal does to the device,
  and how long a deauthorized device takes to come back once let in
  again: up to `refused_max_ms`, or a power cycle.

### 28.5 Tests

- **`test_connect.c`:** each alert of 28.2 a refusal, `internal_error`
  and `tls_verify` not, nor a handshake closed without an alert; the limits'
  growth and the jitter's bounds over a run of refusals; the cap; set
  back after a stable connection, not after a short one.
- **`test_tls.c`:** the alert received reaches the reason, with TLS 1.2
  and 1.3.
- **`test_modules.c`:** `refused_max_ms` checked as the other settings.
- **System, Mosquitto and EMQX:** a device whose certificate the server
  refuses (an unknown CA, and a revoked certificate by CRL) waits the
  refused delay, with growing limits, shortened by the test's settings;
  let in again, it connects at its next attempt and the series starts
  again.

### 28.6 The scenarios it must cover

| Scenario | What the device does | Covered |
|---|---|---|
| A lost device, deauthorized at the TLS terminator | Refused by alert; attempts thin out to every 3 to 6 hours | Yes |
| Tens of lost devices, deauthorized together | As above, each at its own moments | Yes, by the jitter |
| Deauthorized at the broker (CONNACK 0x86, 0x87, 0x8A) | As above | Yes, as today, now growing |
| Refused at registration only | Stays connected and quiet; registers again after the refused delay | Partly: an idle connection stays open; with option A (question 4) |
| A refused device let in again | Back at its next attempt: within `refused_max_ms`, at once after a power cycle | Yes |
| A server mistake refuses the fleet (an expired CA, a broken trust list) | Every device backs off; once fixed, the fleet returns spread over `refused_max_ms` | Yes; the integrator chooses the maximum knowing this is the cost |
| An attacker or an error sets a huge delay through the `mqtt` domain | At most a day | Yes, by the cap |
| A server in trouble (`internal_error`, busy, unavailable) | The normal backoff | Yes |
| A clock not set, a captive portal, a man in the middle | The normal backoff (`tls_verify`) | Yes |
| A server that drops refused certificates silently | The normal backoff, up to every minute | No: the cloud guide asks for an alert (question 2) |
| A clone, two devices with one identity | Refused by the server's takeover; now growing | Yes, as today |

### 28.7 Sub-steps

- **28a:** the TLS refusals: the alert received, the reason
  `tls_refused`; unit tests.
- **28b:** the growing delay, its jitter, the cap, `refused_max_ms`
  in the configuration and both `mqtt` domains, the `refusals` field;
  unit tests.
- **28c:** the system tests on both brokers; CONN-9 and CONN-10, the
  cloud guide, cloud-interop question 11, log-events.md, the
  CHANGELOG.

Each finding stops the step and is shown to the owner, as before.

### 28.8 Decisions

**Decided by the owner on 2026-12-17:**
1. **The nine alerts of 28.2 are refusals,** `handshake_failure`
   among them. Not every server lets the integrator choose which alert
   it sends, and counting them does no real harm. `handshake_failure`
   means the sender couldn't agree security parameters: no common
   cipher suite, group or signature algorithm; with TLS 1.2, OpenSSL
   servers also send it for a client certificate that is missing or
   fails their checks. The one cost: a server misconfigured for the
   whole fleet, such as a cipher suite turned off, sends the fleet into
   the growing delay, and it returns spread over `refused_max_ms` once
   fixed (28.6).
3. **The defaults:** the first limit 10 minutes, the maximum 6 hours,
   the cap 24 hours.
5. **The series isn't kept across a restart:** a power cycle is the
   technician's way to make the device try at once.

**Decided by the owner on 2026-12-17, from the proposals:**
2. **Silent handshake closes aren't refusals.** A slow network can
   cause them: servers end a handshake that takes too long (EMQX's `handshake_timeout`,
   15 s by default; load balancers likewise), and a long certificate
   chain over a slow or congested link may not make it. A server
   overloaded by a fleet reconnecting after an outage resets
   handshakes too. Counting these as refusals would turn a slow link or
   an outage into hours without service, the opposite of what the
   backoff is for. A close and a refusal can't be told apart reliably
   on the wire. So **they aren't counted:** the normal backoff stays,
   and the cloud guide gains a rule that a server refuses with an alert
   or a reason code, never by just closing (28c). AWS IoT Core is
   checked with milestone 3. MQTT 3.1.1's early closes (R-17) stay:
   they come after the server accepted TLS and CONNECT, a stronger
   sign.
4. **Registration refusals wait for option A.** Today `refused` puts the
   device in a state, quiet on the connection and away from registering
   for the refused delay, without the contract saying what the cloud
   means by it. It could mean "not yet known" (a device not yet
   onboarded), "invalid" (a serial mismatch, a broken registration: a
   firmware fault that retrying won't fix) or "shut out" (better done at
   the first component, cloud-guide.md, section 5). Option A redefines
   the registration's answers anyway (`stored`, `hold`, `refused`), so
   **registration refusals stay out of step 17,** with their flat delay
   as today. Option A defines what `refused` means, and what the device
   does with its connection after it.

### 28.9 28a: the TLS refusals

- **The transport keeps the alert.** On a fatal alert, `fail()` asks
  Mbed TLS which one (`mbedtls_ssl_get_fatal_alert()`), keeps its
  number as the error, and marks it as an alert. Mbed TLS's own code
  said only that there was one.
- **`iotc_transport_alert_refuses()`** names the nine alerts of 28.2.
  `iotc_transport_reason()` gives `IOTC_REASON_TLS_REFUSED` for them and
  `IOTC_REASON_TLS_ALERT` for any other; an alert whose number Mbed TLS
  can't give stays `tls_alert`.
- **The connection takes `tls_refused` as a refusal:** `end()` marks it
  as `iotc_conn_refused()` does for a refused CONNACK, so the device
  waits the refused delay, in the handshake (TLS 1.2) and while waiting
  for CONNACK (TLS 1.3) alike. The delay is still flat; 28b makes it
  grow.
- **The reason is new, at the end:** 14, `tls_refused`, so that the
  numbers logs already carry keep their names.
- **Tests:**
  - `test_tls.c`, against Mbed TLS's server: an IDevID refused with TLS
    1.3 (`bad_certificate`, after the handshake) and with TLS 1.2
    (`unknown_ca`, in it), `access_denied` after the handshake, each
    a refusal with the refused delay and the alert's number in the
    event and the log; `internal_error`, an alert with the normal
    backoff; the list of alerts, all 256 numbers checked.
  - The test server gains `alert_after`: a fatal alert of the test's
    choosing once the handshake is over.
  - `test_connection.py` and the firmware's `test_ref.py`: a broker that
    doesn't trust the device is `tls_refused`, with a listed alert, and
    the refused delay.
- **Breaking:** the new reason, and `tls_error` as the alert's number
  (CHANGELOG).

### 28.10 28b: the growing delay

- **`refused_delay()`** in `conn.c`: the limit starts at `refused_ms`
  and doubles for each refusal in a row before this one, up to
  `refused_max_ms`; the delay is the limit less a random part of up to
  half of it. Without a random number, the limit, as the normal backoff
  then takes its maximum.
- **The count,** `refusals` in the client, goes up with each refusal and
  back to 0 when a connection ends that had stayed up `stable_ms`; a
  restart zeroes it with the rest of the client. It stops at 255, long
  after the limit has reached its largest.
- **`refused_max_ms`** in `iotc_backoff_t`: 0 takes `IOTC_REFUSED_MAX_MS`,
  6 hours, or `refused_ms` if that is longer. `iotc_init()` and
  `iotc_module_check_mqtt()` refuse it under `refused_ms` or over
  `IOTC_REFUSED_CAP_MS`, a day, which is not a setting; `refused_ms` over
  a day is refused too. The build refuses defaults over a day.
- **Both `mqtt` domains** take `backoff.refused_max_ms`, from a minute to
  a day; a content whose `refused_ms` would be over its
  `refused_max_ms` is refused whole, in the simple model with the reason
  `refused_ms over refused_max_ms`.
- **`conn.failed`** gains `refusals` (key 55): the refusals in a row,
  this one counted, or 0.
- **Registration refusals** keep their flat delay, as decided (28.8,
  question 4).
- **Tests:**
  - `test_resume.c`: the limits over six refusals in a row (60 s to a
    5-minute maximum), each delay within its jitter and the log's
    `refusals`; the limit itself without a random number; a stable
    connection ends a run and a short one doesn't; `iotc_init()`'s
    checks and defaults. The refusal tests that expected exactly
    `refused_ms` now take the jitter's range, through the fixture's
    `assert_refused_delay()`.
  - `test_modules.c`: the default maximum, and the checks.
  - `test_recon.c` and `test_cfg_simple.c`: the domain's new setting,
    and the two ways to get it wrong.
  - The system and firmware tests of a refusal take the jitter's range
    and `refusals` 1.
  - The fake PAL keeps up to 12 fields of a log record, as `conn.failed`
    now has 9.
- **Breaking:** `iotc_backoff_t` is larger; a `refused_ms` over a day is
  refused; the first refused delay is 5 to 10 minutes rather than 10
  (CHANGELOG).

### 28.11 28c: the system tests and the documents

- **`test_connection.py`,** on Mosquitto and EMQX, with both MQTT
  versions: a broker that doesn't trust the device's root refuses it
  four times in a row, each a `tls_refused` with a listed alert, its
  `refusals` count, and a delay within its limit's jitter (limits 1, 2,
  3 and 3 times the first, with `--backoff-refused-max`). Then the
  broker trusts the root again from a restart, and the device connects
  at its next attempt.
- **Both brokers send `unknown_ca` (48),** after the handshake with TLS
  1.3: the device fails while waiting for CONNACK. They don't differ
  here.
- **`iotc-ref --backoff-refused-max MS`** sets the largest limit, for
  the test.
- **The cloud guide** gains the rule of 28.8, question 2: refuse with a
  reason code or a TLS alert, never by just closing; in section 2 and
  the must-do table.
- **CONN-10 is done;** cloud-interop.md, question 11, records C as done
  and G5 as closed.
- **A device's certificate revoked by a CRL** (28.5) is tested since
  2026-12-24, with tiny-test-harness 0.19.1, whose certificate
  authorities make revocation lists: `test_connection.py`, on Mosquitto,
  for both MQTT versions. The connection that is up when the
  list arrives stays; the next is refused with `certificate_revoked`
  (44), Mosquitto's own word for it, and the refused delay grows as for
  an unknown CA. Off the list again, the device connects at its next
  attempt.
- **Not done: the same on EMQX,** which the tests start without
  revocation lists.
- **A refusal is heard however soon the server closes,** since 2026-12-25.
  The server may refuse the certificate and close while the client still
  signs its proof of the key. Sending that proof then failed, and the client
  gave up with the alert unread in the socket: in QEMU, straight to
  Mosquitto, all of 190 refusals were lost, and on Linux 36 of 919. The
  tests' relay hid it, by its delay.
    - `bio_send()` in `transport_tls.c` now drops what it can't send to a
      server that has closed, as if it had gone. The handshake goes on to
      where the client reads, with the keys the alert is under, and finds
      the alert or the end. A server that closed without a word fails the
      connection as before, at the read.
    - Nothing is accepted that wasn't: what the client needs from the
      server, it still needs.
    - **Tests:** `test_tls.c` closes while the client signs, with TLS 1.2
      and 1.3; `test_connection.py` and the firmware's `test_ref.py`
      connect without the relay.
- **A revoked server certificate isn't checked for,** decided by the
  owner on 2026-12-24 (TLS-11). Short-lived server certificates limit the
  damage instead (cloud-guide.md, section 2). What spoke against a list:
    - Mbed TLS refuses the server when its list has expired. A device that
      was off for too long couldn't connect, and so couldn't fetch the new
      list from the cloud.
    - Whoever can use a stolen key controls the device's network, and can
      hold the new list back.
    - Without a list from the certificate's CA, Mbed TLS accepts the
      certificate, so a missing list goes unnoticed.
    - Memory, on a Cortex-M4 with Mbed TLS 4.1.2: 1.5 KB of flash for
      reading and checking a list (measured), and in the pool 240 bytes,
      the list itself, and 64 bytes for each certificate on it. MEM-1 has
      63 bytes left. Fetching and keeping lists comes on top.
    - OCSP stapling, where the server sends fresh proof, isn't in Mbed
      TLS.

## 29. Step 18: the registration as checkpoint (cloud-interop, question 11, option A)

Drafted on 2026-12-17, at the owner's request, for the owner's review:
the contract first, and the scenarios it must cover (29.8), before any
code. Approved by the owner on 2026-12-18, with the answers in 29.9.

### 29.1 Why

- **The gate opens before the cloud has seen the state** (question 11,
  G1). The registration announces the model and its limits only
  (RCN-4); `stored` opens the gate, and the reconciled model's full
  report goes out at the same moment as the application's first
  publishes.
- **The cloud can only say yes or no.** `stored` serves the device;
  `refused` (REG-6) sends it away. The owner wants a third answer: keep
  the device connected and configurable, but stopped, until the cloud
  has put it right. That is the checkpoint against a bad configuration,
  sent by accident or by an attacker with an operator's credentials:
  the real operator holds the fleet, sends the right configuration or
  firmware, and releases it.
- **`refused` means nothing defined** (28.8, question 4): the device
  stays connected and quiet, and doesn't register again for the refused
  delay.

### 29.2 The answers: `stored`, `hold`, `refused`

The acknowledgement on `c2d/{serial}/register/ack` becomes **the cloud's
current word on this connection's registration.** Its `req` is the
connection's, as now (REG-5).

| Answer | The device | The gate | Configuration | The application |
|---|---|---|---|---|
| `stored` | Registered for the connection, as now | Open | Reconciles | `IOTC_REG_EV_REGISTERED` |
| `hold` (new) | Registered but held: connected, configurable, stopped | Shut | Reconciles: reports, takes changes, answers fetches | `IOTC_REG_EV_HELD` (new) |
| `refused` | Not served: connected, stopped, told why | Shut | Messages pass; no full report | `IOTC_REG_EV_REFUSED` |

- **Neither `hold` nor `refused` is final.** The device sends its
  registration again while held or refused, with the same `req`, at the
  registration's own pace (29.4); the cloud answers its current word
  each time. `stored` releases the device: the gate opens.
- **A later word replaces an earlier one** on the same connection:
  `hold` after `stored` shuts the gate again, `stored` after `hold`
  opens it. A repeated word changes nothing (REG-7, as now).
- **`refused` doesn't end the connection or start a long wait**
  (29.9, question 3). A message on a topic is the weakest authority the
  cloud has: anyone who can publish the acknowledgement could otherwise
  send a fleet away for up to a day per refusal. Only the access layer,
  the broker or TLS refusing the device (CONN-9, CONN-10), starts the
  long, growing wait, because only whoever controls the broker or the
  CA can do that, and then the device couldn't connect anyway. To send a
  device away, the cloud deauthorizes it there (cloud guide, section 5);
  `refused` only tells the device that it isn't served, and why.
- **That changes today's `refused`.** Today the device sends nothing
  more on the connection, however long it stays up, and doesn't register
  on a later one until `refused_ms` is over: a delay the `mqtt` domain
  can set to a day. That is the attack the owner describes, already
  there. The registration no longer uses `refused_ms`.
- **A held device must still be reachable for configuration,** or the
  hold could never be lifted by a fix: both models' messages pass while
  held, as module messages pass the gate today.

### 29.3 The state in the registration

So that the cloud can answer at once whether the device runs what it
intends, rather than wait for the full report:

- **The reconciled model's `config` section gains `state`:** a digest of
  every domain the device has, 32 hex digits: the first 16 bytes of
  SHA-256 over the deterministic CBOR map of each domain's name to its
  schema and content hash, `{name: [schema, hash]}`. The cloud computes
  the same over what it intends for the device, and compares.
- **Equal:** the device runs what the cloud intends; `stored`, with no
  round trip.
- **Different:** the cloud answers `hold`, reads the full report, which
  the device now sends while held, reconciles, and answers `stored`
  when it is content.
- **Only a digest,** not each domain's hash: the registration stays
  small, and the full report already carries the hashes.
- **The simple model** keeps its `config` section: it already lists each
  domain's version, which the cloud can compare.

A cloud that never holds sees no change but the new field.

### 29.4 Held: what the device does

- **The gate stays shut:** the application's publishes fail at once, as
  before registration (REG-8), and the forwarder forwards nothing.
- **The application is told** (`IOTC_REG_EV_HELD`) and decides what
  stopping means for the product, such as a safe state for actuators.
  The client can't know that (question 11, E).
- **Configuration goes on:** the reconciled model reports in full once
  the registration is answered, `stored` or `hold`, rather than once the
  gate opens, and applies the changes the cloud sends.
- **The device asks again until it is served,** sending its
  registration with the same `req`, with the registration's own backoff
  from `ack_timeout_ms` up to `IOTC_REG_RESEND_MAX_MS` (5 minutes, a
  build-time value, not a remote setting). One pace for silence,
  `hold` and `refused` alike (29.9, question 4): asking is cheap, and
  it makes every lost message, either way, a delay rather than a dead
  end. An answer doesn't restart the backoff, so a cloud that answers
  every time still hears from each device every 5 minutes at most.
- **The answers differ in what they mean, not in what the device
  does:** silence means the cloud hasn't heard or can't answer; `hold`,
  that it has the device and means to put it right; `refused`, that it
  won't serve it. The application and the log get each one apart, so
  that a person can tell them apart.
- **A new connection starts unregistered** (REG-8, as now), and the
  cloud answers the new registration with its current word.

### 29.5 What else the checkpoint needs

- **A device already connected** is held by the cloud disconnecting it
  (29.9, question 6): its next registration is answered `hold`. That is
  reliable, and needs nothing new on the device. A `hold` sent on a
  registered device's connection also takes effect (29.2), but the cloud
  can't tell that it arrived, so the guide says to disconnect.
- **The checkpoint's own authority** is the cloud's: an attacker with an
  operator's credentials may also release a hold. The cloud guide says
  that releasing a hold must take more than changing a configuration,
  such as another role, a second person, or a signed configuration.
- **A configuration that cuts the device off** (question 11; cloud
  guide, section 8): a `mqtt` domain that keeps the device from
  connecting would keep it from ever reaching the checkpoint. 29.6
  weighs what the domain can do, and proposes a fallback as a step of
  its own.

### 29.6 The `mqtt` domain: what it can break

The owner asked (29.9, question 5) for the dangers of the `mqtt`
domain to be weighed before deciding on a fallback. The domain holds
only the keep-alive and the reconnect delays; the broker's address, the
credentials, the CA and the topics are the application's, and the cloud
can't change them.

| Setting | The worst it can do | For good? |
|---|---|---|
| `backoff.base_ms`, `max_ms` | A try at most every hour after a failure | No: slow, bounded by the schema |
| `backoff.refused_ms`, `refused_max_ms` | A day's wait after each refusal by the broker or TLS | No: bounded by `IOTC_REFUSED_CAP_MS`; but see below |
| `keep_alive_s` | Over what the broker or the network allows: every connection refused, or dropped before it is stable | **Yes** |

- **`keep_alive_s` can cut a device off for good.** The device checks it
  against the broker's keep-alive limit it was built with (RCN-8), but
  that limit can change after the check: a broker set to a lower
  maximum, or a NAT or mobile network that drops an idle connection
  sooner than the keep-alive. Each connection then fails or dies young,
  and the setting can't be changed, because changing it needs a
  connection. Nothing in the device puts it back.
- **The refused delays lengthen what an attacker can do,** not decide
  it: a day per refusal is the most, and only the broker or TLS refuses.
- **The domain may grow.** A broker address, credentials or a CA in it
  would each be a setting that can cut a device off. The rule for any
  later setting: the fallback covers it, or it doesn't go in the domain.

The fallback, as step 19, after this one:

- **New `mqtt` content is on trial** until a connection with it is
  stable (`stable_ms`) and its registration answered: the checkpoint is
  the proof that the device can still be reached, not the TCP or TLS
  handshake alone.
- **After `IOTC_MQTT_FALLBACK_TRIES` failures** on trial, the device goes
  back to the last content that passed; if that fails as often, to the
  built-in values, the empty map. It logs the fallback and reports the
  domain as it then is, so the cloud sees what happened.
- **Content that passed and later fails,** the broker's limit changed,
  also falls back to the built-in values after as many failures in a
  row. A device can then always return to what it was built with.
- **A refusal by the broker or TLS** doesn't count as a failure:
  deauthorizing a device must not reset its settings.
- **Only the client's own domain:** an application domain that cuts the
  device off, such as a modem's settings, is the application's to guard,
  with the same pattern, and the guide says so.

### 29.7 What changes in the contract

- **`register-ack.schema.json`:** `result` gains `hold`; the description
  says the ack is the cloud's current word.
- **`register.schema.json`:** the reconciled `config` section gains
  `state`.
- **asyncapi.yaml:** the exchange, with `hold`, and the resends until
  `stored`.
- **Requirements:** REG-6 (`refused`: stays connected, asks again, no
  `refused_ms`), REG-7 (a later word), REG-8 (held), RCN-4 (`state`;
  reporting once `stored` or `hold`); new REG-13 (`hold`) and REG-14
  (asking again until served).
- **API:** `IOTC_REG_HELD` and `IOTC_REG_EV_HELD`; breaking for a
  `switch` over either.
- **The cloud guide,** section 3: when to answer `hold` or `refused`,
  comparing the digest, releasing, holding a connected device by
  disconnecting it, the release's authority; section 5: sending a device
  away is done at the broker, not with `refused`.

### 29.8 The scenarios it must cover

| Scenario | What happens | Covered |
|---|---|---|
| A device in sync, the usual case | Digest equal: `stored` at once, as today | Yes |
| A device out of sync, such as after being offline through a change | `hold`; reconciled while held; `stored` | Yes |
| An operator's mistake sends a bad configuration to the fleet | The operator holds the fleet (disconnect, then `hold`); sends the right one; releases | Yes, if the cloud keeps the old configuration to send back |
| An attacker with operator credentials | As above, by the real operator, if releasing takes more than the attacker has | Partly: the cloud's authority, not the client's |
| Bad firmware | Held; the cloud sends firmware through the application's update path | The update path is the application's |
| A `mqtt` domain that cuts the device off | Back to the last content that passed, then to the built-in values | Step 19 (29.6) |
| A device not yet onboarded | Not let in by the broker: CONN-10's growing wait. Let in but unknown to the cloud: `refused`, asking again every 5 minutes | Yes |
| An attacker who can publish the acknowledgement | Can stop devices (`hold`, `refused`) but not send them away: they keep asking, and the cloud's next word undoes it | Yes |
| A suspect device that should be looked at | `hold`: it stays reachable, reports, can be reconfigured | Yes |
| An answer lost at QoS 0 | The device asks again until `stored` | Yes |
| Many devices held at once | Each asks every 5 minutes at most | Yes, by `IOTC_REG_RESEND_MAX_MS` |
| A held device's application keeps acting on its kept configuration | The event tells it; what it stops is the product's | Partly: the application's (E) |
| Commands queued before the hold arrive after CONNACK | Delivered to the application before registration, as today | No: option B (question 2) |

### 29.9 The owner's answers (2026-12-18)

1. **A single digest.** Agreed.
2. **Messages before `stored`:** left to option B. Agreed.
3. **What `refused` means:** that the cloud won't or can't reconcile the
   device. The owner asked whether letting a message put the device
   into a long wait is an attack vector in itself. Proposed in answer
   (29.2): it is, so `refused` neither ends the connection nor starts a
   wait; only the broker or TLS does. Agreed.
4. **Whether silence means asking again,** and what `hold` adds: asking
   is cheap and makes the design robust. Proposed in answer (29.4): one
   pace for all three, up to 5 minutes; the answers differ in meaning.
   Agreed.
5. **The `mqtt` domain:** its dangers to be weighed first, and a reset
   to a known working configuration is needed if anything there can
   keep the device from a good state. Weighed in 29.6: `keep_alive_s`
   can. The fallback as step 19. Agreed.
6. **Holding a connected device by disconnecting it.** Agreed.

### 29.10 Sub-steps, once approved

- **29a:** the contract: the schemas, asyncapi.yaml and its test
  vectors, the requirements, the cloud guide.
- **29b:** registration: `hold`, a later word, asking again until
  `stored`, `refused` no longer waiting `refused_ms`; unit tests.
- **29c:** reconciliation: the digest in the announcement, reporting
  once answered; the system tests' cloud answers `hold` and releases;
  system tests on both brokers.
- **Step 19, planned after:** the `mqtt` fallback (29.6).

### 29.11 29a: the contract (2026-12-18)

- **`state` is optional in the schema,** for good: devices built before
  it leave it out, and the cloud compares their full report instead.
  The system tests in 29c check that the device sends it.
- **asyncapi.yaml's `first-boot` example gains `state` in 29c,** with
  the code: the unit tests check that the device writes that example
  byte for byte. The schema's own example has it now.
- **The digest's worked example** is in the cloud guide, section 3: two
  empty domains at schema 1 give `a1a061e3e9e25c1f9ffc19c037de3299`,
  checked against the PoC's deterministic CBOR.
- **Devices built before `hold`** take it as an invalid acknowledgement,
  ignore it and go on asking with the gate shut: held, without the
  application being told. The guide says so.
- **The requirements** say what is built and what isn't: REG-6, REG-7
  and RCN-4 are Partial, and REG-13 and REG-14 Open, until 29b and 29c.
- **The cloud guide** gains two rows in its table of what the cloud must
  do: a release takes more authority than a configuration change, and a
  device is sent away at the broker, not with `refused`.

### 29.12 29b: registration (2026-12-18)

- **`IOTC_REG_HELD` and `IOTC_REG_EV_HELD` come last** in their enums,
  so the log's numbers for the others stay: `held` is registration state
  5, and `hold` result 2.
- **The module asks again in `REGISTERING`, `HELD`, and `REFUSED` by the
  cloud,** at one backoff: an answer doesn't restart it. Stopped while
  registered, it asks again after the backoff's next wait, not at once.
- **A server's refusal of a subscription,** the module's or the model's,
  keeps today's behaviour: nothing more on the connection, and the
  refused delay before the next registration. That is the broker's word,
  not a message's, as 29.2 asks.
- **`hold` takes a reason or none;** `refused` still needs one.
- **The simple model's system tests** now show a refused device asking
  again and let in by a later `stored`, and a held one released, then
  held again. The reconciled model's, with the digest, are 29c's.

### 29.13 29c: reconciliation (2026-12-18)

- **`iotc_reg_model_t` gains `answered`,** last, so an initializer that
  lists the first three still builds: registration calls it at `stored`
  or `hold`, before the gate opens, and the model's own
  `on_disconnected` ends it. Both models use it; without registration,
  each goes on once the gate is open, as before.
- **Once answered on a connection, a model stays open until it ends:**
  a `refused` after `hold` stops the application, not configuration. A
  connection whose first answer is `refused` gets no full report and
  takes nothing.
- **The digest** is the reconciled model's (`recon_state_digest()`),
  over its domains in CBOR's key order, in its message buffer: a build
  whose full report fits has room for it. `iotc_recon_announce()`
  writes it after the limits, and with ctx NULL, or before the model has
  started, the limits alone. The model must start before registration,
  as the API already said; the unit test that started them the other
  way round now follows it.
- **asyncapi.yaml's `first-boot` example** has `state` now, the cloud
  guide's two empty domains, and the unit tests write it byte for byte.
- **System tests:** the digest equals one computed from the device's
  full report; a held device reports in full, takes a change with its
  gate shut, asks again with the new digest, and is released; on both
  brokers.


## 30. Step 19: the `mqtt` domain falls back (cloud guide, section 8)

Drafted on 2026-12-18, at the owner's request, for the owner's review,
from 29.6, where the owner agreed to the fallback as a step of its own.
Approved by the owner on 2026-12-18, with the answers in 30.9.

### 30.1 What it is for

A configuration must never cut a device off for good (cloud guide,
section 8). 29.6 found the one setting in the `mqtt` domain that can:
`keep_alive_s`. The checkpoint (step 18) can put a device right only if
the device can reach it, so a device whose new `mqtt` content keeps it
from being answered must go back, by itself, to content that worked.

### 30.2 What a setting can break, looked at again

Before planning, 29.6's table was checked against what each setting
touches:

- **The backoff settings only time the attempts.** No attempt fails
  because of them: they can't cut a device off, only slow it. A fallback
  for them would never be triggered.
- **`keep_alive_s` is in the CONNECT,** and nowhere before it. So it can
  fail an attempt only after the TLS handshake: a broker that refuses the
  CONNECT for it (an MQTT 3.1.1 broker with a lower maximum may; MQTT 5's
  answers with its own Server Keep Alive instead), or a connection lost
  before the registration is answered.
- **A NAT or mobile network that drops idle connections** sooner than
  the keep-alive drops them only after a while idle. The device then
  reconnects, is answered each time, and is reachable, if not well. That
  isn't cut off: the cloud can see it in the reconnects and fix it.

So the fallback has one job: a CONNECT that the `mqtt` content keeps
from being answered.

### 30.3 When content is on trial, and when it passes

- **New `mqtt` content is on trial** from when it is applied until a
  connection with it has its registration answered, `stored` or `hold`:
  the checkpoint is the proof that the device can be reached. Without
  the registration module, until a connection is established.
- **The trial survives a restart:** the domain's record says that it is
  on trial, with the content it replaced kept beside it. The count of
  failures is in RAM, so a restart gives the content as many tries
  again.

### 30.4 What counts as a failure (question 2)

Proposed: an attempt with the content on trial that got through the TLS
handshake but wasn't answered:

- CONNACK refused, or the connection closed before the CONNACK;
- the connection lost before the registration was answered.

Not counted:

- **DNS, TCP and TLS failures,** before the CONNECT: no setting in the
  domain plays a part there, so a network outage, however long, never
  turns into a fallback.
- **A TLS alert that refuses the device** (CONN-10): deauthorizing a
  device must not reset its settings.

A CONNACK refusal does count, although it is a refusal (CONN-9),
because the keep-alive is in the CONNECT and a broker may refuse it. A
device deauthorized by CONNACK while its content is on trial therefore
falls back; that is harmless, as the fallback is reported, reversible,
and only to content that worked.

### 30.5 How the cloud learns of it (question 1)

The fallback changes what the device runs; the cloud must see it, or the
digest and the reports would claim content the device has left.

| Option | The device | The cloud sees | Against |
|---|---|---|---|
| **A, proposed: a late rejection** | Takes the domain back to the state before the change: its `n`, `e`, content and hash. Its next report names the change as `rejected` (RCN-8) | A change the device rejected for itself: held for the agent, never sent again (the PoC's `REJECTED`) | The domain's `n` goes back; the contract and the cloud must allow a rejection after the change was applied |
| B: drift | Edits the domain itself, back to the content that worked, `e` one more, with an audit event | Drift, which the agent adopts or replaces (design, 2.6) | Drift is the technician's; a build without local edits never drifts, and has no audit queue to say why |
| C: an override | Keeps the domain, and runs other settings in the core | Nothing, but a log | The cloud believes content the device doesn't run: the digest and the reports would lie |

A fits what happened: the cloud sent a change that the device couldn't
keep. The cloud's agent already handles a rejected change, and a person
decides what to send instead. The changes to the contract (30.8):

- a report may name as `rejected` a change it had applied, with the
  domain back at an earlier `n`;
- the cloud takes that as the change rejected, whatever its state for
  it, and fetches the content of the earlier `n` if it no longer keeps
  it (RCN-10);
- **the cloud must not send the same content again automatically:**
  the guide says so, or the device would fall back again and again.

### 30.6 If the content before fails too (question 3)

The content before passed once, but may fail now, such as when the
broker's limit was lowered after it passed. Proposed: after as many
failures in a row with content that passed, the device goes back to the
built-in values, the empty map at `n` 0, as a new device has, reported
the same way: the domain back at 0, the last change rejected. A device
can then always return to what it was built with, which its integrator
tested against the broker.

The built-in values can fail too, but then the firmware itself can't
connect, which no configuration caused or can fix.

### 30.7 Which models (question 4)

- **The reconciled model, the default:** as above.
- **The simple model,** kept for teaching, has the same `mqtt` domain
  and the same risk. Proposed: left out, its limits as they are, and
  config-simple.md says so. A fallback there needs its own reporting,
  for a model that has no rejection after the fact.

### 30.8 What changes

- **Contract:** `state.schema.json`'s `rejected` may name a change the
  device applied and took back; asyncapi-recon.yaml says when. The
  design (config-reconciliation.md, 2.5) gains the late rejection.
- **Requirements:** new RCN-22 (on trial, failures, the fallback, its
  two levels); CONN-10 notes that a TLS refusal doesn't count.
- **Cloud guide,** section 4: a late rejection, and never sending the
  same content again by itself; section 8: what the client does.
- **Device:** the core tells the model of a failed attempt after the
  handshake (a module hook, or a field in `IOTC_EV_DISCONNECTED`);
  `recon_own.c` keeps the trial and the content before; a log event,
  `recon.fallback`, with the level and the rejected change's `n`.
  `IOTC_MQTT_FALLBACK_TRIES`, proposed 3: with CONNACK refusals waiting
  the growing refused delay, 35 to 70 minutes from the first failure to
  the fallback (question 5).
- **The PoC's cloud:** a rejection after the change was applied.

### 30.9 The owner's answers (2026-12-18)

All five as proposed:

1. **A late rejection:** the device takes the domain back to its state
   before the change, and reports the change as rejected.
2. **A failure** is an attempt with the content on trial that got
   through the TLS handshake but wasn't answered: CONNACK refusals
   included, network and TLS failures not.
3. **The second level,** back to the built-in values, is in this step.
4. **The simple model is left out.** The owner's view: the simple model
   is fit for learning rather than for serious deployment. The work to
   harden the reconciled model's security has shown that today's
   security risks don't allow a naive IoT model to be deployed safely:
   the simple model can't meet the security standard set here, being
   inherently too simple for it.
5. **3 failures,** `IOTC_MQTT_FALLBACK_TRIES`, a build-time setting.

### 30.10 Sub-steps

- **30a:** the contract, the design and the PoC's cloud: a late
  rejection, in Python first, with the PoC's tests.
- **30b:** the device: the trial and its record, counting failures,
  both levels, the log event; unit tests.
- **30c:** system tests: a broker that refuses the keep-alive, on both
  brokers; the guide and the requirements.

### 30.11 30a: the contract and the PoC (2026-12-18)

- **`rejected` goes in the domain's entry,** not beside the report's
  domains, where RCN-8's is. Change numbers count per domain, so a
  number alone can't say which domain took its change back; and the
  device falls back while offline, so it says so in every report of the
  domain until the next change is applied, not once.
- **The cloud takes it once** (the PoC's `taken_back`): the domain is
  `REJECTED`, its desired content and any pending change dropped, until
  the agent decides.
- **Two rules the plan left open,** agreed by the owner the same day:
  - **A technician's local edit of `mqtt` ends its trial.** The
    technician is on site, and a fallback takes back only a change from
    the cloud.
  - **The second level is for the cloud's content only,** `n` above 0
    and no local edits: it goes back to the domain's initial content at
    `n` 0, as a new device has it. The device's own content, the
    factory's at `n` 0 or a technician's, is never taken back.
- **A firmware update that changes `mqtt`'s schema ends its trial:** the
  content before is in the old schema.
- **The PoC's device.py** keeps the trial in the domain's record, beside
  the content, so it survives a restart. The simulation's registration
  passes it, as it is taken as answered. `test_fallback.py` runs with
  device.py; with the C device it is skipped until 30b, whose
  `cdevice.py` has `answered()` as a no-op until then.


### 30.12 30b: the device (2026-12-18)

- **The trial is in the domain's record:** its header gains `on_trial`,
  the state before (`trial_n`, `trial_e`), and the content before's
  length and hash. The content before is a record of its own,
  `RECON_ID_TRIAL(slot)` (`recon_t<slot>`), with a CRC, written before
  the domain's record, so power failing between leaves only a trial
  record that no header names. If it can't be written, the change isn't
  applied, and the cloud resends it. A second change while on trial
  keeps the first one's content before: that is what worked. The record
  format goes to 3.
- **Taken back, the header keeps `has_back` and `back`,** and every
  report of the domain carries `rejected` until a change is applied,
  rebases included.
- **The device's API** gains `recon_trial()`, the domains whose changes
  go on trial, marked at each start; `recon_answered()`, which passes
  what is on trial; and `recon_fall_back()`, which returns the level
  taken: `before`, or `initial` from the cloud's content with no trial,
  or with a trial record lost or damaged. Local edits and
  `recon_update_schema()` end a trial, as 30.11 agreed.
- **The module counts in RAM** the attempts in a row that ended, by
  `IOTC_EV_DISCONNECTED`, with a reason after the handshake (CONNACK
  refused or timed out, lost, PINGRESP missed, the server's DISCONNECT,
  a refused operation) on a connection not answered. An answer, through
  the registration's `answered` hook, passes the trial and starts the
  count again. Without the registration module, a connection
  established is the answer, as 30.3 says: the module knows by whether
  `iotc_recon_model()` was taken.
- **At `IOTC_MQTT_FALLBACK_TRIES`,** the module calls
  `recon_fall_back()` and logs `recon.fallback`; the content is applied
  at once, so the next attempt has its settings. From the device's own
  content nothing happens, and the count starts again.
- **The PoC's C device** runs the five tests of `test_fallback.py`, no
  longer skipped: `cdevice.py` marks the trial at each start and calls
  `recon_answered()` and `recon_fall_back()`; the firmware replay has
  the three operations.
- **The requirement is RCN-22:** 30a named it RCN-20, which the
  client's own domains already had.

### 30.13 30c: system tests and the guide (2026-12-18)

- **A broker that refuses the keep-alive, on both brokers:** the MQTT
  proxy answers each CONNECT with the new keep-alive with a refusing
  CONNACK (identifier rejected in MQTT 3.1.1, implementation specific in
  MQTT 5), so either build meets it on Mosquitto and on EMQX. The
  connection answered before is lost first and doesn't count; after
  three refusals the device logs `recon.fallback`, connects with its
  built-in keep-alive, and its full report carries the change as
  `rejected`; the PoC's cloud holds the domain and sends nothing.
- **Mosquitto's own `max_keepalive`** below the content's: the MQTT
  3.1.1 build is refused and falls back, as above; the MQTT 5 build is
  answered with the broker's Server Keep Alive, so the content passes.
  This is the case 30.2 found, on a real broker. EMQX has no such
  refusal, so that test is Mosquitto's only.
- **The cloud guide,** section 8, says what the client does and that
  the simple model has none; config-simple.md lists it among what the
  simple model can't do. CONN-10 notes that a TLS refusal never counts.
  RCN-22 is done.

## 31. Step 20: no message before the checkpoint (cloud-interop, question 11, option B)

Drafted on 2026-12-18, at the owner's request, for the owner's review,
before any code. The owner's view of option B (2026-12-17): likely;
sending commands only at QoS 0 would close the gap too, but is
probably too restrictive. The owner's answers (31.7) added maintenance
while held (31.8), which the owner agreed to the same day: approved on
2026-12-18.

### 31.1 Why: G2

On a kept session, the broker delivers the QoS 1 messages it queued
while the device was away right after CONNACK, before the registration
is answered: old commands among them, and retained messages at each
subscription. The gate (REG-8) holds what the device publishes, not
what it receives. So a command queued for days acts on a device that
the cloud now holds (REG-13), or would refuse; and a command the
operator meant for yesterday's state acts on today's. Step 18 made the
registration the checkpoint; G2 is the way around it.

### 31.2 What the client can do, and what it can't

| Option | The device | Against |
|---|---|---|
| **B1, proposed: drop while the gate is shut** | A message on an application's subscription that arrives while a module holds the gate is acknowledged (QoS 1), logged and counted, and not delivered | A command sent on purpose before `stored` is lost: the cloud must send commands after it, and resend what isn't answered |
| B2: hold until the gate opens | Kept in RAM, delivered after `stored`; dropped at a disconnect | A buffer as large as what may be queued, or a drop anyway when it is full; what the operator meant for yesterday still acts after the release |
| B3: mark it | `iotc_rx_msg_t` says the gate was shut; the application decides | Fails open: every application must remember to look |
| B4: hold the PUBACK | QoS 1 not acknowledged until the gate opens, so the broker keeps it | coreMQTT acknowledges as the callback returns; a broker resends only at a reconnect, so it would come back as a duplicate, still stale |

**B1 fails closed and costs nothing:** no buffer, no clock. Its one
cost is the rule it puts on the cloud, which is the checkpoint's point:
the cloud acts on a device it has answered `stored` on this connection.
A cloud that wants a command to survive the device's absence keeps it
itself and sends it after `stored`; the application's reply (as the
reference application's `reply`) tells it that the command arrived.

**What passes the gate:** the registration's acknowledgement and the
configuration models' messages, both models, as a held device must be
reconfigurable (29.2). Everything else on the application's
subscriptions is dropped, and so is the forwarder's downstream
(`c2d/{serial}/fwd/...`): it carries the cloud's commands to local
devices, the same risk one hop further.

**Without the registration module** nothing holds the gate, so nothing
changes: an application that registers by itself, or not at all, gets
every message as today.

### 31.3 Expiry, for what the cloud queues (the cloud guide)

B1 stops a stale command before the checkpoint; after `stored` it
passes. So the cloud guide asks the cloud to give every command an
expiry, as cloud-interop's option B said:

- **MQTT 5:** the Message Expiry Interval on each command, which the
  broker applies while the message is queued: no clock on the device.
  The client already passes it to the application
  (`iotc_rx_msg_t.props`, FWD-13).
- **MQTT 3.1.1** has none. A deadline in the payload needs a trusted
  time on the device, which the client doesn't provide; the guide
  leaves it to the application, and recommends sending commands only
  after `stored`, which B1 enforces anyway.

QoS 0 for commands, the owner's alternative, would also close G2, as a
broker queues no QoS 0 message for an absent device, but loses a
command at any disconnect: left to the application, as now.

### 31.4 What changes

- **Core:** a received message on a subscription that isn't a
  module's, while the gate is shut, is acknowledged as coreMQTT does and
  not delivered, unless the subscription is one for maintenance and
  the device is held (31.8); logged as `mqtt.gated` (warn: `topic_len`, `qos`,
  `retain`), counted in `iotc_stats_t`'s new `gated`. A module's
  subscription is marked as such when it subscribes, through a new
  `iotc_module_subscribe()`; `iotc_sub_t` gains a private field for it.
- **Registration, both configuration models:** subscribe through
  `iotc_module_subscribe()`. The forwarder keeps `iotc_subscribe()`.
  Registration tells the core when this connection is held, for 31.8.
- **Requirements:** a new REG-15 (nothing reaches the application, nor
  the forwarder, before `stored`); MQTT-4 or a note on its delivery.
- **Contract:** asyncapi.yaml says that a command arriving before
  `stored` is dropped; the cloud guide, section 3 or 6: send commands
  after `stored`, give each an expiry, resend what isn't answered.
- **Breaking:** an application with registration no longer receives
  what arrives before `stored`, or while held or refused; `iotc_sub_t`
  and `iotc_stats_t` grow.

### 31.5 Questions for the owner (answered in 31.7)

1. **B1, dropping while the gate is shut,** rather than holding (B2) or
   marking (B3)?
2. **Held and refused too:** the gate is shut then, so commands are
   dropped for as long as the device is held. Agreed? (A held device
   is stopped; only configuration reaches it.)
3. **The forwarder's downstream gated** as the application's
   subscriptions are?
4. **Expiry in the cloud guide only:** Message Expiry required for
   commands with MQTT 5, and nothing in the client for a payload
   deadline?
5. **The simple model's subscriptions** pass the gate as the reconciled
   model's do: a one-line change, so that a held device using it can
   still be configured, with nothing else hardened in it. Agreed?

### 31.6 Sub-steps

- **31a:** the contract and the guide: asyncapi.yaml, the cloud guide
  (sending commands after `stored`, expiry, the maintenance topic and
  its place in a quarantine's ACL), REG-15.
- **31b:** the core's receive gate, `iotc_module_subscribe()`, the log
  event and the counter; the modules; unit tests.
- **31c:** system tests on both brokers: a command queued on a kept
  session is dropped before `stored` and while held, and one sent
  after `stored` is delivered; a maintenance command reaches a held
  device and not a refused one; with MQTT 5, an expired command never
  arrives. The reference application subscribes to
  `c2d/{serial}/maint` for maintenance, and logs what it would do.

### 31.7 The owner's answers (2026-12-18)

1. **B1: yes.** Regular messages are dropped while the gate is shut.
2. **Held, the device may still need maintenance.** A device may be
   held because it runs the wrong software, and the operator may then
   want to update its software and restart it from the cloud. Dropping
   everything while held would rule that out: 31.8.
3. **The forwarder may be inoperable while held:** its regular work
   isn't needed then. What a technician on site needs, such as starting
   a software update or a restart, belongs on a local interface of the
   application's, such as a FIFO or a Unix socket, not on the
   forwarder.
4. **Expiry in the cloud guide only,** as the current assumption.
5. **The simple model's subscription passes the gate:** low effort, and
   the contract doesn't change.

### 31.8 Maintenance while held (from answer 2), agreed

Firmware updates are the application's (requirements, out of scope), so
the client can't do the update itself; it must let the application's
maintenance commands through while held, and only then.

- **An application's subscription may be marked for maintenance**
  (`iotc_sub_t` gains `while_held`, public, false by default). Its
  messages pass the gate **once this connection's registration has been
  answered `hold`** (and, as every subscription's, after `stored`).
- **Before any answer, they are dropped** as every other message: what
  arrives then is what the broker queued, which is G2 itself. The
  queued messages come right after CONNACK, before the registration has
  even gone; the cloud's `hold` comes after, so what follows it is the
  cloud's own, sent with the device held.
- **Refused, they are dropped:** the cloud doesn't serve the device.
- **A topic of its own, `c2d/{serial}/maint`,** named by the contract
  for the reference application and recommended by the guide: so that
  the broker's ACL can admit it in a quarantine beside `register` and
  `cfg` (option D), and so that who may publish there can be narrower
  than who may send commands. The client doesn't read it: the
  application decides what a maintenance message means, and checks the
  software it is sent as it would any update.
- **The guide** says that a maintenance command is as powerful as the
  operator who sends it: the hold stops the damage only if sending
  maintenance takes more than sending a command (29.5's point, the
  checkpoint's own authority), and every such command carries an
  expiry.

Agreed by the owner on 2026-12-18: a subscription marked `while_held`,
whose messages pass only after `hold` on this connection, on a topic
`c2d/{serial}/maint` that the contract names.

### 31.9 31a: the contract and the guide (2026-12-18)

- **asyncapi.yaml:** the device's gate is shut both ways until
  `stored`; the new `maintenance` channel, `c2d/{serial}/maint`, with
  `receiveMaintenance` and a `maintenance` message whose payload is the
  application's (the reference application's example: an update); the
  forwarder's downstream dropped until `stored` and while held.
- **The cloud guide:** two rows in section 1's table (commands after
  `stored` with an expiry; maintenance on its own topic, with more
  authority); section 3, what a held device takes; section 6, the
  forwarder does nothing while held; section 7, the rules for commands,
  retained messages and maintenance; section 8, maintenance and the
  checkpoint's authority.
- **A retained message on the application's topics** now reaches the
  application only if it subscribes after it is registered: found while
  writing section 7, which said a retained message works for state.
  The reference application subscribes at start, so 31b decides whether
  it subscribes after `stored`, or leaves state to configuration, as
  the guide recommends.
- **REG-15,** partial until 31b and 31c. cloud-interop.md, question 11,
  says A and C are done and B is being built.

### 31.10 31b: the client (2026-12-18)

- **The core decides at delivery:** a message whose subscription matches
  goes to it only if the gate is open, the subscription is a module's,
  or it is marked `while_held` and every module that shut the gate
  holds it. Otherwise it is counted (`gated`) and logged
  (`mqtt.gated`), and coreMQTT acknowledges it as it returns, so a
  broker doesn't send it again.
- **A module's subscription is marked when it subscribes,**
  `iotc_module_subscribe()`, before it is queued, so that its first
  message passes. Registration and both configuration models use it;
  the forwarder keeps `iotc_subscribe()`, so its downstream is gated.
- **The hold is the module's word:** `iotc_module_hold()` marks a module
  that shut the gate as holding; opening the gate clears it, as does
  registration at a disconnect, a refusal, or any answer but `hold`. A
  hold with the gate open is none.
- **The reference application** subscribes to `c2d/{serial}/maint`,
  marked `while_held`, and logs `app.maintenance`. It keeps subscribing
  to commands at each connection: their retained messages are left to
  configuration, as the guide says (31.9).

### 31.11 31c: system tests (2026-12-18)

- **A command queued while the device was away:** the link refuses the
  device's connections while the cloud publishes at QoS 1, so the
  broker queues it for the kept session; let through again, the device
  logs it `mqtt.gated` right after CONNACK, before its registration.
  One sent while held is dropped too, and one sent after `stored` is
  answered: the reference application logs a single `app.command`.
- **Maintenance:** held, the application's `c2d/{serial}/maint` passes
  and logs `app.maintenance`, while a command is dropped; refused, a
  maintenance message is dropped too.
- **Expiry,** MQTT 5 only: of two commands queued, the one whose
  Message Expiry ran out never reaches the device, which drops only the
  other.
- **The tours and the gate tests** sent a command before `stored` and
  expected its reply to meet the gate; they now expect the command
  dropped. `test_messages.py` counts two subscriptions made again on
  EMQX: commands and maintenance.
- **Found: across a restart of the process,** a kept session's queued
  messages arrive before the application has subscribed again, so the
  client finds no subscription for them and drops them as
  `mqtt.unmatched`, as before this step. Either way nothing reaches
  the application; the tests keep the process running, so the gate is
  what drops them.
- **A flaky test from 30c fixed:** after its restart with
  `max_keepalive 120`, Mosquitto 2.0.21 sometimes ends an MQTT 5
  connection with a keep-alive of 300 at once ("exceeded timeout"),
  before the registration is answered, so the test answered a
  connection already gone (1 run in 6). It now answers each
  connection's registration until one reports.

## 32. Step 21: rules for the cloud (cloud-interop, question 11, option D)

Drafted on 2026-12-18, at the owner's request, for the owner's review,
before any change. The owner's view of option D (2026-12-17): yes, as
good security and safety practice. The owner's question on 2026-12-19
(32.6) turned questions 1 to 4 into one decision, limited until
released (32.7), which the owner agreed to the same day: approved on
2026-12-19. Its four points: deauthorize at the
first component rather than revoke; quarantine with the broker's ACLs,
so that a suspect device can still be inspected and reconfigured;
disconnect a device when it is deauthorized; the gate is no access
control.

### 32.1 What the guide says already, and what it lacks

| Point | Already | Missing |
|---|---|---|
| Deauthorize, don't revoke | Section 5 (shut out at the first component; revoke only a key known to be compromised); section 8 | Why revocation lists are late: brokers load them at start or on a timer, and a connection already up isn't checked again |
| Quarantine | Named only, in section 7 (the maintenance topic "so that a quarantine's ACL can admit it") | What a quarantine is, when to use it rather than a hold, its ACL, and how each broker applies a changed ACL to a device already connected |
| Disconnect when deauthorized | Section 3: disconnect to hold a fleet | That deauthorizing ends nothing by itself (G4); how to end the connection on each broker, and what the device then does |
| The gate is no access control | cloud-interop only | Nothing in the guide: a hold and REG-15 are the honest device's; a hostile one is stopped only at the broker |

So D is mostly the guide. The client changes only if the owner takes
32.4, question 4.

### 32.2 What the brokers do (probed on 2026-12-18)

A probe against Mosquitto 2.0.21 (the container's), with paho as the
device, both MQTT versions, a device user `dev`:

| What | Mosquitto, `acl_file` | Mosquitto, dynamic security plugin |
|---|---|---|
| A subscription the ACL doesn't cover | Granted (SUBACK 1); nothing is delivered on it | Refused: SUBACK 0x87 (0x80 with 3.1.1) |
| A QoS 1 publish the ACL doesn't cover | PUBACK 0x87 with MQTT 5; dropped unseen with 3.1.1 | (not probed; the same expected) |
| The ACL narrowed on a live connection | By SIGHUP: applied to each message from then on, the connection kept: a command no longer arrives, `cfg/change` and `maint` still do, and the device's publish is refused | A role removed: the client is disconnected at once ("disconnected by administrative action"), with no DISCONNECT packet |
| The client disabled | — | Disconnected at once; at its next CONNECT, refused (CONNACK 5, or 0x87) |

What cloud-interop section 3 records of EMQX: a subscription its rules
don't allow is refused (SUBACK 0x87), and a publish as Mosquitto's. Its
rules are checked when a client subscribes, not at each message, so a
narrowed rule doesn't reach a subscription already made; the REST API
can kick a client and ban an identity.

**One finding for the guide:** Mosquitto's `acl_file` can't quarantine
one device. Its `pattern` lines, which section 2 uses, apply to every
user, and a user's own lines only add to them. A quarantine on
Mosquitto needs the dynamic security plugin (a role per state), or an
authorization plugin of the cloud's.

### 32.3 Proposed: section 5 rewritten as four measures, weakest first

| Measure | Where | What the device does | For |
|---|---|---|---|
| **Hold** | Registration's answer (section 3) | Stays connected; takes configuration, and maintenance if its application asks | An honest device that is out of date, or took a bad configuration |
| **Quarantine** | The broker's authorization for that identity | The same as held, as the cloud also answers `hold`; whatever it does, it can publish only `register` and `cfg/*`, and receives only `register/ack`, `cfg/*` and `maint` | A device you suspect: lost, misbehaving, or with an unexplained state, that you still want to inspect and reconfigure |
| **Deauthorize** | The first component that meets the identity: the TLS terminator or the broker's authentication | Refused at its next connection; tries again after 10 minutes, then less often, up to every 3 to 6 hours (CONN-10) | A device you won't serve now, but may let in again when it is found |
| **Revoke** | The CA's revocation list or OCSP | The same as deauthorized, for good | A key known to be compromised: never otherwise (section 8) |

And with them:

- **The gate is no access control.** A hold and REG-15 stop an honest
  device; a hostile one ignores them. What a suspect device may
  publish, and what reaches it, is the broker's to enforce: quarantine
  or deauthorize it.
- **A changed authorization ends nothing by itself** (G4). Check how
  your broker applies it to a connection already up, and end the
  connection where it doesn't: Mosquitto's dynamic security plugin does
  so itself; Mosquitto's `acl_file`, reloaded, applies at once and keeps
  the connection; EMQX needs a kick, and its rules a new subscription;
  AWS IoT Core (to verify against its documentation in 32a).
- **Revocation is late:** a broker loads its revocation list at start
  or on a timer, and checks only new connections. So revoking without
  disconnecting leaves the device connected.
- **Quarantine without refusing subscriptions:** keep the device's
  right to subscribe to `c2d/{serial}/#`, and narrow what it receives
  (Mosquitto's `read`, the plugin's `publishClientReceive`, AWS IoT's
  `iot:Receive`), where the broker separates them. Where it doesn't
  (EMQX), the application's subscriptions are refused, and the device
  reports it (`mqtt.refused`); the reference application subscribes
  again at its next connection, so a release followed by a
  disconnection restores them.
- **Examples:** a quarantine policy for AWS IoT Core, and roles for
  Mosquitto's dynamic security plugin, beside section 2's.

### 32.4 Questions for the owner (questions 1 to 3 widened in 32.6)

1. **Four measures, as 32.3:** a quarantine always comes with a `hold`
   (the broker stops what a hostile device would do; the hold tells an
   honest one), and a hold alone is for an honest device?
2. **The quarantine's ACL:** the device publishes `register` and
   `cfg/*` only, and receives `register/ack`, `cfg/*` and `maint` only?
   The forwarder's topics are closed, as it does nothing while held
   (31.7, answer 3).
3. **The guide's Mosquitto example** gains the dynamic security
   plugin's roles for a quarantine, as `acl_file` can't do it for one
   device; the system tests' plain `acl_file` stays for the rest?
4. **A kick that says why.** EMQX's kick sends MQTT 5's DISCONNECT
   0x98, administrative action (to confirm in 32b); the client takes
   0x98 as a refusal (CONN-9), so a device kicked to apply a hold or a
   quarantine waits 5 to 10 minutes before it comes back. Mosquitto's
   kick just closes the connection, so the same device is back within
   a minute. Either keep 0x98 a refusal (the guide says to expect the
   wait), or let 0x98 be retried at the normal backoff: a deauthorized
   device is then refused at its next CONNECT, one minute later, and
   waits there. Recommended: keep it a refusal, and say so in the
   guide; a kick is the cloud acting against the device, and the
   CONNACK that follows confirms or lifts it.

### 32.5 Sub-steps (as revised by 32.7)

- **32a:** the guide: section 5 rewritten around limited until
  released (new, held and quarantined devices share the limited ACL;
  releasing widens it; deauthorize rather than revoke; revocation is
  late; a changed authorization ends nothing by itself; the gate is no
  access control), section 2's policy split into the limited and the
  released one, with examples for AWS IoT Core (how it applies a
  changed policy to a live connection, checked against its
  documentation) and Mosquitto's dynamic security plugin; releasing or
  holding a fleet in batches; section 1's rows; cloud-interop's
  section 3 with 32.2; CLOUD-6.
- **32b:** the client: DISCONNECT 0x98 retried at the normal backoff
  (CONN-9), a unit test, the guide's refusal paragraph.
- **32c:** system tests, on Mosquitto with the dynamic security plugin
  and on EMQX: a device limited until released registers, reconciles
  and takes maintenance, and its other publishes go nowhere; released,
  it works in its whole namespace; kicked at a change, it comes back
  at the normal backoff; deauthorized while connected, it is
  disconnected, refused at its next connection, waits the refused
  delay, and, authorized again, connects at its next try. First to
  establish: that the plugin works with the certificate's identity as
  user name (`use_identity_as_username`), what EMQX's kick sends, and
  how EMQX's authorization cache delays a widened rule.

### 32.6 The owner's question: limited until released (2026-12-19)

The owner, on questions 1 to 3: a hold means the device needs regular
maintenance before it can take part; a quarantine, that something
about it is suspicious. But from the cloud's defensive standpoint they
are closer than they look: a device with outdated software, under a
newer configuration in a larger system, is an untested combination
that may cause damage by accident. So should a device's authorization
always be limited, with the release of a hold also authorizing the rest
of its own namespace?

On question 4: if a kick becomes part of the normal flow, 5 to 10
minutes for each device costs a large fleet a lot; if it stays a rare
action, a refusal is right.

### 32.7 Limited until released: for and against (proposed, for the owner's decision)

**What it means:** the broker gives every identity the limited ACL of
32.4, question 2, until the cloud releases it; releasing it (answering
`stored`, with the authority release takes) widens it to section 2's
policy. Holding it again narrows it. New, held and quarantined devices
share one broker state; a hold and a quarantine differ in why, and in
who may release them, not in the ACL.

**For:**
- **It fails closed where the doubt is.** The gate (REG-8, REG-15) is
  the device's own code, and the device's software is exactly what is
  in doubt: an old firmware may predate the receive gate or `hold`
  (devices built before step 18 ignore `hold`). The broker's limit
  doesn't depend on it.
- **It covers new and unknown devices too.** One policy for every
  device lets any valid IDevID publish in its namespace (section 5);
  limited until released, an unknown device can only register and
  report its configuration. Monitoring stays needed, but a miss costs
  less.
- **Release becomes an authorization change,** made where identities
  are managed, which is naturally more authority than a configuration
  change: 29.5's point about the checkpoint's own authority, met by the
  architecture rather than by process.
- **One mechanism, one test,** instead of a hold, a quarantine and
  their combinations.

**Against:**
- **The cloud keeps an authorization state per device,** and every
  hold and release changes it: per-device policies or thing groups on
  AWS IoT Core, roles in Mosquitto's dynamic security plugin, rules in
  EMQX's built-in database. More machinery, and one more thing that
  must be up for a release (but it fails safe: a device stays limited).
- **Each broker applies a change to a live connection its own way**
  (32.2): Mosquitto's plugin disconnects the device; EMQX checks a
  subscription only when it is made, and caches its decisions (to
  confirm in 32b); AWS IoT Core to verify. So transitions bring kicks,
  which is question 4.
- **It can't be per connection, only per identity.** Narrowing at
  every disconnect and widening at every `stored` loops on a broker
  that disconnects at a change: the widening ends the connection, which
  narrows again. So a released device stays released across
  reconnects, until the cloud holds it again, and between its CONNACK
  and the cloud's decision only the device's own gate holds it. The
  window is the registration's round trip.

**Recommended: yes, limited until released,** per identity, with the
device's gate kept as the inner layer for that window. The limited
ACL: the device publishes `register` and `cfg/*`, and receives
`register/ack`, `cfg/*` and `maint`. Where the broker separates
subscribing from receiving (Mosquitto, AWS IoT Core), the device keeps
its right to subscribe to `c2d/{serial}/#` and only what it receives is
narrowed; where it doesn't (EMQX), it keeps the right to subscribe, the
cloud's senders send nothing but configuration and maintenance to a
device not released (section 7 already asks that), and the broker
limits what the device publishes, which is what an untested device can
damage. That keeps the application's subscriptions from being
refused, so a release needs no new subscription.

**Question 4, then:** transitions are routine, and on Mosquitto's
plugin every one is a disconnection. Recommended: **take DISCONNECT
0x98, administrative action, as one that retrying may fix** (CONN-9:
the normal backoff). A deauthorized device kicked so is refused at its
next CONNACK, a second or so later, and waits the refused delay from
there: one extra handshake for each deauthorization, which is rare,
against 5 to 10 minutes for each release, which isn't. And the guide:
release or hold a fleet in batches, as a device whose connection was
stable comes back within a second.

**Client changes:** 0x98 retried (CONN-9's list, a unit test, the
guide's refusal paragraph). Nothing else: the limited ACL keeps the
subscriptions as they are.

### 32.8 The owner's decision (2026-12-19)

**Agreed: limited until released, as 32.7,** and DISCONNECT 0x98
retried at the normal backoff. The owner's reasons: it is a good
trade-off between usability and security, and where the trade-off is
reasonable, security comes first. Given the current trend of attacks,
IoT solutions without proper precautions may be compromised, at great
cost even to large companies; this client should show how to be secure
by design without making operations needlessly difficult.

### 32.9 32a: the guide (2026-12-19)

- **Section 2: two policies,** limited and released, as a table, with
  the reason (the gate is the device's own software). The right to
  subscribe is kept in both. AWS IoT Core: the limited policy on the
  CA or by JITR, the released one on a thing group the cloud adds a
  device to; a thing group's policy needs the thing named as the
  client ID, and an explicit deny in the limited policy would defeat
  every release. Mosquitto: the limited policy as `pattern` lines for
  every device, and one block of `topic` lines for each released
  device.
- **Section 3:** holding and releasing go with the broker's policy:
  `stored` only once the device is released there; a fleet held at the
  broker, released in batches; a release made where identities are
  managed. A device with no role yet is released: its capabilities are
  off until its configuration arrives.
- **Section 5,** rewritten: three measures (hold, deauthorize, revoke),
  a hold and a quarantine as one measure that differs in why and in who
  may release; the gate is no access control; deauthorize rather than
  revoke, and revocation is late; how each broker applies a change to a
  connection already up; batches.
- **Sections 1, 6, 7 and 8,** and asyncapi.yaml's maintenance text, to
  match. CLOUD-7 is new (Open until 32c), CLOUD-6 no longer says that
  one policy lets any device publish. cloud-interop: two rows in
  section 3, and D under way.
- **The simple model's `config` topics aren't in the limited policy:**
  a device using it must be released before it can be configured.
  Left so, as the model is for learning (the owner, 2026-12-18), and
  said in config-simple.md, section 5.

**Found while writing it:**
- **32.2 was wrong about `acl_file`:** it can keep one device limited.
  Its `pattern` lines, which apply to every user, are the limited
  policy, and a released device's own lines add to them. Probed with
  2.0.21: a device under the patterns alone sends `register` and `cfg`
  and nothing else, receives `register/ack`, `cfg` and `maint` and no
  command; with its own block it may use its whole namespace; and
  after SIGHUP, either change applies to the next message, with the
  connection kept. So Mosquitto needs neither a plugin nor a kick for a
  hold or a release.
- **Mosquitto's dynamic security plugin doesn't suit:** 2.0.21's doesn't
  substitute `%u` in its ACLs, so every device would need roles of its
  own; it lets a client receive anything unless its default is changed
  (`publishClientReceive`); and, with `use_identity_as_username`, it
  doesn't authenticate at all: it lets in a client it doesn't know, and
  one it has disabled, whose connection `disableClient` only ends. So
  Mosquitto can't refuse one certificate's identity by itself: the
  guide says to deauthorize in front of it, or with an authentication
  plugin of the cloud's. 32c refuses at the system tests' MQTT proxy,
  which stands for that component.
- **AWS IoT Core's documentation** says a policy change takes 6 to 8
  minutes to apply, and not whether an open connection is checked
  again; certificate deactivation is checked when a connection is
  authenticated, and nothing is said of one already open. So the guide
  says: release, wait, then answer `stored`; to hold or deauthorize,
  end the connection with `DeleteConnection` too. Device Defender's
  mitigation actions couldn't be read, and aren't cited.
- **The guide's kick sentence** ("tries again within a second") holds
  for Mosquitto, which just closes the connection; for EMQX's
  DISCONNECT 0x98 it holds from 32b.

### 32.10 32b: a kick is retried (2026-12-19)

- **`iotc_retry_helps()`** takes 0x98, administrative action, as a
  reason after which trying again soon may work; it can come only in a
  DISCONNECT, as MQTT 5 doesn't allow it in a CONNACK. A device kicked
  after a stable connection tries again within a second.
- **Unit tests** (`test_resume.c`): 0x98 in the table of DISCONNECT
  codes now waits the normal backoff; a new test kicks a device after a
  stable connection, sees the normal backoff, and has the next CONNACK
  refuse it: the refused delay, as the first refusal of a run.
- **The guide,** section 2's refusal paragraph and section 5's
  batches; CONN-9; the changelog, under Changed (a behaviour, not the
  API).

### 32.11 32c: system tests (2026-12-19)

`test_authorization.py`, on Mosquitto and EMQX, both builds. The
`policy` fixture (conftest.py) sets the guide's limited policy and
releases or holds a device while the broker runs: Mosquitto's ACL file
and SIGHUP, EMQX's rules file and `emqx ctl conf load`. `emqx.py` gains
`ctl()`, `set_rules()` and `kick()`.

- **Limited until released:** a new device, held, subscribes to its
  commands and maintenance unrefused, reconciles, and takes
  maintenance. Answered `stored` without a release, as a cloud's
  mistake would leave it, it publishes telemetry and the broker lets
  none of it through (MQTT 5: PUBACK 0x87, `mqtt.refused`); a command
  doesn't reach it on Mosquitto, and on EMQX does, its reply refused.
  Released, the same connection carries its telemetry and answers a
  command; limited again, its telemetry stops. One connection
  throughout.
- **A kick and a deauthorization,** through the MQTT proxy: a
  DISCONNECT 0x98 (a close with 3.1.1) is retried within the backoff's
  base, not as a refusal; the next CONNACK refuses the device, which
  waits the refused delay as the first of a run; the CONNACK after it
  lets it in.
- **EMQX's own kick** (`emqx ctl clients kick`), EMQX only: a DISCONNECT
  0x98 with MQTT 5, as 32.4 expected, and a close with 3.1.1; retried
  at once either way.

**Found:**
- **EMQX 6.3.3 applies rules loaded again to the next publish** on a
  connection already up, without a kick; a subscription it checks
  only when it is made. The guide's EMQX paragraph says so.
- **The tests' Mosquitto had no reload of its own:** the fixture sent
  SIGHUP to the harness's process (`_process`), and waited for
  Mosquitto's "Reloading config". tiny-test-harness 0.11.0 has it,
  `Mosquitto.reload(acl)` (its MQTT-15), which the fixture uses since
  2026-12-20.

### 32.12 Release 0.4.0

Prepared on 2026-12-19 at the owner's request, and checked against the
list in [maintaining.md](maintaining.md), section 2:

- **The documents:** read against the code changed since 0.3.0; every
  relative link and heading anchor resolves, every log event, key and
  vocabulary is in log-events.md, and every test the requirements name
  exists. Two still described the gate before step 20, and now don't:
  quick-start.md, whose tour drops a command sent too early rather than
  refusing its reply (with a fresh excerpt), and forwarder-guide.md,
  which now says that nothing comes down before `stored`.
- **System tests:** the tests marked `emqx` pass against EMQX and
  Mosquitto, for both MQTT versions, as `scripts/check.sh emqx`;
  every test new since 0.3.0 about the server's behaviour is marked.
- **Coverage:**
  - Nine floors raised to their figures, rounded down; none lowered.
  - `transport_tls.c` stays at 87% of lines and 64% of branches, below
    the checklist's 90/80. What its unit tests miss is the socket's: a
    write that would block, a send that fails, and an alert Mbed TLS
    doesn't name. The system tests reach them; the floors file now says
    so.
- **Fuzzing:**
  - Every target ran 5 minutes, then 3 more, with no crash.
  - `fuzz_recon`, `fuzz_licence` and `fuzz_reg` still found new code
    edges in the second round; they ran 5 minutes more, and the two
    still finding, `fuzz_recon` and `fuzz_reg`, 15 minutes more, whose
    last new edges came 6 and 10 minutes before the end.
  - The merge kept 323 files, 41 new edges among them, most for
    `fuzz_reg` (24) and `fuzz_recon` (15): the hold, the state's digest
    and the record format 3.
- **Budgets:**
  - MEM-1: 49,001 B with the pool as built, 36 B more than 0.3.0, and
    151 B within 48 KiB. The next growth of `iotc_t` or the PAL may
    need the pool looked at again.
  - The core and coreMQTT grow by 630 B to 29,325 B: the receive gate,
    the refused delay that grows, the TLS refusals, the module hold.
    5.3 KB over MEM-2's 24 KiB, which the owner accepted at 4.1 KB.
  - Registration with the reconciled model grows by 1,733 B of flash
    and 524 B of RAM (the hold, the digest, the fallback's trial), with
    the simple model by 450 B and 16 B.
- **Breaking:** listed in the changelog, each with what to do, and
  `recon_device.h`'s changes added to the record format's entry.
- **CI:** GitHub didn't start CI's jobs from 31b on, for the account's
  billing. The same two jobs ran locally, on a clean clone of the
  release commit. The full check passed. The EMQX job failed once, in
  that clone, right after the full check, and its log was deleted
  before it was read, so which test failed isn't known. It then passed
  16 times in a row on the same commit, 10 of them on a fresh clean
  clone: a rare, unidentified flake, at most about 1 run in 17. If it
  comes back, its log decides. Most likely found on 2026-12-19: the
  harness's TCP proxy dropped the device's last bytes, its DISCONNECT,
  when the server was still sending to the device as it closed, and the
  broker published the will. Two system tests failed so in CI; fixed in
  tiny-test-harness 0.10.1 (dev-process's
  [release-process.md](https://github.com/mmikki/dev-process/blob/main/docs/release-process.md),
  section 13.5).

## 33. Issue #8: what a server can make the `mqtt` domain take back

Decided by the owner on 2026-12-21: option A, with a span of 30
minutes. It changes the owner's answer 2 of 2026-12-18 (30.9), which
counted a connection lost before the registration was answered.

### 33.1 The risk

Every ending that 30.4 counted is the server's to cause. A broker in an
attacker's hands while a change is on trial could end three connections
in a minute or two, and the device would take the change back, for
good. The `mqtt` domain holds only the keep-alive and the reconnect
delays, so the device goes back to content that worked, and reports it;
but the change stays rejected until a person sends it again (30.5).

### 33.2 What changed

- **Only an attempt whose CONNECT wasn't accepted counts:** a CONNACK
  refused or not received, or the connection closed before it. 30.2
  found that the keep-alive can fail an attempt only there: it is in the
  CONNECT and nowhere else, and a keep-alive over the broker's known
  limits is refused before it is applied. A connection accepted and lost
  after is the network's or the server's; counted, it let a flaky
  network, or a hostile server, take a good change back.
- **The attempts must span `IOTC_MQTT_FALLBACK_SPAN_MS`, 30 minutes,**
  from the first one's end to the last's. More may come in between; the
  change goes back at the first counted attempt past the span. A
  brief compromise is too short for it. A bad keep-alive costs a device
  at most that much longer offline. `iotc_recon_config_t`'s
  `fallback_span_ms` can shorten it, for tests: the reference
  application's `--fallback-span-ms`.
- **`recon.fallback` is at error level,** with the attempts counted, the
  last one's ending and the span, so that many devices falling back on
  one broker can be seen. The cloud guide (section 8) says to look at
  the broker before sending such a change again.

### 33.3 What isn't fixed

A server held for longer than the span can still make the device take
a change back. Any sign a bad CONNECT gives, a server can fake; but such
a server could as well refuse every connection, and the fallback only
goes back to content that worked, and is reported.

### 33.4 A rule for later

No setting that chooses the broker or what the device trusts, such as
an endpoint, a trust anchor or credentials, may be taken back on endings
a server can cause. Should the `mqtt` domain gain one, its fallback
needs another design first (RCN-22).

## 34. Sensors, a button and an LED in the reference application

Status: **decided** by the owner on 2026-12-23 (34.8), and built but for the boards' part (34.9). It
carries out section 7 of [test-strategy.md](test-strategy.md).

### 34.1 What it is for

Today the reference application's telemetry is `{"seq":N}`. A device in
the field reads something and acts on something. With readings, an input
and an output, the same tests can follow a value from a pin to the cloud,
and a command from the cloud to a pin, on Linux, in QEMU and on the boards.

It belongs to the application (`app/`), not to the client. The client, its
API and its size don't change, and a product brings its own sensors.

### 34.2 The interface

A table of functions, `app/ref_io.h`, chosen at the start:

```c
typedef struct {
    bool (*temperature)(void *ctx, int32_t *mdeg_c);   /* false: no reading */
    bool (*supply)(void *ctx, int32_t *mv);
    bool (*button)(void *ctx, bool *pressed);
    bool (*led)(void *ctx, bool on);                   /* false: not set */
    void *ctx;
} ref_io_t;
```

- **NULL for what the device hasn't.** A Raspberry Pi 5 may have no supply
  reading, for example.
- **No call blocks.** On Linux they run in the client's own loop (EVT-6). A
  sensor that takes long to read is read elsewhere, and the call gives its
  last value.
- **Whole numbers,** in thousandths of a degree and in millivolts: no
  floating point to format on a small device, and a test compares exactly.

A table rather than functions chosen by the linker, because one `iotc-ref`
then holds both the simulated and the real ones, and a Raspberry Pi can run
the same tests with either.

### 34.3 The messages

| Topic | Message | When |
|---|---|---|
| `d2c/{serial}/telemetry` | `{"seq":7,"temp_mc":21750,"supply_mv":3300}` | As today: at the interval the cloud sets (CFG-10) |
| `d2c/{serial}/event` | `{"button":"pressed","n":3}` | At a press |
| `c2d/{serial}/cmd` | `{"do":"led","id":8,"on":true}` | From the cloud |
| `d2c/{serial}/reply` | `{"do":"led","id":8,"on":true}` | The answer, once the LED is set |

- **A reading that fails is `null`,** never an old value or 0: the cloud can
  tell "no reading" from "0 degrees". One the device doesn't have is left
  out.
- **A press is counted (`n`),** also while offline, so the cloud sees if one
  is missing. At most
  one event goes out each second, with the latest count: a bouncing or stuck
  button can't flood the cloud or fill the application's message slots.
- **The button is a capability** (CFG-10), as telemetry is: it sends only
  while telemetry is enabled.
- **An LED command that can't be done** is answered
  `{"do":"led","id":8,"error":"failed"}`; on a device without an LED,
  `"error":"unknown"`; and without a true or false `on`,
  `{"error":"malformed"}`. The LED is off at each start.
- **The LED is a command, not maintenance.** It acts on the world around
  the device, so a device the cloud holds must not do it; maintenance is
  what is done to the device itself, so that it is fit to work
  (cloud-guide.md, section 7). On a device that registers, the command
  does nothing until the registration is stored (REG-15).

**The shared contract doesn't change.** `api/asyncapi.yaml` has no telemetry
or command message: they are each application's own. The messages above are
documented here and in `app/ref_io.h`.

### 34.4 The implementations

| | Temperature | Supply | Button | LED |
|---|---|---|---|---|
| **Simulated** (levels 3 and 4) | From 20.000 °C up to 25.000 °C and back, 0.250 °C a reading | 3,300 mV | Pressed at every tenth reading | Remembered, and logged as `app.led` |
| **Nucleo** (level 5) | The chip's own sensor | From the chip's voltage reference | The board's button | The board's LED |
| **Raspberry Pi 5** (level 5) | The kernel's thermal zone | None | A GPIO, through the character device | Another GPIO |

The simulated values follow the number of readings, not the clock, so a
test knows each one whatever the timing. A setting makes every Nth
temperature reading fail.

**Off unless asked for.** `iotc-ref --io sim`, and the firmware's setting
`io`, turn them on. Without it the telemetry stays `{"seq":N}`, so the tests
that check exactly that stay as they are.

### 34.5 Tests

| Level | What it shows |
|---|---|
| 2. Unit | The messages, with a negative temperature, a failed reading and a missing sensor; the press count and its limit; each answer to an LED command, malformed ones included |
| 3. System | The exact simulated values at the broker, a press, and an LED command followed to `app.led`. An LED command before the registration is stored does nothing. A press while held is told when the hold ends |
| 4. QEMU | The same on the firmware |
| 5. Hardware, later | A reading within a plausible range, and the pins driven and read by the bench |

A device that is held or refused switches its LED off by itself: the safe
state of section 34.3's rule, as a product would close its valve.

### 34.6 What it costs

The client's size (MEM-2) isn't touched. The reference firmware grows by
948 bytes of flash (194,132 to 195,080) and 152 bytes of RAM, measured with
`arm-none-eabi-size` on the QEMU build. A product doesn't carry the
simulated part.

### 34.7 What waits for the boards

The Nucleo's and the Pi's implementations, their pins and the bench's
wiring. How accurate the chips' sensors are isn't a goal: the tests check
the path, not the thermometer.

### 34.8 The owner's answers (2026-12-23)

All four as proposed. The third made the difference between a command and
maintenance a rule of its own (cloud-guide.md, section 7), and led to the
guide to safe maintenance ([maintenance-guide.md](maintenance-guide.md)).

1. **In the application only,** with nothing added to the client?
   Proposed: yes.
2. **The four:** temperature, supply voltage, a button and an LED?
   Proposed: yes; more would show nothing new.
3. **The LED as a command,** rather than maintenance? Proposed: yes, as a
   held device must not act on the world around it.
4. **Off unless asked for,** or on by default? Proposed: off, so no existing
   test changes. The tour turns it on, so that a newcomer sees real-looking
   readings.

### 34.9 Sub-steps

- **34a, done (2026-12-23):** the interface, the simulated implementation,
  the messages and the LED command (`app/ref_io.h`, `app/ref_commands.h`),
  with unit tests (`test_ref_io.c`, `test_ref_commands.c`).
- **34b, done (2026-12-23):** `iotc-ref --io sim` and the firmware's setting
  `io`, with system tests at levels 3 and 4 (`test_sensors.py`,
  `test_ref.py`), and the tour.
- **34c,** with the boards: the Nucleo's and the Pi's.

## 35. A planned restart in the reference applications

Status: **decided** by the owner on 2026-12-23 (35.10), and built (35.11). The
first of the three examples in [maintenance-guide.md](maintenance-guide.md), section 10.

### 35.1 What it is for

The cloud orders a device to restart, also one it holds. The device does it
once, even if its shutdown hangs, and the cloud sees that it happened. If
the client itself hangs, so that no order can arrive, a watchdog restarts
the device.

An integrator should be able to copy it. It belongs to the applications
(`app/`, `boards/`); the client library and the contract (`api/`) don't
change. The platform layers get one new setting, the restart's reason (35.5).

### 35.2 The order

On `c2d/{serial}/maint`, at QoS 1, in the form the contract's example has:

```json
{"op":"restart","id":"r-17"}
```

| The device receives | It does |
|---|---|
| a `restart` with an ID it hasn't just done | restarts |
| the ID of one of the last four done | nothing, and logs that it was done already |
| more than its limit takes (section 61) | nothing, logs it, and says so in the health report |
| no ID, a malformed one, another `op`, or not a JSON object | nothing, and logs it |
| a retained message | nothing, and logs it: an order is for now, not for whoever subscribes later |

- **The ID** is 1 to 32 characters, as a command's (`ref_commands.h`), and
  must be there. To restart a device again, the cloud uses a new one.
- **An expiry** is the broker's work: MQTT 5's Message Expiry Interval. The
  device doesn't check one itself, as it may not know the time. With
  MQTT 3.1.1, the cloud sends the order only after it has answered the
  registration.
- **Only with registration.** Without it there is no gate (REG-15), and the
  application takes no maintenance orders: on Linux it logs them, and the
  firmware doesn't subscribe.

### 35.3 What the device does, in order

```mermaid
sequenceDiagram
    participant C as Cloud
    participant A as Application
    participant S as Storage
    participant W as Watchdog
    C->>A: restart, id r-17
    Note over A: the handler only notes the order
    A-->>C: PUBACK, as the handler returns
    A->>A: outputs to their safe state (LED off)
    A->>S: the last order done is r-17
    A->>C: DISCONNECT, at most 3 s
    A->>A: restart
    Note over A,W: if any step hangs, the watchdog restarts the device
    A->>C: registration: reason "reset", last order r-17
```

- **The handler only notes the order.** The client's loop does the rest, so
  the message is acknowledged before the device restarts.
- **The ID is stored before the restart,** not after. A power cut in between
  loses the order rather than repeating it: the device starts anyway.
- **If the ID can't be stored, the device restarts all the same,** once it has
  run for 10 minutes. Full or broken storage may be the very reason for the order.
  Sooner than that it doesn't: what can't be stored can't be counted, and new
  orders could then restart it at each start (section 61).
- **Messages on their way are lost,** at most the application's few slots. The
  client doesn't store unsent messages (requirements, "Out of scope").

### 35.4 How each platform restarts

| | Linux | FreeRTOS |
|---|---|---|
| **The restart** | `iotc-ref` exits with code 3; its systemd unit reboots the system | The chip's system reset |
| **If the stop hangs** | systemd's watchdog for the service, then its time limit for stopping | The hardware watchdog |
| **If the client hangs** | The same: systemd kills the service and starts it again | The same |
| **If the operating system hangs** | The hardware watchdog, fed by systemd | The same watchdog |

**On Linux the program has no right to reboot.** It only says, by its exit code, that
it was asked to; the unit, which the integrator installs and can read,
decides what that means. A fault in the program that faces the network then
doesn't come with the power to do anything else to the system. The unit,
`app/linux/iotc-ref.service`, is a part of the example:

- `Restart=always`, without a limit on the number of starts, as a service that
  gives up is a lost device; a delay between starts keeps a crash loop calm;
- `WatchdogSec=60`, fed over systemd's notification socket. That is one datagram, so
  it needs no library;
- `ExecStopPost`, run by systemd with its own rights, reboots on exit code 3;
- a comment on the settings that belong to the system and not to the unit:
  `RuntimeWatchdogSec` and `RebootWatchdogSec`, the hardware watchdog while
  the system runs and while it reboots.

Without the unit, such as in a test or the tour, the program just exits.

**On FreeRTOS** the watchdog starts first thing in `main()`, before the
network, and is never stopped. It resets the board after 30 s without being fed.

**What feeds it,** on both: the client's loop, after a step (EVT-8), never a
timer or an interrupt. In the firmware it does so only if the telemetry
task has reported since the last time, so that either task's hang is caught.
Both wake at least every 10 s for this, on Linux every 20 s. On a
battery that costs energy, and the watchdog's period is the price to choose.

### 35.5 How the cloud sees it

A held device can publish only its registration and its configuration, so
the order has no reply. The next registration says it:

```json
"platform": { "boot": { "reason": "reset" } },
"app": { "version": "0.4.1", "last_order": "r-17" }
```

`last_order` is what the application read from storage **when it
started**. So it appears only after a restart, never on a mere reconnect of
a device that failed to carry the order out.

| Reason | Linux | FreeRTOS |
|---|---|---|
| `reset` | the stored order is marked as new; the start clears the mark | the firmware left word in RAM that it asked for the reset |
| `watchdog` | left out: see below | RAM is intact, and nobody asked |
| `power_on` | left out | RAM holds nothing |

- **On FreeRTOS** the word is kept in a part of RAM that the start-up code
  doesn't clear, with a check value. A board with a register for the cause of
  its last reset uses that instead: QEMU's reads as 0. On QEMU, only the
  watchdog resets the board unasked.
- **On Linux** the program knows only that it was ordered. The reason is
  left out otherwise, rather than guessed, as the contract allows.
- Both platform layers are told the reason with a call,
  `iotc_pal_linux_set_boot_reason()` and
  `iotc_pal_freertos_set_boot_reason()`. A setting in their configuration would come too
  early: on Linux the reason is in the storage, which the platform layer
  opens. Without the call, nothing changes for those who use them today.

### 35.6 What it doesn't protect against

- **Someone who may publish on the maintenance topic** can restart the device
  three times, and then once an hour, with a new ID each time. At first there was no
  limit, as it would also stop the operator who needs a second try. Section 61
  leaves room for that. The first protection is still who has that
  right (cloud-guide.md, sections 7 and 8).
- **A refused device takes no order** (REG-15). Its watchdog still works.
- **A system that runs but has lost the cloud:** that is the system monitor's,
  the third example.
- **A fault** (a bad memory access) still ends the QEMU firmware with an exit code
  of its own, which the tests rely on. A product resets there, with the
  reason `fault`; the code says so where it matters.

### 35.7 Checked before this design

A small program in QEMU 10.0's mps2-an386, not kept:

| Question | Answer |
|---|---|
| Does a system reset start the firmware again, in the same QEMU? | Yes |
| Does RAM keep its content over it? | Yes, over a watchdog's reset too |
| Does the watchdog work? | Yes: first the interrupt (NMI), and a period later the reset |
| Does the board say why it was reset? | No, the register reads as 0 |

**Proved in 35c:** the network comes back after a watchdog's
reset, when the old connection was never closed. The tests' seed for the
random numbers is the same after a reset, so the count of starts, kept in
RAM, is mixed into it, or the firmware could repeat its ports and request IDs. That is a
precaution: the tests pass without it too. TEST ONLY: a product has a real
source of random numbers.

### 35.8 Tests

| Level | What it shows |
|---|---|
| 2. Unit | Each row of 35.2's table; the ID stored and read back; storage that fails; the reason from RAM that is intact, damaged and empty |
| 3. System, Linux | The order while in service and while held, and none while refused: exit code 3, then the reason and the ID in the next registration. The same order twice, and a retained one. A restart without the ID stored. A stop that hangs ends by its time limit. The watchdog is fed while the loop runs, and no longer once the process is stopped with SIGSTOP |
| 4. QEMU, FreeRTOS | The same orders, with a real reset in one QEMU. A hang in the client's task, and one in the telemetry task, each end in a watchdog's reset and a registration that says `watchdog`. A power cut around the storing of the ID |

- **A test plays systemd** at level 3: it reads the exit code, starts the
  program again and listens on the notification socket. The unit file's
  real behaviour, a reboot included, is tested on Linux in QEMU
  (section 36).
- **The hang is a setting of the firmware,** TEST ONLY, and happens only on the
  first start.
- **An unasked reset must not hide a fault:** the firmware tests fail if the
  firmware starts more often than the test expects.

### 35.9 What it costs

The client's size (MEM-2) isn't touched. The reference firmware grows by
1,716 bytes of flash (195,080 to 196,796) and 212 bytes of RAM. Each order writes one small record to flash, and on
Linux a second one at the next start, which clears its mark. CI's job
`device` gets longer by the tests that wait for the watchdog, whose
period a test sets shorter.

### 35.10 The owner's answers (2026-12-23)

All four as proposed.

1. **On Linux, an order reboots the whole system,** by the unit, and not only the
   program? Proposed: yes. Maintenance is about the device, and a system in
   a bad state isn't cured by restarting one program. An integrator who wants less changes
   one line of the unit.
2. **Restart even if the ID can't be stored?** Proposed: yes (35.3). Changed on
   2026-12-30: only once the device has run for 10 minutes (section 61).
3. **No reply, also from a device in service,** where one would be possible?
   Proposed: yes. One way for the cloud to see it, which works in both cases,
   and it proves the restart rather than the intention.
4. **The firmware's watchdog always on,** not a setting? Proposed: yes, as
   an example must show it on. Tests on every level then run with it.

### 35.11 Sub-steps

One pull request, built in this order:

- **35a, done (2026-12-23):** the order, read and remembered, for both applications
  (`app/ref_maint.h`), with unit tests.
- **35b, done (2026-12-23):** Linux: the exit code, the watchdog's feeding, the unit, and the
  reason in the platform layer.
- **35c, done (2026-12-23):** FreeRTOS: the reset, the word in RAM, the watchdog, and the
  subscription to maintenance, which the firmware lacks today.
- **35d, done (2026-12-23):** the documents: section 10 of the guide, the cloud guide's
  example of a restart, and the changelog.

## 36. The Linux device, emulated

Status: **decided** by the owner on 2026-12-23 (36.8), and built (36.9). It
carries out level 4 of [test-strategy.md](test-strategy.md) for Linux.

### 36.1 What it is for

On Linux, the tests today run `iotc-ref` as a program on the build host. What
surrounds it on a device isn't there: an init system, a kernel that can hang,
a disk that loses power, a hardware watchdog. So section 35's unit, which
integrators will copy, is untested, and its reboot has never happened in a
test.

This level starts a whole Linux device in QEMU: a kernel, systemd, the unit
and the program, with the same broker, proxies and cloud as every other
test. It is also what the signed update needs, the next maintenance example.

### 36.2 Measured before this design

A minimal Debian 13 (237 MB, built in 16 s) in QEMU 10.0, on the
development machine. The probe isn't kept.

| Question | Answer |
|---|---|
| From QEMU's start to the service's | 2.2 s with KVM, 12.6 s without |
| Does exit code 3 reboot the system, through the unit's `ExecStopPost`? | Yes, and the service runs again 2.6 s later with KVM, 17 s without |
| Is a hung service killed and started again? | Yes, by `WatchdogSec` |
| Does the hardware watchdog reset a kernel that has crashed? | Yes, by QEMU's emulated i6300ESB, which systemd feeds |
| Does the real `iotc-ref`, with SoftHSM2, run under the shipped unit's restrictions? | Yes: it opens its identity and starts a TLS handshake with a server on the host. SoftHSM2 logs that it can't write to its token, and goes on |

### 36.3 Which processor

The test strategy planned aarch64, nightly, because emulating it on x86-64
is slow. **Proposed instead: x86-64, on every change.**

- What this level alone can show, the unit, the reboot, the watchdogs and
  the power cuts, doesn't depend on the processor.
- On the same processor as the host, QEMU can use KVM, about six times
  faster here. Emulated aarch64 can't, on the x86-64 machines we have.
- What is particular to aarch64, the build and the data's layout, is shown
  better by the arm64 runner at level 3, which stays planned, and by the
  Raspberry Pi at level 5.

A test that runs nightly finds a mistake after it is merged. One that runs on every
change prevents it.

**If a runner has no KVM,** the same tests run without it, only slower. GitHub's
hosted runners are expected to have it; 36b checks that first.

### 36.4 The device

```mermaid
flowchart LR
    subgraph Host["The test's container"]
        T["pytest, tiny-test-harness"]
        B["broker, cloud, proxies"]
        R["the runner, vm_run.py"]
    end
    subgraph VM["QEMU: the device"]
        K["kernel"] --- S["systemd"]
        S -->|"iotc-ref.service, as shipped"| P["iotc-ref"]
        W["i6300ESB watchdog"] -.->|resets| K
        S -->|feeds| W
        D["disk: a layer for each test"]
        C["test shell, TEST ONLY"]
    end
    T --> R
    R <-->|"console: the journal, with the log"| S
    R <-->|"second port"| C
    P <-->|"TLS, over QEMU's network"| B
```

- **The system** is a minimal Debian 13, as the container is, with systemd
  and Debian's small kernel for virtual machines. It is built with the
  container image, so a test downloads nothing.
- **The program and the unit** are copied into it after each build. **The unit
  is the shipped file, unchanged.** For that, its command line moves to a file, in
  the example as well: `EnvironmentFile=/etc/iotc-ref/options`. An
  integrator then needn't edit the unit to set a broker either.
- **What differs in each test,** the token, the trust anchor, the PIN and the
  options, is a small second disk, mounted read-only at `/etc/iotc-ref`: as a
  factory leaves it, and as the firmware's areas are.
- **Each test starts from the same disk,** with a layer of its own on top, so
  that nothing is copied and nothing leaks from one test to the next.
- **The log** goes through systemd's journal to the console. The runner takes
  the JSON lines out of it, as `qemu_run.py` does for the firmware.
- **To the tests it is a device like the others:** a DUT file,
  `boards/linux-vm/dut.toml`, so that they start it, stop it and cut its
  power as they do the firmware's.
- **A test shell on a second port,** TEST ONLY, lets a test do what a
  fault does: stop a process, crash the kernel, fill the disk. It isn't on the
  network, and only this image has it.

### 36.5 Tests

Not the whole system suite again: it would show nothing new, slowly. Only
what needs a whole system:

| Test | What it shows |
|---|---|
| The order to restart, in service and held | The whole system reboots, once, and the next registration has `last_order` and the reason `reset` |
| `iotc-ref` stopped with SIGSTOP | systemd kills it and starts it again, without a reboot, and it registers |
| The program ends or crashes, again and again | It is started each time, never given up |
| The kernel crashes | The hardware watchdog resets the system, and the device registers |
| The reboot itself hangs, on a service that won't stop | It still ends, by systemd's time limits |
| The power is cut while the order is stored, and at random moments of an exchange of configuration | The device starts, with the old or the new record, and registers |
| The disk is full | The order still restarts it |
| The network is there late, or not at all, at the start | The device waits and connects, and doesn't restart for that |
| The unit's restrictions | The program runs without root and can't write outside its own directory |

**A power cut** is QEMU killed. What the kernel had not yet written to the disk is
lost, as on a device. What the disk itself held in its cache isn't: that is
for real storage, at level 5.

**With their own steps:** the kernel's TPM, with swtpm behind
QEMU, which the strategy also places here; and the signed update, which will need
two system partitions and a boot loader. Here QEMU starts the kernel directly.

### 36.6 Where it runs

`scripts/check.sh linux`, a step like the others. In CI it joins the job
`device`, so the required checks stay the same.

**The container needs `/dev/kvm`,** which `scripts/podman.sh` passes in only for
this step, and only if the machine has it. It gives the container the
right to run virtual machines, not to reach the host's disk or
network.

### 36.7 What it costs

- **The container image** grows by QEMU for x86-64 (12 MB of packages) and
  the system (about 240 MB before compression).
- **Time:** 13 tests in about 3 minutes with KVM on the development machine.
  Without it, a sample took about six times as long.
- **Upkeep:** a kernel and a systemd that follow Debian 13's updates, as the
  container's other packages do.
- The client, its size and the firmware aren't touched.

**What the tests found:**
- **The unit waited for the network.** With `network-online.target`, the
  program hadn't started 20 s after a start without a network. It is
  `network.target` now: the client waits by itself.
- **A full disk locked the device out** at its next start, in the client's
  own code (section 37).

### 36.8 The owner's answers (2026-12-23)

All four as proposed.

1. **x86-64 instead of aarch64?** Proposed: yes (36.3). It changes the test
   strategy, which is updated with it.
2. **On every change instead of nightly?** Proposed: yes, if KVM works on
   GitHub's runners. Without it, nightly, as planned.
3. **`/dev/kvm` in the container for this step?** Proposed: yes, for the time
   it saves. The tests run without it too.
4. **The unit's command line in a file,** in the shipped example? Proposed:
   yes, so that the tested unit is the shipped one, to the byte.

### 36.9 Sub-steps

- **36a, done (2026-12-23):** the system in the container image, the runner, the DUT file and the
  first test: it starts, registers and stops.
- **36b, done (2026-12-23):** the step `linux`, in CI's job `device`, with KVM if the runner
  has it.
- **36c, done (2026-12-23):** the tests of 36.5. What section 35, the unit and
  the guide said about being untested is corrected.
- **The kernel's TPM:** section 45.

## 37. A start with storage that takes no writes

Status: **decided** by the owner on 2026-12-23, and built.

### 37.1 The fault

At each start the reconciliation module reserves a block of report numbers
in storage (config-reconciliation.md, 2.3). When storage refused that
write, `iotc_recon_init()` failed and the reference application exited.
systemd started it again every 5 s, for good, and the device never
connected. So a full disk locked the device out, with no way to order the
restart or the update that would repair it. Found by the first test of a
full disk on the emulated Linux device (section 36). The firmware runs the same
code, on a flash that wears out.

### 37.2 What the device does now

- **It starts.** Each domain is applied as storage has it. One that storage
  hasn't, or can't be read, is applied from its initial content.
  `recon.failed` says `storage`, at level error.
- **It connects and registers,** and maintenance arrives as always.
- **It sends no report and takes no change or local edit.** A cloud's
  change is ignored (`not_online`), and the cloud sends it again.
- **It tries the start again** after a minute, then after twice as long
  each time, up to an hour: at most 24 times a day in the long run, so that
  the tries don't wear a failing flash out.
- **Once storage takes the start,** each domain is applied again and the full
  report goes, on the connection there is.

One case waits for a restart: a content of an older schema, at the
first start of a new firmware. Its conversion needs the client's buffer,
which is free only before the first step. The converted content is applied, and
storage keeps the old one untouched for the next start.

### 37.3 Why not a temporary life

The first proposal was to report under a random life kept only in RAM.
Tried on the PoC's cloud with the C device, it fails. At the first start
with room again, the device goes back to its stored life. The cloud has
seen it before the temporary one, takes every report for a late copy, and
never acknowledges one. The device's configuration would be stuck for good.

### 37.4 Tests

- **Unit** (`test_recon.c`, `test_recon_device.c`): a full storage on a new
  and on a configured device, each write of a start refused in turn,
  storage that comes back with its contents, the times between the tries,
  the older schema, and the audit's writes.
- **Level 3** (`test_reconciliation.py`): `iotc-ref` with storage blocked
  registers, takes maintenance and sends telemetry; unblocked, it reports
  without a restart. `--storage-retry-ms` shortens the wait, for tests.
- **Level 4** (`tests/firmware/test_recon.py`): the firmware on a flash that
  refuses every write (the setting `flash_fail`, TEST ONLY).

### 37.5 What it costs

346 bytes of flash and 8 of RAM (`scripts/size.sh tls12+recon`).

### 37.6 What isn't fixed

- An `mqtt` content on trial is taken back only if storage takes the write
  (30.3). With a change the broker refuses, and storage that fills just after
  it, the device keeps trying with the refused content.
- The simple model, for teaching only, isn't changed.

## 38. A signed update in the reference applications

Status: **decided** by the owner on 2026-12-23 (38.11), and built for Linux (38.12). The second of the three examples
in [maintenance-guide.md](maintenance-guide.md), section 10. Linux first, on the
emulated device of section 36; FreeRTOS in outline (38.9).

### 38.1 What it is for

The cloud orders a device to install a named version. The device takes it only if
the maker signed it, tries it, and goes back by itself if the new version can't be
updated again. An integrator should be able to copy how it is put together.

**What this example is not:** a new update tool. Checking signatures, writing
partitions and telling the boot loader are solved, and mistakes in them lock
devices out. The example uses an existing tool, and shows what is left to
the integrator: the order, the trial, the report, and who may do what.

It belongs to the applications (`app/`, `boards/`). The client library doesn't change.

### 38.2 The tool: RAUC

[RAUC](https://rauc.readthedocs.io/) installs signed bundles into the one of two
system partitions that isn't running. It is a separate program, packaged in Debian 13 (1.13).

| Need (maintenance-guide.md, section 6) | RAUC 1.13 |
|---|---|
| Beside the running system | Two slots |
| Signed by the maker, for this model | A signed manifest, checked before anything is written; `compatible` must match |
| Not older than allowed | `min-bundle-version` |
| No room needed for a download | Streams from an HTTPS server straight into the other partition |
| Switch in one step, and go back | Through the boot loader: GRUB, U-Boot, barebox, EFI, or a script of your own |

SWUpdate would do as well. Writing our own would mean owning the most
dangerous code on the device.

### 38.3 Measured before this design

A throwaway probe: a Debian 13 like section 36's, started by UEFI firmware and GRUB
in QEMU, with two system partitions of 700 MB and a data partition, on the
development machine with KVM.

| Question | Answer |
|---|---|
| A bundle of an older version, for another model, from another maker, or with an expired certificate? | Each refused in under 0.6 s, and the boot loader's state is unchanged |
| How long does an install take? | 4.6 s for a bundle of 209 MB, from a server on the same machine |
| Does it need room on the data partition? | No: it worked with that partition full |
| The power cut halfway through the writing? | The old system starts. The other partition is never marked as good |
| The new version isn't confirmed? | It ran once, and the next restart brought back the old one, by itself |
| It is confirmed? | It stays, over the next restart |
| A restart, from the reset to the test's shell, with the boot loader | 3.1 s |

**Not checked by the probe:** that the old partition was still exactly what the maker
signed when the device went back to it (38.6).

**Three traps it showed,** which the example must handle:

1. **The first install after every start failed,** until the kernel module
   `dm-verity` was loaded beforehand. Nothing had been written, and a second try
   worked. The device loads it at its start.
2. **GRUB counts every start as a try,** also of a system that was confirmed long ago.
   Unless each start is marked as good, two restarts in a row bring back the old
   version. So a confirmed version is marked good at each start, without the cloud.
   Only a version on trial waits for it.
3. **RAUC's service must run:** Debian's package takes `rauc install` through D-Bus,
   and refuses without its service (38.8).

### 38.4 The order

On `c2d/{serial}/maint`, also while held, with section 35's rules for the ID, a
retained message and a malformed one:

```json
{"op":"update","id":"u-42","version":"1.3.0"}
```

- **It names a version, never an address.** The device has the server's address and
  its trust anchor in its own system. Whoever takes over the cloud can choose
  only among versions the maker has signed.
- **The version** has 1 to 32 characters of `[A-Za-z0-9._-]`, with no `..`, as it becomes part of the
  bundle's address: `https://updates.example/{model}/{version}.raucb`.
- **What is installed must be what was ordered.** A server could offer another signed
  version. The device compares the installed version with the order before it switches.
- **The version already running** is done at once, and reported so.
- **While one is under way,** another is not taken, and logged. An order to restart is.

### 38.5 Who does what

```mermaid
flowchart LR
    C["Cloud"] -->|"order: version"| P
    subgraph Device
        P["iotc-ref<br/>faces the network,<br/>no rights"]
        U["iotc-update<br/>small, root,<br/>started when needed"]
        R["RAUC"]
        B["boot loader"]
        P -->|"install 1.3.0<br/>works"| U
        U --> R
        R --> B
    end
    S["Update server<br/>needs no trust"] -->|"signed bundle"| R
```

- **`iotc-ref`** reads the order, and says when the new version works. It has no
  right to install or to reboot.
- **`iotc-update`** is new: a small C program that systemd starts when `iotc-ref` connects to its
  local socket, and at each start of the system. It takes three requests, `install` with an ID and
  a version, `works`, and `status`. It checks them again, as `iotc-ref` faces the network and may be taken over.
  It then runs RAUC directly, never through a shell.
- **No local broker, no database, and no room on the disk** is needed: the socket is
  systemd's, and the bundle streams into the partition reserved for it.
- **An attacker inside `iotc-ref`** could install another version the maker signed, not older than
  allowed, or confirm a bad one. They can't install their own.

### 38.6 The trial, and the way back

```mermaid
stateDiagram-v2
    [*] --> Confirmed
    Confirmed --> Installing: order
    Installing --> Confirmed: refused, failed or power cut
    Installing --> Trial: installed, compared, restart as in section 35
    Trial --> Confirmed: registered and maintenance subscribed
    Trial --> Back: no proof in 15 minutes, a hang or a power cut
    Back --> Confirmed: the old version starts
```

- **The proof is that it can be updated again:** the registration is answered, `stored` or
  `hold`, and the subscription to maintenance is in place. Only then does `iotc-ref` say `works`.
- **A time limit of 15 minutes,** kept by `iotc-update`, not by the software on trial. Then the
  system reboots, and the boot loader takes the old version.
- **A crash or a hang needs nothing extra:** the watchdogs of section 35 reset the device,
  and the boot loader has already counted its try.
- **A cloud that is down** during the trial also sends the device back. That is the
  safe side: the cloud orders it again.
- **An installation that is stuck** for an hour (`install_s`) has failed, and `iotc-update` restarts the system:
  what is stuck in the kernel can't be killed. RAUC itself gives up sooner on a server that
  stops halfway: after 141 s if it closed the connections, 313 s if it went silent (measured).
- **Its records have a small partition of their own,** so that full storage can't stop an update.
- **The restart is section 35's:** outputs safe, a stop with a time limit, the ID stored. If
  `iotc-ref` doesn't restart within a minute of the install, `iotc-update` reboots.

**The way back is only as good as what it goes back to** (the owner's point). An old
system that has changed since it was installed is untested software at best, and an
attacker's at worst. So:

- **The system partition is read-only** while it runs. The disk of section 36 is writable
  today; 38a changes that. What must be written goes to memory or to the data partition.
- **All that decides how a version behaves is inside its partition:** kernel, programs, units, trust
  anchors, RAUC's settings. Nothing on the data partition replaces any of it. That holds only the
  identity and the stored records, which the program checks as it reads them.
- **`iotc-update` checks before each install** that the running partition still has the hash that RAUC
  recorded when it was installed. It reads the disk itself (`O_DIRECT`): the kernel's memory of a mounted
  partition differs from it, also of a read-only one, so the first version of the check always failed. If not, the update still goes ahead, as it may be the cure, and the
  device reports `"old_changed": true`. Going back is then no worse than before the update.
- **The check finds accidents and careless changes,** not someone with root rights, who can
  change the recorded hash too. Only a verified start finds that (38.8).

**Going back is also a downgrade.** Someone who can keep the device offline during the trial
brings the old version back, with its known faults. They gain no more than the device had
before the update, and the report shows it. After the trial it matters more: the old
version stays on the disk, and a few interrupted starts would bring it back.
**Decided by the owner (2026-12-23):** the new version's `min-bundle-version` decides. If it still allows the old
version, that stays as a rescue. If not, as after a security fix, confirming the new version also
marks the old one bad, and the boot loader never starts it again. The cost: from then
on, a fault that shows only later has no second system to go back to.

**The boot loader's state can be damaged too** (added 2026-12-23, from a test of nine kinds of damage). At first GRUB
then stopped at its prompt: the device needed a visit, and whoever had the serial port could start
anything. Now:

- **GRUB never ends at its prompt.** Without a usable state it tries system A, then B. A system that
  doesn't load gives way to the next that may start. If none loads, the device resets and tries again.
- **`iotc-update` writes a damaged state anew** at its start, beside the old file and then renamed. Only the running system may
  start then, or both during a trial. Without that, RAUC couldn't switch systems
  or mark one as good again if the file was empty or overwritten (measured).
- **The cost:** with the state lost, nobody knows which system was retired, so the older one may start, even
  below the minimum. The example prefers that to a dead device. A product with strict
  prevention must decide otherwise. While the state is readable, a retired system never starts, even if the other doesn't load.

**What the example's way doesn't stop:** marking the old version bad is a note in the boot loader's
own file. Someone with root rights or the disk in their hands can undo it. Strict prevention needs a
number in hardware that only goes up, checked at each verified start. It depends on the board, and
is left to the integrator, with the guide's comparison of the choices.

**The data outlives both versions.** The new version may have converted a stored
configuration to a newer schema, which the old one can't read. It would then start that domain
from the empty map, and report that. The cloud sends its content again. A test shows it.

### 38.7 What the cloud sees

A held device can't answer, so the next registration tells, in the application's own section:

```json
"app": { "version": "1.3.0", "last_order": "u-42",
         "update": { "id": "u-42", "version": "1.3.0", "result": "installed" } }
```

| `result` | Meaning |
|---|---|
| `trial` | It runs, and isn't confirmed yet: this registration is part of the proof |
| `installed` | Confirmed |
| `went_back` | It was tried, and the old version runs |
| `refused` | The signature, the model or the version |
| `failed` | Not reached, or not written. A new order tries again |

Whenever the result changes without a restart, as after `refused`, `failed` and the end of a trial, `iotc-ref`
closes its connection and connects again, which registers it. That needs no change to the client.
`old_changed` is there, and true, only if the system that ran before wasn't as installed (38.6).
A device that connects again while it installs says `installing`, or `restart` when that is next.

### 38.8 What it protects against, and what it doesn't

| Who | Can | Can't |
|---|---|---|
| Someone who takes over the cloud, or may publish maintenance | order any version the maker signed and that is still allowed; order again and again | install their own software |
| Someone who takes over the update server, or the network | prevent an update | change one |
| Someone who steals the signing key | sign for every device | be stopped by a certificate's expiry: the key must be replaced by an update |

- **When a signature is valid** depends on the product's threats. The example goes by the time of
  signing. The guide's section 6 compares the choices.
- **The signing key stays off the cloud,** in an HSM or a token in a product: RAUC signs through PKCS#11. The
  tests make their own keys at each run. The repository holds none.
- **The system isn't verified at each start.** Someone with root rights or the disk in their hands can
  change it. That takes secure boot with a verified root partition, which depends on
  the board. Said plainly in the guide.
- **D-Bus is one more dependency,** against the guide's advice to have few. It is part of the
  system rather than of the product, and the restart (section 35) works
  without it.

### 38.9 FreeRTOS, in outline

The same order, trial, report and tests, with [MCUboot](https://docs.mcuboot.com/) as the boot
loader rather than one of our own. It checks the signature at each start, and goes back if
the new version isn't confirmed. The firmware itself writes the image it receives. **Section 40 is its design,** with the
download, QEMU's board and downgrades, which were open here.

**On the Raspberry Pi 5,** RAUC 1.13 has no support for the Pi's own boot loader. It takes a
small script, which others have built and
[described](https://bootlin.com/?p=19769). That comes with the bench.

### 38.10 Tests

On the emulated Linux device, on every change. They follow the guide's section 9:

| Test | What it shows |
|---|---|
| An update, in service and held | The new version runs, is confirmed, and is reported |
| Damaged, wrongly signed, too old, for another model, another version than ordered | Refused, reported, and nothing is switched |
| The power cut at random moments: installing, switching, on trial, confirming | The old version or the new, never a mixture, and it registers |
| Signed software that starts but can't connect; that hangs; that crashes | The device goes back by itself, and says so |
| The cloud silent during the trial | It goes back, and the same version can be ordered again |
| A full data partition | The update works |
| The server unreachable, or stopping halfway | `failed`, and the running version isn't disturbed |
| The same order twice, a retained one, and one while installing | Done once |
| The running partition compared before and after a whole trial, with power cuts | Not one byte of the old system has changed |
| A running partition changed on purpose | The update goes ahead, and `old_changed` is reported |
| The clock years behind, or ahead | Known and written down: what is accepted, and whether the download works (38.13) |
| A fix that no longer allows the old version, then interrupted starts | The old version never starts again |
| The boot loader's state gone, empty, overwritten, cut short, without an order, or allowing no system | The device starts, the state is whole again, and an update works |
| The system to start doesn't load | The other starts. If that is retired, the device resets and tries again, and never waits at a prompt |
| Back over a newer configuration schema | The cloud and the device agree again |
| `iotc-update` asked for nonsense by `iotc-ref`'s user | Refused |

**What it costs** (development machine, KVM):

- **One Linux device, not two:** section 36's tests run on the same disk.
- **Time:** 39 tests in just under 5 minutes, in four parts at the same time. One after another they
  would take about 13. The 13 of section 36 took 3.
- **Building** the disk, the three systems and eight bundles: 14 s.
- An update, from the order to the confirmed registration: about 10 s, of which the installation 2 s.
- The client isn't touched. The firmware gets the longer order's fields, unused.

### 38.11 The owner's answers (2026-12-23)

All five as proposed, with these points:

1. **RAUC,** rather than a tool of our own: yes. Its limits are noted and reviewed (38.13).
2. **Debian's package, with D-Bus,** rather than building RAUC ourselves without it: Debian's. Its
   security fixes come with the system's, and the dependency is stated.
3. **An expired signing certificate** is judged by the time of signing (`use-bundle-signing-time`), in the
   example. It isn't right for everyone: the integrator chooses by their own threats, with
   the comparison in the guide's section 6.
4. **15 minutes of trial,** as a setting. The way back needs an old system that is pristine
   in its totality (38.6).
5. **Linux now, FreeRTOS after it,** with a design of its own: what Linux shows then helps
   to decide what is feasible there.

### 38.12 Sub-steps

- **38a, done (2026-12-23):** the disk with the boot loader and two read-only system partitions, and
  section 36's tests on it. Found: the unit's `StateDirectory=` kept the program from starting with a
  damaged data partition, and `systemctl reboot` depended on logind. Both fixed in
  `app/linux/iotc-ref.service`.
- **38b, done (2026-12-23):** `iotc-update`, the order and the report, with unit tests; the update and
  the refusals.
- **38c, done (2026-12-23):** the trial, the way back and the power cuts.
- **38d, done (2026-12-23):** the guide, the cloud guide's example, the changelog, and the first review of
  38.13.
- **FreeRTOS** followed in section 40. **Later:** the Raspberry Pi, on the bench.

### 38.13 RAUC's limits, for review

None of these is a reason to choose another tool. Reviewed at the end of 38d, at each new RAUC
version we take, and before the design for FreeRTOS. "Measured" is from the probe (38.3),
"documented" from RAUC 1.13's documentation.

| Limit | From | What we do |
|---|---|---|
| Debian's package needs its service on D-Bus | Measured | Accepted (38.11). Building it without the service stays possible |
| The signer states the time of signing, so a stolen key can sign with any date | How such signatures work | Replace a stolen key by an update; the guide's section 6 |
| A revocation list has an expiry of its own, and an expired one blocks updates | Documented | Not used in the example |
| The download over HTTPS checks the server's certificate, by the device's clock | Measured | A clock at 1970 is no problem: systemd sets it to the system's date of building (`/usr/lib/clock-epoch`), as the client does (TLS-8). With one years ahead, or a server's certificate newer than the system on a device without time, the download fails, and is reported as `failed` |
| `min-bundle-version` is in each system's own settings, so the old version keeps its old minimum | Documented | 38.6 |
| Going back on purpose to an older version, below the minimum, needs a new bundle with a higher number | Documented | Said in the guide |
| The hash of an installed system is recorded, and we found no check of it before going back | Measured | `iotc-update` checks it before each install (38.6) |
| All its failures have one exit code | Measured | `iotc-update` reads its last message to tell `refused` from `failed`. If a new version words it differently, the tests fail |
| It can stay stuck in the kernel, on its network block device, when it is killed during a download | Measured | It isn't killed: 38.6 |
| With GRUB, each start counts as a try | Measured | Marked good at each start (38.3) |
| The first install after a start fails without `dm-verity` loaded | Measured | Loaded at the start (38.3) |
| No support for the Raspberry Pi's boot loader | Documented | A script, on the bench (38.9) |
| It can't mark or switch systems when the boot loader's state is empty or overwritten | Measured | `iotc-update` repairs it first (38.6) |
| Linux only | Documented | MCUboot for FreeRTOS (section 40) |

**The emulated firmware has a limit of its own** (measured 2026-12-23). UEFI's firmware in QEMU writes its settings as it
starts. After a power cut in its first 0.6 s or so, the next start hung, and the one after it worked: four times out of four.
The tests therefore give it new settings at each power-on, and **don't show what a power cut inside a
board's firmware does.** The guide's section 10 says what a device needs against it.

## 39. A system monitor in the reference applications

Status: **decided** (39.10), and built (39.11). The last of the three examples in
[maintenance-guide.md](maintenance-guide.md), section 10. It carries out that guide's section 5, and is
off by default.

### 39.1 What it is for

A device can run for years with every watchdog fed, and yet be out of the cloud's
reach. Then no order to restart or update it arrives either. The monitor notices
that the cloud has stopped answering, tries small cures first, and restarts the
device as the last one.

**The danger is the monitor itself.** One that restarts devices because the cloud is down does more harm than
the fault it is for. So most of this design is about when it does nothing.

### 39.2 One rule: an answer is an answer

The monitor knows one thing: **how long ago the cloud last answered this device.** These count:

| Answer | Why |
|---|---|
| To the check (39.3) | The cloud's application heard the device, and the device heard it |
| To a registration: `stored`, `hold` or `refused` | The same, whatever it says |
| A refusal of this device by the server: its certificate, its identity or its access | The cloud has decided. A restart changes nothing |

Not counted: a connection, a keep-alive's reply, or an acknowledgement of a publish. They come from the broker,
which can work while everything behind it is down. Nor a server that is busy or unavailable.

**So a held or refused device never restarts for that.** A held one asks again at least every 5
minutes (REG-14) and gets its answer. The client tells the application only the first `hold` in a row, though, so
after a day without a word the second step of 39.5 connects again, and the new connection's first `hold` counts. That is one more
connection a day for a held device, and needs no change in the client. One that is shut out tries at least once a day (CONN-10), and is
refused again. This is simpler than the guide's rule, "while held it doesn't count silence", and safer:
a held device whose connection is really broken is cured as well.

### 39.3 The check

Only while registered. With `--monitor-check S`, `iotc-ref` publishes every `S` seconds, twice a day by default,
with a random part so that a fleet spreads out:

```text
d2c/{serial}/check       {"id":"5f3a90c1"}
c2d/{serial}/check/ack   {"id":"5f3a90c1"}
```

- **The ID is new and random each time.** An old, repeated or retained answer doesn't count.
- **The answer says nothing else.** Anything more in it is ignored: what the device shall do comes as
  maintenance.
- **Without an answer** it asks again each hour (a twelfth of the interval), and connects again after a day (twice the interval).
- **A registration's answer counts too,** so a device that reconnects often seldom asks.

**The simpler way, not chosen:** connect again once a day, as the registration then asks the same question without
a new message. But it gives up a connection that works, to see whether another can be made.

### 39.4 Who does what, on Linux

```mermaid
flowchart LR
    C["Cloud"] <-->|"check, answer"| R
    subgraph Device
        R["iotc-ref<br/>asks; reconnects"]
        H["/run/iotc-ref/heard<br/>when the last answer came"]
        T["systemd timer,<br/>every 10 minutes"]
        M["iotc-monitor<br/>small, root,<br/>looks and ends"]
        N["/update/monitor<br/>restarts in a row"]
        R -->|writes| H
        T -->|starts| M
        H --> M
        M <--> N
        M -->|"restarts iotc-ref and the network,<br/>or the system"| S["systemd"]
    end
```

- **`iotc-ref`** asks, and writes down when an answer came: in memory, so nothing wears out.
- **`iotc-monitor`** is a small C program of its own. systemd's timer starts it. It looks once, decides, and ends,
  so it can't hang for years. It needs no network, no D-Bus and nothing of the client.
- **It works even if `iotc-ref` doesn't:** a program that crashes at each start writes nothing, and that is silence.
  systemd starts it again for ever, so only the monitor would ever restart the system.
- **Time** is counted from the system's start by a clock that only runs forward. The date isn't used.
- **`iotc-ref` without `--monitor-check`** writes `off` there at its start, and the monitor does nothing. Otherwise
  a timer switched on by mistake would restart healthy devices.
- **An attacker inside `iotc-ref`** can keep the monitor quiet, or clear its count, so that it restarts the system every 3
  days at most. They could already restart it, by ending with exit code 3 (section 35).

### 39.5 The steps, and their limits

| No answer for | Done by | Step |
|---|---|---|
| one check | `iotc-ref` | Ask again, each hour |
| 1 day | `iotc-ref` | Close the connection, and connect again |
| 2 days | `iotc-monitor` | Restart `iotc-ref` and the network service, once |
| 3 days | `iotc-monitor` | Restart the system |

```mermaid
stateDiagram-v2
    [*] --> Heard
    Heard --> Silent: a check without an answer
    Silent --> Heard: any answer, and the count is cleared
    Silent --> Restart: 3 days, then 6, 12, 14, 14, ...
    Restart --> Silent: count + 1, stored first
```

- **Each restart that didn't help doubles the wait,** up to 14 days. In a year of silence that is about 27
  restarts, of which 3 in the first month.
- **A random part of up to 6 hours** is added to each wait, new at each start.
- **The count is stored before the restart,** on the update's small partition, which full storage doesn't reach. Only
  an answer clears it.
- **If the count can't be stored,** the monitor always waits the longest time, 14 days. So a
  broken disk can't turn it into a loop, and it still acts.
- **Not while an update is under way** (section 38): that has its own time limits.
- **It never goes back to the older system version.** Silence doesn't show that the version is at fault, and going
  back is a downgrade.
- **Every time is a setting.** The third step must be longer than the cloud's longest thinkable outage.

**What an attacker gains** by blocking the answers: these restarts, and no more. They could already keep
the device from the cloud.

### 39.6 The restart itself

As section 35's: `reboot.target`, started without D-Bus, with the hardware watchdog behind it.

**A gap found while writing this:** when systemd stops `iotc-ref`, it doesn't put the outputs in their safe state. It does so
only for a restart that the cloud orders. The restarts that `iotc-update` makes by itself (38.6) have the same gap.
39a corrects that: every stop makes the outputs safe first.

**What a product adds:** a reason to wait, such as a low battery or a dangerous moment, for a limited time. The
example has one place for it: while the product's own program keeps the file `/run/iotc-monitor.wait`, the restart waits, at most a day longer.

### 39.7 What the cloud sees, and its part

The first registration after such a restart has, in the application's section:

```json
"app": { "version": "1.3.0", "monitor": { "restarts": 2, "silent_s": 777600 } }
```

It is there only after a restart by the monitor, until an answer clears the count.

**The cloud's part,** in the cloud guide and in the tests' cloud:

- **Answer from the application, not from a broker rule.** An answer that comes when the back end is down hides
  the fault.
- **Report a device whose check doesn't come** to a person, after a day and a half: before the device acts by itself.
- **Tell one silent device from many.** Many at once is the cloud's fault, or the network's.
- **Count `monitor.restarts` over the fleet.** A rise means that something is wrong, though each device came back.

### 39.8 FreeRTOS

The same rules, in the same code (`app/ref_monitor.h`), with unit tests of their own. The step is the board's reset. The
count is in the firmware's storage, and the word for the reason in RAM, as in section 35. There is no second step: the
firmware has no program or network service to restart by itself.

**The client's loop decides, not a task of its own,** as the draft had it. If that loop stops, the hardware watchdog
resets the board (section 35), so a second task would add nothing but a stack. And only the client's task may use the
storage, which the count is in.

**A fault found by its test:** a held device restarted after a few seconds. The time of an answer was read a few
milliseconds after the loop's own, and the loop's older time then counted as a wrap of the 32-bit clock: 49 days of silence.
`ref_uptime_s()` now takes an older time for what it is, for all its callers. On Linux the same fault could only cause a
needless new connection, as `iotc-monitor` has a clock of its own.

### 39.9 Tests

| Test | Level |
|---|---|
| A simulated year of silence: when each step comes, and how many restarts | 1, unit |
| Answers that are old, repeated, retained, for another ID or malformed: none counts | 1 |
| The count damaged, or storage that takes no writes: the longest wait | 1, and 4 |
| Only the cloud's application is silent, the broker works: the steps in order, then the count in the registration | 4, Linux and FreeRTOS |
| Held or refused for longer than the restart's limit: no restart | 4, Linux and FreeRTOS (held) |
| A connection refused by the server counts as an answer, a busy server's doesn't | 1 and 3 |
| `iotc-ref` crashes at each start: the system restarts at the third step | 4, Linux |
| The network of the device broken by hand: the second step repairs it, without a restart of the system | 4, Linux |
| The date jumps by years: nothing happens | 4, Linux |
| An update under way during silence: no restart by the monitor | 4, Linux |
| The outputs are safe before every restart | 3 and 4 |
| A device with the monitor off: no check, no restart | 3 |

The times are settings, so that days take seconds in the tests. Eight run on the emulated Linux device, and four on
the firmware. All 47 of the Linux device's tests take about 5 minutes, as 39 did before the four parts were balanced (39d);
the firmware's four take 2 minutes.

**What it costs:** two small messages each way a day for each device; one more small program on Linux. With the monitor off, nothing runs.

### 39.10 The owner's answers (2026-12-23)

Agreed on all five, as proposed:

1. **One rule, any answer counts,** also while held or refused, rather than the guide's rule that doesn't count
   silence while held? Proposed: yes, and the guide is changed with it.
2. **A check message of its own,** rather than a new connection each day? Proposed: a message. It costs the cloud a
   small new part.
3. **A judge apart from `iotc-ref`** on Linux, started by systemd's timer? Proposed: yes. It is one more root program,
   but the only thing that helps when `iotc-ref` can't start at all.
4. **The times:** a check twice a day; steps after 1, 2 and 3 days; then 6, 12 and 14 days between restarts? Proposed: yes,
   as settings.
5. **FreeRTOS in the same piece of work?** Proposed: yes, as with the restart. The rules are shared, and the firmware's
   part is small.

### 39.11 Sub-steps

- **39a, done (2026-12-23):** the outputs safe at every stop; the rules in `app/ref_monitor.h`, with unit tests and the simulated year.
- **39b, done (2026-12-23):** Linux: the check in `iotc-ref`, `iotc-monitor`, its unit and timer, and the tests' cloud.
- **39c, done (2026-12-23):** FreeRTOS.
- **39d, done (2026-12-23):** the guides and the changelog. The Linux device's tests are no longer shared out beforehand: each of
  the four parts takes the next one, and a count at the end checks that all ran.

## 40. A signed update on FreeRTOS

Status: **decided** by the owner on 2026-12-23 (40.13), and built for QEMU's board (40.14). The Nucleo comes later. It follows section 38, which did the same
for Linux, and says only what differs. It belongs to the applications (`app/`, `boards/`, `firmware/`). The client library doesn't change.

### 40.1 The tool: MCUboot

[MCUboot](https://docs.mcuboot.com/) is a small boot loader that never changes. At each start it checks the
signature of the firmware it is about to run. Two places in flash hold two versions, so a new one is written beside the running one.

| Choice | For | Against |
|---|---|---|
| **MCUboot** | Widely used, open, tested against power cuts by its own simulator; works with the crypto library we have | A port to each board; its faults are ours to follow (40.10) |
| The chip maker's own | Ready for its chips | Ties the example to one maker, and can't run in QEMU |
| Our own | Smallest | We would own the most dangerous code on the device |

### 40.2 Measured before this design

Two throwaway probes on the development machine. "Read" is from MCUboot's source and release notes.

| Question | Answer |
|---|---|
| Can QEMU's board run firmware from a second place in its code memory? | Yes. It also outlives a reset, but not QEMU's end. The area QEMU loaded itself is loaded anew at each reset |
| Does MCUboot build with our pinned Mbed TLS 4.1.2? | Yes, without changes, through the PSA interface |
| How large is it, in the mode of 40.3? | 16 KB of code with the small P-256 code (p256-m), 29 KB with the general one; 9 KB of RAM, 8 KB of it a guess at the crypto's working memory. Without a real flash driver, watchdog or messages, and **not yet run**. As built in 40a: 20 KB, and 2.5 KB besides its stack |
| How large is the firmware? | 198 KB |
| Which release? | 2.5.0 is the newest with a tag. 2.5.1 and 2.5.2 are in the release notes on its main branch, without tags (2026-12-23). We need 2.5.1: it fixes two ways in which the mode of 40.3 could fail to start, or erase a good version, when a flash read fails |
| Does the downgrade check work only when the old image is overwritten, as 38.9 first said? | Its documentation says so. Its source also checks before a swap. The hardware counter works in every mode (40.7) |

### 40.3 Two places, and nothing is ever moved

MCUboot can swap the two versions, so that the running one is always in the first place, or start
either **where it lies** ("direct-xip").

| | Swap | Start where it lies |
|---|---|---|
| The old version during an update | Moved in flash, twice if it goes back | **Not touched** |
| A power cut while switching | Resumed from notes in flash | Nothing to resume: a flag of one flash row |
| Files for each release | One | **Two,** one for each place, as firmware is built for its address |
| Which one starts | The one marked | The higher version number, if it is valid |
| Ordering an older version | Possible | Not possible: the higher number wins |

**Proposed: start where it lies.** It is what the owner asked of the way back: the old
software stays pristine in its totality. It also leaves out the code for swapping, where one of this
year's published faults is, and part of another. The price is a second file for each release, which the build makes.

The layout for the Nucleo, to be checked against its reference manual when the board port is made (1 MB, pages of 8 KB):

| Address | Size | Content |
|---|---|---|
| 0 | 64 KB | MCUboot, write-protected |
| 64 KB | 320 KB | Firmware, place A |
| 384 KB | 256 KB | The store (section 24) |
| 640 KB | 320 KB | Firmware, place B |
| 960 KB | 64 KB | Settings, the token, the counter (40.7) |

A and B lie in different halves of the flash, so one half should be able to run while the other is written. The
firmware can grow by about 120 KB.

### 40.4 The download

The order is section 38's, `{"op":"update","id":"u-42","version":"1.3.0"}`, with a version of three numbers.
The owner asked for special care here (2026-12-23): file transfers over MQTT tend to become too complex.

**Why they do.** Most of them rebuild what TCP, TLS and the signature already do. MQTT over TLS never damages a message, or
changes their order within a connection. What is left to solve is small: a message can be lost with its connection, and the
device must not get more than it can write. The signature decides at the end whether the image is right.

**So the download is a read, not a transfer:** "give me 512 bytes of this file, from here". It is the question of a file's `read()`, of
an HTTP range request and of CoAP's [block-wise transfer](https://www.rfc-editor.org/rfc/rfc7959.html), which was made for firmware too and lets the server keep no state.

```text
d2c/{serial}/fw/get                {"version":"1.3.0","place":"B","at":65536,"len":512}
c2d/{serial}/fw/1.3.0/B/65536      the bytes, and nothing else
```

```mermaid
sequenceDiagram
    participant D as Device
    participant C as Cloud
    C->>D: order: update to 1.3.0
    D->>C: get 1.3.0, B, from 0
    C->>D: fw/1.3.0/B/0: 512 bytes
    Note over D: the header is right: erase, write
    D->>C: get 1.3.0, B, from 512
    Note over D,C: lost
    D->>C: get 1.3.0, B, from 512
    C->>D: fw/1.3.0/B/512: 512 bytes
    Note over D,C: and so on
    C->>D: fw/1.3.0/B/197632: 368 bytes, the last
    Note over D: check the signature, restart
```

**The rules, all of them:**

1. The device asks for one piece at a time, from where it has got to.
2. The answer's topic says what it is. The device takes only the one it is waiting for, and drops any other.
3. No answer: it asks again, after 5 s, then twice as long each time, up to a minute.
4. A piece shorter than asked for is the last. An empty one at the start means that there is no such file.
5. After an hour, or more bytes than the place holds, it has failed.

**The device remembers one thing: how far it has got.** The cloud remembers nothing. Its part is one function: read the file named, from there,
and publish what was read. If it takes much more than that, the design has gone wrong.

**What is left out, on purpose:**

| Often found | Why not here |
|---|---|
| A session: start, accept, finish, cancel | Each question stands alone. The result is in the registration (40.8) |
| The cloud pushes, with windows and acknowledgements | It would have to track every device, and could send faster than flash is erased |
| Lists or bitmaps of missing pieces | With one piece at a time, none are missing |
| A request number to match answers with | The topic says what the piece is. A late answer to an earlier question is still the right bytes |
| A checksum for each piece, and another for the file | TLS checks each message, the signature the file |
| JSON with base64 | A third more data, and a decoder. MQTT carries bytes |
| QoS 1 | Two mechanisms for repeating are worse than one. At QoS 0 a broker normally keeps nothing for a device that is away |
| Going on after a reset | It would need a record that must be right. The download starts over, at a cost of minutes |
| MQTT 5's response topic and correlation data | The same exchange works with 3.1.1 |

**Held devices.** An update must reach a device that the cloud holds. It may receive then, but the client refuses the application's publishes (REG-8), so it couldn't ask.
The download is therefore a **module** of the application's (`include/iotc/iotc_module.h`), whose publishes pass. That exists today, and the client doesn't change.
The module must keep to the rule itself: it asks only once the registration is answered `stored` or `hold`, never before and never while refused.

**The other place is erased late:** only once the first piece has arrived, and its header shows the version ordered, built for that place. The counter stands at the image's end, so it is checked there, with the signature. An order for
a version that doesn't exist, or that nobody answers, leaves the rescue as it was, and doesn't wear the flash.

**What it takes,** calculated for today's 198 KB, not measured:

| Piece | Pieces | Data in both directions, with MQTT and TLS | Time, if an answer takes 0.1 s | 1 s |
|---|---|---|---|---|
| **512 bytes,** in the client's buffer of 1,024 | 387 | 268 KB | 39 s | 6.5 min |
| 4,096 bytes, with a larger buffer | 49 | 210 KB | 5 s | 49 s |

Erasing and writing come on top. If it is too slow, the answer is a larger buffer, not several pieces at a time.

**What it costs in AWS** (calculated 2026-12-23 from [AWS's prices](https://aws.amazon.com/iot-core/pricing/); some are its examples for other regions, so check yours). For each piece, a rule starts a function that reads
the file from storage: three messages at $1 a million, a rule and its action at $0.15 each, a function call of about $0.30 with its computing (assumed 128 MB for 50 ms), and
a read at $0.40. That is $4.00 for a million pieces.

| | One device | 1,000 | 100,000 |
|---|---|---|---|
| 512 bytes (387 pieces) | $0.0015 | $1.55 | $155 |
| 4,096 bytes (49 pieces) | $0.0002 | $0.20 | $20 |
| For comparison, HTTPS from storage, at $0.09 a GB | $0.00002 | $0.02 | $2 |

So HTTPS is far cheaper, and both are small: one update is about 1,160 messages, fewer than a device sends in a day at one a minute. A message is billed in steps of 5 KB, so a larger
piece costs no more up to there.

**The limit that matters is the account's, not the device's:** 20,000 publishes a second by default, in some regions 2,000 ([quotas](https://docs.aws.amazon.com/general/latest/gr/iot-core.html)). At 0.1 s for an answer, a device
causes 20 a second, so 1,000 devices at once would use it all up, telemetry's share too. **Order a fleet's update in waves.** 500 at a time update 100,000 devices in a little over two hours.
What the broker drops over a limit is asked for again (rule 3). A connection's own limit is 100 a second, and a topic may have 7 slashes. We use 20 and 5.
On a quicker link the device would pass 100, so it leaves a gap between its questions, 20 ms with AWS's profile.

**Against HTTPS,** the usual way:

| | Over the MQTT connection | HTTPS |
|---|---|---|
| New code on the device | The five rules | An HTTP client, and a second connection |
| RAM | A position and a timer | A second TLS session: its pool is 36 KB today. Or MQTT is closed for the download |
| Ways to be locked out | None new: the image comes the way the order came | An address, a trust anchor or a firewall rule that nobody has tested since the last update |
| Load | On the broker, and on the service that answers | On a web server or a content network, made for it |
| New to specify | This section | Nothing. That is its great advantage |

**Proposed: over MQTT,** for firmware of this size. A product with images of many megabytes, a broker that charges by the message, or a web server it already
depends on should take HTTPS. The code that asks for bytes is kept behind one function, so that a range request can replace it without touching the rest.

### 40.5 Who does what

```mermaid
flowchart LR
    C["Cloud"] -->|"order: version"| F
    C -->|"pieces"| F
    subgraph Device
        F["Firmware<br/>writes the other place,<br/>says when it works"]
        N["The other place"]
        B["MCUboot<br/>never changes,<br/>checks every start"]
        F -->|"writes"| N
        B -->|"starts the newest<br/>valid one"| F
        B --> N
    end
    K["Maker's key,<br/>kept offline"] -->|"signed images"| C
```

- **The firmware** writes the pieces into the other place, and then checks the whole with MCUboot's own code: signature,
  model, version as ordered, and allowed. Only then does it write the last row, which makes the image one that MCUboot
  will consider. So a bad image is refused without a restart.
- **MCUboot** checks all but the order again. It has no connection, no console and no recovery over a serial port.
- **There is no second program to keep the rights apart,** as `iotc-update` does on Linux. An attacker inside the firmware can write
  the flash. What they write doesn't start unless the maker signed it, which is more than the Linux example can say.

### 40.6 The trial, and the way back

```mermaid
stateDiagram-v2
    [*] --> Confirmed
    Confirmed --> Writing: order
    Writing --> Confirmed: refused, failed or power cut
    Writing --> Trial: checked, restart as in section 35
    Trial --> Confirmed: registered and maintenance subscribed
    Trial --> Back: any reset before that, or 15 minutes
    Back --> Confirmed: the old version starts
```

- **The proof is section 38's:** the registration is answered, `stored` or `hold`, and maintenance is subscribed. Then the firmware
  marks itself as confirmed.
- **MCUboot notes the first start before it makes it.** Whatever resets the board before the proof, a crash, the
  watchdog or a power cut, brings the old version back, and the new one is erased.
- **The time limit is weaker than on Linux.** There, another program keeps it. Here it is in the loop that feeds the hardware watchdog:
  after 15 minutes without proof it stops feeding. Firmware bad enough to feed the watchdog and forget the limit
  isn't caught. A hardware timer that MCUboot starts would do it, if the board has one that long.
- **If neither version is valid,** MCUboot resets the board after a pause and tries again. It never waits for anyone. The device needs a visit.

### 40.7 Going back, or preventing it

The owner's rule from 38.6 holds: **the new version decides.** Here it can be enforced better.

- **Each image carries a counter,** signed with it. The device keeps the highest confirmed one, and MCUboot refuses to start any image
  below it. It is raised at the first start after the version is confirmed, never during a trial. Until that start the old version could still be started.
- **An ordinary release keeps the number:** the old version stays as a rescue, and starts by itself if the new one is damaged.
- **A security fix raises it:** the old version never starts again. That is strict prevention, for the releases that need it.
- **How strong it is depends on where the number is kept.** In ordinary flash, firmware that has been taken over could put it back. In memory that can only be
  written once, or that is locked until the next reset, it couldn't. Section 41 proposes the Nucleo's.
- **If the counter can't be raised,** because its rows refuse or are used up, the confirmed version starts all the same, and the boot loader says so. MCUboot alone would start nothing at all, for ever.
  Such a device can't shut the old version out. The firmware refuses an update that needs a raise when no row is left (found in 41a).
- **An order for an older version is refused.** To go back on purpose, the maker signs the old software again with a higher number.
- **Going back by someone at the device** isn't in the example. It would need a path into the boot loader that can't be repaired later. With the
  Nucleo's debug port open, its flash can be written anyway; a product closes it.

### 40.8 What the cloud sees

The same `update` section in the registration, with the same results (38.7). `old_changed` isn't needed: MCUboot checked the old version's
signature when it last started, and nothing has moved it. The cloud must have both files of a release, and answer
requests for pieces. The tests' cloud and the cloud guide get an example.

### 40.9 What it protects against, and what it doesn't

| Who | Can | Can't |
|---|---|---|
| Someone who takes over the cloud | order any signed version that is newer; keep a device from its update | install their own software |
| Someone inside the firmware | erase the other place, use the device until it is updated | make their own software start after a reset |
| Someone who steals the signing key | sign for every device | be stopped by an update: the key is in the boot loader, which doesn't change |
| Someone with the board in their hands | read and write the flash, if the debug port is open | see 40.7: closing it is the product's step |

- **The stolen key is worse than on Linux.** Proposed: MCUboot holds **two** public keys, the second for a spare private key kept elsewhere.
  Moving to the spare keeps updates coming, but the device goes on accepting the stolen one. Shutting that out takes keys that can be revoked in hardware.
- **The image isn't encrypted.** Whoever sees the cloud's files or the flash can read it. It must hold no secrets.

### 40.10 MCUboot's limits, for review

As RAUC's (38.13): reviewed at the end of the work and at each new version we take.

**First review, 2026-12-23:** all 16 advisories of November and December were read, and our pinned source compared with them.

| Advisories | Do they touch us? |
|---|---|
| Two reads outside the image, in the records at its end and in its hash ([GHSA-4fp3](https://github.com/mcu-tools/mcuboot/security/advisories/GHSA-4fp3-3qw2-25jv), [GHSA-c7cx](https://github.com/mcu-tools/mcuboot/security/advisories/GHSA-c7cx-5pqv-x9m6)) | In code we use. Fixed in 2.5.0 |
| A read outside a malformed signature, with PSA ([GHSA-rgg7](https://github.com/mcu-tools/mcuboot/security/advisories/GHSA-rgg7-2fx4-qpqg)) | In code we use. Its page names no fixed version, but the fix is in our pinned commit |
| Checks that vanish in a release build ([GHSA-cr9j](https://github.com/mcu-tools/mcuboot/security/advisories/GHSA-cr9j-p626-pwcc)) | In swapping, which we don't build. Our build also keeps every such check |
| The other twelve: serial recovery, swapping, encryption, measured boot, split images, and three chips' or systems' ports | In parts we leave out |

- **There is still no tag after 2.5.0.** Main has 30 commits more than our pin. None changes how our configuration chooses, checks or starts an image; one lets it be a little larger. The pin stays.
- **We depend on it staying this way:** switching on swapping, serial recovery or encryption would bring most of these back into question.

| Limit | From | What we do |
|---|---|---|
| **It can't be updated in the field.** A fault in it stays for the device's life | By design | As little in it as possible: no swapping, no serial recovery, no encryption |
| 16 faults were published in November and December 2026 | [Its advisories](https://github.com/mcu-tools/mcuboot/security/advisories) | Three are in code we use, and fixed in our pin. See the review above |
| The fixes we need have no tagged release | Read, 2026-12-23 | Pin the commit of 2.5.2's notes (`8465473a2e`), and move to the tag when there is one. `scripts/fetch.sh` learns to pin a commit |
| Its PSA support is called experimental in its source | Read | Our tests run it at every update. The older interface needs our Mbed TLS's private headers |
| A power cut in the note of a trial's first start takes away the way back | Measured, 2.5.2 | Our boot loader ends that trial (40.14; [upstream-issues.md](upstream-issues.md), UP-17) |
| Two files for each release | By design | The build makes both. A request says which place it is for |

### 40.11 Tests, and what QEMU can show

The slots' flash becomes a file on the host, as the store's is (section 24): the same pages, rows and
power cuts. At its start the board copies it into the code memory, where the firmware runs.

| Test, on QEMU at every change | What it shows |
|---|---|
| An update, in service and held, from A to B and back to A | The new version runs, is confirmed and reported |
| Damaged, wrongly signed, for another model or place, older, another version than ordered | Refused without a restart, and reported |
| The power cut at every flash operation of an update, a trial and a confirmation, chosen evenly to keep the time bounded | The old version or the new, and it registers |
| Firmware that can't connect, that hangs, that crashes | The device goes back by itself, and says so |
| Pieces lost, late, repeated, wrong, too long, never asked for, or without end | The image is right, or refused, and it ends |
| An order for a version that doesn't exist, or that nobody answers | `failed`, and the rescue is still whole |
| Held: the same update. Refused, or not yet answered: not one request | The module keeps to the client's rule |
| A release with a raised counter, then the new version damaged | The old one never starts |
| The running version damaged, with an ordinary release | The old one starts |
| The store full, or refusing writes | The update works |
| The boot loader alone, with random contents in both places | It never starts them, never stops trying |

**Only the Nucleo can show:** real power cuts in the middle of a flash row, writing one half while running from the other, the
time an erase takes, write protection, the closed debug port, and where the counter is safe. They join the bench's tests (level 5).

The present firmware tests go on without the boot loader, so they stay as fast as they are.

### 40.12 Costs and limits

- **Flash:** 64 KB reserved for the boot loader, and a second place as large as the first. An update needs a chip with more than twice the firmware's size.
- **The firmware** grows by the download, the check and the flag. Measured when built, with `scripts/size.sh`.
- **One more pinned library,** and its signing tool, a Python program, in the container.
- **The tests' keys** are made at each run. The repository holds none.
- **CI's time:** the firmware tests are the longest already. The new ones run in parts at the same time, as the Linux device's do.

### 40.13 The owner's answers (2026-12-23)

1. **MCUboot, starting each version where it lies,** at the price of two files for each release: yes.
2. **The image over the MQTT connection:** yes, as a read with five rules (40.4). The owner has seen such transfers become too complex, so it was thought
   through again, and its cost in AWS checked first.
3. **Downgrades: the counter in each release decides,** and an order for an older version is always refused: yes.
4. **No way to go back by hand at the device,** in the example: yes. The guide describes the choice.
5. **Two public keys in the boot loader,** one a spare: yes.
6. **QEMU now, the Nucleo with its board port:** yes. 40.11's list stays open until the board has shown it.

### 40.14 Sub-steps

- **40a, done (2026-12-23):** MCUboot pinned and built for QEMU's board (`firmware/bootloader`), the two places as a host file, signed
  images, and a start from either. 20 KB of flash and 2.5 KB of RAM besides its stack; the crypto's working memory uses 256 bytes. It starts the watchdog before the firmware,
  so one that hangs at once is reset too. Found:
  - **MCUboot never goes back after a power cut at one point** (2.5.2). It notes a trial's first start in one flash row. If the power
    is cut in that write, the row can't be written again, and MCUboot starts the image anyway, every time. Our boot loader ends a trial without its note itself:
    the old version starts, and the cloud can order the update again. Only if the flash refuses even the erase does the trial start, as a device that may work is
    better than one that never does. [Reported to MCUboot](https://github.com/mcu-tools/mcuboot/issues/3066).
  - **What outlives a reset needs one address in all versions.** The word that says why the board restarted lay wherever each firmware's
    linker put it. It now has a place of its own.
- **40b, done (2026-12-23):** the order, the download (`app/ref_fetch.c`, its rules alone), the check with MCUboot's own code and the report (`app/freertos/fw_update.c`), and the
  confirmation. On QEMU an update goes from A to B and back to A, in service and held with the limited access rules. What is wrong is refused without a restart. Found:
  - **The device must forget its registration's answer when the connection drops.** Otherwise it asks on the new connection before the cloud has answered there.
  - **Whether a version is on trial is the boot loader's to say, not the record's.** The record may be missing or a step behind. So an update works even when storage refuses
    every write. Only the order's ID is then lost, and reported as `-`.
  - **An order must wake the client's loop.** The first question otherwise waited up to 10 s.
- **40c, done (2026-12-23):** a version that isn't answered, can't connect, hangs at once, crashes or loses its power goes back by itself, says so, and the
  next order works. The power was cut at ten operations of a download, the first, the last and some between, at the note of a trial's first start and at the
  confirmation. The old version's place was never touched. Found:
  - **A rescue must say that it is one.** When a confirmed version was damaged later, the old one started but still reported `installed`. It says `went_back` now.
  - **A cut in the confirmation goes back,** as its row can't be written again. The cloud orders the version again.
- **40d, done (2026-12-23):** the guides, the cloud guide with the access rules and the pieces, the changelog, and the first review (40.10).
  The firmware's tests run in four parts at the same time, as the Linux device's do (`scripts/device-tests.sh`): 98 tests in 5 min 39 s on the
  development machine.
- **The Nucleo's part** is section 41.

## 41. The Nucleo's part of the signed update

Status: **decided** by the owner on 2026-12-24 (41.10). No board has run it. It answers what section 40 left open: where the counter is safe
(40.7), how the boot loader is kept from being changed, and how the debug port is closed. It belongs to the boot loader, the board port and a product's
production line. The client library doesn't change.

What is said of the chip, an STM32C5A3, is read from ST's documents, not measured: the reference manual [RM0522](https://www.st.com/resource/en/reference_manual/rm0522-stm32c5-series-armbased-32bit-mcus-stmicroelectronics.pdf)
(revision 1, "RM" below), the [datasheet](https://www.st.com/resource/en/datasheet/stm32c5a3zg.pdf) and the [errata sheet ES0677](https://www.st.com/resource/en/errata_sheet/es0677-stm32c59xc5a3-device-errata-stmicroelectronics.pdf).

### 41.1 The chip's four protections

| Protection | What it does | What undoes it |
|---|---|---|
| **Hidden pages** (HDP, RM 6.5.1) | One run of pages in each half of the flash that only the code started first can use. Once that code moves on, nobody can read, run, write or erase them | Only a reset, and then the first code runs again |
| **Write protection** (WRP, RM 6.5.5) | Pages, two at a time, that nobody can write or erase | An option byte, while the chip is open |
| **A fixed start** (BOOTADD, BOOT_LOCK, RM 4.1) | Every reset starts at one address | An option byte, while the chip is open |
| **A closed chip** (RDP level 2, RM 6.5.7) | No debug port, no ST boot loader, and the three above can't be changed | The maker's 128-bit key, if one was set, and then the flash is erased. Without a key, nothing |

**They only hold together.** While the chip is open, firmware that was taken over can change the start address to code of its own, and that code runs first after
the next reset, with the hidden pages open to it. **Closing the chip is what makes the other three count.**

### 41.2 Where the counter lives

| Place | Can taken-over firmware lower it? | Can it raise it, so that no version starts? | |
|---|---|---|---|
| Ordinary flash, as in QEMU today | Yes | Yes | The example's gap (40.7) |
| Memory that is written once (OTP) | No | **Yes,** and for ever. Its lock is permanent too, so it can't be open for the boot loader only | Trades one attack for a worse one |
| The backup registers | Yes | Yes | And they need a battery |
| The data flash (EDATA) | Yes | Yes | It can't be hidden or protected (RM 6.5.6) |
| **A hidden page** | **No** | **No** | Only the boot loader reaches it |

**Proposed: a hidden page.** It fits what we have: only the boot loader raises the counter, at the first start after a version was confirmed (40.7).

**One thing must change for it.** Today the firmware also reads the counter, to refuse an order for a version that couldn't start. A hidden page reads as zeros, and our
code takes those for a counter of 0 (tested), so it would allow every version. The boot loader would refuse a wrong one after the restart, but too late to say why. So the
boot loader hands over in RAM, at a fixed address, the number and whether it can still be raised. It is information only: the boot loader never trusts it back.

### 41.3 The layout, checked

The first 64 KB of 40.3 stay the boot loader's, and take in the counter:

| Address | Size | Content | Hidden | Write-protected |
|---|---|---|---|---|
| 0 | 48 KB | MCUboot, 20 KB today | Yes | Yes |
| 48 KB | 8 KB | Spare | Yes | No |
| 56 KB | 8 KB | The counter | Yes | No: the boot loader writes it |
| 64 KB and up | | As in 40.3 | No | No |

| 40.3 assumed | ST says |
|---|---|
| Pages of 8 KB, rows of 16 bytes | Yes (RM 6.2) |
| One half runs while the other is written | Yes. In the same half, reading waits until the write ends |
| How long an erase takes: left open | 2 ms a page, 20 µs a row, typically (datasheet, tables 41 and 42). So even the store's writes in the running half are short waits |
| The store's guess of 10,000 erases a page | 10,000, over the whole temperature range |
| A row cut by a power loss reads as an error | "Not guaranteed". An error that can't be corrected raises an interrupt that can't be ignored (NMI). **The boot loader needs that handler too,** or one bad row stops every start |

### 41.4 The start, step by step

```mermaid
sequenceDiagram
    participant H as Chip
    participant B as Boot loader
    participant L as ST's library, in the chip
    participant F as Firmware
    H->>H: starts the watchdog
    H->>B: reset: the fixed address
    B->>B: sets the watchdog to 30 s
    B->>B: checks and chooses a version
    B->>B: raises the counter, if that version is confirmed
    B->>F: leaves in RAM: the counter, the protections
    B->>L: jump to it, and hide
    L->>L: hides the pages until the next reset
    L->>F: starts it
```

- **The jump goes through ST's library** (RM 6.6.2), as the boot loader can't hide the code that it is running itself. It moves on to the last level, where the
  firmware can't change what is hidden. The library also switches on a region of the memory protection unit, which the firmware's start-up has to know of.
- **The chip can start the watchdog itself** (option IWDG_SW). Then a boot loader that hangs in its first instructions is reset too. The first limit is short, about half a
  second, so setting it is the first thing the boot loader does.
- **The time limit of a trial stays weak** (40.6). The watchdog's longest time is about two minutes, not 15, so it can't keep that limit by itself.

### 41.5 Closing the debug port

Closing is a step of production, not of the firmware. **The example never closes a chip by itself:** a mistake there can't be repaired from afar.

| | Without a key | With a key |
|---|---|---|
| Opening it again | Never, by anyone | With the key, at the chip's pins. The flash is erased first |
| Someone with the board | Can't read or replace anything through the port | The same. With the key: an empty board, without its identity |
| A returned device | Can't be examined or used again | Can be used again. ST can examine it too |
| What has to be guarded | Nothing | The keys, one for each device |
| If something closes it by mistake | The board is lost, unless its firmware is good | It can be saved |

**Proposed: with a key of its own for each device,** and the guide says when to go without. The last row matters more than it seems: any software on an open chip
can close it (RM 6.5.8). Firmware that was taken over could close an open device for good.

**The order in production:**

1. Write the boot loader, the first version, the settings and the identity.
2. Set the key, and check that it is accepted (RM 6.5.9). After step 5 it is too late.
3. Set the write protection, the hidden pages, the watchdog, the start address and its lock.
4. Restart, and let the device register once, so that a bad one is found while it can still be mended.
5. Close the chip, restart, and check that the port is shut and that the device registers again.

**The cloud should see a device that was forgotten.** Proposed: the boot loader reads the chip's options at each start, and the registration says
`"protected": true` or `false`. It starts either way, as refusing would turn a mistake in production into a dead device. Taken-over firmware
can lie here. It is there to find mistakes, not attacks.

### 41.6 What it protects against then

| Who | Open chip, as the example runs | Closed chip |
|---|---|---|
| Someone inside the firmware | Can replace the boot loader, or lower the counter | Can do neither. A reset starts only the maker's software |
| | Can close it for good, if no key is set | Nothing left to close |
| | Can erase both versions, so that the device needs a visit | **Still can** |
| Someone with the board | Reads and writes everything | Is kept out of the port. Attacks on the chip itself, such as disturbing its supply, are outside this example |
| Someone with a stolen signing key | As in 40.9 | As in 40.9: this protection makes the keys in the boot loader permanent too |

**A fault in the boot loader is permanent as well.** That was so in 40.10, but an open chip could at least be mended with a cable. A closed one can only be opened with its key, and is empty then.

### 41.7 Found on the way: Ethernet at 144 MHz

ST's errata sheet says that Ethernet may corrupt both its registers and its data when the chip runs at 144 MHz, its full speed, and gives no workaround (ES0677, 2.2.4 and 2.2.5).
**Proposed: the board port runs slower.** The sheet doesn't say which speed is safe, so the board's tests have to show it. What it costs is mostly the
time of the TLS handshake.

### 41.8 Tests

| Where | What |
|---|---|
| **QEMU, now** | The flash's model hides the first 64 KB once the firmware runs: reads give zeros, writes fail. All of section 40's tests go on passing, and an order for a version below the counter is still refused without a restart |
| QEMU, now | An unreadable row at each place the boot loader reads: it still starts what is good |
| The bench's board, open | Hidden pages, write protection and the watchdog's start by the chip: all three can be undone on an open chip. Power cuts within a row and an erase. The speed at which Ethernet is reliable |
| **A second board, by hand** | The production steps of 41.5, that the port is then shut, and that the key opens an empty chip |

The bench's rule stays: **its tests never close a chip** ([architecture.md](architecture.md), section 10.3). They set a key on the bench's board first, so that a mistake can't lose it.

To check on the board, as the documents leave it open or in doubt:

- Whether the hidden area ends where the manual says. A [user reports](https://community.st.com/stm32-mcus-security-36/reading-flash-ext-user-base-gives-always-0-from-user-application-after-oemirot-jumped-with-exithdplib-pfunc-jumphdplvl2-167282) more pages hidden than set, without an answer from ST that we found.
- Whether FreeRTOS runs well after the library's jump, with that memory region on.
- How long the signature check takes, and whether the watchdog's first half second is enough before it is set.
- Which tool can send the key. ST's own should; whether probe-rs can isn't checked.

### 41.9 Alternatives considered

- **ST's own root of trust for this chip** (OEMiRoT). It is there to do much the same. It would tie the example to one maker and couldn't run in QEMU, which was the reason against it in 40.1.
- **Two boot loaders,** the second one replaceable, so that a fault in it can be mended. The chip has a level for it. It adds a second thing that can fail at every start. Not for an example.

### 41.10 The owner's answers (2026-12-24)

1. **The counter in a hidden page** (41.2), handed over in RAM: yes.
2. **Closing with a key for each device** (41.5) as the example's advice, going without as the integrator's choice: yes.
3. **The registration says whether the device is protected,** and an unprotected one still starts: yes.
4. **The chip starts the watchdog** (41.4): yes, once the board shows that the first half second is enough.
5. **A second Nucleo** for the closing test, done by hand: yes. It can wait until the first one works.

### 41.11 Sub-steps

- **41a, done (2026-12-24):** without a board, on QEMU. The counter is in the boot loader's 64 KB and handed over in RAM (`firmware/bootloader/handover.h`), and the flash's model hides those pages from the firmware.
  A spoiled row at each place the boot loader reads stops no start. The boot loader is 20 KB of its 48 KB. Found: a counter that couldn't be raised stopped every start (40.7).
- **41b, with the board port:** the protections, the jump and the watchdog, on the bench's open board.
- **41c, with a second board:** the production steps, as a script and a page in the maintenance guide.

## 42. Release 0.5.0

Prepared on 2026-12-24 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2:

- **The documents:** read against the code changed since 0.4.0. Links, sections and named files checked by a script: three names of files that had moved or gone were corrected here. In requirements.md two rows named a test that doesn't show them (ID-12, CLOUD-8), and MEM-2 and MEM-5 had old figures. SECURITY.md now says who follows MCUboot, RAUC and GRUB.
- **Fuzzing:**
  - What the reference applications read had no target: `fuzz_ref.c` is new. It checks what each parser promises, as well as crashes. Five length and character checks were broken on purpose, one at a time, and its kept corpus catches each.
  - Every target ran 8 minutes without a crash. The merge kept 25 new files for the five older targets, and 1,040 for the new one.
- **Coverage:**
  - `ref_update.c` and `small_file.c` are now measured. `small_file.c` had no unit test, and has eight. Its branches stay at 77%, below the checklist's 80%: what is missed is a call that is interrupted and a disk that fails.
  - Eleven floors raised, none lowered. The floors file says which files aren't measured, and which tests run them.
- **The second broker:** the system monitor's question and answer is marked `emqx` too. The hostile server's tests aren't, as the proxy plays the server.
- **Budgets:**
  - MEM-1: 49,089 B with the pool as built, 88 B more than 0.4.0 and only 63 B within 48 KiB. The pool's highest measured peak is 31,576 B of 36,864 B.
  - MEM-2: the check counted 1,609 B for the FreeRTOS platform layer, as measured on 2026-12-12, and it is 1,884 B now. Counted right, the core, coreMQTT and platform layer are 31,577 B, 1,191 B within 32 KiB. `scripts/memory.sh firmware` now fails when the layer outgrows what is counted.
  - The core grew by 368 B since 0.4.0. Registration with the reconciled model grew by 774 B of flash and 24 B of RAM, and with the simple model by 194 B of flash.
- **Breaking:** listed in the changelog, each with what to do.

## 43. Release 0.6.0

Prepared on 2026-12-25 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2. A small release soon after 0.5.0, for its two fixes: refusals that the device didn't hear, and the TLS pool on 64-bit Linux.

- **The documents:** read against the code changed since 0.5.0. Links, sections and named files checked by a script.
- **Fuzzing:** every target ran 5 minutes without a crash. No parser is new or changed. The merge kept 25 new files.
- **Coverage:** four floors raised, none lowered. The new `pool_watch.c` is covered whole.
- **The second broker:** the new tests about refusals and record sizes are marked `emqx`.
- **Budgets:**
  - MEM-1: 49,090 B with the pool as built, 4,158 B within the 52 KiB decided after 0.5.0. With the largest documented certificates the pool's highest use is 33,084 B of 36,864 B. After 1,000 reconnects nothing has grown.
  - MEM-2: the core, coreMQTT and platform layer are 32,141 B, 564 B more than 0.5.0 and 627 B within 32 KiB. The whole client is 93,851 B, 596 B more: 193 B for each of the two new reasons, 198 B for the fixes, and 12 B for the curve tables. A saving should come before the next feature in the core.
- **Breaking:** what monitoring should look for, in the changelog.

## 44. Less flash

Agreed with the owner on 2026-12-25, on the condition that safeguards make the risks very unlikely. After 0.6.0 the core, coreMQTT and platform layer had 627 B left of MEM-2's 32 KiB.

**Measured first:** each candidate stubbed at link time, on a Cortex-M4. `MQTT_Connect()`, with what only it uses, took 3,626 B, much of it to build and check a second time what the client had already sent and read. No other single function came near. Compiler flags gave 110 B at most.

**1. Connecting without `MQTT_Connect()`** (MQTT 5; D-14). `iotc_mqtt_conn_finish()` gives the CONNACK to coreMQTT's parser and sets coreMQTT's context. It saves 2,700 B: 29,441 B, 3,327 B within. MQTT 3.1.1 still replays, as its coreMQTT is small.

| Risk | Safeguard |
|---|---|
| Something `MQTT_Connect()` sets is missed, now or in a later coreMQTT | `test_connack_same.c` gives 300,000 random and damaged CONNACKs to both and compares the whole context, not chosen fields. Each of the step's lines was broken on purpose, 19 in all, and each was caught |
| coreMQTT is upgraded without a review | The build stops for any version but 5.0.2, and [maintaining.md](maintaining.md), section 4, says what to review |
| A hostile CONNACK | coreMQTT's parser still reads it. `fuzz_connack.c`, new, makes the same comparison with the sanitizers on, on every change. The hostile server's tests run as before |
| Our CONNECT differs from coreMQTT's, which the replay detected at run time | The same test compares the two CONNECTs' bytes, with and without a will |
| QoS 2 publishing is added later, whose PUBRELs would have to be sent again | `iotc_publish()` refuses QoS 2, tested; a comment stands where they would go |

**Found by the comparison:** `MQTT_Disconnect()` leaves the context connected when the server takes at most 2 bytes ([upstream-issues.md](upstream-issues.md), UP-20). Up to 0.6.0 that cost one connection attempt.

**2. Link-time optimisation as an option** (`IOTC_LTO`, off by default): 3,512 B less, for about 200 B of stack. Mbed TLS is left out, as its constant-time code was reviewed and tested as compiled file by file. GCC only. Every change runs the unit tests on such a build (the step `lto`); the firmware's tests run on one each night and before a release (`fwlto`).

**Not proven:** neither has run on a real board.

## 45. The emulated Linux device's TPM

Status: **decided** by the owner on 2026-12-26 (45.8), and built (45.9). It finishes section 36.

### 45.1 What it is for

Today two tests each show half. The step `tpm` runs the client against a software TPM, but as a program on the build host, with a stand-in for the kernel (`tpm2-abrmd`). The Linux device in QEMU has a real kernel, systemd and power cuts, but its key is in SoftHSM2, which is files on a disk.

A Raspberry Pi has both at once: the kernel's TPM driver, a user with no more rights than it needs, and a TPM that loses power with the rest. That is where the device's identity can be lost, and nothing tested it.

### 45.2 Measured before this design

A trial on 2026-12-26: the device of section 36, with QEMU's TPM (`tpm-crb`) and swtpm 0.7.1 behind it. The trial isn't kept.

| Question | Answer |
|---|---|
| Does the device's kernel have the driver? | Yes, built in: `/dev/tpmrm0`, without a module |
| Does the client register with its key in the TPM, under the shipped unit, unchanged? | Yes, about 5 s after power-on. The user `iotc` has to be in the group `tss` |
| Can tpm2-pkcs11's store be on a read-only disk? | Only with `PKCS11_SQL_LOCK` naming a folder it can write to, such as `/run/iotc-ref`. Without it, the token doesn't open |
| The same disk with another TPM? | Tried with a blank one: the token doesn't open, and the device never connects. The test will use one that was set up for another device |
| No TPM at all? | The same. systemd starts the program again every 5 s |
| **Power cuts** | **The third locked the device out of its own key** (45.3) |

### 45.3 Power cuts lock a TPM

A TPM counts wrong PINs, and refuses every key with a PIN once there are too many. It also counts each time it loses power without being told to shut down, if such a key was used since it started: it can't know whether someone cut the power to hide a guess. The TPM's reference code does so, and Linux tells the TPM at each orderly shutdown for that reason.

The client uses its key at every connection, so every power cut counts. Measured, with the emulated TPM's own limits, 3 failures and one forgotten every 1,000 s:

| Event | Counted? |
|---|---|
| The program restarts or crashes | No |
| The system reboots, or shuts down in order | No |
| The kernel crashes and the hardware watchdog resets the system | **Yes** |
| The power is cut | **Yes** |

After the third, the client logs `identity.failed` with `check` `login` and `error` 164, which is `CKR_PIN_LOCKED`, and can't connect. Only time with the power on heals it, one failure at a time, so the next cut locks it again. A device with an unsteady supply would be unreachable most of the time, with nothing wrong in its software.

**A real chip's limits are its maker's,** often higher than 3. They aren't known for the Pi's module until it is here.

**The limits can be set when the device is made.** With a limit of 1,000,000 the device registered after each of 7 cuts. With 3, and one failure forgotten every 20 s, it was locked out, and registered by itself about 21 s after each start.

### 45.4 The device

```mermaid
flowchart LR
    subgraph VM["QEMU: the device"]
        P["iotc-ref, user iotc"] --> L["tpm2-pkcs11"] --> K["/dev/tpmrm0<br/>the kernel's driver"]
        L -.-> S["its store, read-only,<br/>with the settings"]
    end
    K --> T["swtpm: the TPM's chip"]
    T --> N["its memory, kept for<br/>each device under test"]
```

- **swtpm is the chip.** `vm_run.py` starts it beside QEMU, if the test gave the device a TPM. It ends with QEMU, so a power cut takes both, and its memory stays for the next start.
- **The unit isn't changed.** The library's three settings go to `/etc/iotc-ref/options`, where SoftHSM2's is now.
- **The system gets** the library and what it needs, and the rule that gives `/dev/tpmrm0` to the group `tss`.

### 45.5 What the factory does

The test's fixture does it, as an example for integrators:

1. Puts the IDevID into the token, as today.
2. **Makes the PIN from 128 random bits.** The limits then don't matter for guessing: no one tries that many.
3. **Sets the limits:** 1,000 failures, and one forgotten every 10 s. A device would have to lose its power a thousand times to be locked, and then waits 10 s.
4. **Sets the lockout password,** which the maker keeps, or throws away. Without one, whoever becomes root on the device can clear the TPM, and with it the identity, for good. Tried: with it, `tpm2_clear` is refused, and the device still registers.
5. Shuts the TPM down in order.

### 45.6 Tests

A new file, `tests/linux_vm/test_tpm.py`. The other tests there keep SoftHSM2: they are about the system, not the key.

| Test | What it shows |
|---|---|
| Starts, registers, stops | The key works through the kernel, under the shipped unit, without root |
| Ten power cuts, and a kernel crash | The device registers after each |
| A TPM that is locked | The log says so, and the device registers by itself once the TPM allows it |
| Another device's TPM; no TPM | The device never connects, and the log says which check failed |
| Root on the device tries to clear the TPM | Refused, and the device registers afterwards |

**Seen to fail:** with the emulated TPM's own limits the test of the power cuts fails, and without the lockout password the test of root does.

### 45.7 What it doesn't show, and what it costs

- **Not shown:** a real chip's limits, speed and wear; the Pi's SPI bus, on which a TPM can be listened to; and how an IDevID that the TPM's maker put there gets into the token (R-5).
- **Not protected against:** root on the device can still use the key while it is there, as with any token. It can't take it away.
- **Out of scope:** tying the key to the software that started (measured boot). It would protect more, but each update would have to foresee it. A design of its own, if wanted.
- **Costs:** 1.3 MB of libraries in the emulated system. Nothing in the client. The six tests take 5 to 70 s each, about 2 minutes 20 s together, shared by the four parts that run at the same time.

### 45.8 The owner's answers (2026-12-26)

All four as proposed.

1. **The TPM only in its own tests,** with SoftHSM2 in the others? Proposed: yes. The other tests would show nothing new with it.
2. **The limits and the random PIN of 45.5?** Proposed: yes. It gives up the TPM's protection of a short PIN, which here would be on the same disk as the token anyway.
3. **A warning to integrators in the maintenance guide,** with 45.5's steps as the example? Proposed: yes. It is a way to be locked out that nobody would look for.
4. **On every change,** in the step `linux`? Proposed: yes.

### 45.9 Sub-steps

- **45a, done (2026-12-26):** the device's TPM and the tests.
- **45b, done (2026-12-26):** the maintenance guide, the unit's comments, `error` 164 in the log's document, and the test strategy.

## 46. The Linux client on arm64

Status: **decided** by the owner on 2026-12-26 (46.6). It is level 3 of [test-strategy.md](test-strategy.md) on the Raspberry Pi's kind of processor.

### 46.1 What it is for

The Linux client has only ever run on x86-64. The Pi is arm64, with another compiler, other builds of c-ares, OpenSSL and tpm2-pkcs11, and another system call interface. Whatever breaks there should be found before the bench is built, when it is one fault and not one of many.

The firmware already covers part of it: it runs on an Arm processor, where a plain `char` has no sign, unlike on x86-64. What is new here is 64-bit Arm with Linux.

### 46.2 Measured before this design

A trial on 2026-12-26: the client cross-built for arm64, its programs run on x86-64 by QEMU's user emulation. The trial isn't kept.

| Question | Answer |
|---|---|
| Does it build, with the warnings as errors? | Yes, for both MQTT versions, without a warning |
| Do the unit tests pass? | All but two, for both versions, the identity's and TLS's with an arm64 SoftHSM2 among them. `test_store_lfs`, the longest, had 60 s and didn't finish. `test_store_lfs_san` crashed at its start: probably the address sanitizer under this emulation. Both need a real arm64 machine |
| Do system tests pass? | The 23 of `test_connection.py` and `test_security.py` do. The others weren't tried |
| Are the container's packages there for arm64? | All but GRUB for x86-64, which only the Linux device in QEMU needs. EMQX has an arm64 build |
| Does GitHub have arm64 machines? | Yes, `ubuntu-24.04-arm`: 4 processors, 16 GB, free for public repositories, with the same Podman 4.9.3 as today's |

### 46.3 What runs there

| Step | On arm64? | Why |
|---|---|---|
| `gcc`, `unit` | Yes | The compiler, the layout of data, and the libraries |
| `system` | Yes | The platform layer, the network and the restarts, as a whole |
| `tpm` | Yes | tpm2-pkcs11 on arm64 is what the Pi will use |
| `sanitizers`, `fuzz`, `coverage`, `cppcheck`, `tidy`, `api`, `size` | No | They judge the source, which is the same |
| `emqx` | No | It is about the broker |
| `firmware`, `linux` | No | They emulate their own processor (36.3) |

### 46.4 How

**Two jobs in `check.yml`,** beside today's five and at the same time: `arm64` with `gcc unit system`, and `arm64-tpm` with `tpm`. On x86-64 these steps take 20 and 10 minutes. If arm64 is about as fast, a change waits no longer than today, as `sanitizers` takes 24. The first run shows it.

**The container:** the same `Containerfile`. On arm64 it leaves out EMQX, GRUB and the system of the Linux device.

**The image's cache needs the processor in its key.** Today the key is the `Containerfile`'s hash alone. An arm64 job would find the x86-64 image under it, or save its own there for the other jobs to find. The cache also holds at most 10 GB for the repository, and each image takes 0.8 GB. It is full already, so old ones go sooner; a missing one is built again.

**The harness** needs no change: it already looks for the libraries where arm64 has them.

### 46.5 What it doesn't show

- **The Pi's kernel.** Raspberry Pi OS runs the Pi 5 with memory pages of 16 KiB, as far as known, and GitHub's machine probably with 4 KiB. The bench shows that.
- The Pi's speed, its TPM and its boot (level 5).
- 32-bit Linux devices. Nothing plans for them.

### 46.6 The owner's answers (2026-12-26)

All three as proposed.

1. **On every change, not nightly?** Proposed: yes. It is free, runs beside the others, and finds a fault before it is merged.
2. **The steps of 46.3, in two jobs?** Proposed: yes.
3. **Required before a merge, but only after a trial?** Proposed: yes. For the first five pull requests the jobs run without blocking. If they are steady, they become required: a change of the ruleset, for which the owner is asked, and of `.github/settings-expected.json`.

### 46.7 Sub-steps

- **46a, done (2026-12-26):** the `Containerfile`, the cache's key and the two jobs, and whatever they find.
- **46b, done (2026-12-27):** required. Both jobs passed on the five pull requests of the trial, #62 to #66. `arm64` failed once after it, on main: a test took a line in the log of an earlier test for its own. The fault was the test's, not of the client or of arm64. The step `linux` left the job `device` for one of its own at the same time, as `device` had become the slowest.

## 47. The missing counters

Status: **decided** by the owner on 2026-12-27 (47.8). It is HLT-3, the first step of [health-report.md](health-report.md), section 9, and completes LOG-5.

### 47.1 What it is for

The health report's `client` part has thirteen fields, and `iotc_stats()` gives eight of them. Missing are:

| Field | What nobody can see today |
|---|---|
| `ended` | Why connections fail or end. Only the last reason is known, from the event |
| `not_published` | How many messages were taken and then given up |
| `rtt_min_ms`, `rtt_max_ms` | How fast the network is |
| `ack_max_ms` | How fast the cloud is |

`longest_step_us` is there, but only since the start. The report needs it since the last report: from the start, one old peak would hide every new one.

### 47.2 Tried before this design

A trial on 2026-12-27: 47.3 to 47.5 built, and tested roughly. The trial isn't kept.

| Question | Answer |
|---|---|
| Do the unit tests pass, with both MQTT versions? | Yes, unchanged |
| What does it cost on a Cortex-M4? | **206 B of flash and 88 B of RAM.** 34 B of the flash are `iotc_peaks_take()`, which a product without the health module doesn't link. The core, coreMQTT and platform layer are then at 29,647 B at most, with 3,121 B left of MEM-2's 32 KiB |
| Does coreMQTT tell when a ping is answered? | No: with `MQTT_ProcessLoop()` it keeps PINGRESP to itself. But its `waitingForPingResp` goes from true to false in that call, and `pingReqSendTimeMs` says when the ping went |
| Is the time connected right? | **Not always: a fault found on the way** (47.6) |

### 47.3 Counters, from the client's start

```c
#define IOTC_REASONS 17         /* iotc_reason_t's values, for ended[] */

typedef struct {
    ...                             /* as today, nothing moves */
    uint32_t not_published;         /* taken, then refused, failed or expired */
    uint32_t ended[IOTC_REASONS];   /* attempts and connections ended, by iotc_reason_t */
} iotc_stats_t;
```

- **`ended` counts each attempt and each connection once, when it ends.** So `connects` is always the sum of `ended`, plus one while an attempt or a connection is there. A test can check that after anything. `iotc_disconnect()` between two attempts ends none, and isn't counted.
- **The application's own `iotc_disconnect()` counts too,** as `app`: otherwise the sum wouldn't hold.
- **`connect_failures` stays.** With it, the cloud can tell failed attempts from lost connections where a reason fits both, as `lost` does.
- **`not_published` is counted where the result is reported,** in one place, together with `published`. So the two add up to the `IOTC_EV_PUBLISHED` events. What `iotc_publish()` refuses at once isn't counted: the caller has that answer, and the message was never taken. The client's own messages count in both, as in `published` today; the schema's text will say so.
- **32 bits each.** 16 would save 34 B, but a device that fails every few seconds passes 65,535 within days, and the cloud's difference would be wrong.
- **`IOTC_REASONS` is a macro, not a value of the enum:** a `switch` over every reason then needs no case for it. A unit test (`test_log.c`) compares it with the reasons' names in the log.

### 47.4 Peaks, since they were last taken

```c
/* The longest and shortest since iotc_peaks_take(). 0: not measured; less
 * than 1 ms counts as 1. longest_step_us is as in iotc_stats_t: 0 is less
 * than the clock can tell. */
typedef struct {
    uint32_t rtt_min_ms;        /* from a ping to its answer */
    uint32_t rtt_max_ms;
    uint32_t ack_max_ms;        /* from a QoS 1 publish to its PUBACK */
    uint32_t longest_step_us;
} iotc_peaks_t;

/* The client's task only. Gives the peaks and starts new ones. One caller:
 * the health module if it is attached, or else the application. */
void iotc_peaks_take(iotc_t *c, iotc_peaks_t *out);
```

**Why taking starts them again,** and not the report's PUBACK: whatever happens between the report and its PUBACK would then be lost. On a quiet device that is the report's own wait, often the only one there is.

```
take ──▶ report sent ─────────── PUBACK ─────────▶ take
         └── what happens here belongs to the next report ──┘
```

**A report that is given up loses nothing:** the module keeps the peaks it took until their report is acknowledged, and puts them together with the next ones. It has one report on its way at a time.

**`iotc_stats_t.longest_step_us` stays as it is,** since the start: EVT-8 promises it, and a watchdog's limit is chosen by it.

### 47.5 What exactly is measured

- **The round trip** goes from the step that sends the ping to the step that reads the answer. If something blocks the loop, that is included, and `longest_step_us` shows it. An answer that nobody asked for isn't measured. A device whose own messages replace the pings has no round trip, and the field is left out.
- **The wait for a PUBACK** goes from the last time the message was sent. The time offline isn't in it.
- **A PUBACK that never comes counts as the full wait,** `IOTC_ACK_TIMEOUT_MS`, 30 s. The connection ends then, with the reason `lost`, like many others. Without this, the worst case would be the one that `ack_max_ms` never shows.
- **A ping that is never answered** needs nothing: `ended.ping_timeout` counts it.

### 47.6 Two faults found on the way

**1. The time connected is counted twice for a moment.** While `IOTC_EV_DISCONNECTED` is reported, `iotc_stats()` gives the ended connection's time two times: 200 s in the trial after 100 s connected. After the event it is right again. An application that logs its counters at a disconnect, a natural moment, logs a wrong number. The reference applications don't. **The fix is one line:** the time counted starts again where it is counted.

**2. `iotc_stats()` takes no lock, though section 3 says so.** Each number is whole, but another task may get numbers from two different moments. A lock in the reader alone wouldn't help, as the loop writes without one, and one around every step would make other tasks wait. **Proposed: correct the text.** From the client's task, as the health module calls it, the numbers always fit together.

### 47.7 What changes for others

- **Breaking, as the project counts it:** `iotc_stats_t` grows from 40 to 112 bytes. Code that uses it is rebuilt, and nothing in it has to change. A task that keeps one on its stack needs 72 B more. A later new reason makes it grow again, and that is listed under Breaking already.
- **Nothing on the wire,** and no log event.
- **The contract's text** for `not_published` and `ack_max_ms` says what 47.3 and 47.5 say. No field or number changes.

**Tests,** each seen to fail without its part:

| Test | What it shows |
|---|---|
| Every way an attempt or a connection ends | The right reason counts, and the sum holds. Also after `iotc_disconnect()` in each state |
| Every way a message ends | `published` and `not_published` add up to the events |
| Pings answered after different times, one unasked, none | The shortest and longest, or 0 |
| PUBACK late, refused, never | The wait, or 30 s |
| Peaks taken twice | The second starts from nothing, and what came between them is in it |
| The counters read inside the event | The time connected is right (47.6) |
| A clock that wraps | The waits are right |

### 47.8 The owner's answers (2026-12-27)

All four as proposed.

1. **Peaks apart from the counters, starting again when they are taken?** Proposed: yes. It is one more function in the API, but a peak in `iotc_stats_t` could only run from the start.
2. **A PUBACK that never comes counts as 30 s?** Proposed: yes.
3. **Correct the time connected in the same pull request,** as a commit of its own with its test? Proposed: yes.
4. **Correct the text about the lock, not the code?** Proposed: yes.

### 47.9 Sub-steps

- **47a, done (2026-12-27):** the time connected, with its test, and the text about the lock.
- **47b, done (2026-12-27):** the counters and the peaks, with their tests; HLT-3 and LOG-5 are done. The unit tests' shared fixture checks the two sums of 47.3 after every test that uses it, so also after the ends and results that the older tests bring about.

## 48. The health report's module

Status: **built.** Decided by the owner on 2026-12-27 (48.11); what the building changed is in 48.13. It is step 2 of [health-report.md](health-report.md), section 9, for HLT-2, HLT-4, HLT-5 and HLT-7.

### 48.1 What it is for

The contract says what a device tells about itself, and the client counts its part. Nothing sends it. This module does: every hour, and at once when a problem begins or ends.

**Not here:** the `link` and `cellular` parts (HLT-6). They get a design of their own, tried with a simulated modem (48.12).

### 48.2 Tried before this design

A trial on 2026-12-27: the module without its configuration domain and log events, run through whole days of the unit tests' clock. The trial isn't kept.

| Question | Answer |
|---|---|
| Does the hourly report replace a ping, as the contract wants? | **Not with the contract's rule:** 287 pings a day in place of 288. With 48.4's rule 264, one less for each report |
| What if a problem comes and goes every 10 s, all day? | 288 reports with the contract's 5 minutes. 25 if the wait grows (48.5) |
| What if the server ends the connection at each report, and the session is kept? | **21,284 reconnections a day,** at the tests' short backoff, if the client sends the unanswered report again. 8 on the first day and 1 on the next, if the module gives it up and waits longer each time (48.6) |
| And if the server refuses it with a reason code? | 8 reports on the first day, and the connection stays |
| Does it send while the device is on hold, and stay silent before the registration's answer? | Yes, both |
| Is the uptime right after 60 days, when the clock has wrapped? | Yes |
| Does everything fit in 1,200 bytes? | **Not always:** with every number and name at its longest, the client's part and eight problems alone are 1,460 bytes, and a likely bad case is about 900 before the modem's part (48.8) |
| What does it cost on a Cortex-M4? | 2,700 B of flash and 1,540 B of RAM, 1,200 B of it the message. More than the guess in the contract (48.10) |

The older unit tests of the parts it touches pass unchanged.

### 48.3 The API

A library of its own, `iotc_health` (`src/health/`, `include/iotc/iotc_health.h`). A product that doesn't link it pays nothing.

```c
static iotc_health_t health;                    /* the application's memory, like iotc_t */

iotc_health_config_t cfg = {
    .sections = my_sections, .n_sections = 1,   /* the product's own parts, or none */
    .interval_s = 0,                            /* 0: 3600 */
};
iotc_health_init(&health, &client, &cfg);       /* attaches it: before the first iotc_step() */

/* Any task: */
void iotc_health_work(iotc_health_t *h, uint32_t expected, uint32_t done);          /* added to both */
iotc_status_t iotc_health_problem(iotc_health_t *h, const char *code, bool active); /* begins or ends */
```

- **Work** is added up. An application that reads a sensor each minute calls `iotc_health_work(&health, 1, ok ? 1 : 0)`. If it can hang before the call, it gives the expected work from a timer, and the done work where it is done. Otherwise neither number moves, and the failure looks like a rest.
- **A problem** is a fixed name. Calling with `true` again counts it once more, and sends nothing. The text must stay where it is, as a constant does: only its address is kept. A name the schema doesn't allow gives `IOTC_E_ARG`, and a ninth problem at the same time `IOTC_E_FULL`.
- **Own sections** have the registration's form: a name, a function that writes, and its context. They are written in the client's task and mustn't block.
- **The platform's part** is a new function beside `pal_device_info()`: `iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w)`. The FreeRTOS layer gives the least free memory so far. The Linux layer writes nothing at first: a whole system's free memory says little about this program. **Every other platform layer has to add the function,** if only an empty one, but only if it links the module.

**The calls from other tasks only store,** under the platform's lock, and wake the loop for a new or ended problem. The loop then gives the problem its time: other tasks may not read the platform's clock. The time must be the step's own, not the one the module kept from the step before. In the trial that gave a problem that had just begun an age of 38 s.

### 48.4 When the regular report goes

The contract says: once due, with the next message or in place of the next ping. **On a quiet device that replaces nothing.** An hour is twelve keep-alives of 300 s, so a ping goes at the same moment as the report falls due, just before it.

```
the contract's rule      ping ... ping ... ping+report      24 more transmissions a day
the proposed rule        ping ... ping ... report           none more
                                             └ 1 s before the ping would go
```

**Proposed: the report takes the place of the ping nearest to its time,** up to half a keep-alive early or late.

- **If the device sends something of its own** once the report is due, the report follows it within a second, while the radio is on.
- **If nothing comes** within half a keep-alive after its time, it goes anyway.
- **An interval shorter than the keep-alive** needs none of this: each report goes at its time, and no ping is ever due.
- **The first after a start** goes within a random minute of the registration's answer, and waits for no ping. So does one that fell due while there was no connection: after an outage the whole fleet comes back at once.

The contract's 2.27 MB a month for a device with a modem already counts on this. With its own rule it would be 2.39 MB.

### 48.5 When a problem begins or ends

The report goes at once if the last one is at least 5 minutes old. Otherwise it waits until then, and says the latest.

**Proposed: the wait doubles with each such report in a row,** 5, 10, 20, 40 minutes, up to the interval, and is 5 minutes again after a regular one. Without it, a loose contact costs 288 reports a day, about 10 MB a month with a modem. The first change still goes at once. The price: the end of a short problem may be told 10 minutes later.

**A problem that is over before anyone was told** would never be seen, as `problems` lists what is wrong now. It would be exactly the kind that comes and goes. **Proposed: it stays in the list with a new field, `ended_s`,** how long ago it ended, until one report with it has been acknowledged. No release sends the report yet, so the field breaks nothing.

### 48.6 One report on its way

- **At most one at a time,** at QoS 1. It takes one of the client's four places for unacknowledged messages, for as long as the PUBACK takes. If there is no room, the application's messages come first, and it tries again a second later.
- **It is written when it is sent,** so it always tells the present.
- **If the connection ends before the PUBACK, the module gives it up,** and later writes a new one. Otherwise the client would send the old one again on each connection. A server that ends the connection because it doesn't allow the topic, as AWS IoT Core is said to do, would then end every connection.
- **After a report without PUBACK, or refused,** the next waits 5 minutes, then twice as long each time, up to a day.
- **Nothing is lost with it:** counters run on, the module keeps the peaks for the next report (47.4), and ended problems stay in the list.
- **A server without QoS 1** gets no report. The log says so.

### 48.7 What the core gives the module

The module interface doesn't tell enough yet. Three small additions, for modules only:

```c
/* Connected, and each module that shut the gate has opened it or holds it:
 * the registration was answered, stored or hold. */
bool iotc_module_may_tell(const iotc_t *c);
/* When the last packet went or came, the keep-alive, and when the next ping goes. */
void iotc_module_traffic(const iotc_t *c, iotc_traffic_t *out);
/* Don't send this message again; its result is reported. Only while not connected. */
void iotc_module_give_up(iotc_t *c, uint32_t id);
```

A fourth, `iotc_module_name_ok()`, was the registration module's own: the check of a section's or a code's name.

**So the module doesn't need to know the registration.** It asks about the gate, which is open in a product without registration.

The JSON writer gets numbers with a sign (`iotc_json_i32()`, for dBm and degrees) and lists (`iotc_json_arr()`, for `problems`).

### 48.8 If it doesn't fit

The parts are written in this order: the client's, the work, the problems, the platform's, the product's own. **What doesn't fit is left out whole,** and the next is tried. A problem that doesn't fit is left out alone. So a report always goes, and is always valid.

The log names what was left out. The report itself doesn't: the maker sees in the tests whether the product's own parts fit. `IOTC_HEALTH_PAYLOAD_MAX` (1,200) can be set lower to save RAM, not higher (HLT-7).

### 48.9 The `health` domain, and the log

**The cloud sets the interval** in a configuration domain, as the forwarder's rules: `iotc_health_recon_domain(&health)` gives it, and the application adds it to its list. The content is `{}` or `{"interval_s": 300 to 86400}`, with a schema in `api/schemas/recon/domains/`. It is kept over a restart like the others, and `{}` gives the application's interval back. A new interval counts from the last report. A product with the simple model sets its interval in the application.

**The log** gets a module `health`, number 7, and three events:

| Event | Level | Says |
|---|---|---|
| `health.sent` | debug | Why: start, regular, problem, or again after one that failed; its size |
| `health.failed` | warning | Refused, not answered, no QoS 1, or larger than the server takes; and the wait |
| `health.left_out` | warning | Which part didn't fit |

Number 7 is the last that `IOTC_LOG_MODULE_SLOTS` (8) has room for. The next module has to raise it.

### 48.10 What it costs, and the tests

| | Flash | RAM |
|---|---|---|
| The module | 3,912 B | 1,552 B: the message 1,200, the rest 352 |
| The JSON writer, if the registration doesn't bring it already | 791 B | |
| The core's functions, only if the module is linked | 429 B | |
| The domain, only if it is linked | 220 B | |

Measured with `scripts/size.sh tls12+health`, in which the module has a line of its own, as the registration has. The domain was compiled alone. **The module is about 1,400 B of flash more than in the trial** (2,430 B, and a guess of 500 B for the domain and the log): the log events, the waits after a report that failed, and leaving parts out whole. The core, coreMQTT and platform layer are at 30,048 B with it, with 2,720 B left of MEM-2's 32 KiB, and 6 B larger than before without it.

**Tests,** each to be seen to fail without its part:

| Test | What it shows |
|---|---|
| Whole days: quiet, busy, with keep-alives of 60, 300 and 1,200 s, and without | One ping less for each report; never more than half a keep-alive from its time |
| Each problem case: begins, ends, both within the wait, comes and goes all day, a ninth | 48.5 |
| Not acknowledged, refused, connection ended at each report, session kept or not | 48.6, and that peaks and ended problems come again |
| No room, and the application's messages waiting | The application's go first |
| Before the answer, `stored`, `hold`, `refused`, and without registration | Who may tell |
| Everything at its longest | Never over 1,200 bytes, and valid |
| Other tasks calling, on real threads | The lock (48.13) |
| Every report the tests make | Valid by the schema |
| 60 days, over the clock's wrap | The times |
| The system tests, with a real broker | The report arrives, on hold too, and the domain changes the interval |

**What changes for others:** nothing breaks for a product without the module. The contract's timing rule and `ended_s` change in `health-report.md`, HLT-5, the schema and the AsyncAPI document.

**What it doesn't solve:** if the client's own task hangs, nothing is sent. Only the cloud can notice that silence, and the watchdog end it. And whether the forwarder adds a summary, such as a stall that is going on, stays open (10.1).

### 48.11 The owner's answers (2026-12-27)

All six as proposed.

1. **The report in place of the ping nearest to its time,** up to half a keep-alive early or late, in place of the contract's rule (48.4)? Proposed: yes. Otherwise it saves nothing on a quiet device.
2. **The wait between problem reports doubles up to the interval** (48.5)? Proposed: yes. A flapping problem then costs about as much as none.
3. **A new field `ended_s`** for a problem that ended and hasn't been told (48.5)? Proposed: yes.
4. **A report without PUBACK is given up when the connection ends** (48.6)? Proposed: yes. Sent again, it could keep a device from ever staying connected.
5. **1,540 B of RAM,** more than the 1 KB guessed (48.10)? Proposed: yes. Most is the message itself, only products with the module pay it, and it can be set lower.
6. **`link` and `cellular` as the next design,** with a simulated modem? Proposed: yes. The modem's part is the largest and the one most used in the field, and should be tried before it is fixed.

### 48.12 Sub-steps

All three done.

- **48a:** the JSON writer's and the core's additions, with their tests.
- **48b:** the module, `pal_health()`, the log events, and the contract's changes (HLT-2, HLT-4, HLT-7).
- **48c:** the `health` domain, and the system tests (HLT-5).
- **After it:** the design of `link` and `cellular` (HLT-6), then the report in both reference applications.

### 48.13 What the building changed

- **An interval shorter than the keep-alive** has no "half of the shorter one" (48.4). With that, each report would have gone half an interval late, always.
- **`iotc_module_quiet()` became `iotc_module_traffic()`** (48.7): the module needs the keep-alive too, to know how early a report may go.
- **`app` is left out until the application has called `iotc_health_work()`.** Zeros would say "no work was due". A missing part says that the application gives none (HLT-4).
- **Giving up a message whose session is lost** must not cancel another one: the server may have used its packet ID again. A test found it before the module used it.
- **The lock is tested on real threads, not under the thread sanitizer.** The sanitizer doesn't start in the container: it failed 52 times in 60, because it needs addresses that aren't random, and a container may not switch that off. The test counts instead: 240,000 calls from other tasks while reports go, and none may be lost. Without either lock it fails. **It is weaker:** the sanitizer would also see a race that did no harm in that run.
- **40 mistakes were put into the module and the core's part on purpose,** one at a time. The tests found 36. The four others showed what wasn't tested: a short outage, one of more than 49 days, the lock around the problems, and a problem that ends at the message's last byte. Now they find all 40.
- **`iotc-ref --health`** came with it, for the system tests: the telemetry is its work, and a sensor that fails its problem. The firmware's follows with step 3 of [health-report.md](health-report.md), section 9.

## 49. The connection's and the modem's parts

Status: **decided** by the owner on 2026-12-27 (49.11), and built; 49.13 says what changed meanwhile. It is step 3 of [health-report.md](health-report.md), section 9, for HLT-6 and HLT-9.

### 49.1 What it is for

The contract has two parts that nothing writes yet. `link` says what the device is connected with, and how well that works. `cellular` says why a mobile connection fails: the radio, the network, or the data connection (the PDP context).

**Not here:** `wifi`, until a product needs it. And the client doesn't act on any of this: it connects and waits as before.

### 49.2 Tried before this design

A trial on 2026-12-27, on the unit tests' clock: both parts, a simulated modem that answers as [Quectel's BG95 manual](https://sixfab.com/wp-content/uploads/2023/05/Quectel_BG95BG77BG600L_Series_AT_Commands_Manual_V2.0.pdf) says, and a small driver that reads its text. The modem kept its own record of what happened, and that was compared with the last report. Three runs of 2.6 to 2.8 simulated days, each with 30 random events: no coverage, a short loss, the operator ending the connection, a refusal, a new cell, 2G and back, a crash. The trial isn't kept.

| Question | Answer |
|---|---|
| Are the counts right? | **Yes, all,** whichever order the modem tells things in. The causes too, where the modem gives them |
| Are the times right? | Yes, but for a crash: the 15 s before anyone noticed it are missing. So are the bytes since the driver last asked, at most 0.4% |
| What goes wrong most easily? | **A driver that takes 4G's and 2G's registration apart.** Each move between them then looks like an outage: 33 in place of 19 (49.6) |
| Does the contract have a place for everything? | **No:** a modem that crashed is no `radio`, `network` or `pdp` (49.5) |
| Does it fit in 1,200 bytes? | About 810 bytes after such days, without the work, problems and platform's part. **Not after a bad year:** 1,287, and today's rule would leave out the modem's part whole, for just the device that needs it (49.7) |
| Can Linux count resent segments? | Yes, `TCP_INFO`, also after the connection has died. With 10% and 30% of the packets dropped on purpose it gave 10.5% and 30.6%, of the segments with data |
| And FreeRTOS-Plus-TCP? | It has no such counter. A count of the packets that go out gives the same: 288 against 282 and 1,070 against 1,053, where the few more are probably closing segments, sent again after `TCP_INFO` was read. Tried on Linux's packets, not yet in the firmware |
| What does it cost on a Cortex-M4? | `link`: 556 B of flash and 32 B of RAM. `cellular`: 2,624 B and 288 B, only with a modem |

The module's own tests pass unchanged with both parts linked in.

### 49.3 What modems and their libraries tell

| | Signal | Refused by the network | Data connection lost | Data used |
|---|---|---|---|---|
| **BG95,** AT commands (manual above) | `AT+QCSQ`: strength and quality, the SINR in fifths of a dB | `+CEREG: 3` comes by itself; the cause only when asked, with `AT+CEREG?` | `+CGEV: PDN DEACT`, **without a cause.** After `+CGEV: NW DETACH` it doesn't come at all | Not found in the manual |
| **nRF91,** AT commands | `%CESQ` and `%XSNRSQ`, Nordic's own | [`+CEREG`](https://docs.nordicsemi.com/r/bundle/ref_at_commands_nrf91x1/page/ref/at_commands/nw_service/cereg_read.html), with the cause in its mode 5 | [`+CGEV`](https://docs.nordicsemi.com/r/bundle/ref_at_commands_nrf91x1/page/ref/at_commands/packet_domain/cgev.html), and the cause apart, as [`+CNEC_ESM`](https://docs.nordicsemi.com/bundle/ref_at_commands/page/REF/at_commands/mobile_termination_errors/cnec_set.html) | `%XCONNSTAT` collects statistics; which ones wasn't looked up |
| **[FreeRTOS's cellular library](https://github.com/FreeRTOS/FreeRTOS-Cellular-Interface/blob/main/source/include/cellular_types.h)** | `rsrp`, `rsrq`, `sinr`, `rssi` | The cause, in the service status | A callback | Nothing |
| **ModemManager,** on Linux | [`rsrp`, `rsrq`, `snr`](https://www.freedesktop.org/software/ModemManager/doc/latest/ModemManager/gdbus-org.freedesktop.ModemManager1.Modem.Signal.html) | [`NetworkRejection`](https://www.freedesktop.org/software/ModemManager/doc/latest/ModemManager/gdbus-org.freedesktop.ModemManager1.Modem.Modem3gpp.html), since 1.24 | [`ConnectionError`](https://www.freedesktop.org/software/ModemManager/doc/latest/ModemManager/gdbus-org.freedesktop.ModemManager1.Bearer.html), a name and a text | `total-tx-bytes`, `total-rx-bytes` |

**So:**

- **They tell states and events, not counts.** In the contract's sketch each driver would count for itself: six counters, the times and the last loss. Every product would write that again, and each a little differently.
- **Every field may be missing,** the causes most often. `pdp_drops` above the sum of `pdp_causes` is normal.
- **The number of refusals is a least number.** A modem that is refused again and again may say so once, as its status doesn't change.

### 49.4 The API for `link`

```c
typedef enum { IOTC_HEALTH_LINK_ETHERNET = 1, IOTC_HEALTH_LINK_CELLULAR, IOTC_HEALTH_LINK_WIFI, IOTC_HEALTH_LINK_OTHER } iotc_health_link_t;

/* Any task: what the device uses now, and whether it has a network. */
void iotc_health_link(iotc_health_t *h, iotc_health_link_t type, bool up);

/* The platform layer: TCP segments sent with data, and those sent again, since the start. */
iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent);    /* IOTC_E_NOT_FOUND: not known */
```

- **The application says when the network comes and goes,** from where it hears of it: Plus-TCP's network event hook, or the interface's state on Linux.
- **With a modem as the only connection it needs no call:** the module takes the state from the modem's part. Once called, only the call counts, so a device with the modem in reserve says what it uses.
- **Another type than before counts as a switch.**
- **The wait for the first network after a start isn't a loss.** Every modem needs some seconds for it.
- **Without a call and without a modem there is no `link`.**

**The segments:** the socket is the platform layer's, so it counts them. Linux reads `TCP_INFO` when a report is written and before it closes a socket, and adds up. On FreeRTOS, Plus-TCP's trace macro `iptraceNETWORK_INTERFACE_OUTPUT` sees each packet. The board's `FreeRTOSIPConfig.h` sends it to a function of ours, which compares sequence numbers. A board that doesn't set the macro has no counts. The same goes for a modem that does TCP itself, as with the sockets of FreeRTOS's cellular library.

**`segments` should count those with data only.** Pure acknowledgements are never sent again. With them the trial's 10% looked like 9.4%, and a device that mostly receives would look much better than it is. The schema's text will say so.

### 49.5 The API for `cellular`

A header of its own, `iotc/iotc_health_modem.h`, and storage of its own: a product without a modem doesn't pay for it.

```c
static iotc_health_modem_t modem;
iotc_health_modem_init(&modem, &health);            /* after iotc_health_init() */

/* Any task. None blocks: they only store, under the platform's lock. */
void iotc_health_modem_state(iotc_health_modem_t *m, const iotc_health_modem_state_t *now);     /* at each change */
void iotc_health_modem_refused(iotc_health_modem_t *m, iotc_health_layer_t layer, uint8_t cause);
void iotc_health_modem_restarted(iotc_health_modem_t *m);
void iotc_health_modem_signal(iotc_health_modem_t *m, const iotc_health_signal_t *s);           /* NULL: finds no network */
void iotc_health_modem_data(iotc_health_modem_t *m, uint32_t tx_bytes, uint32_t rx_bytes);      /* as the modem counts */

typedef struct {
    bool registered;            /* with the network, by any technology */
    bool data;                  /* the data connection is there */
    bool asked;                 /* the device ended it itself: no loss */
    bool roaming;
    uint8_t tech, address;      /* 0: not known */
    uint8_t cause;              /* why something was lost; 0: not known */
    char operator_code[7];      /* "": not known */
    uint32_t cell;              /* only compared with the last one, never told */
} iotc_health_modem_state_t;
```

**The driver says what the modem said, and the module counts.** This replaces `iotc_health_cellular()` and `iotc_health_link_lost()` of the contract's sketch. From these calls the module gets the counts, the time with each technology, the lowest SINR and the last loss.

- **`registered` and `data` are kept apart,** as the modem tells them apart, and in any order. The connection is up while both are true. A short loss of coverage often leaves the data connection standing: it is then an outage, but no `pdp_drops`.
- **`last_loss.layer` is the lowest one that failed** during the outage: `pdp` becomes `network` if the registration goes too, and `radio` if the modem then finds no network.
- **A cause may come before or after the loss.** The driver keeps an early one for its next call. A late one goes in a call with the same state.
- **A crashed modem counts in `modem_resets` alone,** not as a lost registration and data connection as well. **The contract needs a new layer, `modem`,** number 3. Otherwise the last loss would blame the network. No release sends the report yet, so it breaks nothing.
- **The modem's byte counts may start again:** a smaller number than before means that. In the report a kilobyte is 1,000 bytes.
- **The levels are told only if they are new** since the last acknowledged report. A driver that has died would otherwise show the same good signal for ever. The levels in `last_loss` are the last ones before it.
- **The times are the loop's,** as a problem's (48.3): the calls wake it when something begins or ends.

**Nothing about places (HLT-9):** the cell's number stays in RAM, to be compared. A test looks for it in every report.

### 49.6 Rules for a driver

They go into health-report.md, section 3.

1. **Run in a task of its own.** `AT+QCSQ` may take 0.3 s, and other commands of the BG95 up to 3 minutes.
2. **Ask for the modem's own messages** (`AT+CEREG=2`, `AT+CGREG=2` for 2G, and `AT+CGEREP=2`) and pass them on at once. Asking once a minute misses what is shorter.
3. **`registered` is true if any technology says so.** On a move from 4G to 2G, `+CEREG: 0` and `+CGREG: 1` belong together.
4. **After `NW DETACH`,** or when the modem starts anew, the data connection is gone, though nothing else says so.
5. **Read the signal soon after the client has sent something,** while the radio is on, and once when the registration is lost: only then can the module tell `radio` from `network`.
6. **Give only 3GPP's causes.** With `<cause_type>` 1 the number is the maker's own: give 0.

### 49.7 If it doesn't fit

48.8 leaves out a part whole. **For `cellular` that is wrong:** its lists grow with the trouble. A made-up but likely device after a bad year, with two problems, seven different refusals and six causes, needs 1,287 bytes.

**Proposed: the modem's part gives up its groups one by one.** First come the state, signal and counters. Then each of `last_loss`, `rejects`, `pdp_causes` and `tech_s`, in that order, if it fits. That device's report then has 1,168 bytes, without the last two. The counters run on, so what is left out one hour isn't lost: it goes when there is room.

The order of the parts becomes: the client's, the work, the problems, `link`, the platform's, `cellular`, the product's own. The platform's few bytes come before the modem's many.

A product with a modem should leave `IOTC_HEALTH_PAYLOAD_MAX` at 1,200. The log names what was left out, as today.

### 49.8 The simulated modem, and an example driver

**`tests/system/modem.py`** answers AT commands on a pseudo-terminal, and a test tells it what happens: no coverage, a refusal, an ended data connection, a crash. It answers slowly on purpose where the manual allows it.

**`iotc-ref --modem DEVICE`** gets a small driver, `app/ref_modem.c`, for the BG95's commands. **It is an example, not a product's driver:** it only watches, and the client's data still goes over the computer's own network. Whoever writes a driver starts from it, and the rules of 49.6 are tested on it.

**What a simulated modem can't show:** what real ones do differently from their manuals, and what the values mean in a bad place. The pilot does (health-report.md, section 9).

### 49.9 Tests

Each to be seen to fail without its part:

| Test | What it shows |
|---|---|
| Random days with the simulated modem, compared with its own record | Every count and time |
| Each loss, with the messages in each order, and the cause before, after or never | 49.5 |
| Moves between technologies | No outage, and the time with each |
| Ended by the device itself; a crash; byte counts that start again | What counts, and what doesn't |
| Levels given once, and never again | They are told once |
| A bad year, and each length around the limit | 49.7: always valid, never over 1,200 bytes |
| Ethernet with the modem in reserve; a switch | `link` and `cellular` apart |
| Calls from other tasks, on real threads | The lock, as in 48.13 |
| The cell's number in no report | HLT-9 |
| Segments with packets dropped on purpose, on Linux; the packet count on FreeRTOS, with given packets | 49.4 |
| The system tests: `iotc-ref` with the simulated modem, slow and crashing | The report arrives, and the loop's longest step stays short |

### 49.10 What changes for others

- **Every other platform layer has to add `pal_segments()`,** if only to say "not known", and only if it links the module.
- **The contract:** the new layer `modem`, and clearer texts for `segments`, `downs`, `registrations_lost` and `rejects`. No number changes.
- **Nothing on the wire** for a product that calls none of this.

### 49.11 The owner's answers (2026-12-27)

All six as proposed.

1. **The driver says what the modem said, and the module counts** (49.5), in place of the contract's sketch? Proposed: yes. It is less work for each product, and the numbers mean the same in all of them.
2. **A crashed modem counts only as a reset, and `last_loss` gets the layer `modem`** (49.5)? Proposed: yes.
3. **The modem's part gives up its groups one by one,** and the platform's part goes before it (49.7)? Proposed: yes.
4. **The levels only if they are new since the last report that arrived** (49.5)? Proposed: yes. An old good signal misleads more than none.
5. **The example driver in `iotc-ref`** (49.8), and no driver as a supported part of the library? Proposed: yes. Modems differ too much, and drivers for them exist.
6. **Resent segments on FreeRTOS counted through Plus-TCP's trace macro** (49.4)? Proposed: yes. The alternative is to leave them out there, and with them the only measure of quality that is the same for every connection.

### 49.12 Sub-steps

- **49a:** `link`, with `pal_segments()` in both platform layers, and the contract's changes.
- **49b:** `cellular`, with the simulated modem in the unit tests (HLT-6, HLT-9).
- **49c:** the example driver, the simulated modem on a pseudo-terminal, and the system tests.
- **After it:** the report in the reference firmware (health-report.md, section 9).

### 49.13 What building it changed

- **A cause belongs to the layer that gave it.** The state's `cause` is only the data connection's. When the last loss moves to a lower layer, its cause goes: 36 means one thing for the data connection and another for the network. A refusal's cause becomes the loss's, if that has none.
- **A restart during an outage doesn't change the layer.** It is mostly the cure, as when the device resets a modem that found no network. Only one that began the outage is `modem`.
- **Levels survive a report that didn't arrive,** the lowest SINR too, and come with the next.
- **On FreeRTOS, a new connection from a port used before begins anew.** Otherwise its first segments could all look like repeats.
- **The FreeRTOS platform layer grew by 246 B,** to 2,130 B, for the count of segments; MEM-2's check counts them now.
- **The example driver** counts a restart once, though a modem on USB shows it twice, by its port going and by `RDY`; and none for the start it sees first. It can't know a data connection that was refused, as it opens none.
- **Its limit:** a loss that is over before both questions are answered, in well under a second, isn't counted. Without the questions, each move between technologies would be.
- **What it costs now:** 3.0 KB of flash and 236 B of RAM for the modem's part, and 0.5 KB for `link`.
- **Not tested:** segments sent again on a real lossy network, in the automatic tests. Linux's number is the kernel's own, compared once by hand (49.2), and the count on FreeRTOS gets given packets.

## 50. The health report in the reference firmware

Status: **decided** by the owner on 2026-12-28 (50.8), and built; 50.10 says what changed meanwhile. It is step 4 of [health-report.md](health-report.md), section 9.

### 50.1 What it is for

`iotc-ref` sends the report, the reference firmware doesn't yet. The firmware is what an integrator starts from on a microcontroller, and the only place where the report's cost, its stack and the connection's part are seen on FreeRTOS.

It also settles the board's second keep-alive, TCP's own, which cancels what the 300 s of MQTT's save (health-report.md, section 7).

**Not here:** the modem's part, as the board has none, and no new fields. The contract doesn't change.

### 50.2 Tried before this design

A trial on 2026-12-28, in QEMU, with the report built into a copy of the measurement firmware. QEMU can pull the board's network cable while it runs. The trial isn't kept.

| Question | Answer |
|---|---|
| Does the report work there? | **Yes.** The first had 416 bytes and was valid, with a failing sensor as its problem |
| Is a pulled cable told rightly? | Yes, if the board is asked. Out for 8 s: `downs` 1, `down_s` 9, and 18 segments sent again. Out for 40 s: `downs` 1, `down_s` 40, and the lost connection in `client` |
| **Does Plus-TCP say that the cable is out?** | **No.** This board's driver never reports it, so the network event hook, as 49.4 has it, would say "up" for ever. The driver can be asked, and then answers rightly |
| What does it cost? | 50.6 |
| **What does the TCP keep-alive find that the client doesn't?** | An idle connection that died, sooner. Nothing else (50.4) |
| **Does it hold a socket for less time?** | **No.** Architecture's R-19 says so, and is wrong (50.5) |

### 50.3 What the firmware reports

- **A setting, `TAG_HEALTH`,** at the end of the list, off by default as `--health` is in `iotc-ref`: a cloud must allow the topic first. With the registration on, the `health` domain is there too, so that the cloud can change the interval.
- **The work** is the telemetry: each message due is expected, and done if every sensor was read. **The problem** is `sensor_read`, as in `iotc-ref`. While the device isn't connected no telemetry is due, so none is expected.
- **The work is counted by the task that does it,** against the rule in health-report.md, section 3. If that task hangs, both numbers stand still. Here the watchdog restarts the board after 30 s, long before the next hourly report. A comment in the code says so, as a product without such a watchdog needs a timer.
- **`ref_telemetry()` will say whether every sensor was read.** `iotc-ref` searches the message for `:null` instead. On the board that search alone brings 1,468 B of the C library.
- **The connection** is Ethernet. The board layer gets `board_net_up()`, which asks the driver for the cable's state, and the telemetry task asks it once a second. Shorter losses aren't seen. A board whose driver reports the change can use the event hook, and a comment says so.
- **The platform's part** is the least that was free of FreeRTOS's heap. Mbed TLS's pool is apart, and not in it.

### 50.4 The second keep-alive

Measured with Plus-TCP's 20 s, without it, and with 1,500 s, which is longer than the longest MQTT keep-alive the cloud can set:

| | 20 s, as now | Off | 1,500 s |
|---|---|---|---|
| An idle connection | A probe and its answer, 80 bytes, every 23 s: **about 9 MB a month** | Nothing | Nothing |
| The other end is gone, and the device idle | Found after 87 s, in one run | By MQTT's ping: at most the keep-alive and 5 s, so **305 s** with 300 s. Measured with 30 s: 33 s | As off |
| The same, with a message waiting | 31 s, by the client's own limit | 31 s | 31 s |
| The close was lost, the other end answers, the device idle | At the next probe, so within 23 s | At the next ping | At the next ping |
| The same, with a message to send | At once | At once | At once |
| The heap's peak with two sockets | 16,696 B | 16,680 B | 16,696 B |
| Flash | | 192 B less | |

**Off.**

- **MQTT's keep-alive does the same work,** and the cloud can set it for each device. The time to find a dead idle connection is then the one chosen for it, 300 s, and not another that nobody chose.
- **Linux is so already:** its platform layer doesn't turn TCP's keep-alive on.
- **Plus-TCP has it off by default.**
- **A long interval gives nothing.** Each packet starts its time again, so behind MQTT's pings it never fires.

**What speaks against it:** a command to a quiet device waits longer if the connection has died, up to 305 s in place of 87 s. A product that can't have that sets a shorter MQTT keep-alive. **One with MQTT's keep-alive at 0 needs TCP's:** otherwise nothing finds a dead idle connection. The comment in `FreeRTOSIPConfig.h` will say so.

### 50.5 Two sockets at once

R-19 says that the old socket stays until Plus-TCP's keep-alive ends it. **The trial shows another cause.** When the client gives a connection up, the platform layer lets the old socket finish for up to 2 s (`CLOSE_LINGER_MS`), so that the last bytes get out. The client often connects again within that time, and the new socket is then the second. The peak came with each of the three settings, when the network was back just as the client gave up. It didn't come in about 1,070 ordinary drops.

**So turning the keep-alive off costs no memory,** and the owner's decision of 2026-12-12 stands: an integrator's heap has room for a second socket. Only R-19's explanation, and the same words in health-report.md and `test_memory.py`, need correcting.

**Not proposed:** closing the old socket at once if the other end is silent. It would lower the peak by 6.4 KB. But the platform layer would have to be told why a connection ended, and each platform would change.

### 50.6 What it costs

| | Flash | RAM |
|---|---|---|
| The module and its domain | 4.3 KB | 1,584 B |
| The rest: the firmware's own code, the client's and platform layer's additions | about 0.6 KB | 80 B |
| **Together** | **about 4.9 KB** | **1.7 KB** |

The trial added 6.4 KB of flash, with the 1.5 KB of the search that 50.3 avoids. The firmware has the JSON writer already, for the registration.

- **There is room:** the image was 218 KB of the 318 KB an update may have.
- **The client task's stack:** 2,804 B used of 6,144. The heap's peak didn't change.
- **MEM-1 stays as it is.** The report's RAM is given beside it, as the registration's is. Counted in, the client would be at 50,830 B of 53,248.

### 50.7 Tests

In `tests/firmware`, each to be seen to fail without its part:

| Test | What it shows |
|---|---|
| The first report, with a failing sensor | It arrives, valid, with the work and the problem |
| The cable pulled, for a time shorter and longer than the client's limits | `downs`, `down_s` and `resent` |
| The `health` domain | The cloud changes the interval |
| Without `TAG_HEALTH` | No report, and no domain |
| An idle connection watched for longer than 23 s | Not a packet (50.4) |
| The network gone while idle, with a short MQTT keep-alive | The client finds it by itself |
| The network back just as the client gives up | At most two sockets, and one again afterwards (R-19) |

- **`scripts/memory.sh firmware`** gets the report's sizes, with the report on in one of its runs, and at least 1,000 reconnects once, as MEM-4 asks.
- **Two existing tests rely on the 20 s:** `test_ref.py` waits 30 s for a drop, and `test_memory.py` 45 s. In December's first runs, QEMU's network lost about 1 close in 100. The trial saw none, so **what happens then without the keep-alive isn't measured for those tests.** They get a short MQTT keep-alive.

**What QEMU can't show:** a real cable's bad contact, and a real driver's answer to it.

### 50.8 The owner's answers (2026-12-28)

All five as proposed.

1. **TCP's own keep-alive off on the reference board** (50.4)? Proposed: yes. An idle device then sends about 9 MB a month less, and a dead idle connection is found after at most 305 s in place of 87 s.
2. **The cable's state asked from the driver once a second** (50.3)? Proposed: yes. The alternative is the event hook alone, which on this board never says "down".
3. **The work counted by the telemetry task itself,** with the watchdog for a hang (50.3)? Proposed: yes. The alternative is a timer, which is the general rule but shows nothing more here.
4. **`TAG_HEALTH` off by default** (50.3)? Proposed: yes, as in `iotc-ref`.
5. **The old socket's 2 s left as they are,** and R-19's explanation corrected (50.5)? Proposed: yes.

### 50.9 Sub-steps

Both done.

- **50a:** the TCP keep-alive off, R-19 and health-report.md corrected, and the tests that relied on it.
- **50b:** the report, `board_net_up()`, the tests with the cable, and the sizes in the memory report.
- **After it:** a pilot with real modems (health-report.md, section 9).

### 50.10 What building it changed

- **It costs 4.8 KB of flash and 1.7 KB of RAM,** as the trial said: 4.7 KB of the flash is the module and its domain. The client task's stack is at 2,800 B, no more than before.
- **The FreeRTOS platform layer is at 2,232 B:** the firmware now links its two functions for the report, 102 B. MEM-2's check counts them for every product, also one without the report, and has 2,801 B left.
- **The tests can pull the network cable, and see the packets** (`tests/firmware/lan.py`). A board's own tests skip them, by the capability `cable`.
- **"Not a packet" is not quite so.** On Ethernet the network stack still asks for its gateway's address now and then (ARP). The test allows that.
- **1,000 reconnects without TCP's keep-alive** left the memory as it was, and none needed a second socket. A test of its own now makes the second one (R-19), which chance had to show before.
- **Five mistakes were put into the firmware on purpose,** and the old 20 s once: the cable always in, failed work counted as done, no problem told, no domain, and the report always on. The tests found all six.
- **Not tested:** a real cable and a real board's driver, and a close lost by QEMU's network without TCP's keep-alive, as it didn't lose one.

## 51. MISRA C, where it is practical

Status: **decided** by the owner on 2026-12-28 (51.7), and built, for CODE-2; 51.9 says what changed meanwhile.

### 51.1 What it is for

MISRA C:2012 is a set of rules for C in systems that must not fail: 143 rules in its first edition, and some more in its amendments. Many of them close the same holes that attackers use: values cut short by a conversion, a forgotten return value, a `switch` that falls through. CODE-2 asks for the rules where they are practical, with the deviations documented.

**Not a claim of compliance.** That needs an answer for every rule, also the ones that no tool can decide, and a record for each deviation. Here the rules are a check on new code, and the documents say "guided by MISRA C:2012", no more.

**The rules' text isn't free** to copy. The rules are named here by number, in our own words.

### 51.2 Tried before this proposal

A trial on 2026-12-28, on lean's own code in `src/`, `pal/` and `include/`, about 23,000 lines, in the three builds that the `cppcheck` step reads: MQTT 5, MQTT 3.1.1 and the firmware. The checker is cppcheck's own MISRA part, which the container has already. The reference applications, the tests and the libraries weren't in it.

| Question | Answer |
|---|---|
| How much of MISRA can the checker see? | It has checks for 120 of the 143 rules, and for 11 of the amendments' |
| How many of those does our code follow already? | **80 of the 131 have no finding.** Among them: no recursion, no fall-through, no shift past the type's width, no variable-length array, no `atoi()` |
| How many findings do the others have? | 2,810, by 51 rules. Two rules give 1,650 of them: one `return` in each function (15.5), and parentheses where the precedence is known (12.1) |
| **Did it find a bug?** | **None in the findings that were read,** which are samples from the rules with many, and all from most of the small ones |
| Is a return value ignored somewhere? | Only those of `memcpy()`, `memset()` and `memmove()`, which say nothing: 199 places |
| Does it catch what it should? | 22 violations were planted, of a rule each. All but one were reported, six of them by cppcheck's ordinary checks and not under the rule's number. The one is a jump backwards (15.2), which was reported as a `goto` (15.1). It can miss a finding when much stands on one line |
| What do GCC's conversion warnings add? | `-Wconversion` and `-Wsign-conversion`, which the build doesn't use, warn in only 5 places in this code. All five are harmless. They look for the same as rule 10.3, and more reliably |
| What does it cost? | The three cppcheck runs take 26 s with the rules and 6 s without, at the same time on 8 cores. Not measured on GitHub's machines |

The checker needs two things to see properly: the libraries' headers, which our build names in a way that cppcheck skips, and `--library=posix`. Without them it reported things that aren't there, and said that its check was incomplete. With them it still says so for names from the system's headers in the Linux files, such as `errno`'s values, the sockets' and c-ares's. That needs a small file of definitions.

### 51.3 What our tools check already

23 rules have no check in cppcheck's MISRA part. Most are covered in another way:

- **The compilers' warnings,** as errors: hidden names (5.3), a missing `return` (17.4), and standard C (1.1).
- **cppcheck and clang-tidy:** variables used before they are set (9.1), code that can't run (2.1), the order of evaluation (13.2), pointers to what is gone (18.6), arrays' limits (18.1), files left open (22.1).
- **The sanitizers and the fuzz targets,** at run time: undefined behaviour (1.3).

### 51.4 The proposal: every rule, less a written list

**All rules that the checker has are on, and each that isn't is on a list with its reason.** A new rule in a later cppcheck is then on until someone decides otherwise. The list is a file that the check reads, so that the document and the check can't differ.

| Group | Rules | Findings | What happens |
|---|---|---:|---|
| Followed already | 80 rules | 0 | On at once |
| To fix | 9.3, 10.1, 10.3, 10.6, 11.8, 14.4 | 25 | On after small changes: 22 places, and 3 in 10.3 are pointers that the checker takes for numbers |
| Right in a few places | 7.1, 8.11, 21.3, 21.6, 21.8, 21.10, 22.8 | 15 | On, with an exception for each file or line. `0600` as a file's mode is one; `malloc()` in the token that QEMU uses is another |
| Return values | 17.7 | 199 | On, except for the three memory functions. **This one matters most for security:** a new call whose result is dropped fails the check, unless it says `(void)` |
| The checker can't see enough | 2.5, 5.5, 5.8, 7.4, 8.6, 8.7, 11.1, 11.4, 12.3, 17.3, 20.7, 20.9, 21.14, 22.10 | 201 | Off. It doesn't know that a library's functions are used by the application, that one of two files is built, what POSIX sets `errno` for, or that a list of variables isn't a comma operator |
| Not for this code | 23 rules, in 51.5 | 2,370 | Off, each with its reason |

**And both conversion warnings on,** for our own library code, after the 5 places are changed. They go where the other warnings are, so every build has them.

### 51.5 The rules left out, and why

| Rules | About | Why not |
|---|---|---|
| 15.5, 15.1, 15.4 | One `return`, no `goto`, one `break` in a loop | The code checks its input and returns at once if it is wrong. One exit would nest the checks, and hide which one failed |
| 12.1, 13.3, 13.4, 17.8, 18.4 | Parentheses, `++` within an expression, assignments used as values, changed parameters, `+` on pointers | Style. Where precedence or the order of evaluation is easily misread, `-Wall` warns already |
| 10.4, 10.8 | Numbers of different kinds together, casts of sums | Nearly all are sizes compared with a plain number, and clocks compared on purpose so that they can wrap. GCC's sign and conversion warnings look for the harmful ones |
| 16.4, 15.7 | A `default` in each `switch`, an `else` at each end | A `switch` over an enum has no `default` on purpose: the compiler then names a value that was forgotten. A `default` would silence it |
| 11.3, 11.5, 19.2 | Casts between object pointers, from `void *`, and unions | How a callback gets its context, and how an event holds its data. Each cast goes back to the type it came from |
| 5.6, 5.9, 8.9, 2.3 | Names used again in another file, where a table stands, unused type names | Names that only one file sees can't collide |
| 14.2, 20.1, 20.5, 20.8 | The form of `for` loops and of the preprocessor's lines | Lists built by macros (the log's names) need `#undef`, and a setting can be a count and a switch in one |

### 51.6 What it doesn't give

- **A clean check isn't compliance** (51.1), and not proof that the code is right. The hostile-server tests, the fuzz targets and the sanitizers stay the evidence for that.
- **The checker is young in places.** It took three-element lists of variables for comma operators, and missed a planted jump. So a rule that is on means "cppcheck finds nothing", not "nothing is there".
- **The libraries aren't covered.** coreMQTT and coreJSON have MISRA settings of their own, for a commercial checker. Mbed TLS and littlefs weren't looked at.

### 51.7 The owner's answers (2026-12-28)

All five as proposed.

1. **Every rule on, less a written list with reasons** (51.4)? Proposed: yes. The other way, a list of chosen rules, lets a new rule pass unseen.
2. **The groups as in the tables,** with 23 rules left out as not for this code? Proposed: yes. The largest, one `return` in each function, would make the code harder to review, not safer.
3. **Fix the 22 places and the 5 conversions, and turn both conversion warnings on?** Proposed: yes. They are small, and new code then can't cut a length short unseen.
4. **Within the `cppcheck` step,** and not as a job of its own? Proposed: yes, as it adds about 20 s here.
5. **"Guided by MISRA C:2012" in the documents,** without a claim of compliance? Proposed: yes. An integrator who needs compliance needs the standard, a commercial checker and a record for each deviation, and can start from this list.

### 51.8 Sub-steps

- **51a:** the 22 places, the 5 conversions, and the two warnings in the build.
- **51b:** the list, the check in the `cppcheck` step, and a test that plants violations and sees them caught, so that a checker that stops working fails the step. CODE-2 is done then.

### 51.9 What building it changed

- **The conversion warnings cover everything we write,** the reference applications and the tests too, as only three more places there needed a change.
- **7 places in the library, not 5.** The trial's GCC run left out the MQTT 3.1.1 build, where coreMQTT takes lengths of 16 bits. There a filter's length was cut without a word. It wasn't a bug, as `iotc_subscribe()` refuses a filter that is longer; now the code says so.
- **Rule 11.8 is on, with an exception for one file.** Its two findings were the checker's mistake, not a lost `const`. So was 7.4 in one file. 17.3 is on without an exception, now that the checker is told what `inet_pton()` is; so is 20.9, whose one finding was in Mbed TLS's settings, which aren't checked.
- **21.6 is off,** not on for a few files: seven files use `<stdio.h>`, for `snprintf()` into sized buffers and for the Linux platform layer's files.
- **An exception that nothing needs any more fails the check,** so the list can only be as long as it must.
- **A name that the checker doesn't know fails it too.** `scripts/misra/posix.h` tells it those that the Linux files need.
- **12 violations are planted** in `scripts/misra/planted.c`, and looked for in each run. Ignoring the result of `iotc_subscribe()` in the library was tried by hand: the check failed, as it should.
- **A new exception shows in the evidence** as a weaker gate (G4), so it needs the owner's `ack`. The list as it begins here is the one agreed above.

## 52. Release 0.7.0

Prepared on 2026-12-28 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2. Its largest part is the health report (sections 47 to 50).

- **The documents:** read against the code changed since 0.6.0. Links, sections and named files checked by a script.
- **Fuzzing:** two readers new since 0.6.0 had no target: the example driver's, of what a modem says, and the health report's, of the interval that the cloud sets. `fuzz_health.c` covers both. It also checks that the report stays valid JSON within its size, whatever the modem said. A limit removed on purpose was found at once, and the 830 reports made from its first inputs all fit the contract's schema. Every target ran 5 minutes without a crash.
- **Coverage:** six floors raised, none lowered.
- **The second broker:** the tests of the health report and of its access rule are marked `emqx`.
- **Budgets:**
  - MEM-1: 49,274 B with the pool as built, 3,974 B within 52 KiB. The 184 B more than 0.6.0 are 84 B of new counters and 100 B of stack. After 1,000 reconnects nothing has grown.
  - MEM-2: the core, coreMQTT and platform layer are 29,969 B, 2,172 B less than 0.6.0 and 2,799 B within 32 KiB. The whole client is 91,679 B. Connecting without `MQTT_Connect()` saved 2.7 KB (section 44); the counters and the segments' count took some of it back.
- **Found on the way:** `scripts/size.sh fwd` no longer built, as nothing ran it. The `size` step does now.
- **Breaking:** two structures grow, in the changelog.

## 53. Old messages wait for the registration

Built on 2026-12-29, after the owner agreed to change the decision of 2026-12-08 (section 15; architecture, R-16).

### 53.1 The fault

A QoS 1 message has no PUBACK when the connection ends, and the cloud holds the device while it is away. On the next connection the client sent the message right after the registration, about a millisecond later, before the answer. The limited policy (section 32) doesn't allow it. Seen in the system tests:

| Server | What happened |
|---|---|
| Mosquitto and EMQX, MQTT 5 | Refused (0x87), and lost. The application was told |
| Mosquitto, MQTT 3.1.1 | Acknowledged and dropped. **The application was told that it had arrived** |
| One that closes the connection, played by the test's proxy | Three connections in a row ended at the same message. Only its expiry or a restart would have ended this |

### 53.2 What it does now

- **The application's kept messages wait for the gate,** as its new ones do. Once the answer is `stored` they go in the order they were first sent, before anything new, with DUP and their packet IDs if the server kept the session.
- **The modules' own don't wait.** They pass the gate the first time too.
- **One that expires while it waits** is reported at the client's next step (`IOTC_PUB_EXPIRED`), and never sent.
- **One more QoS 1 place, for modules only.** Old messages may fill all of the application's for as long as a hold lasts, and the health report matters most then. The place is always there, so a report no longer waits for a busy application either.
- **Without the registration module nothing waits:** no module shuts the gate.

**Is it still MQTT?** Yes, as we read it: a client must send its unacknowledged messages again after a reconnect, and in order. The standard sets no time for it.

### 53.3 What it costs, and what it doesn't do

- **92 B of flash and 52 B of RAM** on a Cortex-M4, for a slot and coreMQTT's record of it.
- **A message can arrive late,** after a hold of weeks. The application's expiry is the limit.
- **If nobody answers registrations, old messages wait too.** Before, a server took them even then.
- **They are kept in RAM,** as before: a restart loses them. The forwarder's come again from its local broker.
- **A server with a small Receive Maximum** counts those that wait, as coreMQTT's records do. If as many wait as it allows, the health report waits with them.
- **Older devices do as before.** The cloud guide, section 3, says what a cloud should expect of them.

### 53.4 What we considered instead

| Way | Why not |
|---|---|
| Correct the cloud guide only | A broker such as EMQX or AWS IoT Core can't be told to take the message and drop it, and the closing server's loop stays |
| Not count the refusal, so that no long wait follows | The message is still lost, and the loop stays |
| Drop old messages when the connection ends | Loses them also when nobody held the device, the usual case |
| Three places for the application instead of four, one for the modules | Costs no RAM, but takes a place from every product |

## 54. A limit on what the application publishes

Agreed with the owner, and built, on 2026-12-29 (MQTT-12, FWD-36).

### 54.1 Why

A fault in an application can make it publish without end. A server may slow the device down and hold it, as lean-iot-gateway does; others store everything until the disk is full. Here the device stops itself first, on any server: `iotc_publish()` refuses what is too much with `IOTC_E_RATE`.

### 54.2 The limit

- **Messages and bytes,** each with a rate and a reserve of so many seconds' worth. What isn't used is saved, up to the reserve, so a burst may go at once.
- **The default:** 10 messages and 32 KB a second, and 60 s of them: 600 messages, about 2 MB. It is on in every device. `iotc_config_t`'s `limit` changes it, and `IOTC_NO_LIMIT` turns it off.
- **Why these numbers:** the gateway slows a device down at 50 messages or 128 KB a second, and holds it after about a minute of that. A loop stops before. The gateway's alarm at 5 a second still shows the fault. They are a first guess, as the gateway's are.
- **Bytes** are the topic and the payload. A message goes if any are left, and what it takes too much is owed: so a message larger than the whole reserve can still go.

### 54.3 What counts

| | Counts |
|---|---|
| The application's messages, once taken | Yes |
| The forwarder's, as the server sees one device | Yes. Over the limit it waits: a stall with the cause `rate`. It doesn't start until the integrator has set both rates (FWD-36) |
| Registration, configuration, health and maintenance | No: a crazy device must still be seen and repaired |
| Old messages sent again | No, they counted the first time |
| Messages refused for another reason, such as a full queue | No |

A new connection brings no new reserve.

### 54.4 What is said of it

- **The log:** one line when it begins, `mqtt.over_limit`, and one when a minute has passed without a refusal, `mqtt.within_limit`, with the count.
- **The health report:** the problem `publish_limit` for the same time.
- **`iotc_stats_t`:** `over_limit` counts the refusals. They aren't in `not_published`, as they were never taken.

### 54.5 What it doesn't do

- **It stops faults, not attackers:** changed software can go round it. The server's limits stay necessary.
- **It can't know which messages matter.** The application's answers to commands count too, so many commands can use up the reserve.
- **Large Linux devices that forward many topics need great care** (the owner's note, 2026-12-29). Their traffic is complex: many machines, bursts, a few topics with most of the messages, and a backlog after each outage. One limit covers all topics, so a chatty one can hold up the important ones. The integrator must set it from measured traffic: [forwarder-guide.md](forwarder-guide.md), section 5. If that isn't enough in practice, the next step is a limit or a priority for each rule.
- **A restart brings a new reserve,** so a device that restarts in a loop isn't stopped by it.
- **Subscribing and reconnecting in a loop** aren't covered.
- **It can't be changed from the cloud.** A wrong limit is repaired with a software update, which it doesn't stop.

### 54.6 What it costs

On a Cortex-M4: 608 B of flash and 48 B of RAM, and 63 B of flash more in the health report. 2,099 B are left of the 32 KiB for the core, coreMQTT and the platform layer. Most of the RAM is `iotc_t`'s: what is left of messages and of bytes, the times, and the setting itself.

## 55. Release 0.8.0

Prepared on 2026-12-29 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2. It carries sections 53 and 54.

- **The documents:** read against the code changed since 0.7.0. Three places were behind: `asyncapi.yaml` still said that no release sends the health report, the architecture left the publish limit out of the forwarder's stalls, and the quick start didn't name `IOTC_E_RATE`. Links, sections and named tests checked by a script.
- **Fuzzing:** no reader of outside data is new. Every target ran 5 minutes without a crash, and 62 inputs joined the seeds.
- **Coverage:** five floors raised, none lowered.
- **The second broker:** the new tests about a server's behaviour are marked `emqx`, but for one whose server is played by a proxy (`test_a_server_that_closes_on_an_old_message_can_still_hold_the_device`).
- **Budgets:**
  - MEM-1: 49,390 B with the pool as built, 3,858 B within 52 KiB, and 116 B more than 0.7.0. After 1,000 reconnects nothing has grown.
  - MEM-2: the core, coreMQTT and platform layer are 30,669 B, 2,099 B within 32 KiB. The whole client is 92,379 B. Both are 700 B more than 0.7.0.
- **Breaking:** in the changelog. The forwarder must be given a limit, and `IOTC_E_RATE` is new.

## 56. More than one name for the server

The owner's decision of 2026-12-29: a device should accept more than one gateway (TLS-12).

### 56.1 Why

A site can have two gateways behind one address: one works, the other takes the address over when it fails. Each has a certificate of its own, whose key can't leave its TPM, so the two have different names. The client compared the certificate with one name, the host's. So a device could trust one gateway, and replacing a broken one meant a visit to each device. [site-gateway.md](site-gateway.md), sections 6.2 and 8.3, has the case.

### 56.2 How

`iotc_trust_t` has `names` and `n_names`, beside the trust anchors, as both say whom the device trusts.

- **With names, the certificate must have one of them, and the host's name counts no more.** The host is what the device looks up and sends as SNI. Otherwise a certificate for the shared address would do, whoever has it.
- **Whole DNS names in subjectAltName, in either case.** No wildcards: `*.gw.example` would be every gateway's, not one's own. No common name either, and no serial number.
- **Everything else is checked as before:** the chain, the dates, and that the certificate is for a server.
- **Without names nothing changes.**

Mbed TLS compares one name. The client's callback, which Mbed TLS calls for each certificate of the chain, decides again for the server's own, and sets or clears only the fault "wrong name".

`iotc-ref` has `--server-name`, up to 4 times, and the reference firmware `TAG_SERVER_NAME`, up to 2 times.

### 56.3 What it doesn't do

- **The list can't be changed while the client runs,** nor from the cloud. The application gives it to `iotc_init()`. A product that keeps it as a setting needs a trial and a way back, as the `mqtt` domain has (RCN-22): a wrong list cuts the device off.
- **It doesn't try the second address.** There is one host, and the network moves its address.

### 56.4 How it was tested, and what it costs

Five unit tests: any of the names, the host's alone, near misses (one with a NUL inside, a wildcard, a common name), a right name with another fault, and lists that are none. The system and firmware tests connect to the second of two gateways, and refuse a certificate for the host itself. Eight faults put into the check on purpose were all found; one of them only after a certificate with a NUL in its name was added.

On a Cortex-M4: 196 B of flash and 16 B of RAM. 1,903 B are left of the 32 KiB for the core, coreMQTT and the platform layer.

## 57. A site's relay, in a tunnel

The first step of [site-connectivity.md](site-connectivity.md), section 7, which the owner approved on 2026-12-29. [relay-guide.md](relay-guide.md) is the integrator's guide.

- **The files are the reference:** `app/site/` has the relay, both ends of the tunnel, the firewall and the name server. The guide explains them, and doesn't repeat them.
- **The test runs the same files.** It changes only the keys and the broker's name. `tests/system/site_net.py` makes three network namespaces, the site's Linux device, a device on its network, and the cloud's end, in a user namespace of their own. So the
  container needs no more rights than before. The machine's kernel must have WireGuard and nftables.
- **The container has five more packages:** HAProxy, WireGuard's tools, iproute2, nftables and dnsmasq. Nothing of them is part of the client.
- **Checked by breaking it:** without the relay's limit for each address, with a firewall that lets everything through, and with an end that listens or connects outside the tunnel, a test fails.
- **What the test can't show:** that the firewall alone stops routing, as routing is off in the test's namespaces too, and what section 9 of the guide lists.
- **Nothing in the client changed.**

## 58. A site gateway's contract: a draft

The second step of [site-connectivity.md](site-connectivity.md), section 7. [site-contract.md](site-contract.md) explains it, for both sides, with the reasons in its section 8. The messages are in [api/asyncapi-site.yaml](../api/asyncapi-site.yaml), and the gateway's two domains, `site` and `readings`, in `schemas/recon/domains/`.

- **It is a draft,** and not part of the public API ([maintaining.md](maintaining.md), section 1), until the reference site has run it.
- **`check_api.py` and the AsyncAPI step check it** like the others. No program here speaks the messages, so no system test does.
- **Nothing in the client changed.** The reference needed one thing from `iotc-ref`: an option that hands these domains to another program (section 59).

## 59. A site gateway's domains, in files

The first part of the reference site ([site-gateway.md](site-gateway.md), section 13). A gateway's site program and store run beside `iotc-ref`, and what the cloud decides for them comes through its connection. `iotc-ref --site-dir DIR` hands it over.

- **Two domains, two files:** `site` in `DIR/site.cbor`, `readings` in `DIR/readings.cbor`. Each is the content as the cloud sent it, so its hash is the cloud's (RCN-6). A file is replaced in one step, and written again at each start.
- **Files, and not messages on the local broker.** The site program needs the list before the broker lets anybody in, and after a restart without the cloud. It also needs no code of ours to read a file.
- **`iotc-ref` checks them whole,** so that a wrong one is refused, the cloud hears it as for any domain (RCN-8), and the last good file stays. It checks what the schemas ask, and three things that they can't: the list has this gateway's own name, no name is on both sides, and no filter takes what a store mustn't have.
- **The empty map doesn't touch a file.** It is what a domain has before the cloud has configured it, and after its record was damaged. Then the site goes on with its last list. To empty a site, the cloud sends a list without devices.
- **A file that can't be written is logged,** `app.site_domain` with `failed`, and tried again at the next start. The device has the content by then and reports so. The cloud sees the difference in the site's state, which names the list in use.
- **Only with `--register` and `--forwarder`:** without them there is no cloud's domain, or no site.
- **In the reference application only** (`app/linux/ref_site.c`). The client's library and its API don't change, and the FreeRTOS firmware has nothing of it.

**Found on the way:** the draft let the cloud ask for `+/#`, which takes `site/batch` too. A store would then have stored its own batches, without end. The rule is in [site-contract.md](site-contract.md), section 4.6, now.

**Tests:** twelve unit tests, a fuzz target's new kind, and three system tests against the forwarder's build, with a list of 680 devices, a rejected list, and domains that are lost. Of 21 faults put into the checks on purpose, one wasn't found at first: a filter with a level after `#`. A case for it was added.

## 60. Release 0.9.0

Prepared on 2026-12-30 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2. It carries sections 56 to 59. The site in lean-iot-cloud-demo needs a release with `iotc-ref --site-dir`.

- **The documents:** read against the code changed since 0.8.0. Two places were behind: the README called the site gateway's contract not built, and the cloud guide didn't name the server's names (TLS-12) where it says what the device checks. Links, sections and named tests checked by a script.
- **Fuzzing:** the only new reader of outside data is `iotc-ref`'s, of a site's two domains, in `fuzz_ref`. Every target ran 5 minutes without a crash, and 265 inputs joined the seeds, 239 of them `fuzz_ref`'s.
- **Coverage:** one floor raised, `transport_tls.c`'s, none lowered.
- **The second broker:** no new test is about a server's behaviour. TLS-12's are about its certificate, and the relay's and the forwarder's have servers of their own.
- **Budgets:**
  - MEM-1: 49,414 B with the pool as built, 3,834 B within 52 KiB, and 24 B more than 0.8.0. After 1,000 reconnects nothing has grown.
  - MEM-2: the core, coreMQTT and platform layer are 30,865 B, 1,903 B within 32 KiB. The whole client is 92,575 B. Both are 196 B more than 0.8.0.
- **Breaking:** three structures grow, for the server's names.

## 61. Commands and orders: once, and not too often

The second step after [command-guide.md](command-guide.md), which the owner asked for on 2026-12-30: CMD-2 and CMD-3, in the reference applications only. The client's library and its API don't change.

**Commands** (`app/ref_commands.h`):

- **What is remembered:** the last 4 commands that switched the LED on, each with its ID, a hash of the whole command and its reply. The hash tells a repeat from another command with the same ID. It is no protection, and needs to be none.
- **A ping isn't remembered.** It is a question, and a flood of them would push out what must be known.
- **`off` isn't checked at all,** neither its ID nor a limit, as it is the LED's safe state. A repeated `off` can only switch off what somebody has switched on since. The other way round would be worse: a back end whose IDs begin again from 1 could not stop the machine.
- **Two limits:** switching on, 10 at once and then one each 6 s; and replies, 6 at once and then one a second. The replies have one because they use the client's publish limit (MQTT-12) together with the telemetry.
- **At most two replies wait for their acknowledgement.** The client has 4 places for the application's (`IOTC_QOS1_SLOTS`), and the other two are the telemetry's and the events'. While two wait, a command is neither done nor answered, but `off`, and uses nothing up. It is counted as refused.
- **When no reply is left, nothing is done** but `off`: nobody would hear of it. The first refusal is still said, and then nothing until there is room.

**Orders** (`app/ref_maint.h`):

| | At once | Then | Why |
|---|---|---|---|
| Restart | 3 | one an hour | An operator can try again. At worst the device still works most of the hour |
| Update | 3 | one each 6 hours | Each writes the whole software. Flash that takes 10,000 of them lasts over 6 years of attack |

- **Only running time counts,** as the device may not know the date. The number used is in storage, and written with the order, so it costs a second small write for each.
- **The last 4 IDs are known,** not only the last one. Before, a device that had done A and then B did A again.
- **Two records.** The last order's is as it was, so an update from an older version, or a way back to it, forgets nothing. The new one has the IDs before it and the counts. It is written first. If the power fails in between, the next start sees that the two differ: the order counts, but wasn't done, so it is done when the cloud sends it again.
- **A damaged record counts as used up,** and an hour opens it again.
- **An installed update's restart isn't counted,** as the update was. An update that isn't taken, as the installer is busy, isn't either.
- **An update that the device refuses for its version is counted,** as it writes to the flash too. So three orders with a wrong version keep the right one waiting, for 6 hours at most.
- **With storage that takes no writes** a restart waits for 10 minutes of running (35.3).

**What it doesn't protect against:** somebody who keeps on sending orders to update can take each place before the operator does. So the one who misuses the right must lose it first. Then the repair waits for 6 hours at most.

**The cost,** in the reference firmware: 2.0 KB of flash and 0.9 KB of RAM, most of it for the last 4 commands with their replies. The client's library doesn't grow.

**The tests** set the clock in the unit tests, so they see hours pass. The system tests send a flood to the real program: before this change 7 of them failed. On the emulated board, three restarts are done and the fourth is refused, and the power fails at each flash operation that keeping an order takes. That last test found a fault in the first form of this: an order counted, but not yet noted as done, was lost, and nobody was told.

**Corrected on the same day.** The first form had only the limits in time, and counted on 8 places. `test_commands.py` failed once on a slow machine, `arm64-tpm`: four replies had taken all the places, and the fifth got `IOTC_E_FULL`. Measured then, with 90 pings and more a second for 12 s:

| Round trip | Replies and readings lost, before | Now |
|---|---|---|
| 300 ms | 3 replies | None |
| 600 ms | 3 replies, 1 reading | None |
| 1.5 s | 12 replies | None |

A reply lost like this was one that the device had promised by doing the command. A command dropped for want of room isn't done, so the cloud's repeat finds nothing half done. A new test holds back every acknowledgement, so it doesn't depend on the machine's speed.

## 62. A limit on changes of the configuration

Agreed with the owner on 2026-12-31 (CMD-4), and built in the client. What the cloud does (62.4, the first two lines) is in the cloud guide. The demo and the gateway have their parts since the same day: 62.11.

### 62.1 Why

The device applies and stores each change that is made for its present state. A back end in a loop, or whoever has its right, can send one after the other without end, and the flash wears out. A page of the flash lasts for 500,000 to 900,000 changes, measured as in 62.7. At 10 changes a second that is about a day.

A fetch, and a change made for another state, write nothing. But each is answered, which costs data.

### 62.2 The limit on changes

- **For each domain, 20 changes at once, and then one each 10 minutes.** What isn't used is saved, up to the 20. A fault in one domain doesn't delay another.
- **The 10 minutes begin with the first that is used.** The domains share one time, to spare 64 bytes of RAM. So while another domain waits for its next change, this one may get its own next one early: 21 at once at the most. In the long run it isn't more.
- **One too many is dropped,** as if it had been lost on its way. Nothing is stored or applied, and it isn't answered. The cloud sends a change again until the device's state shows it ([cloud-guide.md](cloud-guide.md), section 4), so it arrives by itself as soon as there is room. Nothing queues up meanwhile: the cloud sends only the newest content that it wants. Storage that takes no writes is handled the same way today (section 37).
- **The way to off is always open.** A change to the empty map is taken at any time, if the domain isn't empty already. For what sends data or acts, empty means off, and for `debug` and `mqtt` the built-in values (RCN-21). It is the rule that we give for commands: nobody may use up the limit and so keep a machine running ([command-guide.md](command-guide.md), section 3.3). It uses up a change all the same, if need be the next one. So it can't be used to write more, and the change after it waits for 20 minutes at most. If storage refuses to write it, the next try waits for its turn like any other.

What counts:

| | Counts |
|---|---|
| A change that the device goes on to store, also if storage then refuses it | Yes |
| A rebase, which adopts a local edit | Yes, as it writes the record |
| The same change once more | No. It is answered |
| A change made for another state, or with content that isn't valid | No. It is answered, as nothing is written |
| A technician's edit on the device | No. It needs a licence, and a person on the spot |
| The device's own way back to what worked (RCN-22) | No |

### 62.3 The limit on answers

- **At most 20 messages at once, and then one each 30 s,** from the first of them. It covers what this module sends: reports, contents and the audit.
- **An answer waits, and is never lost.** What the device owes is a mark for each domain, so ten fetches are answered once, with what is there then. A full report goes first.
- **While it waits, no message is made,** but for one as the 20 run out, which is thrown away. Each report made takes a number, and each 65,536 numbers cost a write.
- **A healthy cloud hardly notices.** A new device with 16 domains, each changed and answered by itself, sends 17 messages: the full report and 16 answers. If there are more, the last ones come some minutes later.

### 62.4 How the operator hears of it

The device doesn't answer the change, but it isn't silent. Three things together tell the operator, and each works without the others:

| | Who | What the operator sees |
|---|---|---|
| 1 | The cloud keeps a limit of its own, a little below the product's: usually 15 at once for each domain, and then one each 10 minutes | "Too many changes to this device. Wait until 14:20." It is refused before it is sent, so in normal work nobody ever meets the device's limit |
| 2 | The cloud says which changes aren't on the device yet, and since when. If a connected device hasn't taken one for 15 minutes, it is an alarm | "Not on the device yet, since 14:02" |
| 3 | The device reports the problem `config_waits` in its health report, usually within 5 minutes | "It takes no more changes for now, as too many came. Find out who sends them" |

- **`config_waits` begins** with the first change dropped, and ends when none has been dropped for 10 minutes. It isn't called `config_refused`, as nothing is refused for good.
- **It comes without any work in the application,** as `publish_limit` does (section 54.4): this module tells the core, and the health module asks the core.
- **It may take an hour** when problems come and go (48.5). A product without the health module has only the first two, and the log.
- **The log** says `recon.ignored` with the new reason `too_often` and the domain, at most once a minute.
- **The second is worth having without any limit.** A change can get lost, and a device whose storage takes no writes ignores each one. Today the cloud guide asks for no alarm then, and the demo shows only `pending`.

```mermaid
sequenceDiagram
    participant S as Whoever sends too much
    participant O as Operator
    participant C as Cloud
    participant D as Device
    S->>D: 20 changes of one domain
    Note over D: Applied and stored, none left
    S->>D: One more
    Note over D: Dropped
    D->>C: Health report: config_waits
    C->>O: Too many came. Who sends them?
    O->>S: Takes the right away
    O->>C: The right content
    C->>D: Change
    Note over D: Dropped
    C->>O: Not on the device yet, since 14:02
    C->>D: The same again, every few seconds
    Note over D: At most 10 minutes later: applied
    D->>C: State
    C->>O: On the device
```

### 62.5 Who could misuse it

| Somebody who may | Can | Can't |
|---|---|---|
| Change the configuration | Take each change as it comes free, so that the operator's waits until that right is taken away. Then it waits for 10 minutes at most. Until then they can also undo what the operator does | Keep the operator from switching a domain off, or wear out the flash within months (62.7) |
| Also order restarts | Get the 20 back with each restart. The reference applications restart 3 times, and then once an hour (section 61), so it is 26 changes an hour and not 6. With 16 large domains the flash then lasts for about 3 months, by calculation | Go faster than the restarts allow |
| Only fetch | Have one answer sent each 30 s, and so delay the others | Lose one |

**The count is only in RAM,** so a restart gives the 20 back. Our own guide advises storage where a restart would be the way round a limit. Here that would wear the flash that the limit protects, and the restarts have their own limit.

### 62.6 The numbers

| Setting, at build time | Default | A forwarder's build |
|---|---|---|
| `RECON_CHANGES`, 1 to 100 at once | 20 | 100 |
| `RECON_CHANGE_EVERY_S` | 600 | 60 |
| `RECON_ANSWERS`, at once | 20 | 20 |
| `RECON_ANSWER_EVERY_S` | 30 | 30 |

- **Why a forwarder's build has others:** a site's gateway keeps the list of its devices as a domain ([site-contract.md](site-contract.md), section 5). An operator who releases 36 devices one by one changes it 36 times. With the usual numbers, each after the 20th could wait for 10 minutes while a technician stands beside it. It is a Linux device with a larger disk. A lasting attack writes 24 MB a day for each domain there, if each content is 16 KiB.
- **No message switches the limit off** or changes it. A product sets its own at build time, and tells its cloud, as the registration doesn't announce it. A new member there would be refused by clouds that check strictly.
- **For tests,** `iotc_recon_config_t` gets the time between two changes, as it has the others' times. Shorter only for tests. The structure grows, so whoever allocates it must build again: a Breaking entry in the changelog.

### 62.7 What a lasting attack does to the flash

Measured on 2026-12-31: the store of section 24 on the tests' simulated flash, with 32 pages of 8 KB, and 5 domains or all 16. How long until the page used most has been erased 10,000 times, which is what the chip's maker promises:

| Attacked without a pause | One change each 10 minutes | One each hour |
|---|---|---|
| 1 domain of 5, 512 bytes each | 10 years | 82 years |
| 5 of 5, 512 bytes each | 2.7 years | 19 years |
| 5 of 5, 64 bytes each | 11 years | Not measured |
| 16 of 16, 512 bytes each | 1.1 years | 5.7 years |

- **So 10 minutes is enough,** if somebody notices within some months. The health report tells them within the hour.
- **`mqtt` counts three times:** its trial writes up to three records for each change (RCN-22). They are small.
- **Not measured:** a real chip, other stores, and what else the product writes.

### 62.8 If only one side is updated

| | |
|---|---|
| A new device, a cloud of today | Works. No message changes. The health report has a code that the cloud doesn't know, which it shows or ignores. The operator lacks the first two lines of 62.4 |
| A new cloud, a device of today | Works. The cloud's own limit protects the device from the cloud's faults, but not from somebody who sends past it |

If the connection ends, or the cloud restarts, in the middle: the full report at the next connection shows the old state, and the cloud sends its change again. That is so today.

### 62.9 Not chosen

- **An answer "later" in the report.** It would name the domain at once. But the cloud would do the same as without it: wait, and send again. A cloud that checks strictly, as the demo does, refuses a report with a member that it doesn't know, so every cloud would have to be updated before its devices. It can still be added if the health report turns out to be too slow.
- **`rejected`.** It means that the content is wrong, and that the cloud must not send it again.
- **One limit for all domains.** Whoever floods `debug` would keep out a repair of `mqtt`.
- **The dropped change kept, and applied later.** It would need RAM for a whole content, and could be applied when nobody expects it any more.
- **The count in storage.** See 62.5.
- **A limit in the simple model.** It is for learning, and not for products. Its documents will say that it has none.

### 62.10 What it costs, and what changed

Measured on a Cortex-M4 with `-Os`:

| | RAM | Code |
|---|---|---|
| This module | 40 bytes, one for each domain among them | 520 bytes, a little more than the 450 expected |
| The core | None: the flag fits where the structure had a gap | 6 bytes, and none in a product without this module and the health report |
| The health report | None | 56 bytes |

| Where | What |
|---|---|
| `src/recon/recon_device.c` | A new hook, `may_change`. It is asked after the change has been found valid, and before anything is written. Without it there is no limit, as in the PoC, which has no clock |
| `src/recon/recon.c` | The counts and the time, also while there is no connection. They are worked out when something comes, so only an answer that waits, and the end of `config_waits`, wake the device. The limit on answers, and the log |
| The core and `src/health/health.c` | The flag for `config_waits` |
| [cloud-guide.md](cloud-guide.md), section 4 | The cloud's own limit, the alarm after 15 minutes, and what `config_waits` means |
| [command-guide.md](command-guide.md), [config-reconciliation.md](config-reconciliation.md), 2.5 and 2.11, [health-report.md](health-report.md), [log-events.md](log-events.md) | What the device does now |

**The tests.** Each fails if its part of the limit is taken out:

- **Unit:** the 21st change writes nothing and isn't answered, and the next one after 10 minutes is taken, wherever in a period of the device's clock the burst comes. Each domain has its own count. A copy, a wrong state and wrong content use up nothing. Off is always taken, and can't be used to write more. The clock's wrap after 49 days, and time without a connection. Requests without end get 20 messages, and then one each 30 s. `config_waits` begins and ends in the health report.
- **System:** a flood sent to the real program by a broker. The operator's change arrives by itself after it, off is taken at once, another domain isn't delayed, the telemetry goes on, and `config_waits` is in the health report. `iotc-ref --change-every-ms` shortens the 10 minutes, for tests.
- **Firmware,** on the emulated board: 200 changes in a row cost the flash 77 operations, as many as 20 changes do. Without the limit it was 352.
- **Fuzz:** a dropped change leaves everything as it was.

### 62.11 The other repositories

1. **The demo, done on 2026-12-31** ([its data-model.md](https://github.com/mmikki/lean-iot-cloud-demo/blob/main/docs/data-model.md), sections 4 and 5): its own limit for each device and domain, since when a change waits, and the alarm. This helps with devices of today. A site's list isn't limited there, as it also takes held devices off.
2. **The demo with release 0.11.0, done on 2026-12-31:** its page says what `config_waits` means, beside the problem and beside the change that waits. Tested with the real device, which somebody else sends 40 changes.
3. **The gateway, done on 2026-12-31** ([its limits.md](https://github.com/mmikki/lean-iot-gateway/blob/main/docs/limits.md#changes-of-the-configuration)): it limits the right `configure` for each service. New changes: to one device 100 at once, then one a minute, and to all of them 1,000 at once, then 10 a second. It can't tell the domains apart, so to one device it has the numbers of a forwarder's build.
4. **One operator and all devices, in the demo, done on 2026-12-31:** 60 changes in 10 minutes. Whoever asks for more is an alarm that names them. The cloud guide asks each cloud for such a limit now.

## 63. The site contract, after the first site

The reference site in lean-iot-cloud-demo now runs the contract of section 58, all but the store. Building it showed five gaps, and they are closed together, before the store is built. [site-contract.md](site-contract.md) has the text.

| Found | Now |
|---|---|
| The architecture promised a report of the listed devices that never came, and the state had no field for it | `away`: up to 32 listed devices that aren't connected, those that never came first |
| Nobody heard of a listed device whose messages the local broker refused | `denied`: how many, and whose the last ones were. Optional, as Mosquitto 2.0 names them only in its debug log |
| "Refused, and its connection ended" isn't what Mosquitto 2.0 does with a device that isn't on the list: it lets it connect | It can say nothing and hear nothing. The connection ends when it is taken off the list |
| An approved device could stay silent for ten minutes, or for hours | Its connection and subscriptions are granted before its approval, and nothing is delivered (section 5.5 there) |
| A state sent just after a restart of the local broker was lost | It is sent again until it has a reader |

- **Both fields are optional.** What a site sends today is still valid. A cloud with the older schema refuses the new fields, so the cloud is updated first, as section 7 of the contract says.
- **Two devices with one identity got no field:** each pushes the other out and registers again, which the cloud sees.
- **Nothing in the client changed.** The waits after a refusal (CONN-9, CONN-10) protect the cloud, and are right there. It is the site that must not refuse a device that it may soon accept.

## 64. Release 0.10.0

Prepared on 2026-12-30 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2. It carries sections 61 and 63, and [command-guide.md](command-guide.md). The site in lean-iot-cloud-demo needs a release with the new fields of the site's state before it gets its store.

- **The documents:** read against what changed since 0.9.0. Three places were behind: the README and [site-connectivity.md](site-connectivity.md) didn't say how much of the site's contract runs, and the cloud guide gave the reference applications' limit on updates, but not the one on restarts. Links, sections and named tests checked by a script.
- **Fuzzing:** the new readers of outside data are the reference applications', of commands and of their stored orders, in `fuzz_ref`. Every target ran 5 minutes without a crash, and 244 inputs joined the seeds, 206 of them `fuzz_ref`'s.
- **Coverage:** four floors raised, all of the reference applications' files, none lowered.
- **The second broker:** no new test is about a server's behaviour. Those of section 61 are about what the device does.
- **Budgets:** MEM-1 and MEM-2 are as in 0.9.0, to the byte, as nothing in the client changed but its version. After 1,000 reconnects nothing has grown.
- **Found on the way:** a test failed once on main, and it was a fault: on a slow link, a flood of commands took the telemetry's places. It was corrected before the release (section 61), and the fuzzing of `fuzz_ref`, the coverage, the memory and all checks were run again with it.
- **Breaking:** nothing in the public API. A cloud that sends the reference applications a command without an `id` must add one.

## 65. A registration that didn't fit

Found on 2026-12-31, as lean-iot-cloud-demo moved to 0.10.0: an emulated board that had been updated was silent after a power cut. It connected, and never registered.

- **The cause:** the reference application's registration names the last order and the last update, so it grows with the order's ID. With an ID of 32 characters it had 511 bytes after a reset, and 514 after a power cut or a restart by the watchdog, as `power_on` and `watchdog` are longer than `reset`. The buffer had 512. The log said so (`reg.failed`, `too_large`), but nobody sees that in the field. Another power cut doesn't help, and neither can the cloud: an unregistered device drops every order (REG-8).
- **Since when:** 0.5.0, whose reference applications were the first to name an update there. The tests used short IDs.
- **The buffer has 768 bytes now.** The longest that the two reference applications can write, taken together, is 759 bytes, and 763 with MQTT 3.1.1: each name with 32 characters, the serial number with 64, and the longest numbers. `test_reg.c` writes it, so a new member that doesn't fit fails there. `test_update.py` does it on the emulated board, with a power cut.
- **It costs 256 bytes of RAM.** They aren't in MEM-1, which counts the client without registration.
- **What stays:** a product whose own sections grow past the buffer after the start is silent in the same way. REG-3 checks the size at the start only, with what the sections write then. A product sets `IOTC_REG_PAYLOAD_MAX` for its longest.

## 66. Release 0.11.0

Prepared on 2026-12-31 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2. It carries sections 62 and 65: the limit on changes of the configuration (CMD-4), and the registration that didn't fit. The owner decided that it waits for the second, as a release without it has a known fault, and as both make a public structure larger.

- **The documents:** read against what changed since 0.10.0. The cloud guide and the open work said that the limit was still to come. [memory.md](memory.md) gave the RAM of the registration's module as that of the module and its model together, which is 5,792 bytes now. The code and RAM of the two models, here in 5.3 and in [configuration-models.md](configuration-models.md), were those of 2026-12-16. Links, sections and named tests checked by a script.
- **Fuzzing:** no new reader of outside data. Every target ran 5 minutes without a crash, the registration's again with its larger buffer, and 8 inputs joined the seeds.
- **Coverage:** one floor raised, `recon.c`'s, none lowered. `health.c`'s was reached by luck: one branch was taken only when the threads of `test_health_threads` met at the right moment, and the step failed once for it. `test_health.c` now has that case, two problems that have ended, so it is always taken.
- **The second broker:** no new test is about a server's behaviour. Those of section 62 are about what the device does with a flood of changes.
- **Budgets:** MEM-1 and MEM-2 are as in 0.10.0, to the byte. Beside them, the reconciled model's module has 520 bytes more code and 40 more of RAM, the health report 56 more of code, and the registration 256 more of RAM. After 1,000 reconnects nothing has grown.
- **Breaking:** `iotc_recon_t`, `iotc_recon_config_t` and `iotc_reg_t` grow, and `recon_hooks_t` has a new last member. Code that allocates them must be rebuilt.

## 67. The CAs in the firmware's image

Agreed with the owner on 2027-01-01. Until now the reference firmware had its CAs only in its settings, which no update changes. So a CA whose key was stolen stayed trusted for good, and the version said nothing about whom a device trusts. The cloud guide already asked for an update that drops such a CA, and no example showed one.

- **The build names them:** `IOTC_FW_CAS`, up to four certificates, PEM or DER. `firmware/make_cas.py` writes them as C, as `make_keys.py` does the boot loader's keys, and they are signed with the rest. It stops the build for what is no CA's certificate, for one named twice and for a fifth.
- **With CAs in the image, only those count.** One in the settings is ignored and logged (`app.cas_ignored`). Adding it to the image's would let whoever writes the settings choose the cloud, and would keep a stolen CA alive. Refusing to start would lock out each board whose settings had CAs before its first such update.
- **Without the option everything is as before.**
- **Nothing changes in the library, on the wire or in the cloud:** the registration already carries the version.
- **The order matters, and a mistake is harmless:** a version whose CAs don't fit the cloud can't connect, so its trial ends and it goes back (section 40). A false cloud can't confirm a version that no longer trusts it.
- **The cost, measured:** 404 and 407 bytes of flash for the tests' CAs, which is the certificate's own size, and about 490 bytes of Mbed TLS's pool for each while connected, wherever it is stored.
- **On Linux nothing changes:** the CA file belongs in the read-only system partition, as section 38 says.

**The tests,** `test_image_cas.py`: a server of either CA in the image is trusted; one in the settings isn't, not even if it is the broker's own. A board takes an update that drops the first CA, once from an image that had both and once from CAs in its settings. It believed a false cloud with the first CA before, and refuses it after. An update with a wrong CA goes back by itself. And the option gives the firmware the list that it names.

**What this doesn't do:** the broker's address and the names of the server stay in the settings. Whoever writes those can cut a device off, but can't make it trust another CA. Until the update is installed, whoever has the stolen key can hold a device and keep the update from it. And it is tried on the emulated board only.

## 68. Release 0.12.0

Prepared on 2027-01-01 at the owner's request, and checked against the list in [maintaining.md](maintaining.md), section 2. It carries three changes: a server can't delay the device's pings (CONN-2), messages too large for the device are acknowledged (MQTT-8), and the reference firmware can bring its CAs in its image (section 67). The demo needs the last one before its releases can drop a stolen CA.

- **The documents:** read against what changed since 0.11.0. Only the figures were behind. Links, headings and the tests named in the requirements checked by a script.
- **Fuzzing:** one gap. Since MQTT-8's change the client reads the packet ID out of a message that it drops, and no target reached that. `fuzz_drop.c`, new, sends the whole client such messages, in pieces of any size, and checks that exactly the right ones are acknowledged and that the message after each arrives. It ran 5 minutes without a fault, and found one that was planted. Every other target ran 5 minutes too, without a crash. 40 inputs joined their seeds, and the new target begins with 191.
- **Coverage:** no floor raised or lowered.
- **The second broker:** the tests of the messages too large are marked `emqx`, as they depend on what the server does.
- **Budgets:** MEM-1 is 49,422 B with the pool as built, 8 more than in 0.11.0 and 3,826 within. MEM-2: the core, coreMQTT and platform layer are 31,127 B, 1,641 within, and the whole client 92,837 B. Both are 262 more, for the acknowledgement and the keep-alive. After 1,000 reconnects nothing has grown.
- **Breaking:** `iotc_t` grows by 8 bytes. Code that allocates it must be rebuilt.
