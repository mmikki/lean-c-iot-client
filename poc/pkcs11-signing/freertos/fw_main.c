/*
 * PoC-1, part 3: the client as FreeRTOS firmware for QEMU's mps2-an385.
 *
 * The tests write a configuration blob (tests/test_freertos.py) that QEMU
 * loads at POC_BLOB_ADDR (board/mps2_m3.ld): magic "PCFG", then TLV entries,
 * each a u16 tag and a u16 length (little-endian) and the value. The blob
 * holds the token's objects, because this board has no secure storage. The
 * token is linked in: with Mbed TLS 4 the PSA stub (src/psa_token.c), with
 * Mbed TLS 3.6 corePKCS11 (POC_TOKEN_COREPKCS11, corepkcs11/).
 *
 * main() starts FreeRTOS-Plus-TCP with a static address in QEMU's user
 * network (10.0.2.15; the host is 10.0.2.2). When the network is up, the
 * client task connects to the broker and runs the shared client
 * (src/client.c). It then logs its stack and heap use and stops QEMU with
 * the client's exit code.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"
#include "CMSDK_CM3.h"

#include "client.h"
#include "fw.h"
#include "log.h"
#include "platform.h"

enum {
    TAG_KEY = 1,          /* the private key: a scalar (stub), DER (corePKCS11) */
    TAG_CERT = 2,         /* the IDevID, DER */
    TAG_CHAIN = 3,        /* its issuing CA, DER */
    TAG_CLOUD_CA = 4,     /* trust anchors for the broker, PEM */
    TAG_BROKER_IP = 5,    /* 4 bytes */
    TAG_PORT = 6,         /* u16, little-endian */
    TAG_TLS = 7,          /* "1.2" or "1.3" */
    TAG_CLIENT_ID = 8,
    TAG_SERVER_NAME = 9,
    TAG_SEED = 10,        /* TEST ONLY entropy seed */
    TAG_MODE = 11,        /* "eager" or "lazy" (psa_token.c only) */
    TAG_COUNT
};

typedef struct {
    const uint8_t *value;
    uint16_t len;
} tlv_t;

extern const uint8_t _poc_blob[];   /* board/mps2_m3.ld */
static tlv_t blob[TAG_COUNT];

/* Strings in the blob aren't NUL-terminated; these copies are. */
static char tls[8], client_id[64], server_name[128], mode[8];
static uint8_t *cloud_ca;

#define CLIENT_STACK_WORDS 4096u   /* 16 KiB */

#if defined(POC_TOKEN_COREPKCS11)
void corepkcs11_pal_set_objects(const uint8_t *key, size_t key_len, const uint8_t *cert,
                                size_t cert_len, const uint8_t *ca, size_t ca_len);
#else
int psa_token_set_objects(const uint8_t *scalar, size_t scalar_len, const uint8_t *cert,
                          size_t cert_len, const uint8_t *ca, size_t ca_len, int lazy);
#endif

static int parse_blob(void)
{
    const uint8_t *p = _poc_blob;
    size_t total = 0;

    if (memcmp(p, "PCFG", 4) != 0) {
        return -1;
    }
    p += 4;
    for (;;) {
        uint16_t tag = (uint16_t) (p[0] | p[1] << 8), len = (uint16_t) (p[2] | p[3] << 8);
        if (tag == 0) {
            break;
        }
        if (tag >= TAG_COUNT || (total += 4u + len) > 0x40000u) {
            return -1;
        }
        blob[tag].value = p + 4;
        blob[tag].len = len;
        p += 4u + len;
    }
    return 0;
}

static int copy_string(int tag, char *out, size_t size, const char *dflt)
{
    if (blob[tag].value == NULL) {
        strncpy(out, dflt, size - 1);
        return 0;
    }
    if (blob[tag].len >= size) {
        return -1;
    }
    memcpy(out, blob[tag].value, blob[tag].len);
    out[blob[tag].len] = '\0';
    return 0;
}

static int net_send(void *ctx, const unsigned char *buf, size_t len)
{
    BaseType_t n = FreeRTOS_send(*(Socket_t *) ctx, buf, len, 0);
    return n >= 0 ? (int) n : -1;
}

