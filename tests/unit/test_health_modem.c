/* The health report's connection and modem (HLT-6, HLT-9; api-design.md,
 * section 49): what each call of a modem's driver does to the counts, the
 * times and the last loss, and what is left out when there is no room. The
 * client is played (played_client.h). Each report goes to a file, which
 * check_health_reports.py checks against the schema. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotc/iotc_health_modem.h"
#include "iotc_pal.h"
#include "played_client.h"
#include "unity.h"

static iotc_health_modem_t modem;
static iotc_health_modem_state_t now;
static FILE *reports_file;

static void start(void)
{
    played_start();
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_modem_init(&modem, &health));
    memset(&now, 0, sizeof(now));
}

void setUp(void) { start(); }
void tearDown(void) {}

/* A report, now or when its time comes, which arrives. In the file it is
 * without the filler, which the contract doesn't know. */
static const char *report(void)
{
    const char *from;
    const char *to;

    played_report();
    from = strstr(last_report, ",\"platform\":{\"x\":");
    to = from != NULL ? strchr(from, '}') + 1 : last_report;
    (void)fprintf(reports_file, "%.*s%s\n", from != NULL ? (int)(from - last_report) : 0, last_report, to);
    played_answer(true);
    return last_report;
}

static void says(const char *part)
{
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last_report, part), last_report);
}

static void doesnt_say(const char *part)
{
    TEST_ASSERT_NULL_MESSAGE(strstr(last_report, part), last_report);
}

/* The state changes, and the loop sees it at once. */
static void state(bool registered, bool data)
{
    now.registered = registered;
    now.data = data;
    iotc_health_modem_state(&modem, &now);
    played_step();
}

/* On 4G for a minute, with a report behind it. */
static void connect(void)
{
    now.tech = IOTC_HEALTH_TECH_LTE_M;
    state(true, false);
    state(true, true);
    played_run_s(60);
    (void)report();
}

static iotc_health_signal_t levels(int16_t rsrp, int16_t sinr)
{
    const iotc_health_signal_t s = { rsrp, IOTC_HEALTH_UNKNOWN, sinr, IOTC_HEALTH_UNKNOWN, 0, -1, -1 };

    return s;
}

static void signal_is(int16_t rsrp, int16_t sinr)
{
    const iotc_health_signal_t s = levels(rsrp, sinr);

    iotc_health_modem_signal(&modem, &s);
}

/* --- The connection (49.4) ------------------------------------------------------ */

static void test_without_a_word_there_is_neither_part(void)
{
    (void)report();
    doesnt_say("\"link\"");
    doesnt_say("\"cellular\"");
}

static void test_ethernet_that_comes_and_goes(void)
{
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, false);
    played_run_s(100);                          /* the wait for the first isn't a loss */
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, true);
    TEST_ASSERT_EQUAL_UINT(1, wakes);
    played_step();
    (void)report();
    says("\"link\":{\"type\":\"ethernet\",\"downs\":0,\"down_s\":0}");

    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, false);
    TEST_ASSERT_EQUAL_UINT(2, wakes);
    played_step();
    played_run_s(50);
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, false);    /* the same again */
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, true);
    played_step();
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, false);
    played_step();
    played_run_s(7);
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, true);
    TEST_ASSERT_EQUAL_UINT(5, wakes);
    played_step();
    (void)report();
    says("\"link\":{\"type\":\"ethernet\",\"downs\":2,\"down_s\":57}");
}

static void test_an_outage_that_goes_on_is_in_the_report(void)
{
    uint32_t down_s;

    iotc_health_link(&health, IOTC_HEALTH_LINK_WIFI, true);
    (void)report();
    iotc_health_link(&health, IOTC_HEALTH_LINK_WIFI, false);
    played_step();
    down_s = health.uptime_s;
    (void)report();
    TEST_ASSERT_EQUAL_UINT32(health.uptime_s - down_s, strtoul(strstr(last_report, "\"down_s\":") + 9, NULL, 10));
    says("\"type\":\"wifi\",\"downs\":1");
}

