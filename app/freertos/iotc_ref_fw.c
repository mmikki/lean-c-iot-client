/*
 * The reference firmware (api-design.md, section 17, 7d): what iotc-ref
 * (app/iotc_ref.c) does on Linux, as a FreeRTOS device does it, on QEMU's
 * mps2-an386 with the FreeRTOS PAL and the software token
 * (pal/freertos/token). tests/firmware runs it as the device.
 *
 * Its settings come from the settings area (pal/freertos/area.h) in place
 * of iotc-ref's command line, with the same names and defaults:
 * TAG_HOST, TAG_PORT, TAG_CA (DER, up to FW_CAS_MAX), TAG_TOKEN,
 * TAG_KEY and TAG_PIN are needed; see the enum below for the rest. A
 * product's image brings its CAs itself, signed with it (fw_cas.h): then
 * only those count, and a TAG_CA is ignored, and logged. The
 * token's objects come from the token area, as a factory leaves them.
 *
 * With the IDevID's serialNumber as {serial}, it:
 * - publishes {"seq":N} to d2c/{serial}/telemetry while connected, at
 *   TAG_QOS (1 by default), from a task of its own: iotc_publish() from
 *   another task wakes the client's loop. Without TAG_REGISTER, every
 *   TAG_PUBLISH_EVERY ms; with it, as the cloud's telemetry domain says;
 * - subscribes to c2d/{serial}/cmd at QoS 1, and answers each command on
 *   d2c/{serial}/reply, at QoS 1: ping, with its uptime, and a refusal of
 *   any other (app/ref_commands.h);
 * - with TAG_IO, has simulated sensors, a button and an LED (app/ref_io.h),
 *   as iotc-ref --io sim, and every TAG_IO_FAIL_EVERY-th temperature
 *   reading fails;
 * - with TAG_REGISTER, registers, with the "app" section, and gives the
 *   telemetry domain to the configuration reconciliation module
 *   (docs/config-reconciliation.md), as iotc-ref --register: telemetry is
 *   off until the cloud enables it, and TAG_PUBLISH_EVERY is refused
 *   (CFG-10). It needs the store (TAG_FLASH_FILE). Each content applied
 *   logs app.recon_applied;
 * - with TAG_REGISTER, takes maintenance orders (app/ref_maint.h) on
 *   c2d/{serial}/maint, also while held: an order to restart is done once,
 *   the LED off, its ID kept, DISCONNECT and the board's reset. The next
 *   registration has the ID, "last_order" in the "app" section, and why the
 *   board started: power_on, reset or watchdog;
 * - takes an update the same way, if a boot loader started it (TAG_CHIP_FILE,
 *   firmware/bootloader): fw_update.h (api-design.md, section 40);
 * - with TAG_MONITOR_CHECK, asks the cloud that often whether it still hears
 *   the device, as iotc-ref --monitor-check (app/ref_monitor.h), and resets the
 *   board after days without any answer: TAG_MONITOR_RESTART, then twice as
 *   long each time, up to TAG_MONITOR_LONGEST. The count is in the store, and in
 *   the next registration, "monitor". The client's loop decides it: a loop
 *   that doesn't run is the watchdog's to cure (api-design.md, section 39);
 * - with TAG_HEALTH, tells the cloud how it is (docs/health-report.md), as
 *   iotc-ref --health: its work is the telemetry, its problem a sensor that
 *   fails, its connection the board's Ethernet. With TAG_REGISTER the cloud
 *   sets how often, in the domain `health`. Off by default, as the cloud
 *   must allow the topic first (api-design.md, section 50);
 * - runs the board's watchdog, always, which the client's task feeds after
 *   a step, if the telemetry task runs too;
 * - on a byte on UART0 (qemu_run.py sends one on SIGTERM), disconnects
 *   (DISCONNECT, then close_notify), waits for the socket to send them,
 *   and exits 0, waiting at most 3 s.
 *
 * The client's log is the PAL's compact lines on UART0 (LOG-3); the
 * application's own events, "app.*", are JSON lines there, as iotc-ref's
 * on stderr. Exits 2 when the settings are wrong, and 1 when the PAL or
 * iotc_init() refuses them.
 * *
 * TEST ONLY: TAG_SEED seeds test_entropy.c, as QEMU's board has no TRNG
 * (SEC-2); and TAG_UNIX_TIME stands in for SNTP. TAG_FLASH_FILE is the
 * host's file that stands for the store's flash, which QEMU's board
 * hasn't (flash_file.h): without it, the PAL has no store. TAG_FLASH_CUT
 * cuts the power at that program or erase of it. TAG_HANG stops a task
 * for good on the first start, for the watchdog to cure. A fault ends QEMU with a
 * code of its own (board.h), which the tests rely on: a product resets
 * there, with the reason "fault".
 *
 * The measurement build (IOTC_REF_MEASURE; IOTC_FW_MEASURE in
 * firmware/CMakeLists.txt) logs "app.memory" at each connection and at the
 * stop: Mbed TLS's pool, the tasks' stacks, FreeRTOS's heap, which holds
 * the network stack's, and the network buffers (api-design.md, section
 * 17, 7e).
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "area.h"
#include "board.h"
#include "board_net.h"
#include "chip_flash.h"
#include "flash_file.h"
#include "fw_cas.h"
#include "fw_update.h"
#include "iotc/iotc.h"
#include "iotc/iotc_health.h"
#include "iotc/iotc_health_recon.h"
#include "iotc/iotc_module.h"
#include "iotc/iotc_recon.h"
#include "iotc/iotc_reg.h"
#include "iotc_pal_freertos.h"
#include "iotc_token.h"
#include "recon_cbor.h"
#include "ref_commands.h"
#include "ref_maint.h"
#include "ref_monitor.h"
#include "test_entropy.h"

/* The settings area's tags (tests/firmware/area.py writes them). */
enum {
    TAG_CHIP_FILE = 15,         /* TEST ONLY: the chip's flash, a host file: the boot loader's too */
    TAG_HOST = AREA_FIRST_OWN,  /* the broker's name or address */
    TAG_PORT,                   /* u32 */
    TAG_CA,                     /* a trust anchor, DER; repeated */
    TAG_TOKEN,                  /* the token's label */
    TAG_KEY,                    /* the key's label */
    TAG_PIN,                    /* the token's user PIN; never logged */
    TAG_CLIENT_ID,              /* default: the IDevID's serialNumber */
    TAG_KEEP_ALIVE,             /* u32, s; default 300 */
    TAG_CLEAN,                  /* u32: 1 for a clean session */
    TAG_SESSION_EXPIRY,         /* u32, s */
    TAG_PUBLISH_EVERY,          /* u32, ms; 0: no telemetry */
    TAG_QOS,                    /* u32: 0 or 1; default 1 */
    TAG_BACKOFF_BASE,           /* u32, ms */
    TAG_BACKOFF_MAX,            /* u32, ms */
    TAG_BACKOFF_REFUSED,        /* u32, ms */
    TAG_DNS_TIMEOUT,            /* u32, ms per try */
    TAG_DNS_TRIES,              /* u32 */
    TAG_MODEL,                  /* pal_device_info()'s */
    TAG_REGISTER,               /* u32: 1 to register */
    TAG_REG_ACK_TIMEOUT,        /* u32, ms */
    TAG_UNIX_TIME,              /* u32: TEST ONLY, the wall clock at the start */
    TAG_FLASH_FILE,             /* TEST ONLY: the store's flash, a host file */
    TAG_FLASH_CUT,              /* u32: TEST ONLY, cut the power at that flash operation */
    TAG_IO,                     /* u32: 1 for simulated sensors, a button and an LED */
    TAG_IO_FAIL_EVERY,          /* u32 */
    TAG_WATCHDOG,               /* u32, ms; default WATCHDOG_MS */
    TAG_HANG,                   /* u32: TEST ONLY, HANG_CLIENT or HANG_TELEMETRY, once registered */
    TAG_FLASH_FAIL,             /* u32: TEST ONLY, not 0: the flash refuses every program and erase */
    TAG_MONITOR_CHECK,          /* u32, s, such as 43200; default 0: no system monitor */
    TAG_MONITOR_RESTART,        /* u32, s; default 3 days */
    TAG_MONITOR_LONGEST,        /* u32, s; default 14 days */
    TAG_TRIAL,                  /* u32, s; default 15 minutes: how long a new version has */
    TAG_CHIP_CUT,               /* u32: TEST ONLY, cut the power at that operation on the chip's flash */
    TAG_FETCH_LIMIT,            /* u32, s: TEST ONLY; default an hour: how long an update's download may take */
    TAG_HEALTH,                 /* u32: 1 for the health report */
    TAG_SERVER_NAME,            /* a name the broker's certificate may have, instead of TAG_HOST's; repeated */
    TAG_ORDERS_EVERY            /* u32, s: TEST ONLY, as iotc-ref --orders-every */
};

