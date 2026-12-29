/*
 * The TLS transport (architecture, section 5), against an Mbed TLS server
 * in the same process (tls_server.h), with the IDevID on a SoftHSM2 token
 * as a factory leaves it (tests/identity/make_tokens.py).
 */
#include <stdlib.h>
#include <string.h>

#include <mbedtls/net_sockets.h>
#include <mbedtls/platform.h>

#include "fixture.h"
#include "p11_watch.h"
#include "pool_watch.h"
#include "tls_server.h"
#include "transport.h"

static tls_server_t server;
static bool server_up;
static iotc_blob_t anchors[2];

static tls_server_opts_t opts(const char *cert, int max_version)
{
    tls_server_opts_t o = { cert, "root", max_version, NULL, false, 0 };

    return o;
}

/* iotc_init() with the "ok" token and the cloud's root, then a server. */
static iotc_status_t init_with(const tls_server_opts_t *o)
{
    iotc_status_t status;

    if (server_up) {
        tls_server_free(&server);   /* before iotc_init(), which closes PSA */
        server_up = false;
    }
    cfg.identity.module_path = getenv("IOTC_TEST_PKCS11");
    cfg.identity.token_label = "ok";
    cfg.identity.key_label = "idevid";
    cfg.identity.pin = "1234";
    if (cfg.trust.anchors == NULL) {
        anchors[0] = tls_test_der(3, "server/server-root");
        cfg.trust.anchors = anchors;
        cfg.trust.n_anchors = 1;
    }
    status = iotc_init(&client, &cfg, &pal);
    if (status == IOTC_OK) {
        tls_server_init(&server, &pal, o);
        server_up = true;
    }
    return status;
}

/* The client and the server in turn, as a network would let them: the
 * server answers CONNECT with CONNACK. The clock stands still. */
static void run(unsigned int steps)
{
    for (unsigned int i = 0; i < steps; i++) {
        (void)step();
        tls_server_step(&server);
        if (server.plain_len > 0U && server.plain[0] == 0x10U) {
            uint8_t connack[16];
            size_t len = fake_broker_connack_bytes(connack, sizeof(connack), false, 0, 0);

            server.plain_len = 0;
            tls_server_send(&server, connack, len);
        }
    }
}

static void connect_to(const tls_server_opts_t *o)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, init_with(o));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    run(100);
}

static void assert_connected(void)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, server.result, "the server's handshake");
    TEST_ASSERT_EQUAL_INT(IOTC_CONNECTED, iotc_state(&client));
}

static void assert_failed(iotc_reason_t reason, int32_t tls_error)
{
    const iotc_event_t *e = last_event(IOTC_EV_DISCONNECTED);

    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_NOT_NULL(e);
    if (e != NULL) {
        TEST_ASSERT_EQUAL_INT32(tls_error, e->u.disconnected.tls_error);
        TEST_ASSERT_EQUAL_INT(reason, e->u.disconnected.reason);
        TEST_ASSERT_EQUAL_INT32(tls_error, e->u.disconnected.tls_error);
    }
}

/* --- The handshake ------------------------------------------------------------- */

static void test_connects_with_tls_1_3(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_connected();
    TEST_ASSERT_EQUAL_INT(MBEDTLS_SSL_VERSION_TLS1_3, mbedtls_ssl_get_version_number(&server.ssl));
    TEST_ASSERT_EQUAL_HEX16(0x0304, iotc_transport_tls_version(&client.net));   /* REG-10 */
}

static void test_connects_with_tls_1_2(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_2);

    connect_to(&o);
    assert_connected();
    TEST_ASSERT_EQUAL_INT(MBEDTLS_SSL_VERSION_TLS1_2, mbedtls_ssl_get_version_number(&server.ssl));
    TEST_ASSERT_EQUAL_HEX16(0x0303, iotc_transport_tls_version(&client.net));
}

static void test_the_idevid_and_its_ca_are_the_clients_certificate(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);
    const mbedtls_x509_crt *peer;

    connect_to(&o);
    assert_connected();
    peer = mbedtls_ssl_get_peer_cert(&server.ssl);
    TEST_ASSERT_TRUE(peer != NULL && peer->next != NULL);   /* the IDevID, and the CA certificate stored with it */
}

static void test_sends_the_host_name(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    TEST_ASSERT_EQUAL_STRING("broker.test", server.sni);   /* TLS-5 */
}

static void test_the_handshake_takes_one_byte_at_a_time(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    pal.recv_room = 1;
    connect_to(&o);
    run(4000);
    assert_connected();
}