/* Lost and back, and lost, back and lost again, between two steps. */
static void test_changes_faster_than_the_loop_are_counted(void)
{
    iotc_health_link(&health, IOTC_HEALTH_LINK_OTHER, true);
    played_step();
    iotc_health_link(&health, IOTC_HEALTH_LINK_OTHER, false);
    iotc_health_link(&health, IOTC_HEALTH_LINK_OTHER, true);
    played_run_s(10);
    iotc_health_link(&health, IOTC_HEALTH_LINK_OTHER, false);
    iotc_health_link(&health, IOTC_HEALTH_LINK_OTHER, true);
    iotc_health_link(&health, IOTC_HEALTH_LINK_OTHER, false);
    played_step();
    played_run_s(5);
    iotc_health_link(&health, IOTC_HEALTH_LINK_OTHER, true);
    played_step();
    (void)report();
    says("\"link\":{\"type\":\"other\",\"downs\":3,\"down_s\":5}");
}

static void test_the_segments_are_told_if_known(void)
{
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, true);
    segments_known = true;
    segments_sent = 31200;
    segments_resent = 12;
    (void)report();
    says("\"down_s\":0,\"segments\":31200,\"resent\":12}");
}

static void test_the_modem_as_the_only_connection_is_the_link(void)
{
    connect();
    says("\"link\":{\"type\":\"cellular\",\"downs\":0,\"down_s\":0}");
    state(false, true);
    played_run_s(30);
    state(true, true);
    (void)report();
    says("\"link\":{\"type\":\"cellular\",\"downs\":1,\"down_s\":30}");
}

static void test_a_modem_in_reserve_isnt_the_link(void)
{
    connect();
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, true);     /* no switch: only now somebody says it */
    state(false, false);
    (void)report();
    says("\"link\":{\"type\":\"ethernet\",\"downs\":0,\"down_s\":0}");
    says("\"registrations_lost\":1");
    says("\"last_loss\":{\"layer\":\"network\"");
    doesnt_say("\"switches\"");
    state(true, true);
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, false);
    played_step();
    played_run_s(20);
    iotc_health_link(&health, IOTC_HEALTH_LINK_CELLULAR, true);
    played_step();
    (void)report();
    says("\"link\":{\"type\":\"cellular\",\"downs\":1,\"down_s\":20,\"switches\":1}");
}

/* --- What the modem is now (49.5) ------------------------------------------------- */

static void test_what_is_known_is_told(void)
{
    const iotc_health_signal_t s = { -84, -17, -2, -60, 20, 3, 1 };

    now.roaming = true;
    now.address = IOTC_HEALTH_ADDRESS_PRIVATE;
    memcpy(now.operator_code, "24405", 6);
    connect();
    iotc_health_modem_signal(&modem, &s);
    iotc_health_modem_data(&modem, 5000, 7000);
    iotc_health_modem_data(&modem, 6999, 9500);
    (void)report();
    says("\"cellular\":{\"tech\":\"lte_m\",\"operator\":\"24405\",\"roaming\":true,\"band\":20,\"rsrp_dbm\":-84,\"rsrq_db\":-17,"
         "\"sinr_db\":-2,\"rssi_dbm\":-60,\"ber_class\":3,\"repeat_level\":1,\"sinr_min_db\":-2,\"registrations_lost\":0,"
         "\"pdp_drops\":0,\"pdp_failures\":0,\"pdp_address\":\"private\",\"cell_changes\":0,\"modem_resets\":0,"
         "\"tx_kb\":1,\"rx_kb\":2,\"tech_s\":{\"lte_m\":");
    doesnt_say("last_loss");
}

static void test_nonsense_isnt_told(void)
{
    static const char *const bad[] = { "2440", "2440512", "24a05", "" };
    const iotc_health_signal_t s = { -201, 101, INT16_MAX, INT16_MIN, 1025, 8, 4 };
    const int no_such = 7;                      /* of any of the enums */
    iotc_health_link_t link;

    TEST_ASSERT_EQUAL_size_t(sizeof(no_such), sizeof(link));
    memcpy(&link, &no_such, sizeof(link));
    connect();
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        memset(now.operator_code, 0, sizeof(now.operator_code));
        memcpy(now.operator_code, bad[i], strlen(bad[i]));
        now.address = IOTC_HEALTH_ADDRESS_UNKNOWN;
        now.tech = IOTC_HEALTH_TECH_UNKNOWN;
        if (i == 0U) {
            memcpy(&now.address, &no_such, sizeof(now.address));
            memcpy(&now.tech, &no_such, sizeof(now.tech));
        }
        state(true, true);
        iotc_health_modem_signal(&modem, &s);
        (void)report();
        says("\"cellular\":{\"roaming\":false,\"registrations_lost\":0,");
        doesnt_say("pdp_address");
    }
    iotc_health_link(&health, link, true);
    (void)report();
    says("\"link\":{\"type\":\"other\"");
}