#define MAX_NAMES 2
#define SLOTS 8                 /* messages the client holds at once (API-5) */
#define PAYLOAD_MAX 256
#define STOP_MS 3000U
#define WATCHDOG_MS 30000U      /* always on; the longest step is far shorter */
#define HANG_CLIENT 1U
#define HANG_TELEMETRY 2U
#define CLOSE_MS 2000U          /* for DISCONNECT and close_notify to leave */
#define APP_VERSION "1.0.0"         /* without a boot loader: otherwise the signed header's */
#define CLIENT_STACK_WORDS 1536U    /* 6 KiB: 2.6 KB used in 7e, with room for callbacks (MEM-5) */
#define TELEMETRY_STACK_WORDS 1024U
#define CONSOLE_STACK_WORDS 256U
#define CONSOLE_POLL_MS 20U
#define CABLE_POLL_MS 1000U

#if REF_REPLIES_WAITING >= IOTC_QOS1_SLOTS
#error "the replies would leave the telemetry no place (app/ref_commands.h)"
#endif

static iotc_pal_t pal;
static flash_file_t flash;
static char flash_path[128];
static char chip_path[256];
static iotc_t client;
static iotc_reg_t reg;
static SemaphoreHandle_t uart_lock;
static TaskHandle_t telemetry_task_handle;
static TaskHandle_t client_task_handle;
static volatile bool stop_asked;
static volatile bool stopping;
static bool restarting;             /* ordered (ref_maint.h) */
static volatile bool running;       /* the PAL is up: pal_wake() may be called */

/* The settings, NUL-terminated copies of the area's strings. */
static char host[128], token_label[33], key_label[33], pin[64], client_id[64], model[32];
static iotc_blob_t anchors[FW_CAS_MAX];   /* the settings' CAs, for an image without its own */
static char name_text[MAX_NAMES][64];
static const char *names[MAX_NAMES];
static void config_error(const char *message);
/* The device's sensors, button and LED (ref_io.h): NULL without TAG_IO. */
static const ref_io_t *io;
static ref_io_t sim_table;
static ref_io_sim_t sim;
static ref_button_t button;
static volatile bool gate_open;   /* no registration, or the cloud has stored it (REG-8) */
static uint8_t qos = 1;
static volatile uint32_t every;     /* ms between telemetry publishes; 0: none */
static uint32_t reg_ack_timeout_ms;
/* The watchdog: the client's loop feeds it after a step, if the telemetry
 * task has said since the last time that it runs. Both wake at least every
 * wake_ms, a third of its limit. */
static board_start_t started_by;
static uint32_t wake_ms;
static volatile bool telemetry_runs;
static uint32_t hang;               /* TEST ONLY: TAG_HANG, on the first start */
static bool registering;
static iotc_recon_t recon;
static bool reports_health;         /* TAG_HEALTH */
static iotc_health_t health;

/* A message's buffers, the application's until its IOTC_EV_PUBLISHED. The
 * telemetry task takes a slot and the client's task gives it back. */
typedef struct {
    bool busy;
    bool reply;                 /* to a command: the client's task counts them, and sends each */
    uint32_t id;
    uint8_t payload[PAYLOAD_MAX];
} slot_t;

static slot_t slots[SLOTS];
static char telemetry_topic[96];
static char reply_topic[96];
static char event_topic[96];
static char cmd_topic[96];
static iotc_sub_t cmd_sub;
static char maint_topic[96];
static iotc_sub_t maint_sub;   /* while_held: a held device's maintenance (REG-15) */
static ref_maint_t maint;
/* The system monitor: the client's task only. */
#define MONITOR_RECORD "ref_monitor"    /* in the PAL's storage */
static ref_monitor_conf_t monitor_conf = REF_MONITOR_DEFAULTS;
static uint32_t monitor_every_s;        /* 0: off */
static ref_check_state_t check;
static ref_monitor_rec_t monitor_rec;   /* as in storage */
static bool monitor_known;              /* and it can be stored */
static uint32_t monitor_random;         /* the same until the next start */
static char check_topic[96];
static char check_ack_topic[96];
static iotc_sub_t check_sub;
static bool reg_answered;               /* on this connection: `stored` or `hold` */
static bool register_again;             /* an update's result has changed: tell the cloud */

/* --- UART0: the client's log and the application's ---------------------------------- */

/* One whole line at a time, from any task. */
static void uart_write(const char *s, size_t len)
{
    (void)xSemaphoreTake(uart_lock, portMAX_DELAY);
    board_write(s, len);
    (void)xSemaphoreGive(uart_lock);
}

/* One JSON line: {"level":...,"module":"app","event":"app.<name>", then
 * fields, already JSON. */
static void app_log(const char *level, const char *event, const char *fields, ...)
{
    char body[512];   /* app.memory's fields */
    char line[640];
    va_list ap;
    int len;

    va_start(ap, fields);
    (void)vsnprintf(body, sizeof(body), fields, ap);
    va_end(ap);
    len = snprintf(line, sizeof(line), "{\"level\":\"%s\",\"module\":\"app\",\"event\":\"app.%s\"%s%s}\n", level,
                   event, body[0] != '\0' ? "," : "", body);
    if (len > 0) {
        uart_write(line, (size_t)len < sizeof(line) ? (size_t)len : sizeof(line) - 1U);
    }
}

/* s as the inside of a JSON string, without the quotes, cut to fit. The
 * client's task only. */
static const char *escaped(const uint8_t *s, size_t len)
{
    static char out[160];
    size_t n = 0;

    for (size_t i = 0; i < len && n + 7U < sizeof(out); i++) {
        if (s[i] == '"' || s[i] == '\\') {
            out[n++] = '\\';
            out[n++] = (char)s[i];
        } else if (s[i] < 0x20U || s[i] >= 0x7FU) {
            n += (size_t)snprintf(&out[n], sizeof(out) - n, "\\u%04x", s[i]);
        } else {
            out[n++] = (char)s[i];
        }
    }
    out[n] = '\0';
    return out;
}

