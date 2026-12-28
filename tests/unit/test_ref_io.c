/*
 * The reference applications' sensors, button and LED (app/ref_io.h): the
 * telemetry with its readings, a failed one, a missing one and the
 * longest; the button's count and its limit, across the clock's wrap; and
 * the simulated values, one by one.
 */
#include <string.h>

#include "ref_io.h"
#include "unity.h"

static ref_io_t io;
static ref_io_sim_t sim;
static ref_button_t button;
static char out[REF_TELEMETRY_MAX];

static int32_t value;
static bool works, down;

static bool read_value(void *ctx, int32_t *v)
{
    (void)ctx;
    *v = value;
    return works;
}

static bool read_button(void *ctx, bool *pressed)
{
    (void)ctx;
    *pressed = down;
    return works;
}

void setUp(void)
{
    memset(&io, 0, sizeof(io));
    memset(&button, 0, sizeof(button));
    value = 0;
    works = true;
    down = false;
}

void tearDown(void)
{
}

static bool failed;

static const char *telemetry(const ref_io_t *from, uint32_t seq)
{
    size_t len = ref_telemetry(from, seq, out, sizeof(out), &failed);

    TEST_ASSERT_EQUAL_size_t(strlen(out), len);
    return out;
}

static void test_without_sensors_the_telemetry_is_its_sequence_number(void)
{
    TEST_ASSERT_EQUAL_STRING("{\"seq\":0}", telemetry(NULL, 0));
    TEST_ASSERT_EQUAL_STRING("{\"seq\":4294967295}", telemetry(&io, UINT32_MAX));
    TEST_ASSERT_FALSE(failed);   /* a sensor the device hasn't */
}

static void test_a_reading_below_zero(void)
{
    io.temperature = read_value;
    value = -12345;
    TEST_ASSERT_EQUAL_STRING("{\"seq\":1,\"temp_mc\":-12345}", telemetry(&io, 1));
}

/* Never the last value, nor 0. */
static void test_a_failed_reading_is_null(void)
{
    io.temperature = read_value;
    io.supply = read_value;
    value = 21000;
    works = false;
    TEST_ASSERT_EQUAL_STRING("{\"seq\":2,\"temp_mc\":null,\"supply_mv\":null}", telemetry(&io, 2));
    TEST_ASSERT_TRUE(failed);
    works = true;
    (void)telemetry(&io, 3);
    TEST_ASSERT_FALSE(failed);
}

static void test_the_longest_telemetry_fits_and_one_that_does_not_is_none(void)
{
    size_t len;

    io.temperature = read_value;
    io.supply = read_value;
    value = INT32_MIN;
    len = strlen(telemetry(&io, UINT32_MAX));
    TEST_ASSERT_EQUAL_STRING("{\"seq\":4294967295,\"temp_mc\":-2147483648,\"supply_mv\":-2147483648}", out);
    for (size_t cap = 1; cap <= len; cap++) {
        TEST_ASSERT_EQUAL_size_t(0, ref_telemetry(&io, UINT32_MAX, out, cap, &failed));
    }
    TEST_ASSERT_EQUAL_size_t(len, ref_telemetry(&io, UINT32_MAX, out, len + 1U, &failed));
}

static bool look(bool pressed, bool enabled, uint32_t now_ms)
{
    down = pressed;
    return ref_button_look(&button, &io, enabled, true, now_ms);
}

static void test_a_press_is_told_once(void)
{
    io.button = read_button;
    TEST_ASSERT_FALSE(look(false, true, 0));
    TEST_ASSERT_TRUE(look(true, true, 10));
    TEST_ASSERT_EQUAL_UINT32(1, button.n);
    TEST_ASSERT_FALSE(look(true, true, 5000));   /* held down */
    TEST_ASSERT_FALSE(look(false, true, 5010));
    TEST_ASSERT_TRUE(look(true, true, 5020));
    TEST_ASSERT_EQUAL_UINT32(2, button.n);
}

/* 200 presses in 2 s, across the clock's wrap: an event at the first, and
 * one a second, the last with every press counted. */
static void test_a_bouncing_button_is_told_once_a_second(void)
{
    uint32_t now = UINT32_MAX - 500U;
    int told = 0;

    io.button = read_button;
    for (int i = 0; i < 400; i++, now += 5U) {
        told += look(i % 2 == 0, true, now) ? 1 : 0;
    }
    TEST_ASSERT_EQUAL_INT(2, told);
    TEST_ASSERT_TRUE(look(false, true, now));
    TEST_ASSERT_EQUAL_UINT32(200, button.n);
    TEST_ASSERT_FALSE(look(false, true, now + 5000U));
}

/* A capability (CFG-10): off, it neither tells nor counts. */
static void test_with_telemetry_off_a_press_is_nothing(void)
{
    io.button = read_button;
    TEST_ASSERT_FALSE(look(true, false, 0));
    TEST_ASSERT_FALSE(look(true, true, 10));   /* pressed before it was on */
    TEST_ASSERT_FALSE(look(false, true, 20));
    TEST_ASSERT_TRUE(look(true, true, 30));
    TEST_ASSERT_EQUAL_UINT32(1, button.n);
}