static void test_the_names_of_everything(void)
{
    static const char *const techs[] = { "gsm", "lte_m", "nb_iot", "lte", "umts", "nr" };
    static const char *const addresses[] = { "public", "private", "ipv6" };
    char want[64];

    connect();
    for (size_t i = 0; i < 6U; i++) {
        now.tech = (iotc_health_tech_t)(i + 1U);
        now.address = (iotc_health_address_t)(i % 3U + 1U);
        state(true, true);
        (void)report();
        (void)snprintf(want, sizeof(want), "\"tech\":\"%s\"", techs[i]);
        says(want);
        (void)snprintf(want, sizeof(want), "\"pdp_address\":\"%s\"", addresses[i % 3U]);
        says(want);
    }
}

static void test_the_time_with_each_technology(void)
{
    connect();                                  /* 120 s: a minute, and the report's */
    played_run_s(40);
    now.tech = IOTC_HEALTH_TECH_GSM;
    state(true, true);
    TEST_ASSERT_TRUE(wakes >= 2U);
    played_run_s(500);
    state(false, true);                         /* nobody's time */
    played_run_s(70);
    now.tech = IOTC_HEALTH_TECH_LTE_M;
    state(true, true);
    TEST_ASSERT_EQUAL_UINT32(500, modem.tech_s[IOTC_HEALTH_TECH_GSM]);
    played_run_s(5);
    TEST_ASSERT_EQUAL_UINT32(health.uptime_s - 570U, modem.tech_s[IOTC_HEALTH_TECH_LTE_M]);
    (void)report();
    says("\"tech_s\":{\"gsm\":500,\"lte_m\":");
    says("\"registrations_lost\":1");
}

/* The cell's number tells where the device is: compared, never told. */
static void test_cells_are_counted_and_never_told(void)
{
    static const uint32_t cells[] = { 0, 19088743, 19088743, 0, 19088743, 0, 27088744, 19088743 };

    connect();
    for (size_t i = 0; i < sizeof(cells) / sizeof(cells[0]); i++) {
        now.cell = cells[i];
        state(true, true);
        (void)report();
        doesnt_say("19088743");
        doesnt_say("27088744");
        doesnt_say("1234567\"");                /* nor in hexadecimal */
    }
    says("\"cell_changes\":2");
}

/* --- The levels, once each (49.5) ----------------------------------------------------- */

static void test_old_levels_arent_told_again(void)
{
    connect();
    signal_is(-90, 7);
    (void)report();
    says("\"rsrp_dbm\":-90,\"sinr_db\":7,\"sinr_min_db\":7");
    (void)report();
    doesnt_say("rsrp_dbm");
    doesnt_say("sinr");
    signal_is(-91, 3);
    signal_is(-92, 5);
    (void)report();
    says("\"rsrp_dbm\":-92,\"sinr_db\":5,\"sinr_min_db\":3");
}

static void test_levels_of_a_report_that_didnt_arrive_come_again(void)
{
    connect();
    signal_is(-90, -4);
    played_report();
    played_answer(false);
    (void)report();
    says("\"rsrp_dbm\":-90,\"sinr_db\":-4,\"sinr_min_db\":-4");
    (void)report();
    doesnt_say("rsrp_dbm");

    signal_is(-95, 9);                          /* and what comes while one is on its way isn't lost */
    played_report();
    signal_is(-97, 11);
    played_answer(true);
    (void)report();
    says("\"rsrp_dbm\":-97,\"sinr_db\":11,\"sinr_min_db\":11");
}

static void test_without_a_network_there_are_no_levels(void)
{
    connect();
    signal_is(-90, 7);
    iotc_health_modem_signal(&modem, NULL);
    (void)report();
    doesnt_say("rsrp_dbm");
    says("\"sinr_min_db\":7");
    signal_is(-90, IOTC_HEALTH_UNKNOWN);
    (void)report();
    says("\"rsrp_dbm\":-90,\"registrations_lost\"");
}

/* --- Losses, in any order (49.5) ---------------------------------------------------------- */

static void outage_ends(uint32_t s)
{
    played_run_s(s);
    state(true, true);
    (void)report();
}