static void test_the_handshake_has_a_time_limit(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    TEST_ASSERT_EQUAL_INT(IOTC_OK, init_with(&o));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    (void)settle();                       /* the server never answers */
    TEST_ASSERT_EQUAL_INT(IOTC_TLS_HANDSHAKE, iotc_state(&client));
    pal.now_ms += IOTC_TLS_TIMEOUT_MS;
    (void)settle();
    assert_failed(IOTC_REASON_TLS, 0);
}

/* --- The server's certificate (TLS-4, TLS-7) -------------------------------------- */

static void test_a_server_with_another_name_is_refused(void)
{
    tls_server_opts_t o = opts("other-name", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_a_server_from_another_root_is_refused(void)
{
    tls_server_opts_t o = opts("untrusted", MBEDTLS_SSL_VERSION_TLS1_2);

    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_any_of_several_trust_anchors_will_do(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    anchors[0] = tls_test_der(0, "server/other-root");
    anchors[1] = tls_test_der(3, "server/server-root");
    cfg.trust.anchors = anchors;
    cfg.trust.n_anchors = 2;
    connect_to(&o);
    assert_connected();
}

static void test_no_trust_anchors_is_refused_at_init(void)
{
    static const iotc_blob_t garbage = { (const uint8_t *)"not DER", 7 };
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    cfg.trust.anchors = anchors;
    cfg.trust.n_anchors = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, init_with(&o));
    cfg.trust.anchors = &garbage;
    cfg.trust.n_anchors = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, init_with(&o));
}

/* --- The chain and the certificate's use (TLS-4) ------------------------------------ */

static void test_a_server_that_sends_its_intermediate_ca_is_taken(void)
{
    tls_server_opts_t o = opts("via-ca+server-ca", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_connected();
}

static void test_a_server_without_its_intermediate_ca_is_refused(void)
{
    tls_server_opts_t o = opts("via-ca", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);   /* only the root is trusted: the chain doesn't reach it */
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

/* A valid certificate for another name signs one for this name: it
 * isn't a CA, so what it signs counts for nothing. */
static void test_a_certificate_issued_by_one_that_isnt_a_ca_is_refused(void)
{
    tls_server_opts_t o = opts("leaf-issued+other-name", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_a_root_with_the_trusted_ones_name_but_another_key_is_refused(void)
{
    tls_server_opts_t o = opts("impostor", MBEDTLS_SSL_VERSION_TLS1_2);

    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_a_wildcard_matches_a_name_one_label_below(void)
{
    tls_server_opts_t o = opts("wildcard", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);   /* *.test for broker.test */
    assert_connected();
}

static void test_a_wildcard_doesnt_match_a_name_two_labels_below(void)
{
    tls_server_opts_t o = opts("wildcard", MBEDTLS_SSL_VERSION_TLS1_3);

    cfg.host = "a.broker.test";
    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

/* --- The application's own names for the server (TLS-12) -------------------------------- */

static void connect_with_names(const char *cert, const char *const *names, size_t n)
{
    tls_server_opts_t o = opts(cert, MBEDTLS_SSL_VERSION_TLS1_3);

    cfg.trust.names = names;
    cfg.trust.n_names = n;
    pal.rx_len = pal.rx_pos = 0;   /* nothing left of an earlier connection */
    pal.tx_len = 0;
    n_events = 0;
    connect_to(&o);
}

static void test_a_server_with_any_of_the_names_is_taken(void)
{
    static const char *const names[] = { "gw-0001.test", "Other.TEST" };

    connect_with_names("other-name", names, 2);   /* the second, in another case */
    assert_connected();
    TEST_ASSERT_EQUAL_STRING("broker.test", server.sni);   /* the host, as without names (TLS-5) */
    connect_with_names("gateway", names, 2);      /* the first, after a name that isn't a DNS name */
    assert_connected();
}

static void test_with_names_the_hosts_name_isnt_enough(void)
{
    static const char *const names[] = { "gw-0001.test", "gw-0002.test" };

    connect_with_names("ok", names, 2);           /* a certificate for broker.test, the host */
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_only_a_whole_dns_name_counts(void)
{
    static const char *const near[] = { "other.tes", "other.test.", "xother.test", "*.test", "other-test" };
    static const char *const host[] = { "broker.test" };
    static const char *const serial[] = { "GW-0001" };

    connect_with_names("other-name", near, 5);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    connect_with_names("wildcard", host, 1);      /* *.test: any gateway's, so not one's own */
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    connect_with_names("nul", host, 1);           /* it only begins as the name does */
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    connect_with_names("no-san", host, 1);        /* a common name isn't a DNS name */
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    connect_with_names("gateway", serial, 1);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

/* A right name excuses nothing else, nor does one further up the chain. */
static void test_a_right_name_doesnt_excuse_another_fault(void)
{
    static const char *const host[] = { "broker.test" };
    static const char *const other[] = { "other.test" };
    static const char *const bad[] = { "untrusted", "expired", "impostor", "leaf-issued+other-name", "via-ca" };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        connect_with_names(bad[i], host, 1);
        assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
    }
    connect_with_names("leaf-issued+other-name", other, 1);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_a_name_that_is_none_is_refused_at_init(void)
{
    static const char *const empty[] = { "broker.test", "" };
    static const char *const null[] = { NULL };
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    cfg.trust.n_names = 1;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, init_with(&o));
    cfg.trust.names = null;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, init_with(&o));
    cfg.trust.names = empty;
    cfg.trust.n_names = 2;
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, init_with(&o));
}

/* --- Time (TLS-8) ------------------------------------------------------------------- */

static void test_with_the_time_an_expired_certificate_is_refused(void)
{
    tls_server_opts_t o = opts("expired", MBEDTLS_SSL_VERSION_TLS1_3);

    pal.wall_time_known = true;
    pal.wall_time = (int64_t)IOTC_BUILD_TIME + 86400;
    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_without_the_time_an_expired_certificate_is_refused(void)
{
    tls_server_opts_t o = opts("expired", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);   /* it expired before the build */
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_without_the_time_a_certificate_not_valid_yet_is_taken(void)
{
    tls_server_opts_t o = opts("future", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);   /* the real time may be later than the build */
    assert_connected();
}

static void test_with_the_time_a_certificate_not_valid_yet_is_refused(void)
{
    tls_server_opts_t o = opts("future", MBEDTLS_SSL_VERSION_TLS1_3);

    pal.wall_time_known = true;
    pal.wall_time = (int64_t)IOTC_BUILD_TIME + 86400;   /* before 2030 */
    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_VERIFY, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED);
}

static void test_a_time_before_the_build_counts_as_none(void)
{
    tls_server_opts_t o = opts("future", MBEDTLS_SSL_VERSION_TLS1_3);

    pal.wall_time_known = true;
    pal.wall_time = 0;   /* a clock that started at 1970 */
    connect_to(&o);
    assert_connected();
}

/* --- ALPN (CONN-7) ------------------------------------------------------------------- */

static void test_the_profiles_alpn_goes_on_port_443(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    o.alpn = "x-amzn-mqtt-ca";
    cfg.profile = iotc_profile_aws_iot();
    cfg.port = 443;
    connect_to(&o);
    assert_connected();
    TEST_ASSERT_EQUAL_STRING("x-amzn-mqtt-ca", mbedtls_ssl_get_alpn_protocol(&server.ssl));
}

static void test_no_alpn_on_8883(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    o.alpn = "x-amzn-mqtt-ca";
    cfg.profile = iotc_profile_aws_iot();
    connect_to(&o);
    assert_connected();
    TEST_ASSERT_NULL(mbedtls_ssl_get_alpn_protocol(&server.ssl));
}

/* --- The server refuses the IDevID ------------------------------------------------------ */

/* A refusal: the alert's number, and the refused delay, not the backoff's
 * (CONN-10). */
static void assert_refused(int32_t alert, iotc_conn_state_t state)
{
    int failed = fake_pal_find_log(&pal, "conn.failed");

    assert_failed(IOTC_REASON_TLS_REFUSED, alert);
    assert_refused_delay(last_event(IOTC_EV_DISCONNECTED)->u.disconnected.retry_in_ms, 1);
    TEST_ASSERT_TRUE(failed >= 0);
    TEST_ASSERT_EQUAL_INT(state, fake_pal_log_field(&pal, failed, "state")->v.u32);
    TEST_ASSERT_EQUAL_INT32(alert, fake_pal_log_field(&pal, failed, "error")->v.i32);
    TEST_ASSERT_EQUAL_UINT32(last_event(IOTC_EV_DISCONNECTED)->u.disconnected.retry_in_ms,
                             fake_pal_log_field(&pal, failed, "delay_ms")->v.u32);
    TEST_ASSERT_EQUAL_UINT32(1, fake_pal_log_field(&pal, failed, "refusals")->v.u32);
}

static void test_a_refused_idevid_with_tls_1_3_is_a_refusal_while_connecting(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    o.client_root = "server/other-root";
    o.verify_after = true;
    connect_to(&o);
    TEST_ASSERT_TRUE(server.result != 0);
    assert_refused(MBEDTLS_SSL_ALERT_MSG_BAD_CERT, IOTC_MQTT_CONNECTING);
}

static void test_a_refused_idevid_with_tls_1_2_is_a_refusal_in_the_handshake(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_2);

    o.client_root = "server/other-root";
    connect_to(&o);
    assert_refused(MBEDTLS_SSL_ALERT_MSG_UNKNOWN_CA, IOTC_TLS_HANDSHAKE);
}

static void test_access_denied_after_the_handshake_is_a_refusal(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    o.alert_after = MBEDTLS_SSL_ALERT_MSG_ACCESS_DENIED;
    connect_to(&o);
    assert_refused(MBEDTLS_SSL_ALERT_MSG_ACCESS_DENIED, IOTC_MQTT_CONNECTING);
}

/* A server that answers while the client signs: when the client has its
 * signature to send, the server has refused it and closed. */
static void server_closes(void)
{
    pal.send_closed = client.state == IOTC_TLS_HANDSHAKE;   /* not iotc_init()'s signature */
}

static void connect_to_one_that_closes_early(const tls_server_opts_t *o)
{
    pal.pkcs11_wrap = p11_watch_wrap;
    p11_watch_on_sign = server_closes;
    connect_to(o);
    p11_watch_on_sign = NULL;
    TEST_ASSERT_TRUE(pal.send_closed);
}

static void test_a_refusal_before_the_clients_signature_is_heard_with_tls_1_3(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    o.client_root = "server/other-root";
    o.verify_after = true;
    connect_to_one_that_closes_early(&o);
    assert_refused(MBEDTLS_SSL_ALERT_MSG_BAD_CERT, IOTC_MQTT_CONNECTING);
}

static void test_a_refusal_before_the_clients_signature_is_heard_with_tls_1_2(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_2);

    o.client_root = "server/other-root";
    connect_to_one_that_closes_early(&o);
    assert_refused(MBEDTLS_SSL_ALERT_MSG_UNKNOWN_CA, IOTC_TLS_HANDSHAKE);
}

/* The server closed without a word: the client doesn't wait for one. */
static void test_a_server_that_closes_without_a_word_ends_the_handshake(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    TEST_ASSERT_EQUAL_INT(IOTC_OK, init_with(&o));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    pal.send_closed = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    (void)settle();
    assert_failed(IOTC_REASON_TLS, MBEDTLS_ERR_NET_CONN_RESET);
}

/* The server's own trouble passes: the normal backoff (CONN-3). */
static void test_an_internal_error_is_an_alert_with_the_normal_backoff(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    o.alert_after = MBEDTLS_SSL_ALERT_MSG_INTERNAL_ERROR;
    connect_to(&o);
    assert_failed(IOTC_REASON_TLS_ALERT, MBEDTLS_SSL_ALERT_MSG_INTERNAL_ERROR);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(client.cfg.backoff.base_ms,
                                     last_event(IOTC_EV_DISCONNECTED)->u.disconnected.retry_in_ms);
}

/* The nine of api-design.md, section 28.2, and no other. */
static void test_the_alerts_that_refuse_the_client(void)
{
    static const int refuse[] = { 40, 42, 43, 44, 45, 46, 48, 49, 116 };
    unsigned int n = 0;

    for (int alert = 0; alert < 256; alert++) {
        bool listed = false;

        for (size_t i = 0; i < sizeof(refuse) / sizeof(refuse[0]); i++) {
            listed = listed || refuse[i] == alert;
        }
        TEST_ASSERT_EQUAL_MESSAGE(listed, iotc_transport_alert_refuses(alert), "alert");
        n += listed ? 1U : 0U;
    }
    TEST_ASSERT_EQUAL_UINT(9, n);
}

/* --- The token (ID-3, ID-4) ---------------------------------------------------------------- */

/* Through a whole handshake: the key signs in the token, which is opened
 * read-only and logged in to as its user, and nothing is written to it or
 * read of the key. */
static void connect_watched(int max_version)
{
    tls_server_opts_t o = opts("ok", max_version);

    pal.pkcs11_wrap = p11_watch_wrap;
    connect_to(&o);
    assert_connected();
    TEST_ASSERT_TRUE(p11_watch.sessions > 0U);
    TEST_ASSERT_EQUAL_HEX32(0, p11_watch.session_flags & CKF_RW_SESSION_FLAG);
    TEST_ASSERT_TRUE(p11_watch.logins > 0U);
    TEST_ASSERT_EQUAL_UINT(0, p11_watch.logins_not_user);
    TEST_ASSERT_EQUAL_UINT(0, p11_watch.writes);
    TEST_ASSERT_EQUAL_UINT(0, p11_watch.secret_reads);
    TEST_ASSERT_EQUAL_UINT(2, p11_watch.signs);   /* the key matches the IDevID (identity.c), then the handshake */
}

static void test_the_key_signs_in_a_read_only_token_with_tls_1_3(void)
{
    connect_watched(MBEDTLS_SSL_VERSION_TLS1_3);
}

static void test_the_key_signs_in_a_read_only_token_with_tls_1_2(void)
{
    connect_watched(MBEDTLS_SSL_VERSION_TLS1_2);
}

/* --- Connected ---------------------------------------------------------------------------- */

static void test_a_publish_reaches_the_server(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    run(10);
    TEST_ASSERT_TRUE(server.plain_len > msg.topic_len);
    TEST_ASSERT_EQUAL_HEX8(0x30, server.plain[0] & 0xF0U);
}

static void test_disconnecting_sends_close_notify(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_connected();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_disconnect(&client));
    run(10);
    TEST_ASSERT_EQUAL_INT(IOTC_IDLE, iotc_state(&client));
    TEST_ASSERT_TRUE(server.close_notify);
}

/* What a connected client says when it publishes to a server that has
 * just closed, after `said`. */
static iotc_reason_t publish_to_a_closed_server(void (*said)(void))
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    pal.send_closed = false;
    pal.rx_len = pal.rx_pos = 0;
    pal.tx_len = 0;
    connect_to(&o);
    assert_connected();
    if (said != NULL) {
        said();
    }
    pal.send_closed = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    for (unsigned int i = 0; i < 5U; i++) {
        (void)step();   /* a closed socket is readable, and wakes the client */
    }
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    return last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason;
}

static void says_access_denied(void)
{
    tls_server_alert(&server, MBEDTLS_SSL_ALERT_MSG_ACCESS_DENIED);
}

static void test_the_servers_last_word_is_heard_when_a_publish_fails(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_REFUSED, publish_to_a_closed_server(says_access_denied));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_LOST, publish_to_a_closed_server(NULL));
}

static void test_connects_again_after_a_lost_connection(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_connected();
    pal.rx_closed = true;
    run(5);
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_HEX16(0, iotc_transport_tls_version(&client.net));   /* no connection */

    /* A new connection, to a new server. */
    tls_server_free(&server);
    tls_server_init(&server, &pal, &o);
    pal.rx_closed = false;
    pal.rx_len = pal.rx_pos = 0;
    pal.tx_len = 0;
    pal.now_ms += cfg.backoff.max_ms;
    run(100);
    assert_connected();
}

/* --- The pool runs out (IOTC_REASON_TLS_MEMORY) --------------------------------------------- */

/* Take the pool's largest free block but for `spare` bytes of it, so that
 * what the client asks for next fails as it would in a pool too small. */
static void *take_all_but(size_t spare)
{
    size_t fits = 0;

    for (size_t bit = 65536; bit >= 8U; bit /= 2U) {
        void *p = mbedtls_calloc(1, fits + bit);

        if (p != NULL) {
            fits += bit;
            mbedtls_free(p);
        }
    }
    return fits > spare ? mbedtls_calloc(1, fits - spare) : NULL;
}

/* A connection whose client has only `spare` bytes of the pool from the
 * server's first message on. The server, which shares the pool, has it all. */
static const iotc_event_t *connect_with_spare(const tls_server_opts_t *o, size_t spare)
{
    TEST_ASSERT_EQUAL_INT(IOTC_OK, init_with(o));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    pal.rx_len = pal.rx_pos = 0;
    pal.tx_len = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    for (unsigned int i = 0; i < 100U; i++) {
        void *held = pal.rx_len > 0U ? take_all_but(spare) : NULL;

        (void)step();
        mbedtls_free(held);
        if (iotc_state(&client) == IOTC_BACKOFF) {
            return last_event(IOTC_EV_DISCONNECTED);
        }
        tls_server_step(&server);
        if (server.done && server.result == 0) {
            break;
        }
    }
    return NULL;
}

typedef struct {
    unsigned int quiet;     /* only the certificate's verification failed */
    unsigned int loud;      /* Mbed TLS gave another error */
    unsigned int passed;    /* the handshake succeeded */
} starved_t;

/* From nothing to spare to more than enough. */
static starved_t starve(const char *cert, int max_version, iotc_reason_t quiet)
{
    tls_server_opts_t o = opts(cert, max_version);
    starved_t n = { 0, 0, 0 };

    for (size_t spare = 0; spare <= 16384U; spare += 1024U) {
        const iotc_event_t *e = connect_with_spare(&o, spare);

        if (e == NULL) {
            n.passed++;
        } else if (e->u.disconnected.tls_error == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            TEST_ASSERT_EQUAL_INT(quiet, e->u.disconnected.reason);
            n.quiet++;
        } else {
            TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_MEMORY, e->u.disconnected.reason);
            n.loud++;
        }
    }
    return n;
}

