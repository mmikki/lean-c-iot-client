/*
 * The connect step (src/core/mqtt_conn.c, D-14) under libFuzzer (SEC-1):
 * what a server sends after CONNECT, with MQTT 5. The first byte's bits
 * choose the session and the will; the rest is the server's. Beyond the
 * sanitizers, it checks that the client ends as coreMQTT's own
 * MQTT_Connect() does with the same bytes (tests/unit/connack_same.c).
 * Seeds: seeds_connack.py.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "connack_same.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void check(const char *differs)
{
    if (differs != NULL) {
        fprintf(stderr, "fuzz_connack.c: %s differs from MQTT_Connect()'s\n", differs);
        __builtin_trap();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0U || size > 1024U) {
        return 0;
    }
    check(connack_same_init((data[0] & 1U) != 0U, (data[0] & 1U) != 0U ? 0U : 3600U, (data[0] & 2U) != 0U));
    check(connack_same(&data[1], size - 1U));
    check(connack_same(&data[1], size - 1U));   /* again, after a connection */
    return 0;
}