static void test_the_operator_ends_the_data_connection(void)
{
    static const char *const want[] = {
        "\"last_loss\":{\"layer\":\"pdp\",\"cause\":36,\"lasted_s\":",
        "\"last_loss\":{\"layer\":\"pdp\",\"cause\":36,\"lasted_s\":",
        "\"last_loss\":{\"layer\":\"pdp\",\"lasted_s\":" };

    for (unsigned int when = 0; when < 3U; when++) {    /* the cause with it, later, never */
        start();
        connect();
        signal_is(-86, -5);
        now.cause = when == 0U ? 36 : 0;
        state(true, false);
        played_run_s(3);
        if (when == 1U) {
            now.cause = 36;
            state(true, false);
        }
        state(true, false);                     /* and the same again counts no more */
        now.cause = 0;
        outage_ends(187);
        says(want[when]);
        says("\"down_s\":190,\"rsrp_dbm\":-86,\"sinr_db\":-5}");
        says("\"registrations_lost\":0,\"pdp_drops\":1,\"pdp_failures\":0");
        if (when == 2U) {
            doesnt_say("pdp_causes");
        } else {
            says("\"pdp_causes\":{\"36\":1}");
        }
    }
}

static void test_the_time_a_connection_lasted(void)
{
    now.tech = IOTC_HEALTH_TECH_LTE_M;
    state(true, true);
    played_answers = true;
    for (unsigned int day = 0; day < 3U; day++) {
        played_run_s(86400);
        state(true, false);
        played_run_s(5);
        TEST_ASSERT_EQUAL_UINT32(86400, modem.loss.lasted_s);
        state(true, true);
        TEST_ASSERT_EQUAL_UINT32(5, modem.loss.down_s);
    }
    played_answers = false;
    (void)report();
    says("\"lasted_s\":86400,\"down_s\":5");
}

/* No coverage: the registration, the data connection and the signal go, in
 * each order, or the data connection stays. */
static void test_the_lowest_layer_that_failed(void)
{
    for (unsigned int order = 0; order < 4U; order++) {
        start();
        connect();
        if (order == 0U) {
            now.cause = 36;
            state(true, false);
            now.cause = 0;
            state(false, false);
            iotc_health_modem_signal(&modem, NULL);
        } else if (order == 1U) {
            state(false, true);
            state(false, false);
            iotc_health_modem_signal(&modem, NULL);
        } else if (order == 2U) {
            iotc_health_modem_signal(&modem, NULL);
            state(false, false);
        } else {
            state(false, true);
            iotc_health_modem_signal(&modem, NULL);
        }
        outage_ends(20);
        says("\"last_loss\":{\"layer\":\"radio\",\"lasted_s\":");   /* and 36 was the data connection's, not the radio's */
        says("\"down_s\":20");
        says("\"registrations_lost\":1");
        says(order == 3U ? "\"pdp_drops\":0" : "\"pdp_drops\":1");
        says("\"downs\":1");
        state(true, false);                     /* the next is told by itself */
        outage_ends(1);
        says("\"last_loss\":{\"layer\":\"pdp\",\"lasted_s\":");
        state(false, true);                     /* and that there was no network is over */
        outage_ends(1);
        says("\"last_loss\":{\"layer\":\"network\",\"lasted_s\":");
    }
}

/* Why the data connection ended, told when the registration is lost too:
 * counted, but not the loss's cause, as the network's 36 is another thing. */
static void test_a_late_cause_of_a_higher_layer(void)
{
    connect();
    state(true, false);
    state(false, false);
    now.cause = 36;
    state(false, false);
    now.cause = 0;
    outage_ends(5);
    says("\"last_loss\":{\"layer\":\"network\",\"lasted_s\":");
    says("\"pdp_causes\":{\"36\":1}");
}

static void test_the_network_refuses(void)
{
    connect();
    state(true, false);                         /* detached: the data connection first */
    state(false, false);
    iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_NETWORK, 15);
    iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_NETWORK, 15);
    iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_NETWORK, 7);
    iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_NETWORK, 0);    /* the maker's own */
    outage_ends(60);
    says("\"rejects\":{\"15\":2,\"7\":1}");
    says("\"last_loss\":{\"layer\":\"network\",\"cause\":15,");
    doesnt_say("pdp_causes");
}

