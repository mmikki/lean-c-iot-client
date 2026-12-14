/* For the PoC's Python simulation only (cdevice.py): the device with what
 * survives a restart dumped as CBOR, so the simulation's invariants can
 * look into it. Includes the device's source, for its writers. */
#include "recon_device.c"

size_t recon_test_size(void);
size_t recon_test_dump(const recon_device_t *dev, uint8_t *buf, size_t cap);
int recon_test_waiting(const recon_device_t *dev);
void recon_test_set_count(recon_device_t *dev, uint32_t count);

/* As if count reports were sent in this block. */
void recon_test_set_count(recon_device_t *dev, uint32_t count)
{
    dev->count = count;
}

/* The reports waiting for an acknowledgement: how many domains' latest
 * reports, and one more for a full report. */
int recon_test_waiting(const recon_device_t *dev)
{
    int n = dev->full != 0;
    for (int i = 0; i < dev->store.count; i++) {
        n += dev->sent[i] != 0;
    }
    return n;
}

size_t recon_test_size(void)
{
    return sizeof(recon_device_t);
}

/* {"lost", "audit", "block", "domains", "trusted"}: each domain with its content's
 * bytes, not its hash; each event as the audit message has it. */
size_t recon_test_dump(const recon_device_t *dev, uint8_t *buf, size_t cap)
{
    const recon_store_t *s = &dev->store;
    recon_writer_t w;
    recon_w_init(&w, buf, cap);
    recon_w_head(&w, 5, 5);
    recon_w_text(&w, "lost");
#if RECON_AUDIT_EVENTS
    recon_w_uint(&w, s->lost);
    recon_w_text(&w, "audit");
    recon_w_head(&w, 4, s->audit_count);
    for (int k = 0; k < s->audit_count; k++) {
        event(&w, dev, &s->audit[(s->audit_first + k) % RECON_AUDIT_EVENTS]);
    }
#else
    recon_w_uint(&w, 0);
    recon_w_text(&w, "audit");
    recon_w_head(&w, 4, 0);
#endif
    recon_w_text(&w, "block");
    recon_w_uint(&w, s->report_block);
    recon_w_text(&w, "domains");
    recon_w_head(&w, 5, s->count);
    for (int i = 0; i < s->count; i++) {
        const recon_domain_t *d = &s->domains[i];
        recon_w_bytes(&w, RECON_CBOR_TSTR, (const uint8_t *)d->name, d->name_len);
        recon_w_head(&w, 5, d->has_from ? 5 : 4);
        recon_w_text(&w, "e");
        recon_w_uint(&w, d->e);
        recon_w_text(&w, "n");
        recon_w_uint(&w, d->n);
        if (d->has_from) {
            recon_w_text(&w, "from");
            recon_w_head(&w, 5, 2);
            recon_w_text(&w, "schema");
            recon_w_uint(&w, d->from_schema);
            recon_w_text(&w, "content");
            recon_w_bytes(&w, RECON_CBOR_BSTR, d->from_hash, RECON_HASH_BYTES);
        }
        recon_w_text(&w, "schema");
        recon_w_uint(&w, d->schema);
        recon_w_text(&w, "content");
        recon_w_bytes(&w, RECON_CBOR_BSTR, d->content, d->len);
    }
    recon_w_text(&w, "trusted");
#if RECON_LOCAL_EDITS
    recon_w_uint(&w, s->trusted_time);
#else
    recon_w_uint(&w, 0);
#endif
    return w.ok ? w.len : 0;
}
