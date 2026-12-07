/*
 * Spike on FreeRTOS: the spike's own client (src/client.c, unchanged) as
 * firmware for QEMU's mps2-an385 (Cortex-M3), to measure its RAM where it
 * will run (MEM-1).
 *
 * The event loop is src/main.c's, in one task: client_step(), then poll()
 * on the client's sockets until the next deadline. poll() and the socket
 * calls are FreeRTOS-Plus-TCP's (sockets.c).
 *
 * The tests write a configuration blob that QEMU loads at _poc_blob
 * (board/mps2_m3.ld): magic "PCFG", then TLV entries, each a u16 tag and a
 * u16 length (little-endian) and the value; tag 0 ends it. Tags 1-10 are
 * PoC-1's (poc/pkcs11-signing/freertos/fw_main.c). The token is PoC-1's
 * stub on PSA (psa_token.c), with its objects from the blob, because the
 * board has no secure storage.
 *
 * After RUN_MS the task stops the client, logs fw.resources (its stack and
 * Mbed TLS's heap) and stops QEMU: exit code 0 if it was connected to the
 * broker at least once, else 1.
 */
#include <malloc.h>
#include <poll.h>
#include <sys/socket.h>   /* before FreeRTOS_Sockets.h: see below */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"
#include "NetworkBufferManagement.h"
#include "CMSDK_CM3.h"

/* FreeRTOS_Sockets.h makes socklen_t a macro; the client's headers use
 * size/include's typedef. */
#undef socklen_t

#include "client.h"
#include "fw.h"
#include "heap.h"
#include "log.h"
#include "platform.h"

enum {
    TAG_KEY = 1,          /* the private key: the P-256 scalar */
    TAG_CERT = 2,         /* the IDevID, DER */
    TAG_CHAIN = 3,        /* its issuing CA, DER */
    TAG_CLOUD_CA = 4,     /* trust anchors for the broker, PEM */
    TAG_BROKER_IP = 5,    /* 4 bytes */
    TAG_PORT = 6,         /* u16, little-endian */
    TAG_TLS = 7,          /* "1.2" or "1.3": the highest version offered */
    TAG_CLIENT_ID = 8,
    TAG_SERVER_NAME = 9,
    TAG_SEED = 10,        /* TEST ONLY entropy seed */
    TAG_RUN_MS = 12,      /* u32: how long to run before stopping */
    TAG_PUBLISH_EVERY = 13, /* u32, ms; 0: publish nothing */
    TAG_BUFFER = 14,      /* u32: coreMQTT's buffer, bytes */
    TAG_ECC_MAX_OPS = 15, /* u32: restartable ECC's limit per step; 0: none (trim-restartable) */
    TAG_COUNT
};

typedef struct {
    const uint8_t *value;
    uint16_t len;
} tlv_t;

extern const uint8_t _poc_blob[];   /* board/mps2_m3.ld */
static tlv_t blob[TAG_COUNT];

/* Strings in the blob aren't NUL-terminated; these copies are. */
static char tls[8], client_id[64], server_name[128], host[16];
static uint8_t *cloud_ca;

static client_t client;

#define CLIENT_STACK_WORDS 4096u   /* 16 KiB: the high-water mark says what is used */
#define STATS_EVERY_MS 1000U
#define DRAIN_MS 2000U             /* for the last packets after client_stop() */

int psa_token_set_objects(const uint8_t *scalar, size_t scalar_len, const uint8_t *cert,
                          size_t cert_len, const uint8_t *ca, size_t ca_len, int lazy);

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

static uint32_t blob_u32(int tag, uint32_t dflt)
{
    const uint8_t *v = blob[tag].value;

    if (v == NULL || blob[tag].len != 4) {
        return dflt;
    }
    return (uint32_t) v[0] | (uint32_t) v[1] << 8 | (uint32_t) v[2] << 16 | (uint32_t) v[3] << 24;
}

static uint32_t now_ms(void)
{
    return (uint32_t) (poc_now_us() / 1000u);
}