/* Its cause is why it can't open, not why the last one ended. */
static void test_a_data_connection_that_cant_open(void)
{
    connect();
    state(true, false);
    iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_PDP, 26);
    iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_PDP, 255);
    iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_PDP, 0);
    outage_ends(60);
    says("\"pdp_drops\":1,\"pdp_failures\":3");
    says("\"pdp_causes\":{\"26\":1,\"255\":1}");
    says("\"last_loss\":{\"layer\":\"pdp\",\"lasted_s\":");
}

static void test_eight_different_causes(void)
{
    connect();
    for (unsigned int round = 0; round < 2U; round++) {
        for (uint8_t cause = 1; cause <= 9U; cause++) {
            iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_PDP, cause);
        }
    }
    (void)report();
    says("\"pdp_failures\":18");
    says("\"pdp_causes\":{\"1\":2,\"2\":2,\"3\":2,\"4\":2,\"5\":2,\"6\":2,\"7\":2,\"8\":2}");
}

static void test_what_the_device_ended_itself_is_no_loss(void)
{
    connect();
    now.asked = true;
    state(false, false);
    played_run_s(600);
    now.asked = false;
    state(false, false);
    state(true, false);
    state(true, true);
    (void)report();
    says("\"downs\":0,\"down_s\":0");
    says("\"registrations_lost\":0,\"pdp_drops\":0");
    doesnt_say("last_loss");
    played_run_s(100 - health.uptime_s % 100U);
    state(true, false);                         /* and the next one's time began at its return */
    TEST_ASSERT_TRUE(modem.loss.lasted_s < 4000U);
}

static void test_a_modem_that_crashed_is_the_lowest_of_all(void)
{
    connect();
    iotc_health_modem_restarted(&modem);
    played_step();
    state(false, false);                        /* looking for the network, as after any start */
    iotc_health_modem_signal(&modem, NULL);
    state(true, false);
    outage_ends(44);
    says("\"registrations_lost\":0,\"pdp_drops\":0,\"pdp_failures\":0,\"cell_changes\":0,\"modem_resets\":1");
    says("\"last_loss\":{\"layer\":\"modem\",\"lasted_s\":");
    says("\"down_s\":44");
    says("\"downs\":1,\"down_s\":44");
}

/* The device makes the modem start anew, to end an outage. */
static void test_a_restart_that_cures_isnt_the_cause(void)
{
    connect();
    signal_is(-90, 7);
    now.cause = 36;
    state(true, false);
    now.cause = 0;
    played_run_s(100);
    iotc_health_modem_restarted(&modem);
    played_step();
    state(false, false);
    outage_ends(20);
    says("\"modem_resets\":1");
    says("\"registrations_lost\":0,\"pdp_drops\":1");
    says("\"last_loss\":{\"layer\":\"pdp\",\"cause\":36,");
    says("\"down_s\":120");
    TEST_ASSERT_TRUE(strstr(last_report, "rsrp_dbm") > strstr(last_report, "last_loss"));   /* the levels were before it */
}

static void test_an_outage_that_goes_on_has_no_end_yet(void)
{
    iotc_health_link(&health, IOTC_HEALTH_LINK_ETHERNET, true);     /* so a report can go */
    connect();
    state(true, false);
    (void)report();
    says("\"last_loss\":{\"layer\":\"pdp\",\"lasted_s\":");
    doesnt_say("\"down_s\":0}}");
    TEST_ASSERT_NULL(strstr(strstr(last_report, "\"last_loss\""), "down_s"));
}

static void test_a_loss_and_return_between_two_steps(void)
{
    connect();
    now.registered = false;
    iotc_health_modem_state(&modem, &now);
    now.registered = true;
    iotc_health_modem_state(&modem, &now);
    played_run_s(30);
    now.data = false;
    iotc_health_modem_state(&modem, &now);
    now.data = true;
    iotc_health_modem_state(&modem, &now);
    now.data = false;
    iotc_health_modem_state(&modem, &now);
    played_step();
    TEST_ASSERT_EQUAL_UINT32(0, modem.loss.lasted_s);
    outage_ends(9);
    says("\"registrations_lost\":1,\"pdp_drops\":2");
    says("\"lasted_s\":0,\"down_s\":9");
    says("\"downs\":3,\"down_s\":9");

    state(true, false);                         /* and back and lost again, during an outage */
    played_run_s(40);
    now.data = true;
    iotc_health_modem_state(&modem, &now);
    now.data = false;
    iotc_health_modem_state(&modem, &now);
    played_step();
    outage_ends(3);
    says("\"lasted_s\":0,\"down_s\":3");
    says("\"downs\":5");
}