#ifdef IOTC_REF_MEASURE
/* --- Measurement (7e) ----------------------------------------------------------------- */

#include <mbedtls/memory_buffer_alloc.h>

#include "NetworkBufferManagement.h"

/* Bytes of a task's stack it has used at its deepest, of words. */
static unsigned int stack_used(TaskHandle_t task, size_t words)
{
    return task == NULL ? 0U : (unsigned int)((words - uxTaskGetStackHighWaterMark(task)) * sizeof(StackType_t));
}

static void log_memory(const char *when)
{
    size_t peak = 0, peak_blocks = 0, used = 0, blocks = 0;
    TaskHandle_t emac = xTaskGetHandle("EMAC");   /* the MPS2 driver's receive task: its size is the driver's */
    iotc_stats_t st;

    mbedtls_memory_buffer_alloc_max_get(&peak, &peak_blocks);
    mbedtls_memory_buffer_alloc_cur_get(&used, &blocks);
    iotc_stats(&client, &st);
    app_log("info", "memory",
            "\"when\":\"%s\",\"connects\":%u,\"pool_size\":%u,\"pool_peak\":%u,\"pool_peak_blocks\":%u,"
            "\"pool_used\":%u,\"pool_blocks\":%u,\"client_size\":%u,\"pal_size\":%u,\"reg_size\":%u,"
            "\"health_size\":%u,\"stack\":%u,\"stack_size\":%u,\"telemetry_stack\":%u,\"heap_size\":%u,"
            "\"heap_used\":%u,\"heap_peak\":%u,\"ip_stack\":%u,\"ip_stack_size\":%u,\"emac_stack_free\":%u,\"buffers\":%u,"
            "\"buffers_min_free\":%u",
            when, (unsigned int)st.connects, (unsigned int)IOTC_TLS_POOL, (unsigned int)peak,
            (unsigned int)peak_blocks, (unsigned int)used, (unsigned int)blocks, (unsigned int)sizeof(client),
            (unsigned int)sizeof(pal), (unsigned int)sizeof(reg), (unsigned int)sizeof(health),
            stack_used(client_task_handle, CLIENT_STACK_WORDS),
            (unsigned int)(CLIENT_STACK_WORDS * sizeof(StackType_t)),
            stack_used(telemetry_task_handle, TELEMETRY_STACK_WORDS), (unsigned int)configTOTAL_HEAP_SIZE,
            (unsigned int)(configTOTAL_HEAP_SIZE - xPortGetFreeHeapSize()),
            (unsigned int)(configTOTAL_HEAP_SIZE - xPortGetMinimumEverFreeHeapSize()),
            stack_used(FreeRTOS_GetIPTaskHandle(), ipconfigIP_TASK_STACK_SIZE_WORDS),
            (unsigned int)(ipconfigIP_TASK_STACK_SIZE_WORDS * sizeof(StackType_t)),
            emac == NULL ? 0U : (unsigned int)(uxTaskGetStackHighWaterMark(emac) * sizeof(StackType_t)),
            (unsigned int)ipconfigNUM_NETWORK_BUFFER_DESCRIPTORS, (unsigned int)uxGetMinimumFreeNetworkBuffers());
}
#endif

/* --- Publishing ----------------------------------------------------------------------- */

/* Replies that the server hasn't acknowledged. */
static unsigned int replies_waiting(void)
{
    unsigned int n = 0;

    for (int i = 0; i < SLOTS; i++) {
        n += slots[i].busy && slots[i].reply ? 1U : 0U;
    }
    return n;
}

/* Publish payload on topic from a slot of its own. Any task. */
static iotc_status_t publish(const char *topic, const uint8_t *payload, size_t len, uint8_t q)
{
    slot_t *s = NULL;
    iotc_msg_t m;
    iotc_status_t status;

    taskENTER_CRITICAL();
    for (int i = 0; i < SLOTS && s == NULL; i++) {
        if (!slots[i].busy) {
            s = &slots[i];
            s->busy = true;
            s->reply = topic == reply_topic;
        }
    }
    taskEXIT_CRITICAL();
    if (s == NULL || len > sizeof(s->payload)) {
        app_log("warn", "not_published", "\"topic\":\"%s\",\"why\":\"%s\"", topic,
                s == NULL ? "no free slot" : "too large");
        if (s != NULL) {
            s->busy = false;
        }
        return s == NULL ? IOTC_E_FULL : IOTC_E_TOO_LARGE;
    }
    memcpy(s->payload, payload, len);
    memset(&m, 0, sizeof(m));   /* no properties, and whatever iotc_msg_t gains later */
    m.topic = topic;
    m.topic_len = (uint16_t)strlen(topic);
    m.payload = s->payload;
    m.payload_len = len;
    m.qos = q;
    m.retain = false;
    /* The telemetry task runs above the client's, so s->id is set before
     * the client's task can see the message's IOTC_EV_PUBLISHED. */
    status = iotc_publish(&client, &m, &s->id);
    if (status != IOTC_OK) {
        s->busy = false;
        app_log("warn", "not_published", "\"topic\":\"%s\",\"why\":\"%s\"", topic, iotc_status_name(status));
    }
    return status;
}

static ref_uptime_t uptime;
static ref_commands_t commands;      /* the last ones done, and their limits */
static ref_refused_t too_many_commands;
static ref_refused_t too_many_orders;

static uint32_t uptime_now(void)
{
    return ref_uptime_s(&uptime, pal_now_ms(&pal));
}

/* What is refused for its limit: a problem in the health report, until none
 * has been for an hour, and its count in the log. */
static void log_refused(uint32_t now_s)
{
    if (ref_refused_log(&too_many_commands, now_s)) {
        app_log("warn", "commands_refused", "\"since_start\":%u", (unsigned int)too_many_commands.count);
    }
    if (ref_refused_log(&too_many_orders, now_s)) {
        app_log("warn", "orders_refused", "\"since_start\":%u", (unsigned int)too_many_orders.count);
    }
}

/* Nothing else may wake the loop when a flood has ended: its count is still
 * to be logged. */
static uint32_t log_by(uint32_t now, uint32_t next)
{
    const bool more = too_many_commands.count != too_many_commands.logged ||
                      too_many_orders.count != too_many_orders.logged;

    return more && (int32_t)(now + 1000U - next) < 0 ? now + 1000U : next;
}

static void refused(ref_refused_t *what, const char *code)
{
    const uint32_t now_s = uptime_now();

    if (reports_health) {
        (void)iotc_health_problem(&health, code, true);
    }
    ref_refused_now(what, now_s);
    log_refused(now_s);
}

static void look_at_refused(uint32_t now_s)
{
    const bool commands_over = ref_refused_over(&too_many_commands, now_s);
    const bool orders_over = ref_refused_over(&too_many_orders, now_s);

    log_refused(now_s);
    if (commands_over && reports_health) {
        (void)iotc_health_problem(&health, "commands_refused", false);
    }
    if (orders_over && reports_health) {
        (void)iotc_health_problem(&health, "orders_refused", false);
    }
}

static void on_led(bool on)
{
    app_log("info", "led", "\"on\":%s", on ? "true" : "false");
}

/* A command, answered on the reply topic (ref_commands.h). It runs in the
 * client's task, as the main loop that counts the uptime does. */
