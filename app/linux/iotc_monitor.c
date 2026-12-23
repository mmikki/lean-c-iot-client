/*
 * iotc-monitor: restarts what can be restarted when the cloud has been silent
 * for days (docs/api-design.md, section 39; docs/maintenance-guide.md,
 * section 5). An example, off until its timer is enabled.
 *
 *   iotc-monitor [CONF]         /etc/iotc-monitor.conf
 *
 * systemd's timer starts it every few minutes. It looks once, decides
 * (app/ref_monitor.h), and ends, so it can't hang for years. It runs as root,
 * and asks nothing of the network, of D-Bus or of iotc-ref but a small file, which it
 * doesn't trust: at worst it makes these restarts come sooner or later.
 *
 * CONF, section [monitor]: iotc-monitor.conf beside this file.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ref_monitor.h"
#include "small_file.h"
#include "update_rules.h"

#define TEXT_MAX 4096U
#define SERVICES_MAX 8U

typedef struct {
    ref_monitor_conf_t times;
    char heard[SMALL_PATH_MAX];      /* iotc-ref's word */
    char record[SMALL_PATH_MAX];     /* the restarts in a row: outlives them */
    char update[SMALL_PATH_MAX];     /* iotc-update's record */
    char put_off[SMALL_PATH_MAX];    /* there while the product asks to wait */
    char state[SMALL_PATH_MAX];      /* a folder in memory: what it did since the start */
    char services[256];
} conf_t;

static conf_t conf;

static void say(const char *what, const char *more)
{
    (void)fprintf(stderr, "iotc-monitor: %s%s%s\n", what, more[0] != '\0' ? ": " : "", more);
}

static bool seconds(const char *text, const char *key, uint32_t *value)
{
    char v[12];
    char *end;
    unsigned long long n;

    if (!upd_ini_get(text, "monitor", key, v, sizeof(v)) || v[0] < '0' || v[0] > '9') {
        return false;
    }
    n = strtoull(v, &end, 10);
    *value = (uint32_t)n;
    return *end == '\0' && n <= UINT32_MAX;
}

static bool path_of(const char *text, const char *key, char *path)
{
    return upd_ini_get(text, "monitor", key, path, SMALL_PATH_MAX) && path[0] == '/';
}

static bool read_conf(const char *path)
{
    static char text[TEXT_MAX];

    return small_file_read(path, text, sizeof(text)) && seconds(text, "service_s", &conf.times.service_s) &&
           seconds(text, "restart_s", &conf.times.restart_s) && seconds(text, "longest_s", &conf.times.longest_s) &&
           seconds(text, "spread_s", &conf.times.spread_s) && seconds(text, "put_off_s", &conf.times.hold_s) &&
           ref_monitor_conf_ok(&conf.times) && path_of(text, "heard", conf.heard) &&
           path_of(text, "record", conf.record) && path_of(text, "update", conf.update) &&
           path_of(text, "put_off", conf.put_off) && path_of(text, "state", conf.state) &&
           upd_ini_get(text, "monitor", "services", conf.services, sizeof(conf.services));
}

/* The same number all through one start of the system, without keeping it. */
static uint32_t random_of_this_start(void)
{
    char id[64];
    uint32_t h = 2166136261U;   /* FNV-1a */

    (void)small_file_read("/proc/sys/kernel/random/boot_id", id, sizeof(id));
    for (const char *p = id; *p != '\0'; p++) {
        h = (h ^ (uint8_t)*p) * 16777619U;
    }
    return h;
}

static bool under_way(void)
{
    char text[UPD_TEXT_MAX + 1U];
    upd_record_t r;

    return small_file_read(conf.update, text, sizeof(text)) && upd_record_read(&r, text, strlen(text)) &&
           (r.state == UPD_INSTALLING || r.state == UPD_RESTART || r.state == UPD_TRIAL);
}

/* A note of its own in memory: true if it says so already. */
static bool noted(const char *name, const char *what)
{
    char path[SMALL_PATH_MAX + 16U], text[32];

    (void)snprintf(path, sizeof(path), "%s/%s", conf.state, name);
    return small_file_read(path, text, sizeof(text)) && strcmp(text, what) == 0;
}

static bool note(const char *name, const char *what)
{
    char path[SMALL_PATH_MAX + 16U];

    (void)snprintf(path, sizeof(path), "%s/%s", conf.state, name);
    return small_file_replace(path, what, strlen(what), 0600U);
}