/* --- Bytes (49.5) --------------------------------------------------------------------------- */

static void test_bytes_over_a_modems_restart(void)
{
    iotc_health_modem_data(&modem, 1000000, 50);    /* where the count begins */
    iotc_health_modem_data(&modem, 1000999, 50);
    connect();
    says("\"tx_kb\":0,\"rx_kb\":0");
    iotc_health_modem_data(&modem, 1001500, 1049);
    iotc_health_modem_data(&modem, 500, 1050);      /* a smaller one: it began again */
    (void)report();
    says("\"tx_kb\":2,\"rx_kb\":1");
    iotc_health_modem_restarted(&modem);
    iotc_health_modem_data(&modem, 700, UINT32_MAX);    /* more than before, but from 0 */
    (void)report();
    says("\"tx_kb\":2,\"rx_kb\":4294968");
}

/* --- When there is no room (49.7) --------------------------------------------------------------- */

static size_t filler;

static iotc_status_t write_filler(iotc_json_writer_t *w)
{
    static char text[IOTC_HEALTH_PAYLOAD_MAX];

    memset(text, 'x', filler);
    text[filler] = '\0';
    iotc_json_str(w, "x", text);
    return IOTC_OK;
}

static void a_bad_year(void)
{
    static const uint8_t rejects[] = { 7, 11, 13, 15, 17, 19, 22 };
    static const uint8_t causes[] = { 26, 27, 33, 36, 38, 39 };

    now.address = IOTC_HEALTH_ADDRESS_PRIVATE;
    memcpy(now.operator_code, "310410", 7);
    connect();
    signal_is(-124, -12);
    state(false, false);
    for (size_t i = 0; i < sizeof(rejects); i++) {
        iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_NETWORK, rejects[i]);
        modem.rejects.n[i] = 211;
    }
    for (size_t i = 0; i < sizeof(causes); i++) {
        iotc_health_modem_refused(&modem, IOTC_HEALTH_LAYER_PDP, causes[i]);
        modem.pdp_causes.n[i] = 365;
    }
    outage_ends(1900);
    signal_is(-124, -12);
}

/* Each size of what comes before, over every edge: always a valid report,
 * the modem's basics as long as they fit, and its groups given up from the
 * last, each only if it doesn't fit. */
static void test_the_groups_are_given_up_one_by_one(void)
{
    static const char *const groups[] = { "last_loss", "rejects", "pdp_causes", "tech_s" };
    bool seen[1U << 4U] = { false };
    size_t longest = 0;
    unsigned int without = 0;

    a_bad_year();
    platform_part = write_filler;
    for (filler = 200; filler < 900U; filler++) {
        const char *part;
        unsigned int told = 0;

        left_out[0] = '\0';
        played_step();
        signal_is(-124, -12);
        (void)report();
        TEST_ASSERT_EQUAL_CHAR('}', last_report[strlen(last_report) - 1U]);
        longest = strlen(last_report) > longest ? strlen(last_report) : longest;
        part = strstr(last_report, "\"cellular\":{");
        if (part == NULL) {
            TEST_ASSERT_NOT_NULL(strstr(left_out, "cellular "));
            without++;
            continue;
        }
        TEST_ASSERT_EQUAL_UINT(0, without);
        for (unsigned int i = 0; i < 4U; i++) {
            const bool is = strstr(part, groups[i]) != NULL;

            TEST_ASSERT_EQUAL(!is, strstr(left_out, groups[i]) != NULL);
            told |= is ? 1U << i : 0U;
        }
        seen[told] = true;
    }
    TEST_ASSERT_EQUAL_size_t(IOTC_HEALTH_PAYLOAD_MAX, longest);
    TEST_ASSERT_TRUE(without > 0U);
    TEST_ASSERT_TRUE(seen[15]);                 /* all, */
    TEST_ASSERT_TRUE(seen[7]);                  /* without the last, */
    TEST_ASSERT_TRUE(seen[0]);                  /* and none */
}

static iotc_status_t write_memory(iotc_json_writer_t *w)
{
    iotc_json_u32(w, "free_memory_min", 41200);
    return IOTC_OK;
}

