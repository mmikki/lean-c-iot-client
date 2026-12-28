/*
 * What the health report reads (SEC-1), under libFuzzer. The first byte
 * says which:
 *
 *   even: what a modem says, for the example driver (app/ref_modem.h), in
 *         lines. A line that begins with the byte 1 is time: the next byte
 *         times 10 s, in which the driver sends its commands. One that is
 *         the byte 2, the modem's port has gone; the byte 3, the client has
 *         sent something.
 *   odd:  the content of the domain `health`, which the cloud sets
 *         (iotc/iotc_health_recon.h).
 *
 * Beyond the sanitizers, it checks what the module promises: whatever the
 * modem said, a report is JSON within its size, with no cell in it
 * (HLT-7, HLT-9), and an interval taken from the cloud is within its
 * limits. Seeds: seeds_health.py.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "iotc/iotc_health_recon.h"
#include "iotc/iotc_json.h"
#include "played_client.h"
#include "recon_cbor.h"
#include "ref_modem.h"
#include "unity.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* The played client is the unit tests', and Unity asks for these. */
void setUp(void) {}
void tearDown(void) {}

static void fail(int line)
{
    fprintf(stderr, "fuzz_health.c:%d: a promise broken\n", line);
    __builtin_trap();
}
#define check(ok) ((ok) ? (void)0 : fail(__LINE__))

static void report_ok(void)
{
    const size_t len = strlen(last_report);
    iotc_json_t j;

    check(len > 0U && len <= IOTC_HEALTH_PAYLOAD_MAX);
    check(iotc_json_parse(&j, last_report, len) == IOTC_OK);
    check(strstr(last_report, "cell\"") == NULL);
}

/* The driver sends what it has to; the answers are in the input. */
static void time_goes(ref_modem_t *d, uint32_t *now_s, uint32_t s)
{
    unsigned int sent = 0;

    *now_s += s;
    played_run_s(s);
    while (ref_modem_command(d, *now_s) != NULL) {
        sent++;
        check(sent <= 1U);      /* one at a time: the next waits for the answer */
    }
}

static void modem(const uint8_t *p, size_t len)
{
    static iotc_health_modem_t part;
    ref_modem_t d;
    uint32_t now_s = 0;

    played_start();
    played_answers = true;
    check(iotc_health_modem_init(&part, &health) == IOTC_OK);
    ref_modem_start(&d, &part, now_s);
    while (len > 0U) {
        const uint8_t *end = memchr(p, '\n', len);
        const size_t n = end != NULL ? (size_t)(end - p) : len;

        if (n >= 2U && p[0] == 1U) {
            time_goes(&d, &now_s, 10U * p[1]);
        } else if (n == 1U && p[0] == 2U) {
            ref_modem_gone(&d);
        } else if (n == 1U && p[0] == 3U) {
            ref_modem_radio_on(&d, now_s);
        } else {
            char line[256];     /* as ref_tty.c's, or longer */
            const size_t kept = n < sizeof(line) ? n : sizeof(line) - 1U;

            memcpy(line, p, kept);
            line[kept] = '\0';
            ref_modem_line(&d, line);
        }
        p += n;
        len -= n;
        if (len > 0U) {
            p++;
            len--;
        }
    }
    played_answers = false;
    played_report();
    report_ok();
}

static void interval(const uint8_t *p, size_t len)
{
    iotc_recon_domain_t domain;

    if (len > RECON_DOMAIN_BYTES || !recon_cbor_check(p, len)) {
        return;                 /* the device has refused it before (fuzz_recon.c) */
    }
    played_start();
    domain = iotc_health_recon_domain(&health);
    if (domain.valid(domain.ctx, 1, p, len)) {
        domain.apply(domain.ctx, p, len);
    }
    check(health.interval_s >= IOTC_HEALTH_INTERVAL_MIN_S && health.interval_s <= IOTC_HEALTH_INTERVAL_MAX_S);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0U) {
        return 0;
    }
    if (data[0] % 2U == 0U) {
        modem(data + 1, size - 1U);
    } else {
        interval(data + 1, size - 1U);
    }
    return 0;
}
