/* The example driver for a modem (app/ref_modem.h), against a simulated one
 * that answers as Quectel's BG95 manual says and keeps the truth itself:
 * after weeks of events in any order, what the report says is what was
 * (HLT-6; api-design.md, section 49.8). The client is played. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "played_client.h"
#include "ref_modem.h"
#include "unity.h"

static iotc_health_modem_t part;
static ref_modem_t driver;
static uint32_t s;                      /* the time */
static FILE *reports_file;

/* --- The simulated modem -------------------------------------------------------------- */

static struct {
    int stat;                           /* 3GPP's: 1 home, 2 searching, 3 refused, 5 roaming */
    int cause;                          /* of a refusal */
    bool gsm;
    bool no_network;
    bool data;
    bool off;                           /* crashed, or starting */
    unsigned int cell;
    int rsrp;
    int sinr;
    const char *address;
    const char *asked;                  /* the command it is answering */
    unsigned int answers_in;            /* s */
    unsigned int answered;
} sim;

static unsigned int seed;

static unsigned int rnd(unsigned int n)
{
    seed = seed * 1103515245U + 12345U;
    return (seed >> 16) % n;
}

static void says(const char *line)
{
    if (!sim.off) {
        ref_modem_line(&driver, line);
    }
}

static void says_registration(void)
{
    char line[80];

    if (sim.stat == 1 || sim.stat == 5) {
        (void)snprintf(line, sizeof(line), sim.gsm ? "+CGREG: %d,\"1A2B\",\"%08X\",3" : "+CEREG: %d,\"1A2B\",\"%08X\",8", sim.stat, sim.cell);
    } else {
        (void)snprintf(line, sizeof(line), sim.gsm ? "+CGREG: %d" : "+CEREG: %d", sim.stat);
    }
    says(line);
}

static void answer_registration(bool is_2g)
{
    const bool here = is_2g == sim.gsm;
    char line[80];

    if (!here) {
        (void)snprintf(line, sizeof(line), "+C%sREG: 2,0", is_2g ? "G" : "E");
    } else if (sim.stat == 3) {
        (void)snprintf(line, sizeof(line), is_2g ? "+CGREG: 2,3,\"1A2B\",\"%08X\",3,\"01\",0,%d" : "+CEREG: 2,3,\"1A2B\",\"%08X\",8,0,%d",
                       sim.cell, sim.cause);
    } else if (sim.stat == 2) {
        (void)snprintf(line, sizeof(line), "+C%sREG: 2,2", is_2g ? "G" : "E");
    } else {
        (void)snprintf(line, sizeof(line), is_2g ? "+CGREG: 2,%d,\"1A2B\",\"%08X\",3,\"01\"" : "+CEREG: 2,%d,\"1A2B\",\"%08X\",8",
                       sim.stat, sim.cell);
    }
    says(line);
}

static void answer(const char *command)
{
    char line[80];

    sim.answered++;
    if (strcmp(command, "AT+CEREG?") == 0) {
        answer_registration(false);
    } else if (strcmp(command, "AT+CGREG?") == 0) {
        answer_registration(true);
    } else if (strcmp(command, "AT+QNWINFO") == 0) {
        if (sim.stat != 1 && sim.stat != 5) {
            says("+QNWINFO: No Service");
        } else {
            says(sim.gsm ? "+QNWINFO: \"EDGE\",\"24405\",\"GSM 900\",81" : "+QNWINFO: \"eMTC\",\"24405\",\"LTE BAND 20\",6400");
        }
    } else if (strcmp(command, "AT+CGACT?") == 0) {
        says(sim.data ? "+CGACT: 1,1" : "+CGACT: 1,0");
        says("+CGACT: 2,0");
        says("+CGACT: 11,1");
    } else if (strcmp(command, "AT+CGPADDR=1") == 0) {
        (void)snprintf(line, sizeof(line), "+CGPADDR: 1,%s", sim.data ? sim.address : "0.0.0.0");
        says(line);
    } else if (strcmp(command, "AT+QCSQ") == 0) {
        if (sim.no_network) {
            says("+QCSQ: \"NOSERVICE\"");
        } else if (sim.gsm) {
            (void)snprintf(line, sizeof(line), "+QCSQ: \"GSM\",%d", sim.rsrp + 25);
            says(line);
        } else {
            (void)snprintf(line, sizeof(line), "+QCSQ: \"eMTC\",%d,%d,%d,-11", sim.rsrp + 28, sim.rsrp, (sim.sinr + 20) * 5);
            says(line);
        }
    } else {
        TEST_ASSERT_TRUE_MESSAGE(strcmp(command, "ATE0") == 0 || strncmp(command, "AT+CEREG=2", 10) == 0 ||
                                     strcmp(command, "AT+CGREG=2") == 0 || strcmp(command, "AT+CGEREP=2") == 0, command);
    }
    says("");
    says("OK");
}

