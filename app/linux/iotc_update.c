/*
 * iotc-update: installs the signed system version that the cloud ordered, and
 * decides whether it stays (docs/api-design.md, section 38). An example for
 * a device with two system partitions, RAUC and GRUB.
 *
 *   iotc-update [CONF]          /etc/iotc-update.conf
 *
 * It runs as root, and is all that does: iotc-ref faces the network, and has
 * no rights. They talk over a local socket of systemd's (iotc-update.socket),
 * one request and one reply a connection, checked here again:
 *
 *   status                 the last update: update_rules.h, upd_record_write()
 *   install ID VERSION     "ok"; "done": that ID was the last; "busy"; "bad"
 *   works                  "ok": the system on trial stays; "no": there is none
 *
 * At each start of the system it repairs the boot loader's state if that is
 * damaged, and tells the boot loader that the system
 * works, unless it is on trial: then only "works" does, and without it the
 * system restarts after trial_s, and the boot loader takes the other one.
 *
 * CONF, in the system's own partition, section [update]:
 *   version=1.0.0          the running system's
 *   url=https://…          the bundle is URL/VERSION.raucb
 *   trial_s=900            counted from the system's start
 *   install_s=3600         an installation that takes longer is stuck: it has
 *                          failed, and the system restarts
 *   record=/update/last    its record, on a partition of its own, so that full
 *                          storage can't stop an update
 *   rauc_conf=/etc/rauc/system.conf
 *   rauc_status=/update/rauc/central.raucs
 *
 * RAUC does the dangerous part: it checks the signature, the model and the
 * version, and writes. It is run directly, never by a shell.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "update_rules.h"

#define LISTEN_FD 3          /* systemd's first (sd_listen_fds(3)) */
#define IDLE_S 30            /* then it ends: the socket starts it again */
#define RESTART_WITHIN_S 60  /* for iotc-ref to restart the system in order */
#define COMMAND_S 60         /* for a short command of RAUC's */
#define PATH_CAP 128U
#define TEXT_MAX 16384U      /* a settings file, or what RAUC said */

typedef struct {
    char version[UPD_NAME_MAX + 1U];
    char url[256];
    char record[PATH_CAP];
    char rauc_conf[128];
    char rauc_status[128];
    long trial_s;
    long install_s;
} conf_t;

static conf_t conf;
static upd_record_t rec;
static char slot;            /* the running system: 'A' or 'B' */
static char boot[37];
static pid_t installer;      /* 0: none */
static int said_fd = -1;
static char said[TEXT_MAX];
static size_t said_len;
static time_t install_by, restart_by;
static bool asked_to_restart;   /* the next time by force */

static time_t up_s(void)
{
    struct timespec t = { 0, 0 };

    (void)clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec;
}

static void say(const char *what, const char *more)
{
    (void)fprintf(stderr, "iotc-update: %s%s%s\n", what, more[0] != '\0' ? ": " : "", more);
}

/* A whole small file as text. false: none, or too long. */
static bool read_text(const char *path, char *text, size_t cap)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t len = 0;
    ssize_t n = -1;

    text[0] = '\0';
    if (fd < 0) {
        return false;
    }
    while (len < cap && ((n = read(fd, &text[len], cap - len)) > 0 || (n < 0 && errno == EINTR))) {
        len += n > 0 ? (size_t)n : 0U;
    }
    (void)close(fd);
    if (n != 0 || len >= cap) {
        text[0] = '\0';
        return false;
    }
    text[len] = '\0';
    return true;
}

static bool write_all(int fd, const char *b, size_t n)
{
    while (n > 0U) {
        ssize_t w = write(fd, b, n);

        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (w <= 0) {
            return false;
        }
        b += w;
        n -= (size_t)w;
    }
    return true;
}

/* A power cut leaves the old file or the new one. */
static bool replace_file(const char *path, const char *text, size_t len)
{
    char tmp[PATH_CAP + 4U];
    bool ok;
    int fd;

    (void)snprintf(tmp, sizeof(tmp), "%s.new", path);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    ok = fd >= 0 && write_all(fd, text, len) && fsync(fd) == 0;
    if (fd >= 0) {
        ok = close(fd) == 0 && ok;
    }
    if (!ok || rename(tmp, path) != 0) {
        return false;
    }
    *strrchr(tmp, '/') = '\0';
    fd = open(tmp, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
        (void)fsync(fd);
        (void)close(fd);
    }
    return true;
}