static void on_command(void *ctx, const iotc_rx_msg_t *m)
{
    char reply[REF_REPLY_MAX];
    size_t len = 0;
    ref_cmd_t c;

    (void)ctx;
    commands.waiting = replies_waiting();
    c = ref_command(&commands, m->payload, m->payload_len, m->retain, uptime_now(), io, reply, sizeof(reply), &len);
    if (c == REF_CMD_TOO_OFTEN) {
        refused(&too_many_commands, "commands_refused");
    } else {
        app_log("info", "command", "\"topic\":\"%s\",\"bytes\":%u,\"qos\":%u,\"dup\":%s,\"command\":\"%s\"",
                escaped(m->topic, m->topic_len), (unsigned int)m->payload_len, m->qos, m->dup ? "true" : "false",
                ref_command_name(c));
    }
    if (len != 0U) {
        (void)publish(reply_topic, (const uint8_t *)reply, len, 1);
    }
}

/* A maintenance order (ref_maint.h). Only noted here: the client
 * acknowledges the message when this returns, and the loop restarts. */
static void on_maintenance(void *ctx, const iotc_rx_msg_t *m)
{
    ref_order_t order = ref_maint_order(&maint, m->payload, m->payload_len, m->retain, uptime_now());

    (void)ctx;
    if (order == REF_ORDER_TOO_OFTEN) {
        refused(&too_many_orders, "orders_refused");
        return;
    }
    app_log("info", "maintenance", "\"topic\":\"%s\",\"bytes\":%u,\"qos\":%u,\"order\":\"%s\"",
            escaped(m->topic, m->topic_len), (unsigned int)m->payload_len, m->qos, ref_order_name(order));
}

static uint32_t random_number(void)
{
    uint32_t r = 0;

    (void)pal_random(&pal, (uint8_t *)&r, sizeof(r));
    return r;
}

static bool monitor_keep(const ref_monitor_rec_t *r)
{
    char text[REF_MONITOR_TEXT_MAX];
    const iotc_blob_t part = { (const uint8_t *)text, ref_monitor_write(r, text, sizeof(text)) };

    return pal_store_write(&pal, MONITOR_RECORD, &part, 1) == IOTC_OK;
}

static void monitor_start(void)
{
    char text[REF_MONITOR_TEXT_MAX];
    size_t len = 0;
    const iotc_status_t s = pal_store_read(&pal, MONITOR_RECORD, (uint8_t *)text, sizeof(text), &len);

    /* None yet is no damage: whether it can be stored shows when it must be. */
    monitor_known = s == IOTC_OK ? ref_monitor_read(&monitor_rec, text, len) : s == IOTC_E_NOT_FOUND;
    monitor_random = random_number();
    ref_check_start(&check, monitor_every_s, 0U);
}

/* The cloud answered this device, whatever it said. The store is written only
 * after a restart by the monitor. */
static void heard(void)
{
    static const ref_monitor_rec_t none = { 0, 0 };

    if (monitor_every_s == 0U) {
        return;
    }
    ref_check_heard(&check, ref_uptime_s(&uptime, pal_now_ms(&pal)), random_number());
    if (monitor_rec.restarts != 0U || !monitor_known) {
        monitor_known = monitor_keep(&none);
        monitor_rec = none;
    }
}

static void on_check_ack(void *ctx, const iotc_rx_msg_t *m)
{
    const bool ok = ref_check_answer(&check, m->payload, m->payload_len, m->retain);

    (void)ctx;
    if (ok) {
        heard();   /* first, so that who reads the log finds it noted */
    }
    app_log("info", ok ? "check_answered" : "check_ignored", "");
}

static void subscribe(iotc_sub_t *sub)
{
    /* A subscription the client already holds it makes again itself on
     * a new session (MQTT-6): then the call says IOTC_E_STATE. */
    iotc_status_t status = iotc_subscribe(&client, sub);

    if (status != IOTC_OK && status != IOTC_E_STATE) {
        app_log("warn", "not_subscribed", "\"filter\":\"%s\",\"why\":\"%s\"", sub->filter,
                iotc_status_name(status));
    }
}

static void on_event(void *ctx, const iotc_event_t *e)
{
    (void)ctx;
    switch (e->type) {
    case IOTC_EV_CONNECTED:
#ifdef IOTC_REF_MEASURE
        log_memory("connected");
#endif
        subscribe(&cmd_sub);
        if (registering) {
            subscribe(&maint_sub);   /* without registration nothing keeps old orders out (REG-15) */
            fw_update_connected();
        }
        if (monitor_every_s != 0U) {
            subscribe(&check_sub);
        }
        break;
    case IOTC_EV_DISCONNECTED:
        reg_answered = false;
        fw_update_answered(false);
        if (e->u.disconnected.reason == IOTC_REASON_TLS_REFUSED ||
            ((e->u.disconnected.reason == IOTC_REASON_CONNACK_REFUSED ||
              e->u.disconnected.reason == IOTC_REASON_SERVER_DISCONNECT) &&
             ref_check_refusal(e->u.disconnected.server.code))) {
            heard();   /* it has decided: a restart changes nothing */
        }
        break;
    case IOTC_EV_PUBLISHED:
        for (int i = 0; i < SLOTS; i++) {
            if (slots[i].busy && slots[i].id == e->u.published.id) {
                slots[i].busy = false;   /* the buffer is ours again */
            }
        }
        app_log(e->u.published.result <= IOTC_PUB_ACKNOWLEDGED ? "info" : "warn", "published",
                "\"id\":%u,\"result\":%d,\"why\":%u,\"reason_code\":%u", (unsigned int)e->u.published.id,
                (int)e->u.published.result, e->u.published.why, e->u.published.server.code);
        break;
    case IOTC_EV_SUBSCRIBED:
        app_log(e->u.subscription.ok ? "info" : "warn", "subscribed",
                "\"filter\":\"%s\",\"ok\":%s,\"granted_qos\":%u,\"why\":%u,\"reason_code\":%u",
                e->u.subscription.sub->filter,
                e->u.subscription.ok ? "true" : "false", e->u.subscription.granted_qos, e->u.subscription.why,
                e->u.subscription.server.code);
        break;
    default:
        break;   /* the client's own log events say the rest */
    }
}

/* A press of the button, if one is due, on the event topic. */
static void look_at_button(uint32_t now)
{
    if (ref_button_look(&button, io, every != 0U, gate_open && iotc_state(&client) == IOTC_CONNECTED, now)) {
        char body[REF_EVENT_MAX] = "";
        size_t len = ref_button_event(button.n, body, sizeof(body));

        if (len != 0U) {
            (void)publish(event_topic, (const uint8_t *)body, len, 1);
        }
    }
}

/* The health report's connection. The driver must be asked (board_net.h),
 * so a loss shorter than CABLE_POLL_MS may go unseen. The telemetry task
 * only. */
static void look_at_cable(uint32_t now)
{
    static uint32_t looked;

    if (reports_health && now - looked >= CABLE_POLL_MS) {
        looked = now;
        iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, board_net_up());
    }
}

/* A telemetry message was due: the health report's work and problem. Done is
 * what the client took; until the cloud lets the device in, or while it is
 * held, no work is expected of it, or it would look like one that doesn't work.
 * The task that does the work counts it, so if it hung, neither number would
 * move. Here the watchdog ends that long before the next report. A product
 * without one counts the expected work from a timer (docs/health-report.md,
 * section 3). */
