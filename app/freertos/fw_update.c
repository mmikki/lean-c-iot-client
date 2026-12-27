/* The reference firmware's signed update: fw_update.h. */
#include "fw_update.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "bootutil/bootutil_public.h"
#include "bootutil/image.h"
#include "chip_flash.h"
#include "flash_map_backend/flash_map_backend.h"
#include "iotc/iotc_module.h"
#include "ref_fetch.h"
#include "running.h"

#define RECORD "ref_update"     /* in the PAL's storage */
#define PIECE 512U              /* whole rows, and it fits the client's buffer with its topic */
#define SLOW_MS 100U            /* until a publish that found no room is tried again */

_Static_assert(PIECE <= IOTC_MQTT_BUFFER - REF_FETCH_TOPIC_MAX - 16U, "a piece fits the client's buffer");

static struct {
    iotc_t *client;
    iotc_pal_t *pal;
    fw_update_log_t log;
    iotc_module_t module;
    iotc_sub_t sub;
    char filter[96];                  /* c2d/{serial}/fw/# */
    char topic[96];                   /* the same without its end */
    char ask_topic[96];
    char version[RUNNING_VERSION_MAX + 1U];
    const struct flash_area *own;     /* the place that runs */
    const struct flash_area *other;
    ref_fetch_t fetch;
    upd_record_t rec;
    uint32_t trial_ms, trial_end;
    uint32_t fetch_ms;
    bool on;                          /* a boot loader started this firmware */
    bool answered;
    bool changed;                     /* the result, since the last fw_update_look() */
} u;

/* --- The record ------------------------------------------------------------------------ */

/* Written if it can be: a device with full storage updates all the same,
 * and only can't tell afterwards. */
static void keep(upd_state_t state)
{
    char text[UPD_TEXT_MAX];
    iotc_blob_t part;
    bool kept;

    u.rec.state = state;
    part.data = (const uint8_t *)text;
    part.len = upd_record_write(&u.rec, text, sizeof(text));
    kept = pal_store_write(u.pal, RECORD, &part, 1) == IOTC_OK;
    u.log(kept ? "info" : "warn", "update", "\"order\":\"%s\",\"version\":\"%s\",\"result\":\"%s\",\"kept\":%s", u.rec.id,
          u.rec.version, upd_state_name(state), kept ? "true" : "false");
}

/* It has ended without a restart. */
static void ended(upd_state_t state)
{
    u.fetch.active = false;
    keep(state);
    u.changed = true;
}

/* --- The image ------------------------------------------------------------------------- */

/* "1.3.0" exactly as the header's three numbers. */
static bool is_version(const struct image_header *h, const char *version)
{
    char text[RUNNING_VERSION_MAX + 1U];

    (void)snprintf(text, sizeof(text), "%u.%u.%u", (unsigned int)h->ih_ver.iv_major, (unsigned int)h->ih_ver.iv_minor,
                   (unsigned int)h->ih_ver.iv_revision);
    return strcmp(text, version) == 0;
}

/* What was ordered, for this place. The signature comes at the end. */
static bool header_ok(const struct image_header *h)
{
    return h->ih_magic == IMAGE_MAGIC && is_version(h, u.rec.version) && (h->ih_flags & IMAGE_F_ROM_FIXED) != 0U &&
           h->ih_load_addr == flash_area_get_off(u.other);
}

static bool erase_page(uint32_t at)
{
    struct flash_sector page;

    return flash_area_get_sector(u.other, (off_t)at, &page) == 0 &&
           flash_area_erase(u.other, page.fs_off, page.fs_size) == 0;
}

/* The bytes at `at`, a page's start erased first. What is written before the
 * end can't start: the first thing to go is the last page, with MCUboot's
 * trailer. */
static bool put(uint32_t at, const uint8_t *data, size_t len)
{
    struct flash_sector page;
    uint8_t row[MCUBOOT_BOOT_MAX_ALIGN];
    const size_t whole = len - len % sizeof(row);

    if (at == 0U && !erase_page(flash_area_get_size(u.other) - 1U)) {
        return false;
    }
    if (len == 0U) {
        return true;
    }
    if (flash_area_get_sector(u.other, (off_t)at, &page) != 0 || (page.fs_off == at && !erase_page(at))) {
        return false;
    }
    if (whole != 0U && flash_area_write(u.other, at, data, (uint32_t)whole) != 0) {
        return false;
    }
    if (whole != len) {
        memset(row, 0xff, sizeof(row));
        memcpy(row, &data[whole], len - whole);
        return flash_area_write(u.other, at + (uint32_t)whole, row, sizeof(row)) == 0;
    }
    return true;
}

/* The whole image, as MCUboot will check it: the signature, the model and
 * the counter. Then the row that makes MCUboot consider it. */