/* A record that can't be kept is no reason to stop: the boot loader's state
 * decides what runs. */
static void keep(void)
{
    char text[UPD_TEXT_MAX];
    size_t len;

    memcpy(rec.boot, boot, sizeof(rec.boot));
    len = upd_record_write(&rec, text, sizeof(text));
    say("state", text);
    if (!replace_file(conf.record, text, len)) {
        say("can't keep the state", strerror(errno));
    }
}

/* The boot loader starts a system also without its state (grub.cfg), but
 * RAUC can't change an empty or overwritten one: no update would ever be
 * possible again. */
static void repair_boot_state(void)
{
    static char text[TEXT_MAX];
    char path[PATH_CAP], state[UPD_BOOT_STATE_LEN];
    int fd;
    ssize_t n;

    if (!read_text(conf.rauc_conf, text, sizeof(text)) || !upd_ini_get(text, "system", "grubenv", path, sizeof(path)) ||
        path[0] != '/') {
        return;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    n = fd >= 0 ? read(fd, text, sizeof(text)) : 0;
    if (fd >= 0) {
        (void)close(fd);
    }
    if (n >= 0 && upd_boot_state_ok(text, (size_t)n, slot)) {
        return;
    }
    upd_boot_state_new(state, slot, rec.state == UPD_TRIAL);
    if (replace_file(path, state, sizeof(state))) {
        say("the boot loader's state was damaged, and is written anew", "");
    } else {
        say("can't repair the boot loader's state", strerror(errno));
    }
}

/* In a child: become the program, with an environment of its own. */
static void become(const char *const argv[])
{
    static char path[] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin", lang[] = "LC_ALL=C";
    char *const env[] = { path, lang, NULL };

    (void)close(LISTEN_FD);
    /* execve() takes no const, and changes nothing */
    (void)execve(argv[0], (char *const *)(uintptr_t)argv, env);
    _exit(127);
}

/* Start a program with its output on *out, and nothing else of ours. */
static pid_t start(const char *const argv[], int in, int *out)
{
    int p[2];
    pid_t pid;

    if (pipe2(p, O_CLOEXEC) != 0) {
        return -1;
    }
    pid = fork();
    if (pid == 0) {
        if (dup2(in, 0) < 0 || dup2(p[1], 1) < 0 || dup2(p[1], 2) < 0) {
            _exit(126);
        }
        become(argv);
    }
    (void)close(p[1]);
    if (pid < 0) {
        (void)close(p[0]);
        return -1;
    }
    *out = p[0];
    return pid;
}

/* Run a short command. true: it ended with 0, in time. What it said is in
 * text. */
static bool run(const char *const argv[], char *text, size_t cap)
{
    const time_t by = up_s() + COMMAND_S;
    int status = -1, out = -1, null = open("/dev/null", O_RDONLY | O_CLOEXEC);
    size_t len = 0;
    pid_t pid = start(argv, null, &out);

    (void)close(null);
    if (pid < 0) {
        return false;
    }
    for (;;) {
        struct pollfd f = { out, POLLIN, 0 };
        char more[256];
        ssize_t n;

        if (up_s() >= by) {
            (void)kill(pid, SIGKILL);
            break;
        }
        if (poll(&f, 1, 1000) <= 0) {
            continue;
        }
        n = read(out, more, sizeof(more));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            break;
        }
        if ((size_t)n < cap - len) {
            memcpy(&text[len], more, (size_t)n);
            len += (size_t)n;
        }
    }
    text[len] = '\0';
    (void)close(out);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (status != 0) {
        say(argv[1] != NULL ? argv[1] : argv[0], text);
    }
    return status == 0;
}

static bool rauc_status(const char *what, const char *which)
{
    const char *const argv[] = { "/usr/bin/rauc", "status", what, which, NULL };
    char text[1024];

    return run(argv, text, sizeof(text));
}

static void reboot_now(void)
{
    const bool force = asked_to_restart;
    /* Not "systemctl reboot", which asks logind first, over D-Bus. */
    const char *const orderly[] = { "/usr/bin/systemctl", "--no-block", "--job-mode=replace-irreversibly", "start",
                                    "reboot.target", NULL };
    const char *const forced[] = { "/usr/bin/systemctl", "reboot", "--force", NULL };
    char text[256];

    say("restarting the system", force ? "by force" : "");
    asked_to_restart = true;
    restart_by = up_s() + RESTART_WITHIN_S;
    (void)run(force ? forced : orderly, text, sizeof(text));
}