static void client_task(void *arg)
{
    client_config_t cfg = {
        .host = host, .server_name = server_name, .client_id = client_id,
        .keep_alive_s = 60, .publish_topic = "poc/out", .subscribe = "poc/in/#",
        .identity = { .module = "builtin", .token = "psa-token", .key = "idevid", .tls_max = tls },
    };
    struct pollfd fds[1 + RESOLVER_MAX_FDS];
    size_t nfds = 0;
    client_state_t step_state, max_step_state = CLIENT_IDLE;
    uint64_t max_step_us = 0;
    uint32_t start, run_ms, next = 0, next_stats;
    unsigned long steps = 0;
    bool was_connected = false;
    heap_stats_t h;
    int rc;

    (void) arg;
    cfg.port = (uint16_t) (blob[TAG_PORT].value[0] | blob[TAG_PORT].value[1] << 8);
    cfg.publish_every_ms = blob_u32(TAG_PUBLISH_EVERY, 0);
    cfg.buffer_size = blob_u32(TAG_BUFFER, 1024);
    cfg.identity.ecc_max_ops = blob_u32(TAG_ECC_MAX_OPS, 0);
    cfg.identity.ca = cloud_ca;
    cfg.identity.ca_len = blob[TAG_CLOUD_CA].len + 1u;
    run_ms = blob_u32(TAG_RUN_MS, 10000);

    if (heap_install() != 0 || client_init(&client, &cfg, now_ms()) != 0) {
        log_event("config.error", "\"message\":\"client_init failed\"");
        fw_exit(2);
    }
    h = heap_stats();
    log_event("client.started", "\"buffer\":%lu,\"tx_queue\":%d,\"sizeof_client\":%lu,"
              "\"heap_now\":%lu,\"heap_peak\":%lu,\"heap_allocs\":%lu",
              (unsigned long) cfg.buffer_size, SPIKE_TX_QUEUE_SIZE, (unsigned long) sizeof(client),
              (unsigned long) h.now, (unsigned long) h.peak, (unsigned long) h.allocs);

    start = now_ms();
    next_stats = start + STATS_EVERY_MS;
    while ((int32_t) (now_ms() - (start + run_ms)) < 0) {
        uint64_t t0 = poc_now_us(), took;
        uint32_t now = (uint32_t) (t0 / 1000u);
        int32_t wait_ms;

        step_state = client.state;
        client_step(&client, now, fds, nfds, &next);
        took = poc_now_us() - t0;
        steps++;
        if (took > max_step_us) {
            max_step_us = took;
            max_step_state = step_state;
        }
        was_connected = was_connected || client.state == CLIENT_CONNECTED;
        now = now_ms();
        if ((int32_t) (now - next_stats) >= 0) {
            h = heap_stats();
            log_event("loop.stats", "\"steps\":%lu,\"max_step_us\":%lu,\"max_step_state\":\"%s\","
                      "\"state\":\"%s\",\"heap_now\":%lu,\"heap_peak\":%lu",
                      steps, (unsigned long) max_step_us, client_state_name(max_step_state),
                      client_state_name(client.state), (unsigned long) h.now, (unsigned long) h.peak);
            next_stats = now + STATS_EVERY_MS;
        }
        if ((int32_t) (next_stats - next) < 0) {
            next = next_stats;
        }
        if ((int32_t) (start + run_ms - next) < 0) {
            next = start + run_ms;
        }
        wait_ms = (int32_t) (next - now);
        nfds = client_poll_fds(&client, fds, sizeof(fds) / sizeof(fds[0]));
        if (poll(fds, nfds, wait_ms > 0 ? wait_ms : 0) <= 0) {
            for (size_t i = 0; i < nfds; i++) {
                fds[i].revents = 0;
            }
        }
    }
    rc = was_connected ? 0 : 1;
    client_stop(&client, now_ms());
    /* DISCONNECT and close_notify are queued: let Plus-TCP send them. */
    for (uint32_t t = now_ms(); sockets_closing() && now_ms() - t < DRAIN_MS;) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    {
        size_t net_now, net_peak, net_allocs;
        TaskHandle_t ip = FreeRTOS_GetIPTaskHandle();
        TaskHandle_t emac = xTaskGetHandle("EMAC");   /* the MPS2 driver's receive task */
        rtos_heap_stats(&net_now, &net_peak, &net_allocs);
        /* MEM-6: the network stack's dynamic RAM; its static RAM is in the
         * linker map (size/mapsize.py). */
        log_event("fw.network_stack",
                  "\"heap_peak\":%u,\"heap_now\":%u,\"allocs\":%u,"
                  "\"ip_task_stack_bytes\":%u,\"ip_task_stack_used_bytes\":%u,"
                  "\"driver_task_stack_bytes\":%u,\"driver_task_stack_used_bytes\":%u,"
                  "\"buffers\":%u,\"buffers_min_free\":%u,\"tcp_rx\":%u,\"tcp_tx\":%u",
                  (unsigned) net_peak, (unsigned) net_now, (unsigned) net_allocs,
                  (unsigned) (ipconfigIP_TASK_STACK_SIZE_WORDS * sizeof(StackType_t)),
                  (unsigned) ((ipconfigIP_TASK_STACK_SIZE_WORDS - uxTaskGetStackHighWaterMark(ip))
                              * sizeof(StackType_t)),
                  (unsigned) (nwRX_TASK_STACK_SIZE * sizeof(StackType_t)),
                  (unsigned) (emac == NULL ? 0U : (nwRX_TASK_STACK_SIZE - uxTaskGetStackHighWaterMark(emac))
                              * sizeof(StackType_t)),
                  (unsigned) ipconfigNUM_NETWORK_BUFFER_DESCRIPTORS,
                  (unsigned) uxGetMinimumFreeNetworkBuffers(),
                  (unsigned) ipconfigTCP_RX_BUFFER_LENGTH, (unsigned) ipconfigTCP_TX_BUFFER_LENGTH);
    }
    h = heap_stats();
    log_event("fw.resources",
              "\"rc\":%d,\"stack_bytes\":%u,\"stack_used_bytes\":%u,\"sizeof_client\":%u,"
              "\"mbedtls_heap_peak\":%u,\"mbedtls_heap_leaked\":%u,\"mbedtls_allocs\":%lu,"
              "\"max_step_us\":%lu,\"max_step_state\":\"%s\",\"malloc_arena\":%u",
              rc, (unsigned) (CLIENT_STACK_WORDS * 4u),
              (unsigned) ((CLIENT_STACK_WORDS - uxTaskGetStackHighWaterMark(NULL)) * 4u),
              (unsigned) sizeof(client), (unsigned) h.peak, (unsigned) h.now,
              (unsigned long) h.allocs, (unsigned long) max_step_us,
              client_state_name(max_step_state), (unsigned) mallinfo().arena);
    fw_exit(rc);
}

