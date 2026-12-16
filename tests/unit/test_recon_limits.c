/* RCN-5: a build whose limits can't work fails at start. The module is
 * built here with RECON_DOMAIN_BYTES at 1024 (tests/unit/CMakeLists.txt,
 * iotc_recon_variant): within the send queue, which recon_config.h checks
 * as it compiles, but a change that large can't arrive within the client's
 * receive buffer, IOTC_MQTT_BUFFER, which only the start can check. */
#include <psa/crypto.h>
#include <string.h>

#include "fixture.h"
#include "iotc/iotc_recon.h"

#if RECON_DOMAIN_BYTES != 1024 || IOTC_MQTT_BUFFER != 1024
#error "built with other limits than this test is for"
#endif

static iotc_recon_t recon;
static iotc_recon_config_t rcfg;

static bool valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    (void)ctx, (void)schema, (void)content, (void)len;
    return true;
}

static void apply(void *ctx, const uint8_t *content, size_t len)
{
    (void)ctx, (void)content, (void)len;
}

static recon_result_t verify(void *ctx, const uint8_t *licence, size_t len, const char *serial, const char *domain,
                             uint64_t now, uint8_t *id, size_t cap, size_t *id_len)
{
    (void)ctx, (void)licence, (void)len, (void)serial, (void)domain, (void)now, (void)id, (void)cap, (void)id_len;
    return RECON_E_SIGNATURE;
}

static iotc_recon_domain_t domains[1] = {
    { "display", 1, valid, apply, NULL, NULL, 0, NULL },
};

static void test_a_domain_larger_than_the_receive_buffer_takes_fails_at_start(void)
{
    memset(&recon, 0, sizeof(recon));
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.domains = domains;
    rcfg.n_domains = 1;
    rcfg.verify = verify;
    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_crypto_init());
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_init(&client, &cfg, &pal));
    TEST_ASSERT_EQUAL_INT(IOTC_E_TOO_LARGE, iotc_recon_init(&recon, &client, &rcfg));
    TEST_ASSERT_EQUAL_STRING("too_large", fake_pal_log_str(&pal, fake_pal_find_log(&pal, "recon.failed"), "recon_why"));
    TEST_ASSERT_EQUAL_INT(-1, fake_pal_find_log(&pal, "recon.started"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_domain_larger_than_the_receive_buffer_takes_fails_at_start);
    return UNITY_END();
}