static void test_a_pool_that_runs_out_isnt_an_untrusted_certificate_with_tls_1_2(void)
{
    starved_t n = starve("ok", MBEDTLS_SSL_VERSION_TLS1_2, IOTC_REASON_TLS_MEMORY);

    TEST_ASSERT_TRUE(n.quiet > 0U && n.loud > 0U && n.passed > 0U);
}

static void test_a_pool_that_runs_out_isnt_an_untrusted_certificate_with_tls_1_3(void)
{
    starved_t n = starve("ok", MBEDTLS_SSL_VERSION_TLS1_3, IOTC_REASON_TLS_MEMORY);

    /* The key exchange comes before the certificate, and takes as much. */
    TEST_ASSERT_TRUE(n.loud > 0U && n.passed > 0U);
}

/* Its own fault is the reason, though the pool ran out as well. */
static void test_an_expired_certificate_is_one_even_if_the_pool_runs_out(void)
{
    starved_t n = starve("expired", MBEDTLS_SSL_VERSION_TLS1_2, IOTC_REASON_TLS_VERIFY);

    TEST_ASSERT_TRUE(n.quiet > 0U && n.loud > 0U && n.passed == 0U);
}

static void test_a_wrong_name_is_one_even_if_the_pool_runs_out(void)
{
    tls_server_opts_t o = opts("other-name", MBEDTLS_SSL_VERSION_TLS1_2);
    unsigned int both = 0;

    for (size_t spare = 0; spare <= 16384U; spare += 1024U) {
        const iotc_event_t *e = connect_with_spare(&o, spare);

        TEST_ASSERT_NOT_NULL(e);
        if (e != NULL && e->u.disconnected.tls_error == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_VERIFY, e->u.disconnected.reason);
            both += iotc_tls_pool_ran_out() ? 1U : 0U;
        }
    }
    TEST_ASSERT_TRUE(both > 0U);
}

