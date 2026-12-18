/* For the PoC's Python simulation only (cdevice.py): what the device's
 * storage holds, dumped as CBOR, so the simulation's invariants can look
 * into it. Includes the device's source, for its writers. */
#include "recon_device.c"

size_t recon_test_size(void);
size_t recon_test_dump(recon_device_t *dev, uint8_t *buf, size_t cap);
int recon_test_waiting(const recon_device_t *dev);
void recon_test_set_count(recon_device_t *dev, uint32_t count);

/* As if count reports were sent in this block. */
void recon_test_set_count(recon_device_t *dev, uint32_t count)
{
    dev->in_block = count;
}

/* The reports waiting for an acknowledgement: how many domains' latest
 * reports, and one more for a full report. */
int recon_test_waiting(const recon_device_t *dev)
{
    int n = dev->full != 0;
    for (int i = 0; i < dev->count; i++) {
        n += dev->domains[i].sent != 0;
    }
    return n;
}

size_t recon_test_size(void)
{
    return sizeof(recon_device_t);
}

/* {"lost", "audit", "block", "domains", "trusted"}: each domain with its
 * content's bytes, read from storage, not its hash, and on trial the
 * content before with its counts; each event queued as the audit message
 * has it. */
size_t recon_test_dump(recon_device_t *dev, uint8_t *buf, size_t cap)
{
    recon_writer_t w;
    recon_w_init(&w, buf, cap);
    recon_w_head(&w, 5, 5);
    recon_w_text(&w, "lost");
#if RECON_AUDIT_EVENTS
    recon_w_uint(&w, dev->counts.lost);
    recon_w_text(&w, "audit");
    recon_w_head(&w, 4, dev->queued);
    recon_event_t ev;
    for (uint32_t seq = oldest(dev); seq < dev->next_seq; seq++) {
        if (read_event(dev, seq, &ev)) {
            event(&w, dev, &ev);
        }
    }
#else
    recon_w_uint(&w, 0);
    recon_w_text(&w, "audit");
    recon_w_head(&w, 4, 0);
#endif
    recon_w_text(&w, "block");
    recon_w_uint(&w, dev->counts.report_block);
    recon_w_text(&w, "domains");
    recon_w_head(&w, 5, dev->count);
    for (int i = 0; i < dev->count; i++) {
        const recon_head_t *h = &dev->domains[i].head;
        recon_w_bytes(&w, RECON_CBOR_TSTR, (const uint8_t *)h->name, h->name_len);
        recon_w_head(&w, 5, 4U + (h->has_from ? 1U : 0U) + (h->on_trial ? 1U : 0U) + (h->has_back ? 1U : 0U));
        recon_w_text(&w, "e");
        recon_w_uint(&w, h->e);
        recon_w_text(&w, "n");
        recon_w_uint(&w, h->n);
        if (h->has_from) {
            recon_w_text(&w, "from");
            recon_w_head(&w, 5, 2);
            recon_w_text(&w, "schema");
            recon_w_uint(&w, h->from_schema);
            recon_w_text(&w, "content");
            recon_w_bytes(&w, RECON_CBOR_BSTR, h->from_hash, RECON_HASH_BYTES);
        }
        if (h->on_trial) {
            long got = read_before(dev, i);   /* into the device's buffer */
            if (got < 0) {
                return 0;
            }
            recon_w_text(&w, "trial");
            recon_w_head(&w, 5, 3);
            recon_w_text(&w, "e");
            recon_w_uint(&w, h->trial_e);
            recon_w_text(&w, "n");
            recon_w_uint(&w, h->trial_n);
            recon_w_text(&w, "content");
            recon_w_bytes(&w, RECON_CBOR_BSTR, dev->buf, (size_t)got);
        }
        recon_w_text(&w, "schema");
        recon_w_uint(&w, h->schema);
        recon_w_text(&w, "content");
        recon_w_head(&w, RECON_CBOR_BSTR, h->len);
        if (!w.ok || read_content(dev, i, w.buf + w.len, w.cap - w.len) < 0) {
            return 0;
        }
        w.len += h->len;
        if (h->has_back) {
            recon_w_text(&w, "rejected");
            recon_w_uint(&w, h->back);
        }
    }
    recon_w_text(&w, "trusted");
#if RECON_LOCAL_EDITS
    recon_w_uint(&w, dev->trusted_time);
#else
    recon_w_uint(&w, 0);
#endif
    return w.ok ? w.len : 0;
}
