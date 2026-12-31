/*
 * The forwarder's build (the fwd preset; api-design.md, section 18.5,
 * decision 4): the client's sizes for the forwarding module's defaults, a
 * window of 16 and 16 KiB messages (iotc_fwd_config_t).
 *
 * - QoS 1 slots: the window, and one left to the application (FR-6,
 *   FWD-35).
 * - The MQTT buffer: a down message of max_message bytes, with the longest
 *   topic and the packet's own bytes (FWD-20).
 * - The send queue: two such messages up, so one can wait while the other
 *   goes.
 * - The reconciled domains' largest content: the rules (below).
 *
 * A product with other forwarder settings sizes these to them:
 * iotc_fwd_init() refuses a configuration they can't hold.
 */
#ifndef IOTC_FWD_CONFIG_H
#define IOTC_FWD_CONFIG_H

#define IOTC_QOS1_SLOTS 17
#define IOTC_MQTT_BUFFER 17408
#define IOTC_TX_QUEUE 34816
#define IOTC_CONTENT_TYPE_MAX 128   /* the forwarder passes on longer ones (FWD-13) */

/* The reconciled model: one domain holds the forwarder's rules (decided by
 * the owner on 2026-12-15; api-design.md, 25.4), 16 KiB in CBOR, which a
 * change from the cloud carries within the MQTT buffer above (FWD-32). */
#define RECON_DOMAIN_BYTES 16384

/* More changes than on a small device (api-design.md, 62.6): the list of a
 * site's devices is a domain, and an operator who releases them one by one
 * changes it each time. */
#define RECON_CHANGES 100
#define RECON_CHANGE_EVERY_S 60

#endif /* IOTC_FWD_CONFIG_H */
