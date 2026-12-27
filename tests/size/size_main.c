/*
 * The code-size build only (tests/size): a program that uses the client as
 * a device's event loop does, so the linker keeps what a device would, on a
 * PAL of stubs that do nothing. On a device the PAL is the network stack's
 * sockets and resolver, the token, the entropy source and the clocks: not
 * measured here (the spike's FreeRTOS PAL was about 1.9 KB).
 */
#include <string.h>

#include <mbedtls/platform.h>
#include <mbedtls/platform_time.h>
#include <p11-kit/pkcs11.h>
#include <psa/crypto.h>

#include "iotc/iotc.h"
#include "iotc/iotc_module.h"
#include "iotc_log_compact.h"
#ifdef IOTC_SIZE_REG
#include "size_reg.h"
#endif
#ifdef IOTC_SIZE_HEALTH
#include "size_health.h"
#endif

struct iotc_pal {
    int unused;
};

/* Volatile results, so the compiler can't drop the code that uses them. */
static volatile int result;
static volatile char sink;

int pal_resolve_start(iotc_pal_t *p, const char *h) { (void)p; (void)h; return result; }
int pal_resolve_poll(iotc_pal_t *p, iotc_addr_t *o) { (void)p; memset(o, 0, sizeof(*o)); return result; }
int pal_sock_connect(iotc_pal_t *p, const iotc_addr_t *a, uint16_t port) { (void)p; (void)a; (void)port; return result; }
int pal_sock_connect_poll(iotc_pal_t *p) { (void)p; return result; }
int pal_sock_send(iotc_pal_t *p, const uint8_t *b, size_t n) { (void)p; (void)b; (void)n; return result; }
int pal_sock_recv(iotc_pal_t *p, uint8_t *b, size_t n) { (void)p; (void)b; (void)n; return result; }
void pal_sock_close(iotc_pal_t *p) { (void)p; }
uint32_t pal_now_ms(iotc_pal_t *p) { (void)p; return (uint32_t)result; }
void pal_wait(iotc_pal_t *p, uint32_t d, unsigned int w) { (void)p; (void)d; (void)w; }
void pal_wake(iotc_pal_t *p) { (void)p; }
void pal_lock(iotc_pal_t *p) { (void)p; }
void pal_unlock(iotc_pal_t *p) { (void)p; }
iotc_status_t pal_random(iotc_pal_t *p, uint8_t *b, size_t n) { (void)p; memset(b, result, n); return (iotc_status_t)result; }
iotc_status_t pal_wall_time(iotc_pal_t *p, int64_t *s) { (void)p; *s = result; return (iotc_status_t)result; }
iotc_status_t pal_device_info(iotc_pal_t *p, iotc_json_writer_t *w) { (void)p; (void)w; return (iotc_status_t)result; }
iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent) { (void)p; *sent = 0; *resent = 0; return (iotc_status_t)result; }
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w) { (void)p; (void)w; return (iotc_status_t)result; }
iotc_status_t pal_store_read(iotc_pal_t *p, const char *n, uint8_t *b, size_t c, size_t *l) { (void)p; (void)n; (void)b; (void)c; *l = 0; return (iotc_status_t)result; }
iotc_status_t pal_store_read_at(iotc_pal_t *p, const char *n, size_t o, uint8_t *b, size_t l, size_t *g) { (void)p; (void)n; (void)o; (void)b; (void)l; *g = 0; return (iotc_status_t)result; }
iotc_status_t pal_store_write(iotc_pal_t *p, const char *n, const iotc_blob_t *b, size_t c) { (void)p; (void)n; (void)b; (void)c; return (iotc_status_t)result; }
void pal_store_erase(iotc_pal_t *p, const char *n) { (void)p; (void)n; }

/* The token's library, linked in: here, one that does nothing. */
static CK_FUNCTION_LIST token;
iotc_status_t pal_pkcs11(iotc_pal_t *p, const char *module_path, void **functions)
{
    (void)p;
    (void)module_path;
    *functions = &token;
    return (iotc_status_t)result;
}

void pal_log(iotc_pal_t *p, const iotc_log_event_t *e)
{
    char b[128];
    size_t n = iotc_log_compact(b, sizeof(b), e);

    (void)p;
    for (size_t i = 0; i < n; i++) {
        sink = b[i];
    }
}

/* The platform's entropy and millisecond clock, for Mbed TLS. */
int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t *estimate_bits, unsigned char *output,
                                 size_t output_size)
{
    (void)flags;
    memset(output, result, output_size);
    *estimate_bits = 8U * output_size;
    return result;
}

mbedtls_ms_time_t mbedtls_ms_time(void)
{
    return result;
}

static iotc_t client;
static struct iotc_pal pal;

static void on_msg(void *ctx, const iotc_rx_msg_t *msg)
{
    (void)ctx;
    (void)msg;
}

static void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    sink = (char)e->type;
}

int main(void)
{
    static const uint8_t anchor[1];
    static const iotc_blob_t anchors[1] = { { anchor, sizeof(anchor) } };
    static iotc_sub_t sub = { "c2d/#", 1, on_msg, 0, 0 };
    static iotc_module_t mod;
    iotc_config_t cfg;
    uint32_t next = 0;

    memset(&cfg, 0, sizeof(cfg));
    cfg.host = "a1example-ats.iot.eu-west-1.amazonaws.com";
    cfg.port = 8883;
    cfg.profile = iotc_profile_aws_iot();
    cfg.identity.token_label = "idevid";
    cfg.identity.key_label = "idevid";
    cfg.trust.anchors = anchors;
    cfg.trust.n_anchors = 1;
    cfg.on_event = on_event;
    if (iotc_init(&client, &cfg, &pal) != IOTC_OK) {
        return 1;
    }
#ifdef IOTC_SIZE_REG
    size_reg_init(&client);
#endif
#ifdef IOTC_SIZE_HEALTH
    size_health_init(&client);
#endif
    (void)iotc_attach(&client, &mod);
    iotc_module_gate(&client, &mod, false);
    (void)iotc_connect(&client);
    {
        iotc_msg_t m = { "r", 1, (const uint8_t *)"x", 1, 1, false, NULL };
        (void)iotc_module_publish(&client, &mod, &m, &next);
    }
    {
        iotc_msg_t m = { "t", 1, (const uint8_t *)"x", 1, 1, false, NULL };
        (void)iotc_publish(&client, &m, &next);
    }
    (void)iotc_subscribe(&client, &sub);
    (void)iotc_unsubscribe(&client, &sub);
    sink = iotc_serial(&client)[0];
    for (;;) {
        (void)iotc_step(&client, pal_now_ms(&pal), &next);
        pal_wait(&pal, next, iotc_wait_for(&client));
        if (result == 7) {
            (void)iotc_disconnect(&client);
        }
    }
}