/* This build's sessions have no tickets and no renegotiation: sending and
 * receiving take nothing from the pool, so what connects stays connected. */
static void connected_without_a_pool(int max_version)
{
    static uint8_t packet[2000] = { 0x30, 0xCD, 0x0F };   /* a PUBLISH of 1,997 more bytes, its topic empty */
    tls_server_opts_t o = opts("ok", max_version);
    void *held;

    connect_to(&o);
    assert_connected();
    held = take_all_but(0);
    iotc_tls_pool_watch();
    TEST_ASSERT_NULL(mbedtls_calloc(1, 4096));
    TEST_ASSERT_TRUE(iotc_tls_pool_ran_out());
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_publish(&client, &msg, NULL));
    (void)step();
    TEST_ASSERT_FALSE(iotc_tls_pool_ran_out());
    assert_connected();
    mbedtls_free(held);
    tls_server_step(&server);
    TEST_ASSERT_TRUE(server.plain_len > msg.topic_len);

    tls_server_send(&server, packet, sizeof(packet));
    held = take_all_but(0);
    (void)step();
    TEST_ASSERT_FALSE(iotc_tls_pool_ran_out());
    TEST_ASSERT_EQUAL_size_t(pal.rx_len, pal.rx_pos);   /* all of it was read */
    mbedtls_free(held);
}

