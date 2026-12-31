/* The integrator's choices for configuration reconciliation, set at
 * build time (docs/config-reconciliation.md, 2.11). Each can be given with
 * -D, or in a header named by RECON_CONFIG_FILE; the application and the
 * module must be built with the same, as recon_device_t's size follows
 * them. The defaults fit the client's own buffers (iotc_config.h). */
#ifndef RECON_CONFIG_H
#define RECON_CONFIG_H

#ifdef RECON_CONFIG_FILE
#include RECON_CONFIG_FILE
#endif

#include "../iotc_config.h"

/* The most domains a device has. */
#ifndef RECON_MAX_DOMAINS
#define RECON_MAX_DOMAINS 16
#endif

/* The largest content of one domain, in bytes: at most what fits one
 * message, sent and received: a change from the cloud must fit the
 * client's receive buffer, IOTC_MQTT_BUFFER, with its topic and its other
 * members. */
#ifndef RECON_DOMAIN_BYTES
#define RECON_DOMAIN_BYTES 512
#endif

/* Local edits with a technician's licence: 0 for a device that takes
 * configuration only from the cloud, with no verifier and no audit. */
#ifndef RECON_LOCAL_EDITS
#define RECON_LOCAL_EDITS 1
#endif

/* The audit queue's length in events; 0 for none. */
#ifndef RECON_AUDIT_EVENTS
#if RECON_LOCAL_EDITS
#define RECON_AUDIT_EVENTS 32
#else
#define RECON_AUDIT_EVENTS 0
#endif
#endif

/* The largest licence ID the audit keeps. */
#ifndef RECON_LICENCE_ID_BYTES
#define RECON_LICENCE_ID_BYTES 32
#endif

/* The technician's tool's reason code, passed through: 0 to leave it out. */
#ifndef RECON_REASONS
#define RECON_REASONS 1
#endif

/* The largest message the device sends, its payload: at most the
 * client's send buffer, IOTC_TX_QUEUE, with the topic. */
#ifndef RECON_MAX_PACKET
#define RECON_MAX_PACKET (IOTC_TX_QUEUE - 128)
#endif

/* How often the device takes a change from the cloud (CMD-4; api-design.md,
 * section 62): so many at once for each domain, and then one each so many
 * seconds. Each is a write to the flash. No message changes it, so tell the
 * cloud if a product has other numbers. */
#ifndef RECON_CHANGES
#define RECON_CHANGES 20
#endif
#ifndef RECON_CHANGE_EVERY_S
#define RECON_CHANGE_EVERY_S 600
#endif

/* The same for the messages the device sends, all domains together: what
 * is over waits, and isn't lost. */
#ifndef RECON_ANSWERS
#define RECON_ANSWERS 20
#endif
#ifndef RECON_ANSWER_EVERY_S
#define RECON_ANSWER_EVERY_S 30
#endif

/* The longest domain name, in bytes. */
#ifndef RECON_NAME_BYTES
#define RECON_NAME_BYTES 15
#endif

/* The hash's length: 16 for SHA-256 cut to 128 bits, 32 for the full one
 * (the draft, 2.2). */
#ifndef RECON_HASH_BYTES
#define RECON_HASH_BYTES 16
#endif

/* How deep the checker lets CBOR nest. */
#ifndef RECON_MAX_DEPTH
#define RECON_MAX_DEPTH 8
#endif

#if !RECON_LOCAL_EDITS && RECON_AUDIT_EVENTS
#error "a device without local edits has no audit queue"
#endif
#if RECON_DOMAIN_BYTES > RECON_MAX_PACKET - 128
#error "a domain must fit one message"
#endif
#if RECON_CHANGES < 1 || RECON_CHANGES > 100 || RECON_ANSWERS < 1 || RECON_ANSWERS > 100
#error "at least one at once, and at most 100"
#endif
#if RECON_CHANGE_EVERY_S < 1 || RECON_CHANGE_EVERY_S > 86400 || RECON_ANSWER_EVERY_S < 1 || RECON_ANSWER_EVERY_S > 3600
#error "one change each second to each day, and one answer each second to each hour"
#endif
#if RECON_MAX_DOMAINS > 255 || RECON_NAME_BYTES > 23 || RECON_DOMAIN_BYTES > 65535
#error "out of the spike's range"
#endif

#endif
