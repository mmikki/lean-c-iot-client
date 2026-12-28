/*
 * The reference applications' sensors, button and LED (api-design.md,
 * section 34): the table an implementation fills, the simulated one, and
 * the messages:
 * - d2c/{serial}/telemetry: {"seq":7,"temp_mc":21750,"supply_mv":3300}, in
 *   thousandths of a degree Celsius and in millivolts. A reading that
 *   fails is null, never an old value or 0; one the device hasn't is left
 *   out, so without a table the message is {"seq":7};
 * - d2c/{serial}/event: {"button":"pressed","n":3}, n counting the presses
 *   since the start.
 * The LED is a command (app/ref_commands.h). An example for a product's
 * own: the client knows nothing of it.
 */
#ifndef REF_IO_H
#define REF_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What the device has: NULL for what it hasn't. No call blocks, as they
 * run in the client's loop on Linux (EVT-6): a sensor that takes long is
 * read elsewhere, and the call gives its last value. */
typedef struct {
    bool (*temperature)(void *ctx, int32_t *mdeg_c);   /* false: no reading */
    bool (*supply)(void *ctx, int32_t *mv);
    bool (*button)(void *ctx, bool *pressed);
    bool (*led)(void *ctx, bool on);                   /* false: not set */
    void *ctx;
} ref_io_t;

/* The longest message: each number of ten digits, with its sign. */
#define REF_TELEMETRY_MAX 80U
#define REF_EVENT_MAX 40U

/* The telemetry message, with a reading taken now, in out: its length, or
 * 0 if it doesn't fit cap. io: NULL for none. *failed: whether a sensor
 * gave no reading, for the health report. */
size_t ref_telemetry(const ref_io_t *io, uint32_t seq, char *out, size_t cap, bool *failed);

/* The button's presses. At most one event each REF_BUTTON_MS, with the
 * latest count: a stuck or bouncing button can't flood the cloud. */
#define REF_BUTTON_MS 1000U

typedef struct {
    bool pressed;       /* as last seen */
    uint32_t n;         /* presses counted */
    uint32_t told;      /* the count in the last event */
    uint32_t told_ms;
} ref_button_t;

/* How often to look at it, at least. */
#define REF_BUTTON_POLL_MS 50U

/* Look at the button. enabled: whether the cloud has telemetry on (CFG-10);
 * presses aren't counted while it is off. can_send: connected, and the
 * registration, if any, stored (REG-8); presses are counted without it, and
 * told after. True when an event is due, with b->n; it counts as told then. */
bool ref_button_look(ref_button_t *b, const ref_io_t *io, bool enabled, bool can_send, uint32_t now_ms);

/* The outputs' safe state, the LED off: for a device the cloud holds or
 * refuses, which the application takes by itself (cloud-guide.md,
 * sections 3 and 7). */
void ref_io_safe(const ref_io_t *io);

/* The event message for press n, as ref_telemetry(). */
size_t ref_button_event(uint32_t n, char *out, size_t cap);

/* --- Simulated, for the tests ------------------------------------------------------- */

/* Its values follow the number of temperature readings taken, not the
 * clock, so that a test knows each one:
 * - the temperature goes from 20.000 degrees up to 25.000 and back, by
 *   0.250 a reading, and fails at every fail_every-th (0: never);
 * - the supply is 3,300 mV;
 * - the button is down from every tenth reading until the next one;
 * - the LED is remembered, and on_led told. */
typedef struct {
    uint32_t readings;
    uint32_t fail_every;
    bool led;
    void (*on_led)(bool on);   /* or NULL */
} ref_io_sim_t;

/* Fill io with the simulated ones; sim stays the caller's, and is kept. */
void ref_io_sim(ref_io_t *io, ref_io_sim_t *sim, uint32_t fail_every, void (*on_led)(bool on));

#endif /* REF_IO_H */
