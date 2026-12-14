/* The integrator's choices, set at build time (the draft, 2.11). Each
 * can be given with -D, or in a header named by RECON_CONFIG_FILE. */
#ifndef RECON_CONFIG_H
#define RECON_CONFIG_H

#ifdef RECON_CONFIG_FILE
#include RECON_CONFIG_FILE
#endif

/* The most domains a device has. */
#ifndef RECON_MAX_DOMAINS
#define RECON_MAX_DOMAINS 16
#endif

/* The largest content of one domain, in bytes: at most what fits one
 * message. */
#ifndef RECON_DOMAIN_BYTES
#define RECON_DOMAIN_BYTES 1024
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

/* The client's largest packet: every message the device sends fits it. */
#ifndef RECON_MAX_PACKET
#define RECON_MAX_PACKET 4096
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
#if RECON_MAX_DOMAINS > 255 || RECON_NAME_BYTES > 23 || RECON_DOMAIN_BYTES > 65535
#error "out of the spike's range"
#endif

#endif