/* The serial line, for a second: an answer comes at once, or in a second. */
static void line_s(void)
{
    for (unsigned int i = 0; i < 40U; i++) {
        if (sim.asked == NULL) {
            sim.asked = ref_modem_command(&driver, s);
            sim.answers_in = rnd(2);
            if (sim.asked == NULL) {
                return;
            }
        }
        if (sim.off) {
            sim.asked = NULL;           /* nobody hears it */
            return;
        }
        if (sim.answers_in > 0U) {
            sim.answers_in--;
            return;
        }
        {
            const char *command = sim.asked;

            sim.asked = NULL;
            answer(command);
        }
    }
    TEST_FAIL_MESSAGE("the driver asks without an end");
}

static void wait_s(unsigned int n)
{
    while (n-- > 0U) {
        s++;
        line_s();
        played_run_s(1);
    }
}

static void both(const char *a, const char *b, bool swapped)
{
    says(swapped ? b : a);
    if (rnd(2) == 1U) {
        wait_s(1);                      /* the driver may ask in between */
    }
    says(swapped ? a : b);
}

static void start(void)
{
    played_start();
    played_answers = true;
    TEST_ASSERT_EQUAL_INT(IOTC_OK, iotc_health_modem_init(&part, &health));
    memset(&sim, 0, sizeof(sim));
    sim.stat = 2;
    sim.cell = 0x100;
    sim.rsrp = -84;
    sim.sinr = 9;
    sim.address = "10.76.51.180";
    s = 0;
    ref_modem_start(&driver, &part, s);
}

void setUp(void) { start(); }
void tearDown(void) {}

/* What opens the data connection isn't the driver. */
static void opens(void)
{
    sim.data = true;
    says("+CGEV: PDN ACT 1");
}

static void connect(void)
{
    sim.stat = 1;
    says_registration();
    wait_s(2);
    opens();
    wait_s(20);
}

static const char *report(void)
{
    const unsigned int before = reports;

    while (reports == before) {
        TEST_ASSERT_TRUE_MESSAGE(s < 100000000U, "no report");
        wait_s(1);
    }
    (void)fprintf(reports_file, "%s\n", last_report);
    return last_report;
}

static void report_says(const char *text)
{
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(last_report, text), last_report);
}

static void report_doesnt_say(const char *text)
{
    TEST_ASSERT_NULL_MESSAGE(strstr(last_report, text), last_report);
}

/* --- What it says, line by line ----------------------------------------------------------- */

static void test_it_asks_all_after_a_start(void)
{
    static const char *const want[] = { "ATE0",      "AT+CEREG=2", "AT+CGREG=2", "AT+CGEREP=2",  "AT+CEREG?",
                                        "AT+CGREG?", "AT+QNWINFO", "AT+CGACT?",  "AT+CGPADDR=1", "AT+QCSQ" };

    for (unsigned int round = 0; round < 2U; round++) {
        for (size_t i = 0; i < 10U; i++) {
            TEST_ASSERT_EQUAL_STRING(want[i], ref_modem_command(&driver, 0));
            TEST_ASSERT_NULL(ref_modem_command(&driver, 0));        /* one at a time */
            ref_modem_line(&driver, i % 3U == 0U ? "OK" : i % 3U == 1U ? "ERROR" : "+CME ERROR: 100");
        }
        TEST_ASSERT_NULL(ref_modem_command(&driver, 0));
        ref_modem_line(&driver, "RDY");
    }
    TEST_ASSERT_EQUAL_UINT32(2, part.resets);
    ref_modem_line(&driver, "RDY");             /* the same start, told twice */
    ref_modem_gone(&driver);
    TEST_ASSERT_EQUAL_UINT32(2, part.resets);
}