/* RAUC's record of what is in a system partition. */
static bool installed(char which, const char *key, char *out, size_t cap)
{
    static char text[TEXT_MAX];
    char section[] = "slot.rootfs.0";

    section[sizeof(section) - 2U] = which == 'A' ? '0' : '1';
    return read_text(conf.rauc_status, text, sizeof(text)) && upd_ini_get(text, section, key, out, cap);
}

static char other(void)
{
    return slot == 'A' ? 'B' : 'A';
}

#define BLOCK 65536U
#define ALIGN 4096U

/* The hash of a partition's first `size` bytes, as RAUC wrote them. Runs in
 * the installer's own process. Read from the disk itself, O_DIRECT: the kernel's
 * memory of a mounted partition differs from it, also of a read-only one. */
static bool partition_is(const char *device, long long size, const char *sha256)
{
    static char room[BLOCK + ALIGN];
    char *const block = room + (ALIGN - (uintptr_t)room % ALIGN) % ALIGN;
    const char *const argv[] = { "/usr/bin/sha256sum", NULL };
    char text[128] = "";
    int in[2], out = -1, fd = open(device, O_RDONLY | O_CLOEXEC | O_DIRECT);
    size_t len = 0;
    ssize_t n = 0;
    pid_t pid;

    if (fd < 0 || pipe2(in, O_CLOEXEC) != 0) {
        return false;
    }
    pid = start(argv, in[0], &out);
    (void)close(in[0]);
    while (pid > 0 && size > 0) {
        n = read(fd, block, BLOCK);
        if (n > size) {
            n = (ssize_t)size;   /* the image ends within the block */
        }
        if (n <= 0 || !write_all(in[1], block, (size_t)n)) {
            break;
        }
        size -= n;
    }
    (void)close(in[1]);
    (void)close(fd);
    while (pid > 0 && len < sizeof(text) - 1U && (n = read(out, &text[len], sizeof(text) - 1U - len)) > 0) {
        len += (size_t)n;
    }
    return size == 0 && strlen(sha256) == 64U && len > 64U && memcmp(text, sha256, 64) == 0;
}

/* Is the running system, which the device may have to go back to, still what
 * was installed? */
static bool pristine(void)
{
    static char text[TEXT_MAX];
    char device[128], sha256[65], size[24], section[] = "slot.rootfs.0";

    section[sizeof(section) - 2U] = slot == 'A' ? '0' : '1';
    return read_text(conf.rauc_conf, text, sizeof(text)) && upd_ini_get(text, section, "device", device, sizeof(device)) &&
           installed(slot, "sha256", sha256, sizeof(sha256)) && installed(slot, "size", size, sizeof(size)) &&
           partition_is(device, strtoll(size, NULL, 10), sha256);
}

#define CHANGED_MARK "old system changed\n"

/* In a process of its own, for its time: a second or two for the hash, then
 * RAUC in its place. */
static bool start_installer(void)
{
    char url[sizeof(conf.url) + UPD_NAME_MAX + 8U];
    const char *const argv[] = { "/usr/bin/rauc", "install", url, NULL };
    int p[2];

    (void)snprintf(url, sizeof(url), "%s/%s.raucb", conf.url, rec.version);
    if (pipe2(p, O_CLOEXEC) != 0) {
        return false;
    }
    installer = fork();
    if (installer == 0) {
        if (dup2(p[1], 1) < 0 || dup2(p[1], 2) < 0) {
            _exit(126);
        }
        if (!pristine()) {
            (void)write_all(1, CHANGED_MARK, strlen(CHANGED_MARK));
        }
        become(argv);
    }
    (void)close(p[1]);
    if (installer < 0) {
        installer = 0;
        (void)close(p[0]);
        return false;
    }
    said_fd = p[0];
    said_len = 0;
    install_by = up_s() + conf.install_s;
    return true;
}

static void finish(upd_state_t state)
{
    rec.state = state;
    keep();
}