static void tell_health(iotc_status_t sent, bool failed)
{
    if (reports_health) {
        if (sent != IOTC_E_GATED) {
            iotc_health_work(&health, 1, sent == IOTC_OK && !failed ? 1U : 0U);
        }
        (void)iotc_health_problem(&health, "sensor_read", failed);
    }
}

/* Wait ms, or less when the telemetry domain changes the interval, and look
 * at the button and the cable meanwhile. */
static void wait_for_next(uint32_t ms)
{
    while (ms != 0U) {
        uint32_t most = io != NULL ? REF_BUTTON_POLL_MS : wake_ms;
        uint32_t part;

        if (reports_health && most > CABLE_POLL_MS) {
            most = CABLE_POLL_MS;
        }
        part = ms > most ? most : ms;

        if (hang == HANG_TELEMETRY && gate_open) {
            vTaskSuspend(NULL);
        }
        telemetry_runs = true;

        if (running && !stopping) {
            look_at_button(pal_now_ms(&pal));
            look_at_cable(pal_now_ms(&pal));
        }
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(part)) != 0U) {
            return;
        }
        ms -= part;
    }
}

/* Telemetry from a task of its own, as a device's sensors would give it:
 * each publish wakes the client's loop (pal_wake()). */
static void telemetry_task(void *arg)
{
    uint32_t seq = 0;
    ref_timer_t next = { pal_now_ms(&pal), 0 };

    (void)arg;
    for (;;) {
        uint32_t ms = every;
        uint32_t now = pal_now_ms(&pal);
        bool on = !stopping && ms != 0U && iotc_state(&client) == IOTC_CONNECTED;

        if (ref_due(&next, now, ms, on)) {
            char body[REF_TELEMETRY_MAX] = "";
            bool failed;
            size_t len = ref_telemetry(io, seq++, body, sizeof(body), &failed);
            iotc_status_t sent = IOTC_E_TOO_LARGE;

            if (len != 0U) {
                sent = publish(telemetry_topic, (const uint8_t *)body, len, qos);
            }
            tell_health(sent, failed);
        }
        /* Until the next one, or sooner when the telemetry domain changes
         * the interval; while not connected, look again soon. */
        wait_for_next(on ? next.at - now : 50U);
    }
}

/* --- Registration and its domain (TAG_REGISTER) ------------------------------------ */

static iotc_status_t write_app_section(iotc_json_writer_t *w, void *ctx)
{
    const upd_record_t *last = fw_update_last();

    (void)ctx;
    iotc_json_str(w, "version", fw_update_version(APP_VERSION));
    if (maint.last[0] != '\0') {
        iotc_json_str(w, "last_order", maint.last);   /* read at the start: it was carried out */
    }
    register_again = false;   /* this one has the result as it is now */
    if (last != NULL) {
        iotc_json_obj(w, "update");
        iotc_json_str(w, "id", last->id);
        iotc_json_str(w, "version", last->version);
        iotc_json_str(w, "result", upd_state_name(last->state));
        iotc_json_end(w);
    }
    if (monitor_rec.restarts != 0U) {
        iotc_json_obj(w, "monitor");
        iotc_json_u32(w, "restarts", monitor_rec.restarts);
        iotc_json_u32(w, "silent_s", monitor_rec.silent_s);
        iotc_json_end(w);
    }
    return IOTC_OK;
}

static void on_reg_event(void *ctx, const iotc_reg_event_t *e)
{
    (void)ctx;
    if (e->type != IOTC_REG_EV_UNREGISTERED) {
        heard();
    }
    reg_answered = e->type == IOTC_REG_EV_REGISTERED || e->type == IOTC_REG_EV_HELD;
    fw_update_answered(reg_answered);
    switch (e->type) {
    case IOTC_REG_EV_REGISTERED:
        gate_open = true;
        app_log("info", "registered", "");
        break;
    case IOTC_REG_EV_REFUSED:
        gate_open = false;
        ref_io_safe(io);
        app_log("warn", "registration_refused", "\"reason\":\"%s\"",
                escaped((const uint8_t *)e->reason, strlen(e->reason)));
        break;
    case IOTC_REG_EV_UNREGISTERED:
        gate_open = false;
        app_log("info", "unregistered", "");
        break;
    case IOTC_REG_EV_HELD:   /* a product stops its work here: the reference has its LED */
        gate_open = false;
        ref_io_safe(io);
        app_log("warn", "registration_held", "\"reason\":\"%s\"",
                e->reason != NULL ? escaped((const uint8_t *)e->reason, strlen(e->reason)) : "");
        break;
    }
}

/* The telemetry domain, as iotc-ref's: the whole of its settings (CFG-10),
 * off until the cloud enables it, with the interval. A CBOR map:
 * nothing else in it, "enabled" a bool, "interval_s" 1 to 86400 and needed
 * when enabled. The map is checked CBOR already, with keys under 24
 * entries. */
static bool recon_telemetry_read(const uint8_t *content, size_t len, uint32_t *ms)
{
    recon_span_t map = { content, len };
    recon_span_t v;
    uint64_t interval_s = 0;
    bool enabled = false, has_interval = false;
    size_t known = 0;

    if (len == 0U || (content[0] & 0xe0U) != 0xa0U || (content[0] & 0x1fU) > 2U) {
        return false;   /* a map of at most the two settings */
    }
    if (recon_cbor_get(map, "enabled", &v)) {
        if (v.p[0] != 0xf4U && v.p[0] != 0xf5U) {   /* the span runs to the map's end: its first byte */
            return false;
        }
        enabled = v.p[0] == 0xf5U;
        known++;
    }
    if (recon_cbor_get(map, "interval_s", &v)) {
        if (!recon_cbor_uint(v, &interval_s) || interval_s < 1U || interval_s > 86400U) {
            return false;
        }
        has_interval = true;
        known++;
    }
    if (known != (size_t)(content[0] & 0x1fU) || (enabled && !has_interval)) {
        return false;   /* an unknown setting, or enabled without its interval */
    }
    *ms = enabled ? (uint32_t)interval_s * 1000U : 0U;
    return true;
}

static bool recon_telemetry_valid(void *ctx, uint32_t schema, const uint8_t *content, size_t len)
{
    uint32_t ms;

    (void)ctx;
    return schema == 1U && recon_telemetry_read(content, len, &ms);
}

static void recon_telemetry_apply(void *ctx, const uint8_t *content, size_t len)
{
    uint32_t ms = 0;

    (void)ctx;
    (void)recon_telemetry_read(content, len, &ms);   /* valid() took it */
    every = ms;
    (void)xTaskNotifyGive(telemetry_task_handle);   /* the new interval, from the last publish */
    app_log("info", "recon_applied", "\"domain\":\"telemetry\",\"every_ms\":%u", (unsigned int)ms);
}

/* After iotc_init(), and before the reconciliation, which takes its domain. */
static iotc_status_t start_health(void)
{
    iotc_health_config_t hc;

    memset(&hc, 0, sizeof(hc));   /* hourly, and no sections of its own */
    return iotc_health_init(&health, &client, &hc);
}

static iotc_status_t start_reconciliation(void)
{
    static iotc_recon_domain_t domains[2] = {
        { "telemetry", 1, recon_telemetry_valid, recon_telemetry_apply, NULL, NULL, 0, NULL },
    };
    iotc_recon_config_t rc;

    memset(&rc, 0, sizeof(rc));
    rc.domains = domains;
    rc.n_domains = 1;
    if (reports_health) {
        domains[rc.n_domains++] = iotc_health_recon_domain(&health);
    }
    return iotc_recon_init(&recon, &client, &rc);   /* no verifier: no local edits */
}

