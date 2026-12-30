/*
 * A site gateway's two configuration domains (docs/site-contract.md, a
 * draft): checked, and left in files for the programs beside iotc-ref, the
 * site program and the store, which have no connection of their own to the
 * cloud. iotc-ref --site-dir DIR:
 * - "site", the list of the site's gateways and devices: DIR/site.cbor;
 * - "readings", which readings the store takes, and how long each may wait:
 *   DIR/readings.cbor.
 * A file is the domain's content as the cloud sent it, so that its hash is
 * the one the cloud knows (RCN-6).
 */
#ifndef REF_SITE_H
#define REF_SITE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The contents' checks: what the schemas in api/schemas/recon/domains/ ask,
 * and what a schema can't. content: deterministic CBOR already. The empty
 * map, a domain that nobody has configured, is always valid. */

/* own: this gateway's serial number, which the list must have. */
bool ref_site_list_ok(const uint8_t *content, size_t len, const char *own);
bool ref_site_readings_ok(const uint8_t *content, size_t len);

typedef enum {
    REF_SITE_WRITTEN,
    REF_SITE_KEPT,      /* the empty map: a file from before stays, so a gateway whose storage
                         * was damaged goes on with the last list (site-contract.md, 5.4) */
    REF_SITE_FAILED     /* errno says why; a file from before stays */
} ref_site_file_t;

/* Whether both files' paths fit. */
bool ref_site_dir_ok(const char *dir);
/* DIR/{domain}.cbor, replaced in one step. */
ref_site_file_t ref_site_write(const char *dir, const char *domain, const uint8_t *content, size_t len);

#endif /* REF_SITE_H */