static void test_a_modem_that_doesnt_answer(void)
{
    TEST_ASSERT_EQUAL_STRING("ATE0", ref_modem_command(&driver, 0));
    TEST_ASSERT_NULL(ref_modem_command(&driver, REF_MODEM_ANSWER_S - 1U));
    TEST_ASSERT_EQUAL_STRING("AT+CEREG=2", ref_modem_command(&driver, REF_MODEM_ANSWER_S));
}

static void test_a_report_of_an_ordinary_day(void)
{
    connect();
    (void)report();
    report_says("\"link\":{\"type\":\"cellular\",\"downs\":0,\"down_s\":0}");
    report_says("\"cellular\":{\"tech\":\"lte_m\",\"operator\":\"24405\",\"roaming\":false,\"band\":20,\"rsrp_dbm\":-84,"
                "\"rsrq_db\":-11,\"sinr_db\":9,\"sinr_min_db\":9,\"registrations_lost\":0,\"pdp_drops\":0,\"pdp_failures\":0,"
                "\"pdp_address\":\"private\",\"cell_changes\":0,\"modem_resets\":0,\"tech_s\":{\"lte_m\":");
    report_doesnt_say("tx_kb");                 /* this modem counts none */
    report_doesnt_say("last_loss");
    TEST_ASSERT_TRUE(sim.answered < 40U + s / REF_MODEM_SIGNAL_S);
}

static void test_2g_abroad(void)
{
    sim.gsm = true;
    sim.stat = 5;
    says_registration();
    wait_s(2);
    opens();
    wait_s(20);
    (void)report();
    report_says("\"tech\":\"gsm\",\"operator\":\"24405\",\"roaming\":true,\"rssi_dbm\":-59,\"registrations_lost\":0");
    report_doesnt_say("band");
    report_doesnt_say("rsrp");
}

static void test_the_address(void)
{
    static const struct { const char *address; iotc_health_address_t is; } addresses[] = {
        { "10.0.0.1", IOTC_HEALTH_ADDRESS_PRIVATE },     { "11.0.0.1", IOTC_HEALTH_ADDRESS_PUBLIC },
        { "172.15.0.1", IOTC_HEALTH_ADDRESS_PUBLIC },    { "172.16.0.1", IOTC_HEALTH_ADDRESS_PRIVATE },
        { "172.31.0.1", IOTC_HEALTH_ADDRESS_PRIVATE },   { "172.32.0.1", IOTC_HEALTH_ADDRESS_PUBLIC },
        { "192.168.1.1", IOTC_HEALTH_ADDRESS_PRIVATE },  { "192.169.1.1", IOTC_HEALTH_ADDRESS_PUBLIC },
        { "100.63.0.1", IOTC_HEALTH_ADDRESS_PUBLIC },    { "100.64.0.1", IOTC_HEALTH_ADDRESS_PRIVATE },
        { "100.127.0.1", IOTC_HEALTH_ADDRESS_PRIVATE },  { "100.128.0.1", IOTC_HEALTH_ADDRESS_PUBLIC },
        { "2001:DB8::1", IOTC_HEALTH_ADDRESS_IPV6 },
    };

    connect();
    for (size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); i++) {
        sim.address = addresses[i].address;
        opens();
        wait_s(3);
        TEST_ASSERT_EQUAL_INT_MESSAGE(addresses[i].is, part.now.address, addresses[i].address);
    }
}

static void test_other_data_connections_arent_this_ones(void)
{
    connect();
    says("+CGEV: PDN DEACT 2");
    says("+CGEV: PDN DEACT 11");
    says("+CGEV: PDN DEACT");
    says("+CGEV: NW DEACT \"IP\",\"10.0.0.2\",2");
    says("+CGEV: NW MODIFY 1,0");
    TEST_ASSERT_TRUE(part.now.data);
    TEST_ASSERT_EQUAL_UINT32(0, part.pdp_drops);
    says("+CGEV: NW DEACT \"IP\",\"10.0.0.2\",1");
    TEST_ASSERT_FALSE(part.now.data);
    says("+CGEV: PDN ACT 11");
    TEST_ASSERT_FALSE(part.now.data);
    TEST_ASSERT_EQUAL_UINT32(1, part.pdp_drops);
}