static iotc_status_t start_registration(void)
{
    static const iotc_reg_section_t sections[] = { { "app", write_app_section, NULL } };
    iotc_reg_config_t rc;

    memset(&rc, 0, sizeof(rc));
    rc.sections = sections;
    rc.n_sections = 1;
    rc.model = iotc_recon_model(&recon);
    rc.on_event = on_reg_event;
    rc.ack_timeout_ms = reg_ack_timeout_ms;
    return iotc_reg_init(&reg, &client, &rc);
}

/* --- The client's task -------------------------------------------------------------- */

/* A product's own reason to put a restart by the monitor off, for a day at
 * most: a low battery, or a machine that moves. The reference has none. */
static bool dangerous_moment(void)
{
    return false;
}

/* The system monitor's part of the loop, which runs at least every wake_ms:
 * ask, connect again, or, after days, restart. */
static void look_at_monitor(uint32_t now, bool *reconnecting)
{
    const uint32_t now_s = ref_uptime_s(&uptime, now);
    const uint32_t silent_s = now_s - check.heard_s;
    ref_monitor_now_t m = { NULL, silent_s, monitor_random, fw_update_under_way(), dangerous_moment() };
    ref_monitor_rec_t next = monitor_rec;
    char question[REF_CHECK_MAX];
    size_t len;
    bool kept;

    if (monitor_every_s == 0U) {
        return;
    }
    switch (ref_check_look(&check, now_s, iotc_state(&client) == IOTC_CONNECTED, gate_open, random_number())) {
    case REF_CHECK_ASK:
        len = ref_check_message(&check, question, sizeof(question));
        app_log("info", "check", "");
        (void)publish(check_topic, (const uint8_t *)question, len, 1);
        break;
    case REF_CHECK_RECONNECT:
        app_log("warn", "check_reconnect", "\"silent_s\":%u", (unsigned int)silent_s);
        *reconnecting = true;
        (void)iotc_disconnect(&client);
        break;
    case REF_CHECK_NOTHING:
        break;
    }
    m.rec = monitor_known ? &monitor_rec : NULL;
    if (ref_monitor_step(&monitor_conf, &m) != REF_MONITOR_RESTART) {
        return;   /* REF_MONITOR_SERVICE: the board has nothing smaller to restart */
    }
    ref_monitor_count(&next, silent_s);
    kept = monitor_keep(&next);   /* before the restart */
    if (!kept && monitor_known) {
        monitor_known = false;    /* one that can't count makes them as rare as they get */
        app_log("warn", "monitor_not_kept", "");
        return;
    }
    app_log("warn", "monitor_restarting", "\"restarts\":%u,\"silent_s\":%u,\"kept\":%s", (unsigned int)next.restarts,
            (unsigned int)silent_s, kept ? "true" : "false");
    restarting = true;
    stop_asked = true;
}

/* The update's part of the loop: an order, its result, the restart into the
 * new version, and the proof that this one can be updated again. true if
 * there is something new for the client's step. */
static bool look_at_update(uint32_t now, bool *reconnecting)
{
    bool ordered = false;

    if (maint.update) {
        ordered = fw_update_order(maint.update_id, maint.version);
        if (ordered) {
            app_log("info", "updating", "\"order\":\"%s\",\"version\":\"%s\",\"kept\":%s", maint.update_id,
                    maint.version, ref_maint_taken(&maint, &pal, uptime_now()) == IOTC_OK ? "true" : "false");
        } else {
            app_log("warn", "update_not_taken", "\"order\":\"%s\"", maint.update_id);
            maint.update = false;
        }
    }
    switch (fw_update_look(now, reg_answered && iotc_module_subscribed(&client, &maint_sub))) {
    case FW_UPDATE_RESTART:
        app_log("info", "restarting", "\"order\":\"%s\",\"kept\":true", fw_update_last()->id);
        restarting = true;
        stop_asked = true;
        break;
    case FW_UPDATE_REPORT:
        register_again = true;
        break;
    case FW_UPDATE_NOTHING:
        break;
    }
    if (register_again && !stop_asked && reg_answered && iotc_state(&client) == IOTC_CONNECTED) {
        register_again = false;
        *reconnecting = true;   /* a registration of its own: at the next connection */
        (void)iotc_disconnect(&client);
    }
    return ordered;
}

/* The token's C_GetFunctionList(), as the PAL takes it. */
static unsigned long token_functions(void **functions)
{
    CK_FUNCTION_LIST *list = NULL;
    CK_RV rv = C_GetFunctionList(&list);

    *functions = list;
    return rv;
}

static _Noreturn void stop(void)
{
    iotc_stats_t st;

    iotc_stats(&client, &st);
    app_log("info", "stopped", "\"state\":%d,\"connects\":%u,\"published\":%u,\"received\":%u,"
            "\"longest_step_us\":%u,\"flash_ops\":%u", (int)iotc_state(&client), (unsigned int)st.connects,
            (unsigned int)st.published, (unsigned int)st.received, (unsigned int)st.longest_step_us,
            (unsigned int)flash.ops);   /* TEST ONLY: the programs and erases of TAG_FLASH_FILE's */
#ifdef IOTC_REF_MEASURE
    log_memory("stopped");
#endif
    if (restarting) {
        board_restart();
    }
    board_exit(0);
}

