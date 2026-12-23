/* What iotc-ref leaves for iotc-monitor: ref_heard.h. */
#include "ref_heard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "small_file.h"

static char path[SMALL_PATH_MAX];   /* "": nobody looks */

static void leave(const char *text)
{
    if (path[0] != '\0') {
        (void)small_file_replace(path, text, strlen(text), 0644U);   /* if it fails, it is silence */
    }
}

bool ref_heard_open(bool asks, const char *record, ref_monitor_rec_t *rec)
{
    const char *dir = getenv("RUNTIME_DIRECTORY");
    char text[REF_MONITOR_TEXT_MAX + 1U];

    memset(rec, 0, sizeof(*rec));
    if (dir != NULL && dir[0] == '/' && strlen(dir) + sizeof("/heard") <= sizeof(path)) {
        (void)snprintf(path, sizeof(path), "%s/heard", dir);
    }
    if (!asks) {
        leave("off\n");
        return false;
    }
    if (record != NULL && small_file_read(record, text, sizeof(text))) {
        (void)ref_monitor_read(rec, text, strlen(text));
    }
    return rec->restarts != 0U && (path[0] == '\0' || !small_file_read(path, text, sizeof(text)));
}

void ref_heard_now(void)
{
    struct timespec t = { 0, 0 };
    char text[24];

    (void)clock_gettime(CLOCK_BOOTTIME, &t);
    (void)snprintf(text, sizeof(text), "%lld\n", (long long)t.tv_sec);
    leave(text);
}
