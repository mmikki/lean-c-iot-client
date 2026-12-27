/*
 * The FreeRTOS PAL (iotc_pal_freertos.h; architecture, section 7). Nothing
 * here blocks but pal_wait()'s FreeRTOS_select() (EVT-2). Where
 * FreeRTOS-Plus-TCP differs from POSIX (the spike's findings):
 *
 * - A connecting socket counts as writable before it is connected: it has
 *   room to send. So pal_wait() doesn't ask for "writable" while it
 *   connects; the socket's connect handler, which Plus-TCP calls from its
 *   IP task when the connection opens or fails, signals the set instead.
 * - FreeRTOS_closesocket() drops what is still unsent. pal_sock_close()
 *   therefore shuts the connection down, which sends FIN once the data is
 *   out, and releases the socket later: when the peer has acknowledged the
 *   FIN, or after CLOSE_LINGER_MS, Plus-TCP's documented way to close.
 *   Not when recv() fails: it does as soon as the shutdown begins.
 * - Plus-TCP has no Nagle algorithm to turn off (PoC-1, finding 4).
 */
#include "iotc_pal_freertos.h"

#include <string.h>

#include "task.h"

#include "iotc/iotc_json.h"
#include "iotc_log_compact.h"
#include "segments.h"

#define CLOSE_LINGER_MS 2000U

/* The store, on the board's flash: logged when it is new, or fails. */
static void mount_store(iotc_pal_t *p)
{
    bool formatted = false;
    iotc_log_field_t f;
    iotc_log_event_t e;

    memset(&f, 0, sizeof(f));
    if (iotc_store_lfs_mount(&p->store, p->cfg.flash, &formatted) != IOTC_OK) {
        f.key = (uint8_t)IOTC_KEY_ERROR;
        f.type = IOTC_FIELD_I32;
        f.v.i32 = (int32_t)p->store.error;
        e.level = IOTC_LOG_ERROR;
        e.id = (uint16_t)IOTC_LOG_STORE_FAILED;
    } else if (formatted) {
        f.key = (uint8_t)IOTC_KEY_BYTES;
        f.type = IOTC_FIELD_U32;
        f.v.u32 = p->cfg.flash->page_size * p->cfg.flash->pages;
        e.level = IOTC_LOG_INFO;
        e.id = (uint16_t)IOTC_LOG_STORE_FORMATTED;
    } else {
        return;
    }
    e.fields = &f;
    e.n_fields = 1;
    pal_log(p, &e);
}

iotc_status_t iotc_pal_freertos_init(iotc_pal_t *p, const iotc_pal_freertos_config_t *cfg)
{
    memset(p, 0, sizeof(*p));
    p->cfg = *cfg;
    p->lock = xSemaphoreCreateMutex();
    p->log_lock = xSemaphoreCreateMutex();
    p->set = FreeRTOS_CreateSocketSet();
    p->wake = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_DGRAM, FREERTOS_IPPROTO_UDP);
    if (p->lock == NULL || p->log_lock == NULL || p->set == NULL || p->wake == FREERTOS_INVALID_SOCKET) {
        if (p->wake == FREERTOS_INVALID_SOCKET) {
            p->wake = NULL;
        }
        iotc_pal_freertos_free(p);
        return IOTC_E_INTERNAL;
    }
    /* Never bound, so it never has data: it is in the set only for
     * FreeRTOS_SignalSocket() to reach the set through it. */
    FreeRTOS_FD_SET(p->wake, p->set, eSELECT_READ);
    if (cfg->flash != NULL) {
        mount_store(p);
    }
    return IOTC_OK;
}

static void release(Socket_t *s)
{
    if (*s != NULL) {
        (void)FreeRTOS_closesocket(*s);
        *s = NULL;
    }
}

