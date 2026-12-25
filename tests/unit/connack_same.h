/* The connect step (src/core/mqtt_conn.c, D-14) beside coreMQTT's own
 * MQTT_Connect(), on the same bytes from the server, with MQTT 5. For
 * test_connack_same.c and tests/fuzz/fuzz_connack.c. */
#ifndef CONNACK_SAME_H
#define CONNACK_SAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Set up both, for cfg's kind of session and with or without a will. NULL,
 * or what differs: the CONNECT they send must be the same bytes. */
const char *connack_same_init(bool clean_session, uint32_t session_expiry_s, bool will);
/* What the server sends, given to both. NULL, or what differs: the status,
 * or, once connected, anything in coreMQTT's context or its records. The
 * two are "not connected" again after it. */
const char *connack_same(const uint8_t *data, size_t len);
/* How many of them connected. */
extern unsigned int connack_same_accepted;

#endif /* CONNACK_SAME_H */
