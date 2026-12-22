/*
 * MQTT-11's promise on the event's layout, checked when this is compiled.
 *
 * The reason a publish or subscription failed (`why`) sits in what was
 * padding: no field of the event moves, and it keeps its size, so an
 * application built before it reads the same. Where padding falls is the
 * ABI's, so the unit tests compile this for the host, and the firmware
 * build (tests/abi/event_layout.c) for the Cortex-M4 the devices use. A
 * change that breaks the promise on either fails the build.
 */
#ifndef IOTC_TESTS_EVENT_LAYOUT_H
#define IOTC_TESTS_EVENT_LAYOUT_H

#include <stddef.h>

#include "iotc/iotc.h"

/* The structs as they were before `why`. */
struct old_published {
    uint32_t id;
    iotc_pub_result_t result;
    iotc_server_reason_t server;
};
struct old_subscription {
    iotc_sub_t *sub;
    bool ok;
    uint8_t granted_qos;
    iotc_server_reason_t server;
};
struct old_disconnected {
    iotc_reason_t reason;
    iotc_server_reason_t server;
    int32_t tls_error;
    uint32_t retry_in_ms;
};
union old_u {
    struct old_disconnected disconnected;
    struct old_published published;
    struct old_subscription subscription;
};

/* Where field f of the event's member m is, from the union's start. */
#define AT(m, f) (offsetof(iotc_event_t, u.m.f) - offsetof(iotc_event_t, u))

/* C99 has no static assertion: an array of size -1 stops the build. */
#define LAYOUT_HOLDS(name, cond) typedef char event_layout_##name[(cond) ? 1 : -1]

LAYOUT_HOLDS(size, sizeof(union old_u) == sizeof(((iotc_event_t *)0)->u));
LAYOUT_HOLDS(disconnected_reason, offsetof(struct old_disconnected, reason) == AT(disconnected, reason));
LAYOUT_HOLDS(disconnected_server, offsetof(struct old_disconnected, server) == AT(disconnected, server));
LAYOUT_HOLDS(disconnected_tls_error, offsetof(struct old_disconnected, tls_error) == AT(disconnected, tls_error));
LAYOUT_HOLDS(disconnected_retry_in, offsetof(struct old_disconnected, retry_in_ms) == AT(disconnected, retry_in_ms));
LAYOUT_HOLDS(published_id, offsetof(struct old_published, id) == AT(published, id));
LAYOUT_HOLDS(published_result, offsetof(struct old_published, result) == AT(published, result));
LAYOUT_HOLDS(published_server, offsetof(struct old_published, server) == AT(published, server));
LAYOUT_HOLDS(subscription_sub, offsetof(struct old_subscription, sub) == AT(subscription, sub));
LAYOUT_HOLDS(subscription_ok, offsetof(struct old_subscription, ok) == AT(subscription, ok));
LAYOUT_HOLDS(subscription_granted, offsetof(struct old_subscription, granted_qos) == AT(subscription, granted_qos));
LAYOUT_HOLDS(subscription_server, offsetof(struct old_subscription, server) == AT(subscription, server));

#endif /* IOTC_TESTS_EVENT_LAYOUT_H */