void iotc_pal_freertos_free(iotc_pal_t *p)
{
    iotc_store_lfs_unmount(&p->store);
    iotc_pal_freertos_dns_cancel(p);
    pal_sock_close(p);
    release(&p->closing);
    release(&p->wake);
    if (p->set != NULL) {
        FreeRTOS_DeleteSocketSet(p->set);
        p->set = NULL;
    }
    if (p->lock != NULL) {
        vSemaphoreDelete(p->lock);
        p->lock = NULL;
    }
    if (p->log_lock != NULL) {
        vSemaphoreDelete(p->log_lock);
        p->log_lock = NULL;
    }
}

/* --- The socket --------------------------------------------------------------- */

/* Release the closed socket once what was sent is out, or at once. Its
 * state says so: FIN_WAIT_2 once the peer has acknowledged our FIN, and
 * with it every byte before it; TIME_WAIT or CLOSED once both sides have
 * closed, or the peer reset it. */
static void reap(iotc_pal_t *p, bool now)
{
    uint8_t byte;
    BaseType_t state;

    if (p->closing == NULL) {
        return;
    }
    while (FreeRTOS_recv(p->closing, &byte, 1, 0) > 0) {
        /* what the peer still sends, so its FIN is seen */
    }
    state = FreeRTOS_connstatus(p->closing);
    if (now || state == (BaseType_t)eFIN_WAIT_2 || state == (BaseType_t)eTIME_WAIT ||
        state == (BaseType_t)eCLOSED ||
        xTaskGetTickCount() - p->closed_at > pdMS_TO_TICKS(CLOSE_LINGER_MS)) {
        release(&p->closing);
    }
}

bool iotc_pal_freertos_closing(iotc_pal_t *p)
{
    reap(p, false);
    return p->closing != NULL;
}

/* Plus-TCP's connect handler, from its IP task: the connection opened, or
 * failed, or closed. The socket is in the set while the loop waits for it,
 * and the signal wakes FreeRTOS_select(). If pal_wait() has it out of the
 * set just then, the signal stays on the socket instead, and its next send
 * or receive returns -EINTR once: sock_error() takes that as "try again". */
static void on_connected(Socket_t s, BaseType_t connected)
{
    (void)connected;
    (void)FreeRTOS_SignalSocket(s);
}

int pal_sock_connect(iotc_pal_t *p, const iotc_addr_t *a, uint16_t port)
{
    static const TickType_t zero = 0;
    static const F_TCP_UDP_Handler_t handlers = { .pxOnTCPConnected = on_connected };
    struct freertos_sockaddr to;
    BaseType_t r;

    pal_sock_close(p);
    if (a->family != 4) {
        return IOTC_PAL_ERROR;   /* IPv4 only (FreeRTOSIPConfig.h) */
    }
    p->sock = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_STREAM, FREERTOS_IPPROTO_TCP);
    if (p->sock == FREERTOS_INVALID_SOCKET) {
        p->sock = NULL;
        return IOTC_PAL_ERROR;
    }
    (void)FreeRTOS_setsockopt(p->sock, 0, FREERTOS_SO_RCVTIMEO, &zero, sizeof(zero));
    (void)FreeRTOS_setsockopt(p->sock, 0, FREERTOS_SO_SNDTIMEO, &zero, sizeof(zero));
    (void)FreeRTOS_setsockopt(p->sock, 0, FREERTOS_SO_TCP_CONN_HANDLER, &handlers, sizeof(handlers));
    memset(&to, 0, sizeof(to));
    to.sin_len = (uint8_t)sizeof(to);
    to.sin_family = FREERTOS_AF_INET;
    to.sin_port = FreeRTOS_htons(port);
    memcpy(&to.sin_address.ulIP_IPv4, a->addr, 4);
    /* In the set before it connects, so the handler's signal reaches the
     * set however soon the connection opens. */
    p->sock_bits = eSELECT_READ | eSELECT_EXCEPT;
    FreeRTOS_FD_SET(p->sock, p->set, p->sock_bits);
    p->connecting = true;
    iotc_pal_freertos_segments_to(a->addr, to.sin_port);
    r = FreeRTOS_connect(p->sock, &to, sizeof(to));
    if (r != 0 && r != -pdFREERTOS_ERRNO_EWOULDBLOCK && r != -pdFREERTOS_ERRNO_EINPROGRESS) {
        pal_sock_close(p);
        return IOTC_PAL_ERROR;
    }
    return 0;
}