static int net_recv(void *ctx, unsigned char *buf, size_t len)
{
    BaseType_t n = FreeRTOS_recv(*(Socket_t *) ctx, buf, len, 0);
    return n > 0 ? (int) n : (n == 0 ? -1 /* timeout */ : (n == -pdFREERTOS_ERRNO_ENOTCONN ? 0 : -1));
}

static Socket_t tcp_connect(const uint8_t ip[4], uint16_t port)
{
    struct freertos_sockaddr addr;
    TickType_t timeout = pdMS_TO_TICKS(20000);
    Socket_t s = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_STREAM, FREERTOS_IPPROTO_TCP);

    if (s == FREERTOS_INVALID_SOCKET) {
        return s;
    }
    FreeRTOS_setsockopt(s, 0, FREERTOS_SO_RCVTIMEO, &timeout, sizeof(timeout));
    FreeRTOS_setsockopt(s, 0, FREERTOS_SO_SNDTIMEO, &timeout, sizeof(timeout));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = FREERTOS_AF_INET;
    addr.sin_port = FreeRTOS_htons(port);
    addr.sin_address.ulIP_IPv4 = FreeRTOS_inet_addr_quick(ip[0], ip[1], ip[2], ip[3]);
    if (FreeRTOS_connect(s, &addr, sizeof(addr)) != 0) {
        FreeRTOS_closesocket(s);
        return FREERTOS_INVALID_SOCKET;
    }
    return s;
}

static void client_task(void *arg)
{
    poc_client_config_t cfg;
    Socket_t sock;
    size_t now, peak, allocs;
    uint16_t port;
    uint64_t start;
    int rc = 1, leaked;

    (void) arg;
    if (blob[TAG_BROKER_IP].len != 4 || blob[TAG_PORT].len != 2) {
        log_event("config.error", "\"what\":\"broker address\"");
        fw_exit(2);
    }
    port = (uint16_t) (blob[TAG_PORT].value[0] | blob[TAG_PORT].value[1] << 8);

    start = poc_now_us();
    sock = tcp_connect(blob[TAG_BROKER_IP].value, port);
    if (sock == FREERTOS_INVALID_SOCKET) {
        log_event("tcp.error", NULL);
        fw_exit(1);
    }
    log_event("tcp.connected", "\"us\":%llu", (unsigned long long) (poc_now_us() - start));

    memset(&cfg, 0, sizeof(cfg));
    cfg.module = "builtin";
    cfg.key = "idevid";
#if defined(POC_TOKEN_COREPKCS11)
    cfg.token = NULL;   /* corePKCS11 has one slot and no token information */
    cfg.cert_label = "idevid-cert";
    cfg.ca_label = "idevid-ca";
#else
    cfg.token = "psa-token";
#endif
    cfg.ca = cloud_ca;
    cfg.ca_len = blob[TAG_CLOUD_CA].len + 1u;
    cfg.tls = tls;
    cfg.server_name = server_name;
    cfg.client_id = client_id;
    cfg.net = &sock;
    cfg.send = net_send;
    cfg.recv = net_recv;
    rc = poc_client_run(&cfg);

    FreeRTOS_shutdown(sock, FREERTOS_SHUT_RDWR);
    FreeRTOS_closesocket(sock);

    leaked = fw_platform_finish();
    fw_mem_stats(&now, &peak, &allocs);
    log_event("fw.resources",
              "\"rc\":%d,\"stack_bytes\":%u,\"stack_used_bytes\":%u,"
              "\"mbedtls_heap_peak\":%u,\"mbedtls_heap_leaked\":%u,\"mbedtls_allocs\":%u,"
              "\"mutexes_leaked\":%d",
              rc, (unsigned) (CLIENT_STACK_WORDS * 4u),
              (unsigned) ((CLIENT_STACK_WORDS - uxTaskGetStackHighWaterMark(NULL)) * 4u),
              (unsigned) peak, (unsigned) now, (unsigned) allocs, leaked);
    fw_exit(rc);
}