/* The last thing it does: become systemctl. */
static int become(const char *const argv[])
{
    static char path[] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin", lang[] = "LC_ALL=C";
    char *const env[] = { path, lang, NULL };

    /* execve() takes no const, and changes nothing */
    (void)execve(argv[0], (char *const *)(uintptr_t)argv, env);
    say("can't start systemctl", strerror(errno));
    return 1;
}

static int restart_services(const char *since)
{
    const char *argv[SERVICES_MAX + 4U] = { "/usr/bin/systemctl", "--no-block", "restart" };
    size_t n = 3;

    if (noted("services", since)) {
        return 0;   /* once in a silence */
    }
    if (!note("services", since)) {
        say("can't note the restart of the services, so there is none", strerror(errno));
        return 1;
    }
    for (char *s = strtok(conf.services, " "); s != NULL && n < SERVICES_MAX + 3U; s = strtok(NULL, " ")) {
        argv[n++] = s;
    }
    argv[n] = NULL;
    say("the cloud is silent: restarting the services", "");
    return become(argv);
}

static int restart_system(void)
{
    /* Not "systemctl reboot", which asks logind first, over D-Bus. */
    static const char *const orderly[] = { "/usr/bin/systemctl", "--no-block", "--job-mode=replace-irreversibly",
                                           "start", "reboot.target", NULL };
    static const char *const forced[] = { "/usr/bin/systemctl", "reboot", "--force", NULL };
    const bool again = noted("restarting", "yes");

    (void)note("restarting", "yes");
    say("the cloud is silent: restarting the system", again ? "by force" : "");
    return become(again ? forced : orderly);
}

int main(int argc, char **argv)
{
    struct timespec up = { 0, 0 };
    ref_monitor_rec_t rec = { 0, 0 }, next;
    ref_monitor_now_t now;
    ref_monitor_step_t step;
    char text[REF_MONITOR_TEXT_MAX + 1U], since[24] = "never";
    bool known;

    if (!read_conf(argc > 1 ? argv[1] : "/etc/iotc-monitor.conf")) {
        say("the settings are missing or wrong", "");
        return 1;
    }
    (void)clock_gettime(CLOCK_BOOTTIME, &up);
    memset(&now, 0, sizeof(now));
    now.silent_s = (uint32_t)up.tv_sec;
    if (small_file_read(conf.heard, text, sizeof(text))) {
        char *end;
        const long long heard = strtoll(text, &end, 10);

        if (strcmp(text, "off\n") == 0) {
            return 0;   /* iotc-ref doesn't ask, so nobody answers */
        }
        if (text[0] >= '0' && text[0] <= '9' && strcmp(end, "\n") == 0 && heard <= (long long)up.tv_sec) {
            now.silent_s = (uint32_t)((long long)up.tv_sec - heard);
            (void)snprintf(since, sizeof(since), "%lld", heard);
        } else {
            say("iotc-ref's word makes no sense, and is taken as none", "");
        }
    }

    known = small_file_read(conf.record, text, sizeof(text)) ? ref_monitor_read(&rec, text, strlen(text))
                                                             : errno == ENOENT;
    if (!known || text[0] == '\0') {
        memset(&rec, 0, sizeof(rec));
    }
    if (strcmp(since, "never") != 0 && (!known || rec.restarts != 0U)) {
        static const ref_monitor_rec_t none = { 0, 0 };

        /* The cloud answers again. */
        if (small_file_replace(conf.record, text, ref_monitor_write(&none, text, sizeof(text)), 0644U)) {
            rec = none;
            known = true;
        }
    }

    now.rec = known ? &rec : NULL;
    now.random = random_of_this_start();
    now.updating = under_way();
    now.put_off = access(conf.put_off, F_OK) == 0;
    step = ref_monitor_step(&conf.times, &now);
    if (step == REF_MONITOR_RESTART && !noted("restarting", "yes")) {
        next = rec;
        ref_monitor_count(&next, now.silent_s);
        if (!small_file_replace(conf.record, text, ref_monitor_write(&next, text, sizeof(text)), 0644U) && known) {
            /* One that can't count its restarts makes them as rare as they get. */
            say("can't store the count, so the longest wait goes", strerror(errno));
            now.rec = NULL;
            step = ref_monitor_step(&conf.times, &now);
        }
    }
    switch (step) {
    case REF_MONITOR_RESTART:
        return restart_system();
    case REF_MONITOR_SERVICE:
        return restart_services(since);
    case REF_MONITOR_NOTHING:
        break;
    }
    return 0;
}
