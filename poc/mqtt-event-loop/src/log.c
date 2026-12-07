#include "log.h"

#include <stdarg.h>
#include <stdio.h>

void log_event(const char *event, const char *fields, ...)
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

const char *log_json_string(char *out, size_t out_size, const char *text, size_t len)
{
    size_t o = 0;

    out[o++] = '"';
    for (size_t i = 0; i < len && o + 8 < out_size; i++) {
        unsigned char c = (unsigned char) text[i];
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = (char) c;
        } else if (c < 0x20 || c >= 0x7f) {
            o += (size_t) snprintf(&out[o], out_size - o, "\\u%04x", c);
        } else {
            out[o++] = (char) c;
        }
    }
    out[o++] = '"';
    out[o] = '\0';
    return out;
}

static void coremqtt(const char *level, const char *format, va_list ap)
{
    char text[256], json[sizeof(text) * 2];
    int n = vsnprintf(text, sizeof(text), format, ap);

    if (n < 0) {
        return;
    }
    if ((size_t) n >= sizeof(text)) {
        n = (int) sizeof(text) - 1;
    }
    log_event(level, "\"message\":%s", log_json_string(json, sizeof(json), text, (size_t) n));
}

void log_coremqtt_error(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    coremqtt("coremqtt.error", format, ap);
    va_end(ap);
}

void log_coremqtt_warn(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    coremqtt("coremqtt.warn", format, ap);
    va_end(ap);
}