static void client_task(void *arg)
{
    const area_t *settings = arg;
    iotc_pal_freertos_config_t pc;
    iotc_config_t cfg;
    iotc_status_t status;
    uint32_t next = 0, stop_by = 0;
    bool reconnecting = false;
    size_t at = 4, cas_ignored = 0;
    uint16_t tag;
    const uint8_t *value;
    size_t len;

    memset(&pc, 0, sizeof(pc));
    memset(&cfg, 0, sizeof(cfg));
    pc.log_write = uart_write;
    pc.pkcs11_get_function_list = token_functions;
    pc.model = model[0] != '\0' ? model : NULL;
    pc.firmware = fw_update_version(APP_VERSION);
    pc.dns_timeout_ms = area_u32(settings, TAG_DNS_TIMEOUT, 0);
    pc.dns_tries = area_u32(settings, TAG_DNS_TRIES, 0);
    pc.flash = flash_path[0] != '\0' ? &flash.flash : NULL;
    cfg.host = host;
    cfg.port = (uint16_t)area_u32(settings, TAG_PORT, 0);
    cfg.client_id = client_id[0] != '\0' ? client_id : NULL;
    cfg.identity.token_label = token_label;
    cfg.identity.key_label = key_label;
    cfg.identity.pin = pin[0] != '\0' ? pin : NULL;
    cfg.trust.anchors = fw_cas_count > 0U ? fw_cas : anchors;
    cfg.trust.n_anchors = fw_cas_count;
    cfg.trust.names = names;
    while (area_next(settings, &at, &tag, &value, &len)) {
        if (tag == TAG_CA && fw_cas_count > 0U) {
            cas_ignored++;   /* nobody signed the settings: they add no CA to the image's */
        } else if (tag == TAG_CA && cfg.trust.n_anchors < FW_CAS_MAX) {
            anchors[cfg.trust.n_anchors].data = value;   /* in place: the area stays */
            anchors[cfg.trust.n_anchors++].len = len;
        }
        if (tag == TAG_SERVER_NAME && (cfg.trust.n_names == MAX_NAMES || len >= sizeof(name_text[0]))) {
            config_error("server names: at most 2, of 63 characters");
        } else if (tag == TAG_SERVER_NAME) {
            memcpy(name_text[cfg.trust.n_names], value, len);   /* the rest is zero */
            names[cfg.trust.n_names] = name_text[cfg.trust.n_names];
            cfg.trust.n_names++;
        }
    }
    if (cas_ignored > 0U) {
        app_log("warn", "cas_ignored", "\"ignored\":%u,\"image\":%u", (unsigned int)cas_ignored,
                (unsigned int)fw_cas_count);
    }
    cfg.keep_alive_s = (uint16_t)area_u32(settings, TAG_KEEP_ALIVE, 300);
    cfg.clean_session = area_u32(settings, TAG_CLEAN, 0) != 0U;
    cfg.session_expiry_s = area_u32(settings, TAG_SESSION_EXPIRY, 0);
    cfg.backoff.base_ms = area_u32(settings, TAG_BACKOFF_BASE, 0);
    cfg.backoff.max_ms = area_u32(settings, TAG_BACKOFF_MAX, 0);
    cfg.backoff.refused_ms = area_u32(settings, TAG_BACKOFF_REFUSED, 0);
    cfg.on_event = on_event;

    if (!board_net_wait_up(10000U) || iotc_pal_freertos_init(&pal, &pc) != IOTC_OK) {
        app_log("error", "init_failed", "\"status\":\"no network\"");
        board_exit(1);
    }
    if (area_u32(settings, TAG_UNIX_TIME, 0) != 0U) {
        iotc_pal_freertos_set_time(&pal, (int64_t)area_u32(settings, TAG_UNIX_TIME, 0));
    }
    iotc_pal_freertos_set_boot_reason(&pal, started_by == BOARD_POWER_ON    ? "power_on"
                                            : started_by == BOARD_RESTARTED ? "reset"
                                                                            : "watchdog");
    if (registering) {
        (void)ref_maint_start(&maint, &pal);
        if (area_u32(settings, TAG_ORDERS_EVERY, 0) != 0U) {
            ref_maint_every(&maint, area_u32(settings, TAG_ORDERS_EVERY, 0));
        }
        monitor_start();
    }
    status = iotc_init(&client, &cfg, &pal);   /* opens and checks the identity (ID-12) */
    memset(pin, 0, sizeof(pin));               /* the token has it now */
    if (status == IOTC_OK && reports_health) {
        status = start_health();
    }
    if (status == IOTC_OK && registering) {
        status = start_reconciliation();   /* applies what the store has, before the first step */
    }
    if (status == IOTC_OK && registering) {
        status = start_registration();
    }
    if (status == IOTC_OK && registering && chip_path[0] != '\0') {
        status = fw_update_start(&client, &pal, area_u32(settings, TAG_TRIAL, FW_UPDATE_TRIAL_MS / 1000U) * 1000U,
                                 area_u32(settings, TAG_FETCH_LIMIT, REF_FETCH_LIMIT_MS / 1000U) * 1000U, app_log);
        maint.updates = status == IOTC_OK;
    }
    if (status != IOTC_OK) {
        app_log("error", "init_failed", "\"status\":\"%s\"", iotc_status_name(status));
        board_exit(1);
    }
    (void)snprintf(telemetry_topic, sizeof(telemetry_topic), "d2c/%s/telemetry", iotc_serial(&client));
    (void)snprintf(event_topic, sizeof(event_topic), "d2c/%s/event", iotc_serial(&client));
    (void)snprintf(reply_topic, sizeof(reply_topic), "d2c/%s/reply", iotc_serial(&client));
    (void)snprintf(cmd_topic, sizeof(cmd_topic), "c2d/%s/cmd", iotc_serial(&client));
    cmd_sub.filter = cmd_topic;
    cmd_sub.qos = 1;
    cmd_sub.on_message = on_command;
    (void)snprintf(maint_topic, sizeof(maint_topic), "c2d/%s/maint", iotc_serial(&client));
    maint_sub.filter = maint_topic;
    maint_sub.qos = 1;
    maint_sub.on_message = on_maintenance;
    maint_sub.while_held = true;
    (void)snprintf(check_topic, sizeof(check_topic), "d2c/%s/check", iotc_serial(&client));
    (void)snprintf(check_ack_topic, sizeof(check_ack_topic), "c2d/%s/check/ack", iotc_serial(&client));
    check_sub.filter = check_ack_topic;
    check_sub.qos = 1;
    check_sub.on_message = on_check_ack;
    app_log("info", "started", "\"serial\":\"%s\",\"client_size\":%u,\"flash_ops\":%u", iotc_serial(&client),
            (unsigned int)sizeof(client), (unsigned int)flash.ops);
    running = true;
    ref_uptime_start(&uptime, pal_now_ms(&pal));
    ref_commands_start(&commands, 0U);
    (void)iotc_connect(&client);   /* subscribes once connected: on_event() */

    for (;;) {
        uint32_t now = pal_now_ms(&pal);

        look_at_refused(ref_uptime_s(&uptime, now));   /* at least every 49 days, for its clock's wrap */

        if (hang == HANG_CLIENT && gate_open) {
            vTaskSuspend(NULL);
        }
        if (maint.asked && !stopping) {
            bool kept;

            if (ref_maint_done(&maint, &pal, false, uptime_now(), &kept)) {   /* before the restart: never twice */
                app_log(kept ? "info" : "warn", "restarting", "\"order\":\"%s\",\"kept\":%s", maint.next,
                        kept ? "true" : "false");
                restarting = true;   /* kept or not: a full store may be what the restart is for */
                stop_asked = true;   /* which switches the LED off */
            } else {
                refused(&too_many_orders, "orders_refused");
                app_log("warn", "order_not_kept", "\"order\":\"%s\"", maint.next);
            }
        }
        if (reconnecting && !stopping && iotc_state(&client) == IOTC_IDLE) {
            reconnecting = false;
            (void)iotc_connect(&client);
        }
        if (stop_asked && !stopping) {
            stopping = true;
            stop_by = now + STOP_MS;
            ref_io_safe(io);   /* whoever stops it: soon nothing is in control */
            (void)iotc_disconnect(&client);
        }
        if (stopping && (iotc_state(&client) == IOTC_IDLE || (int32_t)(now - stop_by) >= 0)) {
            break;
        }
        (void)iotc_step(&client, now, &next);
        if (telemetry_runs && !fw_update_trial_over(now)) {   /* after a step, never from a timer (EVT-8) */
            telemetry_runs = false;
            board_watchdog_feed();
        }
        if ((int32_t)(now + wake_ms - next) < 0) {
            next = now + wake_ms;
        }
        if (!stopping) {
            look_at_monitor(now, &reconnecting);
            if (look_at_update(now, &reconnecting)) {
                next = now;
            }
        }
        if ((maint.asked || stop_asked || reconnecting) && !stopping) {
            next = now;   /* the step brought an order: at once */
        }
        pal_wait(&pal, log_by(now, next), iotc_wait_for(&client));
    }
    /* What the closed socket still holds, DISCONNECT's close_notify, goes
     * out before the board stops. */
    for (uint32_t t = pal_now_ms(&pal); iotc_pal_freertos_closing(&pal) && pal_now_ms(&pal) - t < CLOSE_MS;) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    stop();
}