void vApplicationIPNetworkEventHook_Multi(eIPCallbackEvent_t event, struct xNetworkEndPoint *ep)
{
    static int started;

    (void) ep;
    if (event == eNetworkUp && !started) {
        started = 1;
        log_event("fw.network_up", NULL);
        if (xTaskCreate(client_task, "client", CLIENT_STACK_WORDS, NULL,
                        tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
            log_event("fw.error", "\"what\":\"client task\"");
            fw_exit(2);
        }
    }
}

int main(void)
{
    static NetworkInterface_t interface;
    static NetworkEndPoint_t endpoint;
    static const uint8_t ip[4] = { 10, 0, 2, 15 }, mask[4] = { 255, 255, 255, 0 };
    static const uint8_t gateway[4] = { 10, 0, 2, 2 }, dns[4] = { 10, 0, 2, 3 };
    static const uint8_t mac[6] = { configMAC_ADDR0, configMAC_ADDR1, configMAC_ADDR2,
                                    configMAC_ADDR3, configMAC_ADDR4, configMAC_ADDR5 };
    extern NetworkInterface_t *pxMPS2_FillInterfaceDescriptor(BaseType_t, NetworkInterface_t *);

    log_event("fw.started", NULL);
    fw_platform_init();
    if (parse_blob() != 0
        || copy_string(TAG_TLS, tls, sizeof(tls), "1.3") != 0
        || copy_string(TAG_CLIENT_ID, client_id, sizeof(client_id), "poc-1") != 0
        || copy_string(TAG_SERVER_NAME, server_name, sizeof(server_name), "localhost") != 0
        || copy_string(TAG_MODE, mode, sizeof(mode), "eager") != 0
        || blob[TAG_KEY].value == NULL || blob[TAG_CERT].value == NULL
        || blob[TAG_CLOUD_CA].value == NULL || blob[TAG_SEED].len < 32) {
        log_event("config.error", "\"what\":\"configuration blob\"");
        fw_exit(2);
    }
    fw_seed_test_entropy(blob[TAG_SEED].value, blob[TAG_SEED].len);

    /* The PEM parser needs the terminating NUL, which the blob lacks. */
    cloud_ca = malloc(blob[TAG_CLOUD_CA].len + 1u);
    if (cloud_ca == NULL) {
        fw_exit(2);
    }
    memcpy(cloud_ca, blob[TAG_CLOUD_CA].value, blob[TAG_CLOUD_CA].len);
    cloud_ca[blob[TAG_CLOUD_CA].len] = '\0';

#if defined(POC_TOKEN_COREPKCS11)
    corepkcs11_pal_set_objects(blob[TAG_KEY].value, blob[TAG_KEY].len,
                               blob[TAG_CERT].value, blob[TAG_CERT].len,
                               blob[TAG_CHAIN].value, blob[TAG_CHAIN].len);
#else
    if (psa_token_set_objects(blob[TAG_KEY].value, blob[TAG_KEY].len,
                              blob[TAG_CERT].value, blob[TAG_CERT].len,
                              blob[TAG_CHAIN].value, blob[TAG_CHAIN].len,
                              strcmp(mode, "lazy") == 0) != 0) {
        log_event("config.error", "\"what\":\"token objects\"");
        fw_exit(2);
    }
#endif

    NVIC_SetPriority(ETHERNET_IRQn, configMAC_INTERRUPT_PRIORITY);
    pxMPS2_FillInterfaceDescriptor(0, &interface);
    FreeRTOS_FillEndPoint(&interface, &endpoint, ip, mask, gateway, dns, mac);
    if (FreeRTOS_IPInit_Multi() != pdPASS) {
        log_event("fw.error", "\"what\":\"FreeRTOS_IPInit_Multi\"");
        fw_exit(2);
    }
    vTaskStartScheduler();
    fw_exit(3);
}

/* --- FreeRTOS hooks ------------------------------------------------------ */

void vApplicationMallocFailedHook(void)
{
    log_event("fw.fatal", "\"what\":\"malloc failed\"");
    fw_exit(4);
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void) task;
    log_event("fw.fatal", "\"what\":\"stack overflow\",\"task\":\"%s\"", name);
    fw_exit(4);
}

void vAssertCalled(void)
{
    log_event("fw.fatal", "\"what\":\"assert\"");
    fw_exit(4);
}

void vLoggingPrintf(const char *format, ...)
{
    (void) format;
}

/* FreeRTOS-Plus-TCP asks for these when it is built with DNS/LLMNR off. */
BaseType_t xApplicationDNSQueryHook_Multi(struct xNetworkEndPoint *ep, const char *name)
{
    (void) ep;
    (void) name;
    return pdFALSE;
}

const char *pcApplicationHostnameHook(void)
{
    return "poc-1";
}
