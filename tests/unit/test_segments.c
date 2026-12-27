/* The FreeRTOS PAL's count of TCP segments (pal/freertos/segments.h), given
 * the packets of a connection's life and all that isn't the client's. */
#include <string.h>

#include "segments.h"
#include "unity.h"

#define FIN 0x01U
#define SYN 0x02U
#define ACK 0x10U
#define SERVER 8883U

static const uint8_t server[4] = { 192, 0, 2, 7 };
static uint32_t sent0, resent0;         /* they count from the start, over the tests */

/* The frame as it is to go out, and what a test may change in it. */
static uint8_t frame[1600];
static size_t frame_len;

static void put16(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v >> 8);
    b[1] = (uint8_t)v;
}

static void make(uint16_t from, uint8_t flags, uint32_t seq, size_t data)
{
    const size_t options = (flags & SYN) != 0U ? 4U : 0U;
    uint8_t *ip = &frame[14];
    uint8_t *tcp = &ip[20];

    memset(frame, 0, sizeof(frame));
    put16(&frame[12], 0x0800);
    ip[0] = 0x45;
    put16(&ip[2], (uint32_t)(40U + options + data));
    ip[9] = 6;
    memcpy(&ip[16], server, 4);
    put16(tcp, from);
    put16(&tcp[2], SERVER);
    put16(&tcp[4], seq >> 16);
    put16(&tcp[6], seq);
    tcp[12] = (uint8_t)((5U + options / 4U) << 4);
    tcp[13] = flags;
    frame_len = 54U + options + data;
}

static void go(void)
{
    iotc_pal_freertos_sent(frame, frame_len);
}

static void sends(uint16_t from, uint8_t flags, uint32_t seq, size_t data)
{
    make(from, flags, seq, data);
    go();
}

static void counted(uint32_t sent, uint32_t resent)
{
    uint32_t s;
    uint32_t r;

    TEST_ASSERT_TRUE(iotc_pal_freertos_segments(&s, &r));
    TEST_ASSERT_EQUAL_UINT32(sent, s - sent0);
    TEST_ASSERT_EQUAL_UINT32(resent, r - resent0);
}

static void to_server(void)
{
    uint8_t port[2];
    uint16_t as_it_is;

    put16(port, SERVER);
    memcpy(&as_it_is, port, 2);         /* network order */
    iotc_pal_freertos_segments_to(server, as_it_is);
}

void setUp(void)
{
    (void)iotc_pal_freertos_segments(&sent0, &resent0);
    to_server();
}

void tearDown(void) {}

/* First of all: without the trace macro nothing is known. */
static void test_nothing_seen_isnt_none_sent(void)
{
    uint32_t s;
    uint32_t r;

    TEST_ASSERT_FALSE(iotc_pal_freertos_segments(&s, &r));
    memset(frame, 0, sizeof(frame));
    iotc_pal_freertos_sent(frame, 42);  /* an ARP question is enough to know that it works */
    counted(0, 0);
}

static void test_a_connection_without_a_loss(void)
{
    sends(50001, SYN, 1000, 0);
    sends(50001, ACK, 1001, 0);
    sends(50001, ACK, 1001, 300);
    sends(50001, ACK, 1301, 1400);
    sends(50001, ACK, 2701, 0);         /* acknowledgements aren't segments with data */
    sends(50001, ACK, 2701, 1);
    sends(50001, ACK | FIN, 2702, 0);
    sends(50001, ACK, 2703, 0);
    counted(3, 0);
}

static void test_what_is_sent_again(void)
{
    sends(50002, SYN, 1000, 0);
    sends(50002, SYN, 1000, 0);         /* 1 */
    sends(50002, ACK, 1001, 300);
    sends(50002, ACK, 1301, 300);
    sends(50002, ACK, 1001, 300);       /* 2 */
    sends(50002, ACK, 1301, 300);       /* 3 */
    sends(50002, ACK, 1601, 100);
    sends(50002, ACK, 1601, 200);       /* more than before: new */
    sends(50002, ACK | FIN, 1801, 0);
    sends(50002, ACK | FIN, 1801, 0);   /* 4 */
    counted(6, 4);
}

