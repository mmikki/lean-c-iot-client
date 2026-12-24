/* iotc-ref's side of a signed update: ref_update.h. */
#include "ref_update.h"

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define EVERY_MS 1000U     /* while something is under way */
#define LOOK_MS 50U        /* while a reply is awaited */
#define GIVE_UP_MS 20000U  /* a reply that long overdue: ask again */
#define FIRST_MS 3000U

static bool past(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static bool send_next(ref_update_t *u)
{
    struct sockaddr_un a;
    const char *text = "status";

    u->sent = 's';
    if (u->order[0] != '\0') {
        text = u->order;
        u->sent = 'i';
    } else if (u->works) {
        text = "works";
        u->sent = 'w';
    }
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    if (strlen(u->path) >= sizeof(a.sun_path)) {
        return false;
    }
    memcpy(a.sun_path, u->path, strlen(u->path));
    u->fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (u->fd < 0) {
        return false;
    }
    if (connect(u->fd, (const struct sockaddr *)&a, sizeof(a)) != 0 ||
        send(u->fd, text, strlen(text), MSG_NOSIGNAL) != (ssize_t)strlen(text)) {
        (void)close(u->fd);
        u->fd = -1;
        return false;
    }
    return true;
}

static bool under_way(upd_state_t s)
{
    return s == UPD_INSTALLING || s == UPD_RESTART || s == UPD_TRIAL;
}

static ref_upd_event_t take(ref_update_t *u, const char *reply, size_t len)
{
    const bool ok = len == 2U && memcmp(reply, "ok", 2) == 0;

    if (u->sent == 'i') {
        const bool done = len == 4U && memcmp(reply, "done", 4) == 0;

        u->order[0] = '\0';
        u->watch = true;   /* what became of it */
        return ok || done ? REF_UPD_TAKEN : REF_UPD_NOT_TAKEN;
    }
    if (u->sent == 'w') {
        u->works = false;
        u->said = true;     /* now ask what came of it: still on trial, and it is said again */
        return REF_UPD_NOTHING;
    }
    {
        upd_record_t r;
        bool changed;

        if (!upd_record_read(&r, reply, len)) {
            return REF_UPD_NOTHING;
        }
        changed = r.state != u->rec.state || strcmp(r.id, u->rec.id) != 0;
        u->rec = r;
        u->said = false;
        u->watch = under_way(r.state);
        return changed ? REF_UPD_CHANGED : REF_UPD_NOTHING;
    }
}

ref_upd_event_t ref_update_poll(ref_update_t *u, uint32_t now, uint32_t *next)
{
    ref_upd_event_t e = REF_UPD_NOTHING;

    if (u->path == NULL) {
        return e;
    }
    if (u->fd >= 0) {
        char reply[UPD_TEXT_MAX];
        ssize_t n = recv(u->fd, reply, sizeof(reply), MSG_DONTWAIT);

        if (n >= 0 || past(now, u->give_up)) {   /* 0: it closed without a word */
            (void)close(u->fd);
            u->fd = -1;
            u->next = now + EVERY_MS;
            if (n > 0) {
                e = take(u, reply, (size_t)n);
            }
        }
    } else if ((u->watch || u->works || u->order[0] != '\0') && past(now, u->next)) {
        u->give_up = now + GIVE_UP_MS;
        u->next = now + EVERY_MS;
        (void)send_next(u);
    } else if (past(now, u->next)) {
        u->next = now;   /* kept up with the clock: after 24.9 days, half of it, it would be ahead */
    }
    if (u->fd >= 0 || u->watch || u->works || u->order[0] != '\0') {
        const uint32_t at = u->fd >= 0 ? now + LOOK_MS : u->next;

        if ((int32_t)(at - *next) < 0) {
            *next = at;
        }
    }
    return e;
}

void ref_update_open(ref_update_t *u, const char *path, uint32_t (*now_ms)(void *ctx), void *ctx)
{
    const uint32_t start = now_ms(ctx);

    memset(u, 0, sizeof(*u));
    u->path = path;
    u->fd = -1;
    u->next = start;
    u->watch = path != NULL;   /* until its first word */
    while (u->watch && u->rec.state == UPD_NONE && !past(now_ms(ctx), start + FIRST_MS)) {
        uint32_t next = start;

        (void)ref_update_poll(u, now_ms(ctx), &next);
        (void)usleep(20000);
    }
}

void ref_update_install(ref_update_t *u, const char *id, const char *version)
{
    (void)snprintf(u->order, sizeof(u->order), "install %s %s", id, version);
    if (u->fd < 0) {
        u->next -= EVERY_MS;   /* at once */
    }
}

void ref_update_works(ref_update_t *u)
{
    u->works = !u->said;
}