static void test_a_move_isnt_a_loss(void)
{
    connect();
    for (unsigned int i = 0; i < 6U; i++) {
        const char *const gone = sim.gsm ? "+CGREG: 0" : "+CEREG: 0";

        sim.gsm = !sim.gsm;
        if (i % 2U == 0U) {
            says(gone);
            wait_s(i);                          /* the driver asks, and hears of the other */
            says_registration();
        } else {
            says_registration();
            says(gone);
        }
        wait_s(100);
        TEST_ASSERT_EQUAL_INT(sim.gsm ? IOTC_HEALTH_TECH_GSM : IOTC_HEALTH_TECH_LTE_M, part.now.tech);
    }
    TEST_ASSERT_EQUAL_UINT32(0, part.registrations_lost);
    TEST_ASSERT_EQUAL_UINT32(0, health.link.downs);
}

/* It moves while the driver is asking: the answers before the news say
 * nothing about after it. */
static void test_a_move_during_the_questions(void)
{
    connect();
    ref_modem_line(&driver, "+CEREG: 2");
    TEST_ASSERT_EQUAL_STRING("AT+CEREG?", ref_modem_command(&driver, s));
    ref_modem_line(&driver, "+CEREG: 2,1,\"1A2B\",\"00000100\",8");
    ref_modem_line(&driver, "OK");
    TEST_ASSERT_EQUAL_STRING("AT+CGREG?", ref_modem_command(&driver, s));
    ref_modem_line(&driver, "+CEREG: 0");
    ref_modem_line(&driver, "+CGREG: 2,0");
    ref_modem_line(&driver, "OK");
    TEST_ASSERT_TRUE(part.now.registered);
    TEST_ASSERT_EQUAL_STRING("AT+CEREG?", ref_modem_command(&driver, s));
    ref_modem_line(&driver, "+CEREG: 2,0");
    ref_modem_line(&driver, "OK");
    TEST_ASSERT_EQUAL_STRING("AT+CGREG?", ref_modem_command(&driver, s));
    ref_modem_line(&driver, "+CGREG: 2,1,\"1A2B\",\"00000101\",3,\"01\"");
    ref_modem_line(&driver, "OK");
    TEST_ASSERT_TRUE(part.now.registered);
    TEST_ASSERT_EQUAL_UINT32(0, part.registrations_lost);
}

static void test_a_refusal_counts_once(void)
{
    for (unsigned int is_2g = 0; is_2g < 2U; is_2g++) {
        start();
        sim.gsm = is_2g != 0U;
        connect();
        sim.stat = 3;
        sim.cause = 15;
        says_registration();
        wait_s(1000);                           /* the state is asked for again and again, the refusal was one */
        TEST_ASSERT_EQUAL_UINT8(15, part.rejects.cause[0]);
        TEST_ASSERT_EQUAL_UINT32(1, part.rejects.n[0]);
        TEST_ASSERT_EQUAL_UINT32(1, part.registrations_lost);
        TEST_ASSERT_EQUAL_UINT8(15, part.loss.cause);
    }
}

/* A cause of the maker's own, or none: told as not known. */
static void test_a_refusal_without_3gpps_cause(void)
{
    static const char *const answers[] = { "+CEREG: 2,3,\"1A2B\",\"00000100\",8,1,15", "+CEREG: 2,3,\"1A2B\",\"00000100\",8,0,256",
                                           "+CEREG: 2,3,\"1A2B\",\"00000100\",8,0,x", "+CEREG: 2,3" };

    connect();
    for (size_t i = 0; i < 4U; i++) {
        says("+CEREG: 3");
        TEST_ASSERT_TRUE(driver.refused);
        says(answers[i]);
        TEST_ASSERT_FALSE(driver.refused);
    }
    TEST_ASSERT_EQUAL_UINT32(0, part.rejects.n[0]);
}

static void test_the_levels_when_the_radio_is_on(void)
{
    unsigned int before;

    connect();
    wait_s(REF_MODEM_SIGNAL_S - s % REF_MODEM_SIGNAL_S + 30U);
    before = sim.answered;
    for (unsigned int i = 0; i < 240U; i++) {   /* something each second */
        ref_modem_radio_on(&driver, s);
        wait_s(1);
    }
    TEST_ASSERT_UINT_WITHIN(1, 4, sim.answered - before);
}

/* Lines cut, mixed and longer than any: nothing breaks (with the
 * sanitizers' build), and the driver goes on. */