/* Plus-TCP's keep-alive: the byte before, without any data. */
static void test_a_keep_alive_isnt_a_segment(void)
{
    sends(50003, SYN, 1000, 0);
    sends(50003, ACK, 1001, 10);
    sends(50003, ACK, 1010, 0);
    counted(1, 0);
}

static void test_a_short_frame_is_filled_up(void)
{
    sends(50004, SYN, 1000, 0);
    make(50004, ACK, 1001, 0);
    frame_len = 60;
    go();
    counted(0, 0);
    make(50004, ACK, 1001, 2);
    frame_len = 60;
    go();
    sends(50004, ACK, 1003, 5);
    counted(2, 0);
}

static void test_the_sequence_number_starts_again_from_0(void)
{
    sends(50005, SYN, 0xFFFFFFF0U, 0);
    sends(50005, ACK, 0xFFFFFFF1U, 100);
    sends(50005, ACK, 85, 100);
    sends(50005, ACK, 0xFFFFFFF1U, 100);
    counted(3, 1);
}

static void test_what_isnt_the_clients(void)
{
    sends(50006, SYN, 1000, 0);
    make(50006, ACK, 1001, 50);
    put16(&frame[12], 0x86DD);          /* IPv6 */
    go();
    make(50006, ACK, 1001, 50);
    frame[14] = 0x65;
    go();
    make(50006, ACK, 1001, 50);
    frame[14] = 0x44;                   /* a header too short to be one */
    go();
    make(50006, ACK, 1001, 50);
    frame[14 + 9] = 17;                 /* UDP */
    go();
    make(50006, ACK, 1001, 50);
    frame[14 + 19] = 8;                 /* another server */
    go();
    make(50006, ACK, 1001, 50);
    put16(&frame[14 + 22], 443);        /* another port */
    go();
    make(50006, ACK, 1001, 50);
    frame_len -= 1U;                    /* cut */
    go();
    make(50006, ACK, 1001, 50);
    frame_len = 53;
    go();
    make(50006, ACK, 1001, 0);
    frame[14 + 32] = 0x60;              /* a TCP header longer than the packet */
    go();
    make(50006, ACK, 1001, 50);
    put16(&frame[16], 39);
    go();
    sends(50099, ACK, 1001, 50);        /* and another connection to the same server */
    counted(0, 0);
    sends(50006, ACK, 1001, 50);
    counted(1, 0);
}

static void test_ip_options_are_no_data(void)
{
    sends(50007, SYN, 1000, 0);
    make(50007, ACK, 1001, 4);
    memmove(&frame[14 + 24], &frame[14 + 20], 24);
    frame[14] = 0x46;
    put16(&frame[16], 48);
    frame_len = 14U + 48U;
    go();
    sends(50007, ACK, 1005, 4);
    counted(2, 0);
}

/* What an older connection still sends isn't counted; and a port may be
 * used again, with any sequence number. */
static void test_one_connection_after_another(void)
{
    sends(50008, SYN, 900000, 0);
    sends(50008, ACK, 900001, 10);
    to_server();
    sends(50009, SYN, 1000, 0);
    sends(50008, ACK | FIN, 900011, 0);
    sends(50008, ACK, 900001, 10);
    sends(50009, ACK, 1001, 10);
    counted(2, 0);
    to_server();
    sends(50009, SYN, 500, 0);
    sends(50009, ACK, 501, 10);
    counted(3, 0);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_nothing_seen_isnt_none_sent);
    RUN_TEST(test_a_connection_without_a_loss);
    RUN_TEST(test_what_is_sent_again);
    RUN_TEST(test_a_keep_alive_isnt_a_segment);
    RUN_TEST(test_a_short_frame_is_filled_up);
    RUN_TEST(test_the_sequence_number_starts_again_from_0);
    RUN_TEST(test_what_isnt_the_clients);
    RUN_TEST(test_ip_options_are_no_data);
    RUN_TEST(test_one_connection_after_another);
    return UNITY_END();
}