static void check_and_switch(void)
{
    struct image_header h;
    fih_ret rc = FIH_FAILURE;

    if (flash_area_read(u.other, 0, &h, sizeof(h)) != 0) {
        ended(UPD_FAILED);
        return;
    }
    if (header_ok(&h)) {
        static uint8_t buffer[256];

        FIH_CALL(bootutil_img_validate, rc, NULL, &h, u.other, buffer, sizeof(buffer), NULL, 0, NULL);
    }
    if (FIH_NOT_EQ(rc, FIH_SUCCESS)) {
        ended(UPD_REFUSED);
    } else if (boot_set_next(u.other, false, false) != 0) {
        ended(UPD_FAILED);
    } else {
        u.fetch.active = false;
        keep(UPD_RESTART);
    }
}

/* A check in MCUboot's code failed, which says that the flash isn't as it
 * was left. The board starts again. */
_Noreturn void iotc_boot_stop(const char *why)
{
    u.log("error", "update_stopped", "\"why\":\"%s\"", why);
    board_restart();
}

/* --- The pieces ------------------------------------------------------------------------ */

static void on_piece(void *ctx, const iotc_rx_msg_t *m)
{
    const ref_piece_t p = ref_fetch_answer(&u.fetch, m->topic, m->topic_len, m->payload_len);
    struct image_header h;

    (void)ctx;
    switch (p) {
    case REF_PIECE_DROPPED:
        return;
    case REF_PIECE_NO_FILE:
        ended(UPD_FAILED);
        return;
    case REF_PIECE_NO_ROOM:
        ended(UPD_REFUSED);
        return;
    case REF_PIECE_NEXT:
    case REF_PIECE_LAST:
        break;
    }
    if (u.fetch.at == 0U) {
        /* Nothing is erased for what can't be it. */
        memset(&h, 0, sizeof(h));
        memcpy(&h, m->payload, m->payload_len < sizeof(h) ? m->payload_len : sizeof(h));
        if (!header_ok(&h)) {
            ended(UPD_REFUSED);
            return;
        }
    }
    if (!put(u.fetch.at, m->payload, m->payload_len)) {
        ended(UPD_FAILED);
        return;
    }
    ref_fetch_taken(&u.fetch, (uint32_t)m->payload_len, iotc_module_now(u.client));
    if (p == REF_PIECE_LAST) {
        check_and_switch();
    }
}

static uint32_t on_step(iotc_module_t *m, uint32_t now)
{
    uint32_t next = now + SLOW_MS * 1000U;
    char question[REF_FETCH_MESSAGE_MAX];
    iotc_msg_t msg;

    (void)m;
    switch (ref_fetch_look(&u.fetch, now, u.answered && iotc_module_subscribed(u.client, &u.sub), &next)) {
    case REF_FETCH_NOTHING:
        break;
    case REF_FETCH_GIVE_UP:
        ended(UPD_FAILED);
        break;
    case REF_FETCH_ASK:
        memset(&msg, 0, sizeof(msg));
        msg.topic = u.ask_topic;
        msg.topic_len = (uint16_t)strlen(u.ask_topic);
        msg.payload = (const uint8_t *)question;
        msg.payload_len = ref_fetch_message(&u.fetch, question, sizeof(question));
        (void)iotc_module_publish(u.client, &u.module, &msg, NULL);   /* one that isn't sent is a lost one: rule 3 */
        break;
    }
    return next;
}

/* --- The application's side --------------------------------------------------------------- */

/* What became of the last update, at a start of this firmware. The boot
 * loader's rows say whether this version is on trial; the record says only
 * which order it came from. It may be missing, or a step behind: storage was
 * full, or the power was cut between the two. */
static void look_back(void)
{
    char text[UPD_TEXT_MAX];
    size_t len = 0;
    struct boot_swap_state s;
    const bool confirmed = boot_read_swap_state(u.own, &s) == 0 && s.image_ok == BOOT_FLAG_SET;
    bool open;
    bool ours;

    if (pal_store_read(u.pal, RECORD, (uint8_t *)text, sizeof(text), &len) != IOTC_OK ||
        !upd_record_read(&u.rec, text, len)) {
        memset(&u.rec, 0, sizeof(u.rec));
    }
    open = u.rec.state == UPD_INSTALLING || u.rec.state == UPD_RESTART || u.rec.state == UPD_TRIAL;
    ours = open && u.rec.slot == running_place() && strcmp(u.rec.version, u.version) == 0;
    if (!confirmed) {
        if (!ours) {
            memset(&u.rec, 0, sizeof(u.rec));
            u.rec.slot = running_place();
            (void)snprintf(u.rec.id, sizeof(u.rec.id), "-");
            (void)snprintf(u.rec.version, sizeof(u.rec.version), "%s", u.version);
            (void)snprintf(u.rec.boot, sizeof(u.rec.boot), "-");
        }
        keep(UPD_TRIAL);
    } else if (ours) {
        keep(UPD_INSTALLED);
    } else if (open) {
        keep(u.rec.state == UPD_INSTALLING ? UPD_FAILED : UPD_WENT_BACK);
    } else if (u.rec.state == UPD_INSTALLED && strcmp(u.rec.version, u.version) != 0) {
        keep(UPD_WENT_BACK);   /* confirmed once, and damaged since: this is the rescue */
    }
}