/* A byte on UART0 asks the firmware to stop, as SIGTERM asks iotc-ref. */
static void console_task(void *arg)
{
    (void)arg;
    while (board_read() < 0) {
        vTaskDelay(pdMS_TO_TICKS(CONSOLE_POLL_MS));
    }
    stop_asked = true;
    if (running) {
        pal_wake(&pal);   /* otherwise the loop sees stop_asked when it starts */
    }
    vTaskSuspend(NULL);
}

/* --- Start-up ------------------------------------------------------------------------- */

static void config_error(const char *message)
{
    char line[160];
    int len = snprintf(line, sizeof(line),
                       "{\"level\":\"error\",\"module\":\"app\",\"event\":\"app.config_error\",\"message\":\"%s\"}\n",
                       message);

    board_write(line, (size_t)len < sizeof(line) ? (size_t)len : sizeof(line) - 1U);
    board_exit(2);
}

/* A string setting into out; a missing one is empty. */
static void setting(const area_t *a, uint16_t tag, char *out, size_t size, const char *name)
{
    const uint8_t *value;
    size_t len;

    out[0] = '\0';
    if (area_get(a, tag, &value, &len) && !area_str(a, tag, out, size)) {
        config_error(name);
    }
}

int main(void)
{
    static const board_net_t net = {
        { 10, 0, 2, 15 }, { 255, 255, 255, 0 }, { 10, 0, 2, 2 }, { 10, 0, 2, 2 }
    };
    static area_t settings;
    static StaticTask_t client_tcb, telemetry_tcb, console_tcb;
    static StackType_t client_stack[CLIENT_STACK_WORDS];
    static StackType_t telemetry_stack[TELEMETRY_STACK_WORDS];
    static StackType_t console_stack[CONSOLE_STACK_WORDS];
    const uint8_t *seed;
    size_t seed_len;
    uint32_t starts, watchdog_ms;

    started_by = board_start_reason(&starts);
    board_watchdog_start(WATCHDOG_MS);   /* first, so that a start that hangs is one it cures */
    if (!area_open(&settings, iotc_settings_area, AREA_BOARD_SIZE, AREA_SETTINGS_MAGIC)) {
        config_error("no settings area");
    }
    if (!area_get(&settings, AREA_SEED, &seed, &seed_len)) {
        config_error("no entropy seed");
    }
    /* The seed is the same after a reset: the count makes the numbers new,
     * such as the ports, while the network still has the old connection. */
    iotc_test_entropy_seed((const uint8_t *)&starts, sizeof(starts));
    iotc_test_entropy_seed(seed, seed_len);
    watchdog_ms = area_u32(&settings, TAG_WATCHDOG, WATCHDOG_MS);
    if (watchdog_ms < 1000U || watchdog_ms > 170000U) {
        config_error("watchdog: 1000 to 170000 ms");
    }
    board_watchdog_start(watchdog_ms);
    wake_ms = watchdog_ms / 3U;
    hang = starts == 1U ? area_u32(&settings, TAG_HANG, 0) : 0U;
    setting(&settings, TAG_HOST, host, sizeof(host), "host");
    setting(&settings, TAG_TOKEN, token_label, sizeof(token_label), "token");
    setting(&settings, TAG_KEY, key_label, sizeof(key_label), "key");
    setting(&settings, TAG_PIN, pin, sizeof(pin), "pin");
    setting(&settings, TAG_CLIENT_ID, client_id, sizeof(client_id), "client id");
    setting(&settings, TAG_MODEL, model, sizeof(model), "model");
    setting(&settings, TAG_FLASH_FILE, flash_path, sizeof(flash_path), "flash file");
    setting(&settings, TAG_CHIP_FILE, chip_path, sizeof(chip_path), "chip file");
    if (chip_path[0] != '\0' && !chip_flash_open(chip_path, area_u32(&settings, TAG_CHIP_CUT, 0), false)) {
        config_error("chip file: the host refused it");
    }
    if (flash_path[0] != '\0' && !flash_file_open(&flash, flash_path, FLASH_FILE_PAGES, area_u32(&settings, TAG_FLASH_CUT, 0),
                                                   area_u32(&settings, TAG_FLASH_FAIL, 0) != 0U)) {
        config_error("flash file: the host refused it");
    }
    qos = (uint8_t)area_u32(&settings, TAG_QOS, 1);
    every = area_u32(&settings, TAG_PUBLISH_EVERY, 0);
    registering = area_u32(&settings, TAG_REGISTER, 0) != 0U;
    if (area_u32(&settings, TAG_IO, 0) != 0U) {
        ref_io_sim(&sim_table, &sim, area_u32(&settings, TAG_IO_FAIL_EVERY, 0), on_led);
        io = &sim_table;
    }
    gate_open = !registering;
    if (registering && every != 0U) {
        config_error("publish_every: not with register (CFG-10)");
    }
    if (registering && flash_path[0] == '\0') {
        config_error("register: needs flash_file, the store");
    }
    reports_health = area_u32(&settings, TAG_HEALTH, 0) != 0U;
    reg_ack_timeout_ms = area_u32(&settings, TAG_REG_ACK_TIMEOUT, 0);
    monitor_every_s = area_u32(&settings, TAG_MONITOR_CHECK, 0);
    monitor_conf.restart_s = area_u32(&settings, TAG_MONITOR_RESTART, monitor_conf.restart_s);
    monitor_conf.longest_s = area_u32(&settings, TAG_MONITOR_LONGEST, monitor_conf.longest_s);
    monitor_conf.service_s = monitor_conf.restart_s / 3U * 2U;   /* not used here */
    monitor_conf.spread_s = monitor_conf.restart_s / 12U;        /* 6 hours of 3 days */
    if (monitor_every_s != 0U && (!registering || !ref_monitor_conf_ok(&monitor_conf))) {
        config_error("monitor: with register, and longest not under restart");
    }
    if (host[0] == '\0' || area_u32(&settings, TAG_PORT, 0) == 0U || area_u32(&settings, TAG_PORT, 0) > 65535U ||
        (fw_cas_count == 0U && !area_get(&settings, TAG_CA, &seed, &seed_len)) || key_label[0] == '\0' || qos > 1U) {
        config_error("host, port, a CA and the key are needed; qos is 0 or 1");
    }
    if (!iotc_token_add(iotc_token_area, AREA_BOARD_SIZE)) {
        config_error("no token area");
    }

    uart_lock = xSemaphoreCreateMutex();
    if (uart_lock == NULL || !board_net_start(&net)) {
        return 2;
    }
    client_task_handle = xTaskCreateStatic(client_task, "client", CLIENT_STACK_WORDS, &settings,
                                           tskIDLE_PRIORITY + 1, client_stack, &client_tcb);
    /* Above the client's task: see publish(). */
    telemetry_task_handle = xTaskCreateStatic(telemetry_task, "telemetry", TELEMETRY_STACK_WORDS, NULL,
                                              tskIDLE_PRIORITY + 2, telemetry_stack, &telemetry_tcb);
    if (client_task_handle == NULL || telemetry_task_handle == NULL ||
        xTaskCreateStatic(console_task, "console", CONSOLE_STACK_WORDS, NULL, tskIDLE_PRIORITY + 1, console_stack,
                          &console_tcb) == NULL) {
        return 2;
    }
    vTaskStartScheduler();
    return 2;
}