static void test_presses_while_offline_are_counted_and_told_after(void)
{
    io.button = read_button;
    down = true;
    TEST_ASSERT_FALSE(ref_button_look(&button, &io, true, false, 0));
    down = false;
    TEST_ASSERT_FALSE(ref_button_look(&button, &io, true, false, 50));
    TEST_ASSERT_TRUE(look(true, true, 100));
    TEST_ASSERT_EQUAL_UINT32(2, button.n);
}

static void test_a_button_that_cannot_be_read_is_as_it_was(void)
{
    TEST_ASSERT_FALSE(ref_button_look(&button, NULL, true, true, 0));
    TEST_ASSERT_FALSE(look(true, true, 0));   /* the device has none */
    io.button = read_button;
    TEST_ASSERT_TRUE(look(true, true, 0));
    works = false;
    TEST_ASSERT_FALSE(look(false, true, 2000));
    works = true;
    TEST_ASSERT_FALSE(look(true, true, 3000));   /* still the same press */
}

static void test_the_event(void)
{
    char small[8];

    size_t len = ref_button_event(3, out, sizeof(out));

    TEST_ASSERT_EQUAL_STRING("{\"button\":\"pressed\",\"n\":3}", out);
    TEST_ASSERT_EQUAL_size_t(strlen(out), len);
    TEST_ASSERT_NOT_EQUAL_size_t(0, ref_button_event(UINT32_MAX, out, REF_EVENT_MAX));
    TEST_ASSERT_EQUAL_size_t(0, ref_button_event(3, small, sizeof(small)));
}

static void test_the_simulated_values(void)
{
    int32_t v = 0;

    ref_io_sim(&io, &sim, 0, NULL);
    TEST_ASSERT_EQUAL_STRING("{\"seq\":0,\"temp_mc\":20000,\"supply_mv\":3300}", telemetry(&io, 0));
    TEST_ASSERT_EQUAL_STRING("{\"seq\":1,\"temp_mc\":20250,\"supply_mv\":3300}", telemetry(&io, 1));
    for (int i = 2; i <= 40; i++) {
        TEST_ASSERT_TRUE(io.temperature(io.ctx, &v));
        TEST_ASSERT_EQUAL_INT32(i <= 20 ? 20000 + 250 * i : 30000 - 250 * i, v);
    }
    TEST_ASSERT_EQUAL_INT32(20000, v);   /* and round again */
}

static void test_the_simulated_temperature_fails_when_asked_to(void)
{
    int32_t v = 0;

    ref_io_sim(&io, &sim, 3, NULL);
    TEST_ASSERT_TRUE(io.temperature(io.ctx, &v));
    TEST_ASSERT_TRUE(io.temperature(io.ctx, &v));
    TEST_ASSERT_FALSE(io.temperature(io.ctx, &v));
    TEST_ASSERT_TRUE(io.temperature(io.ctx, &v));
    TEST_ASSERT_EQUAL_INT32(20750, v);   /* the failed one had its turn */
}

static void test_the_simulated_button_is_pressed_at_every_tenth_reading(void)
{
    int told = 0;

    ref_io_sim(&io, &sim, 0, NULL);
    for (uint32_t i = 0; i < 30U; i++) {
        told += ref_button_look(&button, &io, true, true, i * 1000U) ? 1 : 0;
        (void)telemetry(&io, i);
        TEST_ASSERT_EQUAL_INT((int)(i / 10U), told);
    }
}

static int led_told;

static void on_led(bool on)
{
    led_told = on ? 1 : 0;
}

static void test_the_simulated_led_is_remembered_and_told(void)
{
    led_told = -1;
    ref_io_sim(&io, &sim, 0, on_led);
    TEST_ASSERT_TRUE(io.led(io.ctx, true));
    TEST_ASSERT_TRUE(sim.led);
    TEST_ASSERT_EQUAL_INT(1, led_told);
    ref_io_safe(&io);
    TEST_ASSERT_FALSE(sim.led);
    TEST_ASSERT_EQUAL_INT(0, led_told);
    led_told = 1;
    io.led = NULL;
    ref_io_safe(&io);   /* nothing to switch */
    ref_io_safe(NULL);
    TEST_ASSERT_EQUAL_INT(1, led_told);
    ref_io_sim(&io, &sim, 0, NULL);
    TEST_ASSERT_FALSE(sim.led);   /* off at each start */
    TEST_ASSERT_TRUE(io.led(io.ctx, true));
    TEST_ASSERT_EQUAL_INT(1, led_told);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_without_sensors_the_telemetry_is_its_sequence_number);
    RUN_TEST(test_a_reading_below_zero);
    RUN_TEST(test_a_failed_reading_is_null);
    RUN_TEST(test_the_longest_telemetry_fits_and_one_that_does_not_is_none);
    RUN_TEST(test_a_press_is_told_once);
    RUN_TEST(test_a_bouncing_button_is_told_once_a_second);
    RUN_TEST(test_with_telemetry_off_a_press_is_nothing);
    RUN_TEST(test_presses_while_offline_are_counted_and_told_after);
    RUN_TEST(test_a_button_that_cannot_be_read_is_as_it_was);
    RUN_TEST(test_the_event);
    RUN_TEST(test_the_simulated_values);
    RUN_TEST(test_the_simulated_temperature_fails_when_asked_to);
    RUN_TEST(test_the_simulated_button_is_pressed_at_every_tenth_reading);
    RUN_TEST(test_the_simulated_led_is_remembered_and_told);
    return UNITY_END();
}