/* The device of 49.2 and 49.7. */
static void test_a_device_after_a_bad_year(void)
{
    static const uint32_t ended[][2] = { { 1, 410 },   { 2, 1200 }, { 3, 90 },   { 8, 44 },
                                         { 9, 210 }, { 10, 2100 }, { 11, 7 }, { 16, 2 } };

    a_bad_year();
    platform_part = write_memory;
    health.uptime_s = 31536000;
    modem.timed_s = health.uptime_s;
    for (size_t i = 0; i < 8U; i++) {
        played_stats.ended[ended[i][0]] = ended[i][1];
    }
    played_stats.connects = 5120;
    played_stats.connect_failures = 3100;
    played_stats.connected_s = 31000000;
    played_stats.published = 525600;
    segments_known = true;
    segments_sent = 3120000;
    segments_resent = 487000;
    modem.registrations_lost = 1840;
    modem.pdp_drops = 2310;
    modem.cell_changes = 15700;
    modem.tech_s[IOTC_HEALTH_TECH_GSM] = 2288000;
    iotc_health_modem_data(&modem, 0, 0);
    modem.tx.kb = 137100;
    modem.rx.kb = 29400;
    iotc_health_work(&health, 525600, 498120);
    (void)iotc_health_problem(&health, "sensor_read", true);
    (void)iotc_health_problem(&health, "fwd_stall", true);
    (void)report();
    says("\"platform\":{\"free_memory_min\":41200},\"cellular\":{\"tech\":\"lte_m\"");
    says("\"last_loss\":{\"layer\":\"network\",\"cause\":7,");
    says("\"rejects\":{\"7\":211,");
    TEST_ASSERT_TRUE(strlen(last_report) > 1000U);
}

/* --- Starting ---------------------------------------------------------------------------------- */

static void test_the_start_is_checked(void)
{
    static iotc_health_t none;
    static iotc_health_modem_t other;

    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_modem_init(NULL, &health));
    TEST_ASSERT_EQUAL_INT(IOTC_E_ARG, iotc_health_modem_init(&other, NULL));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_health_modem_init(&other, &none));
    TEST_ASSERT_EQUAL_INT(IOTC_E_STATE, iotc_health_modem_init(&other, &health));   /* it has one */
}

int main(void)
{
    int result;

    reports_file = fopen(HEALTH_REPORTS, "w");
    if (reports_file == NULL) {
        return 1;
    }
    UNITY_BEGIN();
    RUN_TEST(test_without_a_word_there_is_neither_part);
    RUN_TEST(test_ethernet_that_comes_and_goes);
    RUN_TEST(test_an_outage_that_goes_on_is_in_the_report);
    RUN_TEST(test_changes_faster_than_the_loop_are_counted);
    RUN_TEST(test_the_segments_are_told_if_known);
    RUN_TEST(test_the_modem_as_the_only_connection_is_the_link);
    RUN_TEST(test_a_modem_in_reserve_isnt_the_link);
    RUN_TEST(test_what_is_known_is_told);
    RUN_TEST(test_nonsense_isnt_told);
    RUN_TEST(test_the_names_of_everything);
    RUN_TEST(test_the_time_with_each_technology);
    RUN_TEST(test_cells_are_counted_and_never_told);
    RUN_TEST(test_old_levels_arent_told_again);
    RUN_TEST(test_levels_of_a_report_that_didnt_arrive_come_again);
    RUN_TEST(test_without_a_network_there_are_no_levels);
    RUN_TEST(test_the_operator_ends_the_data_connection);
    RUN_TEST(test_the_time_a_connection_lasted);
    RUN_TEST(test_the_lowest_layer_that_failed);
    RUN_TEST(test_a_late_cause_of_a_higher_layer);
    RUN_TEST(test_the_network_refuses);
    RUN_TEST(test_a_data_connection_that_cant_open);
    RUN_TEST(test_eight_different_causes);
    RUN_TEST(test_what_the_device_ended_itself_is_no_loss);
    RUN_TEST(test_a_modem_that_crashed_is_the_lowest_of_all);
    RUN_TEST(test_a_restart_that_cures_isnt_the_cause);
    RUN_TEST(test_an_outage_that_goes_on_has_no_end_yet);
    RUN_TEST(test_a_loss_and_return_between_two_steps);
    RUN_TEST(test_bytes_over_a_modems_restart);
    RUN_TEST(test_the_groups_are_given_up_one_by_one);
    RUN_TEST(test_a_device_after_a_bad_year);
    RUN_TEST(test_the_start_is_checked);
    result = UNITY_END();
    return fclose(reports_file) == 0 ? result : 1;
}