static void test_garbage(void)
{
    static const char *const lines[] = {
        "+CEREG: 2,3,\"1A2B\",\"0100ABCD\",8,0,15", "+CGREG: 2,1,\"1A2B\",\"0100ABCD\",3,\"01\",0,7", "+CEREG: 1,\"1A2B\",\"0100ABCD\",8",
        "+CGEV: NW DEACT \"IP\",\"10.0.0.2\",1",     "+CGACT: 1,1",       "+CGPADDR: 1,10.76.51.180",
        "+QNWINFO: \"NBIoT\",\"24405\",\"LTE BAND 20\",6400", "+QCSQ: \"eMTC\",-52,-81,195,-10", "+QCSQ: \"NOSERVICE\"",
    };
    char line[200];

    connect();
    seed = 7;
    for (unsigned int i = 0; i < 20000U; i++) {
        size_t len;

        memset(line, 0, sizeof(line));
        (void)snprintf(line, sizeof(line), "%s%s", lines[rnd(9)], rnd(4) == 0U ? lines[rnd(9)] : "");
        len = strlen(line);
        if (rnd(3) == 0U) {
            line[rnd((unsigned int)len)] = '\0';
        }
        if (rnd(2) == 0U) {
            line[rnd((unsigned int)len)] = (char)(1U + rnd(255));
        }
        ref_modem_line(&driver, line);
        (void)ref_modem_command(&driver, s);
    }
    ref_modem_line(&driver, "RDY");
    sim.data = false;
    sim.asked = NULL;
    connect();
    TEST_ASSERT_TRUE(part.up);
}

/* --- Weeks of everything --------------------------------------------------------------------- */

static struct {
    uint32_t registrations, data, cells, resets, refused, downs, down_s, gsm_s;
    uint32_t lost_at, back_at, lasted_s;
    const char *layer;
    bool up;
} truth;

/* After each change of the modem's. */
static void truth_now(const char *layer)
{
    const bool up = !sim.off && (sim.stat == 1 || sim.stat == 5) && sim.data;

    if (truth.up && !up) {
        truth.downs++;
        truth.lost_at = s;
        truth.lasted_s = s - truth.back_at;
        truth.layer = layer;
    } else if (!truth.up && up) {
        truth.down_s += truth.lost_at != 0U ? s - truth.lost_at : 0U;
        truth.back_at = s;
    }
    truth.up = up;
}

static void passes(unsigned int n)
{
    truth.gsm_s += sim.gsm && !sim.off && (sim.stat == 1 || sim.stat == 5) ? n : 0U;
    wait_s(n);
}

static void returns(void)
{
    sim.stat = 1;
    sim.no_network = false;
    truth_now(NULL);
    says_registration();
}

static void opens_again(void)
{
    sim.data = true;
    truth_now(NULL);
    says("+CGEV: PDN ACT 1");
}

static void no_coverage(void)
{
    const bool gsm = sim.gsm;

    sim.stat = 2;
    sim.no_network = true;
    sim.data = false;
    truth.registrations++;
    truth.data++;
    truth_now("radio");
    both(gsm ? "+CGREG: 2" : "+CEREG: 2", "+CGEV: PDN DEACT 1", rnd(2) == 1U);
    passes(20 + rnd(900));
    sim.cell += 7;
    truth.cells++;
    returns();
    passes(1 + rnd(20));
    opens_again();
}

static void short_loss(void)
{
    sim.stat = 2;
    truth.registrations++;
    truth_now("network");
    says_registration();
    passes(8 + rnd(20));
    returns();                                  /* the data connection stayed */
}

static void operator_ends_it(void)
{
    sim.data = false;
    truth.data++;
    truth_now("pdp");
    says("+CGEV: PDN DEACT 1");
    passes(1 + rnd(60));
    opens_again();
}

static void detached(void)
{
    sim.stat = 3;
    sim.cause = 15;
    sim.data = false;
    truth.registrations++;
    truth.data++;
    truth.refused++;
    truth_now("network");
    both("+CGEV: NW DETACH", sim.gsm ? "+CGREG: 3" : "+CEREG: 3", rnd(2) == 1U);
    passes(20 + rnd(300));
    returns();
    passes(5);
    opens_again();
}