static void test_a_connection_takes_nothing_from_the_pool_with_tls_1_2(void)
{
    connected_without_a_pool(MBEDTLS_SSL_VERSION_TLS1_2);
}

static void test_a_connection_takes_nothing_from_the_pool_with_tls_1_3(void)
{
    connected_without_a_pool(MBEDTLS_SSL_VERSION_TLS1_3);
}

static void test_asking_for_nothing_isnt_running_out(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    TEST_ASSERT_EQUAL_INT(IOTC_OK, init_with(&o));   /* the pool is ready */
    iotc_tls_pool_watch();
    mbedtls_free(mbedtls_calloc(0, 8));
    mbedtls_free(mbedtls_calloc(8, 0));
    TEST_ASSERT_FALSE(iotc_tls_pool_ran_out());
}

static void run_out(void)
{
    TEST_ASSERT_NULL(mbedtls_calloc(8, IOTC_TLS_POOL));
}

/* Another configuration of Mbed TLS may take some: simulated. */
static void test_a_pool_that_runs_out_while_connected_says_so(void)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);

    connect_to(&o);
    assert_connected();
    pal.on_recv = run_out;
    (void)step();
    pal.on_recv = NULL;
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_MEMORY, last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason);
}

/* --- More than the receive buffer holds (IOTC_REASON_TLS_RECORD) ----------------------------- */

