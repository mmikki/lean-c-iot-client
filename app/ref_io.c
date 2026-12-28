/*
 * The reference applications' readings and button, as messages:
 * ref_io.h. Whole numbers only, and no allocation.
 */
#include "ref_io.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Add to out at *len; false once it doesn't fit. */
static bool add(char *out, size_t cap, size_t *len, const char *format, ...)
{
    va_list ap;
    int n;

    va_start(ap, format);
    n = vsnprintf(&out[*len], cap - *len, format, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *len) {
        return false;
    }
    *len += (size_t)n;
    return true;
}

static bool add_reading(char *out, size_t cap, size_t *len, const char *key, bool (*read)(void *, int32_t *),
                        void *ctx, bool *failed)
{
    int32_t v = 0;

    if (read == NULL) {
        return true;   /* the device hasn't it */
    }
    if (!read(ctx, &v)) {
        *failed = true;
        return add(out, cap, len, ",\"%s\":null", key);
    }
    return add(out, cap, len, ",\"%s\":%" PRId32, key, v);
}

size_t ref_telemetry(const ref_io_t *io, uint32_t seq, char *out, size_t cap, bool *failed)
{
    size_t len = 0;

    *failed = false;
    if (add(out, cap, &len, "{\"seq\":%" PRIu32, seq) &&
        (io == NULL || (add_reading(out, cap, &len, "temp_mc", io->temperature, io->ctx, failed) &&
                        add_reading(out, cap, &len, "supply_mv", io->supply, io->ctx, failed))) &&
        add(out, cap, &len, "}")) {
        return len;
    }
    return 0;
}

bool ref_button_look(ref_button_t *b, const ref_io_t *io, bool enabled, bool can_send, uint32_t now_ms)
{
    bool pressed = false;

    if (io == NULL || io->button == NULL || !io->button(io->ctx, &pressed)) {
        return false;   /* not known now: as it was */
    }
    if (pressed && !b->pressed && enabled) {
        b->n++;
    }
    b->pressed = pressed;
    if (!enabled || !can_send || b->n == b->told || (b->told != 0U && now_ms - b->told_ms < REF_BUTTON_MS)) {
        return false;
    }
    b->told = b->n;
    b->told_ms = now_ms;
    return true;
}

void ref_io_safe(const ref_io_t *io)
{
    if (io != NULL && io->led != NULL) {
        (void)io->led(io->ctx, false);
    }
}

size_t ref_button_event(uint32_t n, char *out, size_t cap)
{
    size_t len = 0;

    return add(out, cap, &len, "{\"button\":\"pressed\",\"n\":%" PRIu32 "}", n) ? len : 0U;
}

/* --- Simulated -------------------------------------------------------------------------- */

#define SIM_LOW_MC 20000
#define SIM_STEP_MC 250
#define SIM_STEPS 20U   /* up to 25.000 degrees */

static bool sim_temperature(void *ctx, int32_t *mdeg_c)
{
    ref_io_sim_t *s = ctx;
    uint32_t at = s->readings % (2U * SIM_STEPS);

    s->readings++;
    if (s->fail_every != 0U && s->readings % s->fail_every == 0U) {
        return false;
    }
    *mdeg_c = SIM_LOW_MC + SIM_STEP_MC * (int32_t)(at <= SIM_STEPS ? at : 2U * SIM_STEPS - at);
    return true;
}

static bool sim_supply(void *ctx, int32_t *mv)
{
    (void)ctx;
    *mv = 3300;
    return true;
}

static bool sim_button(void *ctx, bool *pressed)
{
    const ref_io_sim_t *s = ctx;

    *pressed = s->readings != 0U && s->readings % 10U == 0U;
    return true;
}

static bool sim_led(void *ctx, bool on)
{
    ref_io_sim_t *s = ctx;

    s->led = on;
    if (s->on_led != NULL) {
        s->on_led(on);
    }
    return true;
}

void ref_io_sim(ref_io_t *io, ref_io_sim_t *sim, uint32_t fail_every, void (*on_led)(bool on))
{
    memset(sim, 0, sizeof(*sim));
    sim->fail_every = fail_every;
    sim->on_led = on_led;
    io->temperature = sim_temperature;
    io->supply = sim_supply;
    io->button = sim_button;
    io->led = sim_led;
    io->ctx = sim;
}