static void moves(void)
{
    const char *const gone = sim.gsm ? "+CGREG: 0" : "+CEREG: 0";
    const bool gone_first = rnd(2) == 1U;

    sim.gsm = !sim.gsm;
    sim.cell++;
    truth.cells++;
    if (gone_first) {
        says(gone);
        passes(rnd(4));
    }
    says_registration();
    if (!gone_first) {
        says(gone);
    }
}

/* The driver knows of it when the modem says that it is ready again: the
 * loss begins then. */
static void crashes(void)
{
    sim.off = true;
    passes(3 + rnd(15));
    truth.resets++;
    truth_now("modem");
    sim.off = false;
    sim.gsm = false;
    sim.data = false;
    sim.stat = 2;
    sim.asked = NULL;
    says("RDY");
    passes(rnd(20));
    returns();
    passes(3);
    opens_again();
}

static unsigned long number(const char *key)
{
    const char *at = strstr(last_report, key);

    TEST_ASSERT_NOT_NULL_MESSAGE(at, last_report);
    return strtoul(&at[strlen(key)], NULL, 10);
}

static void test_weeks_of_everything(void)
{
    static void (*const events[])(void) = { no_coverage, short_loss, operator_ends_it, detached, moves, crashes };

    for (unsigned int round = 1; round <= 40U; round++) {
        char want[64];

        start();
        seed = round;
        memset(&truth, 0, sizeof(truth));
        connect();
        truth_now(NULL);
        truth.back_at = 2;
        for (unsigned int i = 0; i < 60U; i++) {
            passes(30 + rnd(1500));
            if (rnd(5) == 0U) {
                sim.cell++;
                truth.cells++;
                says_registration();
            } else {
                events[rnd(6)]();
            }
        }
        passes(30);
        {
            const uint32_t gsm_from = s;

            (void)report();
            truth.gsm_s += sim.gsm ? s - gsm_from : 0U;
        }
        TEST_ASSERT_EQUAL_UINT32(truth.downs, number("\"downs\":"));
        TEST_ASSERT_UINT32_WITHIN(3U * truth.downs, truth.down_s, number("\"down_s\":"));
        TEST_ASSERT_EQUAL_UINT32(truth.registrations, number("\"registrations_lost\":"));
        TEST_ASSERT_EQUAL_UINT32(truth.data, number("\"pdp_drops\":"));
        TEST_ASSERT_EQUAL_UINT32(truth.cells, number("\"cell_changes\":"));
        TEST_ASSERT_EQUAL_UINT32(truth.resets, number("\"modem_resets\":"));
        if (truth.refused > 0U) {
            TEST_ASSERT_EQUAL_UINT32(truth.refused, number("\"rejects\":{\"15\":"));
        }
        if (truth.gsm_s > 0U) {
            TEST_ASSERT_UINT32_WITHIN(5U * 60U, truth.gsm_s, number("\"tech_s\":{\"gsm\":"));
        }
        (void)snprintf(want, sizeof(want), "\"last_loss\":{\"layer\":\"%s\"", truth.layer);
        report_says(want);
        TEST_ASSERT_UINT32_WITHIN(5, truth.lasted_s, number("\"lasted_s\":"));
        TEST_ASSERT_UINT32_WITHIN(5, truth.back_at - truth.lost_at, strtoul(strstr(strstr(last_report, "\"last_loss\""), "down_s\":") + 8, NULL, 10));
    }
}

int main(void)
{
    int result;

    reports_file = fopen(HEALTH_REPORTS, "w");
    if (reports_file == NULL) {
        return 1;
    }
    UNITY_BEGIN();
    RUN_TEST(test_it_asks_all_after_a_start);
    RUN_TEST(test_a_modem_that_doesnt_answer);
    RUN_TEST(test_a_report_of_an_ordinary_day);
    RUN_TEST(test_2g_abroad);
    RUN_TEST(test_the_address);
    RUN_TEST(test_other_data_connections_arent_this_ones);
    RUN_TEST(test_a_move_isnt_a_loss);
    RUN_TEST(test_a_move_during_the_questions);
    RUN_TEST(test_a_refusal_counts_once);
    RUN_TEST(test_a_refusal_without_3gpps_cause);
    RUN_TEST(test_the_levels_when_the_radio_is_on);
    RUN_TEST(test_garbage);
    RUN_TEST(test_weeks_of_everything);
    result = UNITY_END();
    return fclose(reports_file) == 0 ? result : 1;
}