/* The server's bytes, as they are: a record's header, and `len` zeros of
 * it. Returns how many of them the socket had no room for. */
static size_t raw_record(uint8_t type, size_t claims, size_t len)
{
    size_t now = len < sizeof(pal.rx) - 5U ? len : sizeof(pal.rx) - 5U;
    const uint8_t header[5] = { type, 3, 3, (uint8_t)(claims >> 8U), (uint8_t)claims };

    memcpy(pal.rx, header, sizeof(header));
    memset(&pal.rx[sizeof(header)], 0, now);
    pal.rx_pos = 0;
    pal.rx_len = sizeof(header) + now;
    return len - now;
}

/* What a connected client says about a record that breaks the connection. */
static iotc_reason_t after_record(int max_version, size_t claims, size_t len, size_t recv_room)
{
    tls_server_opts_t o = opts("ok", max_version);

    pal.rx_len = pal.rx_pos = 0;   /* the last connection's */
    pal.tx_len = 0;
    connect_to(&o);
    assert_connected();
    TEST_ASSERT_EQUAL_size_t(0, raw_record(MBEDTLS_SSL_MSG_APPLICATION_DATA, claims, len));
    pal.rx_closed = len > 0U && len < claims;
    pal.recv_room = recv_room;
    for (unsigned int i = 0; i < 100U && iotc_state(&client) == IOTC_CONNECTED; i++) {
        (void)step();
    }
    pal.rx_closed = false;
    pal.recv_room = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    return last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason;
}

