/* iotc-update's decisions: update_rules.h. */
#include "update_rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ref_commands.h"

static const char *const names[] = { "none",      "installing", "restart", "trial",
                                     "installed", "went_back",  "refused", "failed" };
#define STATES (sizeof(names) / sizeof(names[0]))

bool upd_version_ok(const char *s, size_t len)
{
    /* ref_name_ok(): the ID's characters, of which ':' isn't one here */
    if (!ref_name_ok(s, len) || memchr(s, ':', len) != NULL || s[0] == '-' || s[0] == '.') {
        return false;
    }
    for (size_t i = 1; i < len; i++) {
        if (s[i] == '.' && s[i - 1U] == '.') {
            return false;
        }
    }
    return true;
}

const char *upd_state_name(upd_state_t s)
{
    return (size_t)s < STATES ? names[s] : names[0];
}

/* The next word of a line, its words apart by one space each. */
static bool word(const char **at, const char *end, const char **w, size_t *len)
{
    const char *space;

    if (*at == NULL || *at >= end) {
        return false;
    }
    *w = *at;
    space = memchr(*at, ' ', (size_t)(end - *at));
    *len = (size_t)((space != NULL ? space : end) - *at);
    *at = space != NULL ? space + 1 : NULL;
    return *len != 0U;
}

static bool is(const char *w, size_t len, const char *what)
{
    return len == strlen(what) && memcmp(w, what, len) == 0;
}

static bool copy_id(char *to, const char *w, size_t len)
{
    if (!ref_name_ok(w, len)) {
        return false;
    }
    memcpy(to, w, len);
    to[len] = '\0';
    return true;
}

static bool copy_version(char *to, const char *w, size_t len)
{
    return upd_version_ok(w, len) && copy_id(to, w, len);
}

upd_ask_t upd_request(const char *text, size_t len, char *id, char *version)
{
    const char *at = text;
    const char *const end = text + len;
    const char *w;
    size_t n;
    upd_ask_t ask;

    if (!word(&at, end, &w, &n)) {
        return UPD_ASK_BAD;
    }
    if (is(w, n, "status")) {
        ask = UPD_ASK_STATUS;
    } else if (is(w, n, "works")) {
        ask = UPD_ASK_WORKS;
    } else if (is(w, n, "install") && word(&at, end, &w, &n) && copy_id(id, w, n) && word(&at, end, &w, &n) &&
               copy_version(version, w, n)) {
        ask = UPD_ASK_INSTALL;
    } else {
        ask = UPD_ASK_BAD;
    }
    return at == NULL ? ask : UPD_ASK_BAD;   /* and nothing after it */
}

size_t upd_record_write(const upd_record_t *r, char *text, size_t cap)
{
    int n = r->state == UPD_NONE ? snprintf(text, cap, "none")
                                 : snprintf(text, cap, "%s %s %s %c %c %s", upd_state_name(r->state), r->id, r->version,
                                            r->slot, r->old_changed ? '1' : '0', r->boot);

    return n > 0 && (size_t)n < cap ? (size_t)n : 0U;
}

bool upd_record_read(upd_record_t *r, const char *text, size_t len)
{
    const char *at = text;
    const char *const end = text + len;
    upd_record_t got;
    const char *w;
    size_t n;

    memset(r, 0, sizeof(*r));
    memset(&got, 0, sizeof(got));
    if (!word(&at, end, &w, &n)) {
        return false;
    }
    for (size_t i = 0; i < STATES; i++) {
        if (is(w, n, names[i])) {
            got.state = (upd_state_t)i;
        }
    }
    if (got.state == UPD_NONE) {
        return is(w, n, names[UPD_NONE]) && at == NULL;
    }
    if (!word(&at, end, &w, &n) || !copy_id(got.id, w, n) || !word(&at, end, &w, &n) || !copy_version(got.version, w, n) ||
        !word(&at, end, &w, &n) || n != 1U || (w[0] != 'A' && w[0] != 'B' && w[0] != '-')) {
        return false;
    }
    got.slot = w[0];
    if (!word(&at, end, &w, &n) || n != 1U || (w[0] != '0' && w[0] != '1')) {
        return false;
    }
    got.old_changed = w[0] == '1';
    if (!word(&at, end, &w, &n) || n >= sizeof(got.boot) || at != NULL) {
        return false;
    }
    memcpy(got.boot, w, n);
    *r = got;
    return true;
}