iotc_status_t fw_update_start(iotc_t *client, iotc_pal_t *pal, uint32_t trial_ms, uint32_t fetch_ms,
                              fw_update_log_t log)
{
    const char place = running_place();
    iotc_status_t status;

    u.client = client;
    u.pal = pal;
    u.log = log;
    u.trial_ms = trial_ms;
    u.fetch_ms = fetch_ms;
    if (!running_version(u.version) || flash_area_open(place == 'A' ? 1 : 2, &u.own) != 0 ||
        flash_area_open(place == 'A' ? 2 : 1, &u.other) != 0) {
        return IOTC_E_STATE;
    }
    look_back();
    u.trial_end = pal_now_ms(pal) + trial_ms;
    (void)snprintf(u.topic, sizeof(u.topic), "c2d/%s/fw", iotc_serial(client));
    (void)snprintf(u.filter, sizeof(u.filter), "c2d/%s/fw/#", iotc_serial(client));
    (void)snprintf(u.ask_topic, sizeof(u.ask_topic), "d2c/%s/fw/get", iotc_serial(client));
    u.sub.filter = u.filter;
    u.sub.qos = 0;
    u.sub.on_message = on_piece;
    u.sub.while_held = true;
    u.module.name = "fw_update";
    u.module.on_step = on_step;
    status = iotc_attach(client, &u.module);
    u.on = status == IOTC_OK;
    return status;
}

const char *fw_update_version(const char *without)
{
    static char version[RUNNING_VERSION_MAX + 1U];

    return running_version(version) ? version : without;
}

const upd_record_t *fw_update_last(void)
{
    return u.rec.state != UPD_NONE ? &u.rec : NULL;
}

void fw_update_connected(void)
{
    if (u.on) {
        const iotc_status_t status = iotc_subscribe(u.client, &u.sub);

        if (status != IOTC_OK && status != IOTC_E_STATE) {
            u.log("warn", "not_subscribed", "\"filter\":\"%s\",\"why\":\"%s\"", u.filter, iotc_status_name(status));
        }
    }
}

void fw_update_answered(bool answered)
{
    u.answered = answered;
}

bool fw_update_order(const char *id, const char *version)
{
    const uint32_t rate = iotc_module_publish_rate(u.client);

    if (!u.on || u.changed || fw_update_under_way()) {
        return false;
    }
    memset(&u.rec, 0, sizeof(u.rec));
    (void)snprintf(u.rec.id, sizeof(u.rec.id), "%s", id);
    (void)snprintf(u.rec.version, sizeof(u.rec.version), "%s", version);
    (void)snprintf(u.rec.boot, sizeof(u.rec.boot), "-");
    u.rec.slot = running_place() == 'A' ? 'B' : 'A';
    if (strcmp(version, u.version) == 0) {
        ended(UPD_INSTALLED);
    } else if (!ref_fetch_version_ok(version) || upd_version_cmp(version, u.version) <= 0) {
        ended(UPD_REFUSED);   /* MCUboot starts the higher number */
    } else {
        keep(UPD_INSTALLING);
        ref_fetch_start(&u.fetch, u.topic, version, u.rec.slot, PIECE,
                        flash_area_get_size(u.other) - CHIP_PAGE, pal_now_ms(u.pal));
        u.fetch.limit_ms = u.fetch_ms;
        if (rate != 0U) {
            u.fetch.gap_ms = (2000U + rate - 1U) / rate;   /* the question and the answer both count */
        }
    }
    return true;
}

fw_update_do_t fw_update_look(uint32_t now, bool can_be_updated)
{
    if (!u.on) {
        return FW_UPDATE_NOTHING;
    }
    if (u.rec.state == UPD_TRIAL && can_be_updated) {
        struct boot_swap_state s;

        if (boot_set_next(u.own, true, true) == 0 && boot_read_swap_state(u.own, &s) == 0 &&
            s.image_ok == BOOT_FLAG_SET) {
            ended(UPD_INSTALLED);
        } else {
            u.log("error", "update_not_confirmed", "");
            u.trial_end = now;   /* the flash refuses: the old version, by the watchdog */
        }
    }
    if (u.changed) {
        u.changed = false;
        return FW_UPDATE_REPORT;
    }
    return u.rec.state == UPD_RESTART ? FW_UPDATE_RESTART : FW_UPDATE_NOTHING;
}

bool fw_update_under_way(void)
{
    return u.rec.state == UPD_INSTALLING || u.rec.state == UPD_RESTART || u.rec.state == UPD_TRIAL;
}

bool fw_update_trial_over(uint32_t now)
{
    return u.on && u.rec.state == UPD_TRIAL && (int32_t)(now - u.trial_end) >= 0;
}