int pal_sock_connect_poll(iotc_pal_t *p)
{
    BaseType_t state;

    if (p->sock == NULL) {
        return IOTC_PAL_ERROR;
    }
    if (FreeRTOS_issocketconnected(p->sock) == pdTRUE) {
        p->connecting = false;
        return 0;
    }
    state = FreeRTOS_connstatus(p->sock);
    /* Refused, reset or timed out: Plus-TCP closes the socket. */
    return state == (BaseType_t)eCLOSED || state == (BaseType_t)eCLOSE_WAIT ? IOTC_PAL_ERROR
                                                                            : IOTC_PAL_PENDING;
}

/* Any other error fails the connection, and the core sees only that: its
 * number, Plus-TCP's, is logged here. */
static int sock_error(iotc_pal_t *p, BaseType_t r, iotc_log_id_t id)
{
    iotc_log_field_t f;
    iotc_log_event_t e;

    /* EINTR: the connect handler's signal, when it found the socket out of
     * the set (on_connected()). The call that returns it clears it. */
    if (r == 0 || r == -pdFREERTOS_ERRNO_EWOULDBLOCK || r == -pdFREERTOS_ERRNO_ENOSPC ||
        r == -pdFREERTOS_ERRNO_EAGAIN || r == -pdFREERTOS_ERRNO_EINTR) {
        return IOTC_PAL_WOULD_BLOCK;
    }
    /* Plus-TCP says ENOTCONN alike for a FIN and a reset. */
    if (r == -pdFREERTOS_ERRNO_ENOTCONN) {
        return IOTC_PAL_CLOSED;
    }
    memset(&f, 0, sizeof(f));
    f.key = (uint8_t)IOTC_KEY_ERROR;
    f.type = IOTC_FIELD_I32;
    f.v.i32 = (int32_t)r;
    e.level = IOTC_LOG_WARN;
    e.id = (uint16_t)id;
    e.fields = &f;
    e.n_fields = 1;
    pal_log(p, &e);
    return IOTC_PAL_ERROR;
}

int pal_sock_send(iotc_pal_t *p, const uint8_t *buf, size_t len)
{
    BaseType_t r;

    if (p->sock == NULL || p->connecting) {
        return IOTC_PAL_ERROR;
    }
    r = FreeRTOS_send(p->sock, buf, len > INT32_MAX ? INT32_MAX : len, 0);
    return r > 0 ? (int)r : sock_error(p, r, IOTC_LOG_SOCK_SEND_ERROR);
}

int pal_sock_recv(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    BaseType_t r;

    if (p->sock == NULL || p->connecting) {
        return IOTC_PAL_ERROR;
    }
    r = FreeRTOS_recv(p->sock, buf, len > INT32_MAX ? INT32_MAX : len, 0);
    return r > 0 ? (int)r : sock_error(p, r, IOTC_LOG_SOCK_RECV_ERROR);
}

void pal_sock_close(iotc_pal_t *p)
{
    if (p->sock == NULL) {
        return;
    }
    if (p->sock_bits != 0U) {
        FreeRTOS_FD_CLR(p->sock, p->set, eSELECT_ALL);
        p->sock_bits = 0;
    }
    reap(p, true);   /* one closing at a time */
    if (FreeRTOS_issocketconnected(p->sock) == pdTRUE &&
        FreeRTOS_shutdown(p->sock, FREERTOS_SHUT_RDWR) == 0) {
        p->closing = p->sock;   /* FIN once the data is out; released by reap() */
        p->closed_at = xTaskGetTickCount();
        p->sock = NULL;
    } else {
        release(&p->sock);      /* never connected, or gone: nothing to send */
    }
    p->connecting = false;
}

/* --- Time, waiting and waking ------------------------------------------------------ */

/* Milliseconds since the scheduler started, counting the tick count's
 * overflows, so it doesn't wrap. */