static void installer_ended(bool ok)
{
    char version[UPD_NAME_MAX + 1U] = "";

    if (rec.state != UPD_INSTALLING) {
        return;   /* given up before: the restart is on its way */
    }
    rec.old_changed = strstr(said, CHANGED_MARK) != NULL;
    if (!ok) {
        say("not installed", said);
        finish(upd_why(said));
        return;
    }
    /* A server may offer another version than the one asked for, just as well
     * signed. Nothing is switched until this is compared. */
    if (!installed(other(), "bundle.version", version, sizeof(version)) || strcmp(version, rec.version) != 0) {
        say("another version than ordered", version);
        finish(UPD_REFUSED);
        return;
    }
    rec.slot = other();
    finish(UPD_RESTART);   /* before the switch: a cut between them goes back to this system */
    if (!rauc_status("mark-active", "other")) {
        finish(UPD_FAILED);
        return;
    }
    restart_by = up_s() + RESTART_WITHIN_S;
}

static void look_at_installer(void)
{
    ssize_t n = read(said_fd, &said[said_len], sizeof(said) - 1U - said_len);
    int status = -1;

    if (n < 0 && errno == EINTR) {
        return;
    }
    if (n > 0) {
        said_len += (size_t)n;
        said[said_len] = '\0';
        if (said_len >= sizeof(said) - 1U) {
            said_len = sizeof(said) / 2U;   /* its end says why: the rest is progress */
        }
        return;
    }
    (void)close(said_fd);
    said_fd = -1;
    while (waitpid(installer, &status, 0) < 0 && errno == EINTR) {
    }
    installer = 0;
    installer_ended(status == 0);
}

/* RAUC gives up by itself when a server stops halfway, after some minutes.
 * One that doesn't is stuck in the kernel, where killing it doesn't help: only
 * a restart does, of the system that runs. */
static void give_up_installer(void)
{
    say("the installation took too long", "");
    finish(UPD_FAILED);
    reboot_now();
}

/* The system on trial stays. The old one is a rescue, unless the new one
 * no longer allows its version: then it never starts again (38.6). */
static bool confirm(void)
{
    static char text[TEXT_MAX];
    char oldest[UPD_NAME_MAX + 1U], old[UPD_NAME_MAX + 1U];

    if (!rauc_status("mark-good", "booted")) {
        return false;
    }
    if (read_text(conf.rauc_conf, text, sizeof(text)) &&
        upd_ini_get(text, "system", "min-bundle-version", oldest, sizeof(oldest)) &&
        (!installed(other(), "bundle.version", old, sizeof(old)) || upd_version_cmp(old, oldest) < 0)) {
        say("the old version is retired", old);
        if (!rauc_status("mark-bad", "other")) {
            return false;   /* "works" comes again */
        }
    }
    finish(UPD_INSTALLED);
    return true;
}

static size_t answer(const char *text, size_t len, char *reply, size_t cap)
{
    char id[UPD_NAME_MAX + 1U] = "", version[UPD_NAME_MAX + 1U] = "";
    const char *word = "bad";

    switch (upd_request(text, len, id, version)) {
    case UPD_ASK_STATUS:
        return upd_record_write(&rec, reply, cap);
    case UPD_ASK_WORKS:
        word = rec.state == UPD_TRIAL ? (confirm() ? "ok" : "busy") : "no";
        break;
    case UPD_ASK_INSTALL:
        if (rec.state != UPD_NONE && strcmp(rec.id, id) == 0) {
            word = "done";
        } else if (rec.state == UPD_INSTALLING || rec.state == UPD_RESTART || rec.state == UPD_TRIAL ||
                   asked_to_restart) {
            word = "busy";   /* on trial, the other partition is the way back */
        } else {
            word = "ok";
            memset(&rec, 0, sizeof(rec));
            memcpy(rec.id, id, sizeof(rec.id));
            memcpy(rec.version, version, sizeof(rec.version));
            rec.slot = '-';
            if (strcmp(version, conf.version) == 0) {
                finish(UPD_INSTALLED);
            } else {
                finish(UPD_INSTALLING);
                if (!start_installer()) {
                    finish(UPD_FAILED);
                }
            }
        }
        break;
    case UPD_ASK_BAD:
        break;
    }
    return (size_t)snprintf(reply, cap, "%s", word);
}