bool upd_at_start(upd_record_t *r, char slot, const char *boot)
{
    upd_state_t before = r->state;

    if (r->state == UPD_INSTALLING) {
        r->state = UPD_FAILED;   /* cut short: nothing was switched */
    } else if (r->state == UPD_RESTART && strcmp(r->boot, boot) == 0) {
        return false;            /* only iotc-update was started again */
    } else if (r->state == UPD_RESTART || r->state == UPD_TRIAL) {
        r->state = r->slot == slot ? UPD_TRIAL : UPD_WENT_BACK;
    }
    return r->state != before;
}

int upd_version_cmp(const char *a, const char *b)
{
    for (int part = 0; part < 3; part++) {
        char *end_a, *end_b;
        unsigned long x = strtoul(a, &end_a, 10);   /* 0 where there is no number */
        unsigned long y = strtoul(b, &end_b, 10);

        if (x != y) {
            return x < y ? -1 : 1;
        }
        a = *end_a == '.' ? end_a + 1 : "";
        b = *end_b == '.' ? end_b + 1 : "";
    }
    return 0;
}

bool upd_ini_get(const char *text, const char *section, const char *key, char *out, size_t cap)
{
    bool inside = false;

    while (*text != '\0') {
        size_t len = strcspn(text, "\n");

        if (text[0] == '[') {
            inside = len == strlen(section) + 2U && memcmp(&text[1], section, len - 2U) == 0 && text[len - 1U] == ']';
        } else if (inside && len > strlen(key) && memcmp(text, key, strlen(key)) == 0 && text[strlen(key)] == '=') {
            size_t n = len - strlen(key) - 1U;

            if (n == 0U || n >= cap) {
                return false;
            }
            memcpy(out, &text[strlen(key) + 1U], n);
            out[n] = '\0';
            return true;
        }
        text += len + (text[len] == '\n' ? 1U : 0U);
    }
    return false;
}

#define BOOT_STATE_HEAD "# GRUB Environment Block\n"

/* Is `line` one of the block's lines? */
static bool has_line(const char *state, size_t len, const char *line)
{
    const size_t n = strlen(line);

    for (size_t at = 0; at + n < len; at++) {
        if ((at == 0U || state[at - 1U] == '\n') && memcmp(&state[at], line, n) == 0 && state[at + n] == '\n') {
            return true;
        }
    }
    return false;
}

bool upd_boot_state_ok(const char *state, size_t len, char slot)
{
    return len == UPD_BOOT_STATE_LEN && memcmp(state, BOOT_STATE_HEAD, strlen(BOOT_STATE_HEAD)) == 0 &&
           memchr(state, '\0', len) == NULL && state[len - 1U] == '#' &&
           (has_line(state, len, "ORDER=A B") || has_line(state, len, "ORDER=B A")) &&
           has_line(state, len, slot == 'A' ? "A_OK=1" : "B_OK=1");
}

void upd_boot_state_new(char *state, char slot, bool trial)
{
    char text[128];
    const char other = slot == 'A' ? 'B' : 'A';
    const int n = snprintf(text, sizeof(text), BOOT_STATE_HEAD "ORDER=%c %c\n%c_OK=1\n%c_TRY=%d\n%c_OK=%d\n%c_TRY=0\n",
                           slot, other, slot, slot, trial ? 1 : 0, other, trial ? 1 : 0, other);

    memset(state, '#', UPD_BOOT_STATE_LEN);
    memcpy(state, text, (size_t)n);
}

upd_state_t upd_why(const char *said)
{
    /* RAUC has one exit code for all. A text it changes gives UPD_FAILED, and
     * the tests on the emulated device then fail. */
    static const char *const refusals[] = { "signature verification failed", "Compatible mismatch",
                                            "Version mismatch" };
    const char *last = strstr(said, "LastError: ");

    for (size_t i = 0; i < sizeof(refusals) / sizeof(refusals[0]); i++) {
        if (last != NULL && strstr(last, refusals[i]) != NULL) {
            return UPD_REFUSED;
        }
    }
    return UPD_FAILED;
}