uint64_t iotc_pal_freertos_ms64(void)
{
    TimeOut_t t;
    uint64_t ticks;

    vTaskSetTimeOutState(&t);
    ticks = ((uint64_t)(uint32_t)t.xOverflowCount << 32) | (uint64_t)t.xTimeOnEntering;
    /* A 1 kHz tick needs no 64-bit division, which would pull in libgcc's. */
    return configTICK_RATE_HZ == 1000U ? ticks : ticks * 1000U / configTICK_RATE_HZ;
}

uint32_t pal_now_ms(iotc_pal_t *p)
{
    (void)p;
    return (uint32_t)iotc_pal_freertos_ms64();   /* wraps after 49 days, as iotc_pal.h says */
}

void pal_wait(iotc_pal_t *p, uint32_t deadline_ms, unsigned int want)
{
    int32_t left = (int32_t)(deadline_ms - pal_now_ms(p));   /* wraps safely */
    EventBits_t bits = 0;

    reap(p, false);
    if (p->sock != NULL && want != 0U) {
        bits = eSELECT_EXCEPT;
        if ((want & IOTC_WAIT_READ) != 0U) {
            bits |= eSELECT_READ;
        }
        if ((want & IOTC_WAIT_WRITE) != 0U && !p->connecting) {
            bits |= eSELECT_WRITE;   /* while connecting, the connect handler says */
        }
    }
    if (bits != p->sock_bits) {   /* each change is a message to the IP task */
        if (p->sock_bits != 0U) {
            FreeRTOS_FD_CLR(p->sock, p->set, eSELECT_ALL);
        }
        if (bits != 0U) {
            FreeRTOS_FD_SET(p->sock, p->set, bits);
        }
        p->sock_bits = bits;
    }
    if (p->connecting && (want & IOTC_WAIT_WRITE) != 0U) {
        BaseType_t state = FreeRTOS_connstatus(p->sock);

        if (state != (BaseType_t)eCONNECT_SYN && state != (BaseType_t)eSYN_FIRST) {
            left = 0;   /* opened or failed already: the poll says which */
        }
    }
    (void)FreeRTOS_select(p->set, left > 0 ? pdMS_TO_TICKS((uint32_t)left) : 0);
}

void pal_wake(iotc_pal_t *p)
{
    /* Sets the set's signal bit, which stays set until the next
     * FreeRTOS_select() returns for it: a wake before the wait isn't lost. */
    (void)FreeRTOS_SignalSocket(p->wake);
}

void pal_lock(iotc_pal_t *p)
{
    (void)xSemaphoreTake(p->lock, portMAX_DELAY);
}

void pal_unlock(iotc_pal_t *p)
{
    (void)xSemaphoreGive(p->lock);
}

/* --- The token ---------------------------------------------------------------------- */

iotc_status_t pal_pkcs11(iotc_pal_t *p, const char *module_path, void **functions)
{
    (void)module_path;   /* no shared libraries: the token is linked in */
    *functions = NULL;
    if (p->cfg.pkcs11_get_function_list == NULL || p->cfg.pkcs11_get_function_list(functions) != 0UL) {
        *functions = NULL;
        return IOTC_E_NOT_FOUND;
    }
    return IOTC_OK;
}

/* --- Randomness and wall-clock time ------------------------------------------------------ */

iotc_status_t pal_random(iotc_pal_t *p, uint8_t *buf, size_t len)
{
    (void)p;
    return iotc_pal_freertos_entropy(buf, len) ? IOTC_OK : IOTC_E_INTERNAL;
}

void iotc_pal_freertos_set_time(iotc_pal_t *p, int64_t unix_s)
{
    taskENTER_CRITICAL();
    p->time_base_s = unix_s;
    p->time_base_ms = pal_now_ms(p);
    p->time_known = true;
    taskEXIT_CRITICAL();
}

