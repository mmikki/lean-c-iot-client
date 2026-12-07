/*
 * PoC-1: structured log events, one JSON object per line on stderr, which
 * tiny-test-harness reads (requirements, LOG-1, LOG-2).
 */
#ifndef POC_LOG_H
#define POC_LOG_H

#include <stdarg.h>
#include <stdio.h>

/* log_event("tls.handshake", "\"version\":\"%s\"", v) prints
 * {"event":"tls.handshake","version":"TLSv1.3"}. fields may be NULL. */
static inline void log_event(const char *event, const char *fields, ...)
{
    fprintf(stderr, "{\"event\":\"%s\"", event);
    if (fields != NULL) {
        va_list ap;
        fputc(',', stderr);
        va_start(ap, fields);
        vfprintf(stderr, fields, ap);
        va_end(ap);
    }
    fputs("}\n", stderr);
    fflush(stderr);
}

#endif /* POC_LOG_H */