static void test_a_record_too_large_says_so(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_RECORD, after_record(MBEDTLS_SSL_VERSION_TLS1_2, 20000, 0, 0));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_RECORD, after_record(MBEDTLS_SSL_VERSION_TLS1_3, 20000, 0, 0));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_RECORD, after_record(MBEDTLS_SSL_VERSION_TLS1_3, 20000, 0, 1));
}

/* Records that fit, and break the connection for another reason. */
static void test_a_bad_record_isnt_one_too_large(void)
{
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_LOST, after_record(MBEDTLS_SSL_VERSION_TLS1_2, 100, 100, 0));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_LOST, after_record(MBEDTLS_SSL_VERSION_TLS1_3, 100, 100, 0));
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_LOST, after_record(MBEDTLS_SSL_VERSION_TLS1_3, 0, 0, 0));      /* empty */
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_LOST, after_record(MBEDTLS_SSL_VERSION_TLS1_3, 100, 50, 0));   /* cut */
}

/* What the client says when the server's first record is this one. */
static iotc_reason_t first_record(size_t claims, size_t len)
{
    tls_server_opts_t o = opts("ok", MBEDTLS_SSL_VERSION_TLS1_3);
    size_t more = 0;

    TEST_ASSERT_EQUAL_INT(IOTC_OK, init_with(&o));
    pal.resolve_result = 0;
    pal.connect_result = 0;
    pal.rx_len = pal.rx_pos = 0;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_connect(&client));
    for (unsigned int i = 0; i < 100U && iotc_state(&client) != IOTC_BACKOFF; i++) {
        if (iotc_state(&client) == IOTC_TLS_HANDSHAKE && pal.rx_len == 0U) {
            more = raw_record(MBEDTLS_SSL_MSG_HANDSHAKE, claims, len);
        } else if (more > 0U && pal.rx_pos == pal.rx_len) {
            memset(pal.rx, 0, sizeof(pal.rx));
            pal.rx_pos = 0;
            pal.rx_len = more < sizeof(pal.rx) ? more : sizeof(pal.rx);
            more -= pal.rx_len;
        }
        (void)step();
    }
    TEST_ASSERT_EQUAL_INT(IOTC_BACKOFF, iotc_state(&client));
    return last_event(IOTC_EV_DISCONNECTED)->u.disconnected.reason;
}