iotc_status_t pal_wall_time(iotc_pal_t *p, int64_t *unix_s)
{
    iotc_status_t st = IOTC_E_NOT_FOUND;

    taskENTER_CRITICAL();
    if (p->time_known) {
        *unix_s = p->time_base_s + (int64_t)((pal_now_ms(p) - p->time_base_ms) / 1000U);
        st = IOTC_OK;
    }
    taskEXIT_CRITICAL();
    return st;
}

/* Plus-TCP's random numbers: DNS query IDs, ports, TCP's initial sequence
 * numbers. */
BaseType_t xApplicationGetRandomNumber(uint32_t *pulNumber)
{
    return iotc_pal_freertos_entropy((uint8_t *)pulNumber, sizeof(*pulNumber)) ? pdTRUE : pdFALSE;
}

uint32_t ulApplicationGetNextSequenceNumber(uint32_t ulSourceAddress, uint16_t usSourcePort,
                                            uint32_t ulDestinationAddress, uint16_t usDestinationPort)
{
    uint32_t n = 0;

    (void)ulSourceAddress;
    (void)usSourcePort;
    (void)ulDestinationAddress;
    (void)usDestinationPort;
    (void)xApplicationGetRandomNumber(&n);   /* random: RFC 6528 asks no more of a client */
    return n;
}

/* --- Logs ------------------------------------------------------------------------------ */

void pal_log(iotc_pal_t *p, const iotc_log_event_t *e)
{
    char line[160];
    size_t len = iotc_log_compact(line, sizeof(line) - 1U, e);

    line[len++] = '\n';
    if (p->cfg.log_write == NULL) {
        return;
    }
    (void)xSemaphoreTake(p->log_lock, portMAX_DELAY);   /* lines from two tasks don't mix */
    p->cfg.log_write(line, len);
    (void)xSemaphoreGive(p->log_lock);
}

/* --- The device (REG-10) ------------------------------------------------------------------ */

void iotc_pal_freertos_set_boot_reason(iotc_pal_t *p, const char *reason)
{
    p->boot_reason = reason;
}

/* The signature is the PAL contract's, which other PALs need writable. */
// cppcheck-suppress constParameterPointer
iotc_status_t pal_device_info(iotc_pal_t *p, iotc_json_writer_t *w)
{
    if (p->cfg.model != NULL) {
        iotc_json_str(w, "model", p->cfg.model);
    }
    if (p->cfg.firmware != NULL) {
        iotc_json_str(w, "fw", p->cfg.firmware);
    }
    if (p->boot_reason != NULL) {
        iotc_json_obj(w, "boot");
        iotc_json_str(w, "reason", p->boot_reason);
        iotc_json_end(w);
    }
    return IOTC_OK;
}

/* The heap's smallest free space since the start, in bytes (heap_4). */
// cppcheck-suppress constParameterPointer
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w)
{
    (void)p;
    iotc_json_u32(w, "free_memory_min", (uint32_t)xPortGetMinimumEverFreeHeapSize());
    return IOTC_OK;
}

/* Known if the board's FreeRTOSIPConfig.h has the trace macro (segments.h). */
iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent)
{
    (void)p;
    return iotc_pal_freertos_segments(sent, resent) ? IOTC_OK : IOTC_E_NOT_FOUND;
}

/* --- Storage (CFG-6, RCN-14): LittleFS on the board's flash, if it has one ----------------------- */

iotc_status_t pal_store_read(iotc_pal_t *p, const char *name, uint8_t *buf, size_t cap, size_t *len)
{
    return iotc_store_lfs_read(&p->store, name, buf, cap, len);
}

iotc_status_t pal_store_read_at(iotc_pal_t *p, const char *name, size_t offset, uint8_t *buf, size_t len,
                                size_t *got)
{
    return iotc_store_lfs_read_at(&p->store, name, offset, buf, len, got);
}

iotc_status_t pal_store_write(iotc_pal_t *p, const char *name, const iotc_blob_t *parts, size_t n)
{
    return iotc_store_lfs_write(&p->store, name, parts, n);
}

void pal_store_erase(iotc_pal_t *p, const char *name)
{
    iotc_store_lfs_erase(&p->store, name);
}