static void serve(void)
{
    const struct timeval limit = { 1, 0 };
    char text[UPD_TEXT_MAX];
    int fd = accept4(LISTEN_FD, NULL, NULL, SOCK_CLOEXEC);
    ssize_t n;

    if (fd < 0) {
        return;
    }
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    n = recv(fd, text, sizeof(text), MSG_TRUNC);
    if (n > 0 && (size_t)n <= sizeof(text)) {
        char reply[UPD_TEXT_MAX];
        size_t len = answer(text, (size_t)n, reply, sizeof(reply));

        (void)send(fd, reply, len, MSG_NOSIGNAL | MSG_DONTWAIT);
    }
    (void)close(fd);
}

static bool number(const char *text, const char *key, long *value)
{
    char v[16];
    char *end;

    if (!upd_ini_get(text, "update", key, v, sizeof(v))) {
        return false;
    }
    *value = strtol(v, &end, 10);
    return *end == '\0' && *value > 0 && *value < 1000000L;
}

static bool read_conf(const char *path)
{
    static char text[TEXT_MAX];

    return read_text(path, text, sizeof(text)) &&
           upd_ini_get(text, "update", "version", conf.version, sizeof(conf.version)) &&
           upd_version_ok(conf.version, strlen(conf.version)) &&
           upd_ini_get(text, "update", "url", conf.url, sizeof(conf.url)) &&
           upd_ini_get(text, "update", "record", conf.record, sizeof(conf.record)) && conf.record[0] == '/' &&
           upd_ini_get(text, "update", "rauc_conf", conf.rauc_conf, sizeof(conf.rauc_conf)) &&
           upd_ini_get(text, "update", "rauc_status", conf.rauc_status, sizeof(conf.rauc_status)) &&
           number(text, "trial_s", &conf.trial_s) && number(text, "install_s", &conf.install_s);
}

/* Which system runs, and which start of it this is. */
static bool where(void)
{
    char text[1024];
    const char *at;

    if (!read_text("/proc/sys/kernel/random/boot_id", text, sizeof(text)) || strlen(text) != 37U) {
        return false;
    }
    memcpy(boot, text, 36);
    if (!read_text("/proc/cmdline", text, sizeof(text)) || (at = strstr(text, "rauc.slot=")) == NULL) {
        return false;
    }
    slot = at[strlen("rauc.slot=")];
    return slot == 'A' || slot == 'B';
}

int main(int argc, char **argv)
{
    char text[UPD_TEXT_MAX];
    time_t idle_by;

    if (!read_conf(argc > 1 ? argv[1] : "/etc/iotc-update.conf") || !where()) {
        say("the settings or the boot loader's word are missing", "");
        return 1;
    }
    if (read_text(conf.record, text, sizeof(text)) && !upd_record_read(&rec, text, strlen(text))) {
        say("a damaged record, taken as none", "");
    }
    if (upd_at_start(&rec, slot, boot)) {
        keep();
    }
    repair_boot_state();
    if (rec.state == UPD_WENT_BACK) {
        /* Never by itself again, also when every try is used up. */
        (void)rauc_status("mark-bad", "other");
        (void)rauc_status("mark-active", "booted");
    }
    if (rec.state == UPD_RESTART) {
        restart_by = up_s() + RESTART_WITHIN_S;
    } else if (rec.state != UPD_TRIAL) {
        (void)rauc_status("mark-good", "booted");   /* the boot loader counts each start as a try */
    }
    idle_by = up_s() + IDLE_S;

    for (;;) {
        struct pollfd f[2] = { { LISTEN_FD, POLLIN, 0 }, { said_fd, POLLIN, 0 } };
        const time_t now = up_s();

        if (rec.state == UPD_TRIAL && now >= conf.trial_s && now >= restart_by) {
            say("no proof that the new version works", "");
            reboot_now();
        } else if ((rec.state == UPD_RESTART || asked_to_restart) && now >= restart_by) {
            reboot_now();
        } else if (rec.state == UPD_INSTALLING && now >= install_by) {
            give_up_installer();
        } else if (rec.state == UPD_INSTALLING || rec.state == UPD_RESTART || rec.state == UPD_TRIAL ||
                   asked_to_restart) {
            idle_by = now + IDLE_S;
        } else if (now >= idle_by) {
            return 0;
        }
        if (poll(f, said_fd >= 0 ? 2U : 1U, 1000) <= 0) {
            continue;
        }
        if (f[0].revents != 0) {
            serve();
            idle_by = up_s() + IDLE_S;
        }
        if (said_fd >= 0 && f[1].revents != 0) {
            look_at_installer();
        }
    }
}