static void test_a_record_too_large_in_the_handshake_says_so(void)
{
    const size_t fits = MBEDTLS_SSL_IN_CONTENT_LEN;

    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_RECORD, first_record(20000, 0));
    /* In the buffer's spare room, for encryption: taken, then refused. */
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS_RECORD, first_record(fits + 25U, fits + 25U));
    /* The largest that fits: zeros aren't a handshake message. */
    TEST_ASSERT_EQUAL_INT(IOTC_REASON_TLS, first_record(fits, fits));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_connects_with_tls_1_3);
    RUN_TEST(test_connects_with_tls_1_2);
    RUN_TEST(test_the_idevid_and_its_ca_are_the_clients_certificate);
    RUN_TEST(test_sends_the_host_name);
    RUN_TEST(test_the_handshake_takes_one_byte_at_a_time);
    RUN_TEST(test_the_handshake_has_a_time_limit);
    RUN_TEST(test_a_server_with_another_name_is_refused);
    RUN_TEST(test_a_server_from_another_root_is_refused);
    RUN_TEST(test_any_of_several_trust_anchors_will_do);
    RUN_TEST(test_no_trust_anchors_is_refused_at_init);
    RUN_TEST(test_a_server_that_sends_its_intermediate_ca_is_taken);
    RUN_TEST(test_a_server_without_its_intermediate_ca_is_refused);
    RUN_TEST(test_a_certificate_issued_by_one_that_isnt_a_ca_is_refused);
    RUN_TEST(test_a_root_with_the_trusted_ones_name_but_another_key_is_refused);
    RUN_TEST(test_a_wildcard_matches_a_name_one_label_below);
    RUN_TEST(test_a_wildcard_doesnt_match_a_name_two_labels_below);
    RUN_TEST(test_a_server_with_any_of_the_names_is_taken);
    RUN_TEST(test_with_names_the_hosts_name_isnt_enough);
    RUN_TEST(test_only_a_whole_dns_name_counts);
    RUN_TEST(test_a_right_name_doesnt_excuse_another_fault);
    RUN_TEST(test_a_name_that_is_none_is_refused_at_init);
    RUN_TEST(test_without_the_time_an_expired_certificate_is_refused);
    RUN_TEST(test_with_the_time_an_expired_certificate_is_refused);
    RUN_TEST(test_without_the_time_a_certificate_not_valid_yet_is_taken);
    RUN_TEST(test_with_the_time_a_certificate_not_valid_yet_is_refused);
    RUN_TEST(test_a_time_before_the_build_counts_as_none);
    RUN_TEST(test_the_profiles_alpn_goes_on_port_443);
    RUN_TEST(test_no_alpn_on_8883);
    RUN_TEST(test_a_refused_idevid_with_tls_1_3_is_a_refusal_while_connecting);
    RUN_TEST(test_a_refused_idevid_with_tls_1_2_is_a_refusal_in_the_handshake);
    RUN_TEST(test_a_refusal_before_the_clients_signature_is_heard_with_tls_1_3);
    RUN_TEST(test_a_refusal_before_the_clients_signature_is_heard_with_tls_1_2);
    RUN_TEST(test_a_server_that_closes_without_a_word_ends_the_handshake);
    RUN_TEST(test_access_denied_after_the_handshake_is_a_refusal);
    RUN_TEST(test_an_internal_error_is_an_alert_with_the_normal_backoff);
    RUN_TEST(test_the_alerts_that_refuse_the_client);
    RUN_TEST(test_the_key_signs_in_a_read_only_token_with_tls_1_3);
    RUN_TEST(test_the_key_signs_in_a_read_only_token_with_tls_1_2);
    RUN_TEST(test_a_publish_reaches_the_server);
    RUN_TEST(test_disconnecting_sends_close_notify);
    RUN_TEST(test_the_servers_last_word_is_heard_when_a_publish_fails);
    RUN_TEST(test_connects_again_after_a_lost_connection);
    RUN_TEST(test_a_pool_that_runs_out_isnt_an_untrusted_certificate_with_tls_1_2);
    RUN_TEST(test_a_pool_that_runs_out_isnt_an_untrusted_certificate_with_tls_1_3);
    RUN_TEST(test_an_expired_certificate_is_one_even_if_the_pool_runs_out);
    RUN_TEST(test_a_wrong_name_is_one_even_if_the_pool_runs_out);
    RUN_TEST(test_a_connection_takes_nothing_from_the_pool_with_tls_1_2);
    RUN_TEST(test_a_connection_takes_nothing_from_the_pool_with_tls_1_3);
    RUN_TEST(test_asking_for_nothing_isnt_running_out);
    RUN_TEST(test_a_pool_that_runs_out_while_connected_says_so);
    RUN_TEST(test_a_record_too_large_says_so);
    RUN_TEST(test_a_bad_record_isnt_one_too_large);
    RUN_TEST(test_a_record_too_large_in_the_handshake_says_so);
    if (server_up) {
        tls_server_free(&server);
    }
    return UNITY_END();
}