void vApplicationIPNetworkEventHook_Multi(eIPCallbackEvent_t event, struct xNetworkEndPoint *ep)
{
    static int started;

    (void) ep;
    if (event == eNetworkUp && !started) {
        started = 1;
        log_event("fw.network_up", NULL);
        /* Static, so FreeRTOS's heap holds only the network stack's
         * (rtos_heap.c, MEM-6). */
        static StaticTask_t tcb;
        static StackType_t stack[CLIENT_STACK_WORDS];
        if (xTaskCreateStatic(client_task, "client", CLIENT_STACK_WORDS, NULL,
                              tskIDLE_PRIORITY + 1, stack, &tcb) == NULL) {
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
    if (parse_blob() != 0
        || copy_string(TAG_TLS, tls, sizeof(tls), "1.3") != 0
        || copy_string(TAG_CLIENT_ID, client_id, sizeof(client_id), "spike") != 0
        || copy_string(TAG_SERVER_NAME, server_name, sizeof(server_name), "localhost") != 0
        || blob[TAG_KEY].value == NULL || blob[TAG_CERT].value == NULL
        || blob[TAG_CLOUD_CA].value == NULL || blob[TAG_SEED].len < 32
        || blob[TAG_BROKER_IP].len != 4 || blob[TAG_PORT].len != 2) {
        log_event("config.error", "\"what\":\"configuration blob\"");
        fw_exit(2);
    }
    fw_seed_test_entropy(blob[TAG_SEED].value, blob[TAG_SEED].len);
    snprintf(host, sizeof(host), "%u.%u.%u.%u", blob[TAG_BROKER_IP].value[0],
             blob[TAG_BROKER_IP].value[1], blob[TAG_BROKER_IP].value[2], blob[TAG_BROKER_IP].value[3]);

    /* The PEM parser needs the terminating NUL, which the blob lacks. */
    cloud_ca = malloc(blob[TAG_CLOUD_CA].len + 1u);
    if (cloud_ca == NULL) {
        fw_exit(2);
    }
    memcpy(cloud_ca, blob[TAG_CLOUD_CA].value, blob[TAG_CLOUD_CA].len);
    cloud_ca[blob[TAG_CLOUD_CA].len] = '\0';

    if (psa_token_set_objects(blob[TAG_KEY].value, blob[TAG_KEY].len,
                              blob[TAG_CERT].value, blob[TAG_CERT].len,
                              blob[TAG_CHAIN].value, blob[TAG_CHAIN].len, 0) != 0) {
        log_event("config.error", "\"what\":\"token objects\"");
        fw_exit(2);
    }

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

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack,
                                   configSTACK_DEPTH_TYPE *words)
{
    static StaticTask_t idle_tcb;
    static StackType_t idle_stack[configMINIMAL_STACK_SIZE];

    *tcb = &idle_tcb;
    *stack = idle_stack;
    *words = configMINIMAL_STACK_SIZE;
}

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

BaseType_t xApplicationDNSQueryHook_Multi(struct xNetworkEndPoint *ep, const char *name)
{
    (void) ep;
    (void) name;
    return pdFALSE;
}

const char *pcApplicationHostnameHook(void)
{
    return "spike";
}
