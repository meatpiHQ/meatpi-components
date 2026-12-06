/**
 * @file test_link.c
 * @brief Host tests for what follows the link in ble_http's core: the v2
 *        notify mode (PDU-aligned frames, the app's credits, the REQ_BODY
 *        counter) and whose link it is. The fake HTTP side and the capturing
 *        emit are test_main.c's (test_support.h). Run from test_main.c.
 */
#include <string.h>

#include "unity.h"

#include "ble_http_core.h"
#include "test_support.h"

/* ---- v2: notify mode (PDU-aligned frames, app credits, counter) ------------------- */

static uint8_t BIG[40000];

static void big_init(void)
{
    for (size_t i = 0; i < sizeof(BIG); i++)
    {
        BIG[i] = (uint8_t)(i * 7 + (i >> 8));
    }
}

/* every RSP_BODY frame in E in order: sizes <= cap, counters 0,1,2.. mod 16,
   payload bytes equal to BIG[], exactly one LAST at the end */
static void assert_body_stream(size_t cap, size_t total)
{
    size_t off = 0;
    uint8_t ctr = 0;
    int last = 0;

    for (int i = 0; i < E_n; i++)
    {
        if (E[i].hdr.type != BLEH_T_RSP_BODY)
        {
            continue;
        }

        TEST_ASSERT_TRUE(E[i].hdr.len <= cap);
        TEST_ASSERT_EQUAL_HEX8(ctr, E[i].hdr.flags >> BLEH_F_CTR_SHIFT);
        ctr = (uint8_t)((ctr + 1) & 0x0F);

        if (E[i].hdr.len > 0)
        {
            TEST_ASSERT_EQUAL_MEMORY(BIG + off, E[i].payload, E[i].hdr.len);
            off += E[i].hdr.len;
        }

        if (E[i].hdr.flags & BLEH_F_LAST)
        {
            last++;
            TEST_ASSERT_EQUAL(0, E[i].hdr.len);
        }
    }

    TEST_ASSERT_EQUAL(total, off);
    TEST_ASSERT_EQUAL(1, last);
}

static void test_notify_mode_pdu_aligned_frames(void)
{
    reset_all();
    big_init();
    F.rsp = BIG;
    F.rsp_len = 10000;
    F.len = 10000;
    bleh_core_set_link(&C, true, 490); /* MTU 517: one frame per notification */

    feed_req(7, "{\"m\":\"GET\",\"p\":\"/api/fs/download?path=/data/a\"}", 0);
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);
    TEST_ASSERT_EQUAL(482, C.out_frame);
    TEST_ASSERT_EQUAL_UINT32(BLEH_OUT_WINDOW, C.out_window);

    /* 10000 B < the window: streams without any credit; 16 frames per pump */
    TEST_ASSERT_TRUE(bleh_core_pump(&C, 1));
    TEST_ASSERT_EQUAL(17, E_n); /* head + 16 */
    drain(2);
    TEST_ASSERT_EQUAL(BLEH_ST_IDLE, C.state);
    /* 20 x 482 + 360 = 21 frames + LAST */
    TEST_ASSERT_EQUAL(1 + 21 + 1, E_n);
    assert_body_stream(482, 10000);
    TEST_ASSERT_EQUAL_UINT32(0, C.ctr.credit_stalls);
    TEST_ASSERT_EQUAL_UINT32(10000, C.ctr.bytes_out);
}

static void test_notify_window_waits_for_credit(void)
{
    reset_all();
    big_init();
    F.rsp = BIG;
    F.rsp_len = sizeof(BIG);
    F.len = sizeof(BIG);
    bleh_core_set_link(&C, true, 490);

    feed_req(8, "{\"m\":\"GET\",\"p\":\"/api/fs/download?path=/data/b\"}", 1000);
    drain(1000);
    /* blocked: 33 x 482 = 15906 in flight, one more would pass 16384 */
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);
    TEST_ASSERT_EQUAL_UINT32(15906, C.out_sent);
    TEST_ASSERT_EQUAL_UINT32(1, C.ctr.credit_stalls);
    int blocked_at = E_n;

    TEST_ASSERT_FALSE(bleh_core_pump(&C, 1001));
    TEST_ASSERT_EQUAL(blocked_at, E_n);

    /* a credit beyond what went out is ignored; a stale one too */
    feed_credit(8, 20000, 1002);
    TEST_ASSERT_EQUAL_UINT32(0, C.out_acked);
    feed_credit(8, 8192, 1003);
    TEST_ASSERT_EQUAL_UINT32(8192, C.out_acked);
    feed_credit(8, 4096, 1004);
    TEST_ASSERT_EQUAL_UINT32(8192, C.out_acked);
    TEST_ASSERT_EQUAL_UINT32(3, C.ctr.credits_rx);

    /* the pump resumes for exactly the credited room */
    drain(1005);
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);
    TEST_ASSERT_TRUE(C.out_sent - C.out_acked <= BLEH_OUT_WINDOW);
    TEST_ASSERT_TRUE(C.out_sent > 15906);

    /* the app keeps crediting everything it received: the stream completes */
    for (int i = 0; i < 40 && C.state == BLEH_ST_RESPONDING; i++)
    {
        feed_credit(8, C.out_sent, 1010 + (uint32_t)i);
        drain(1010 + (uint32_t)i);
    }

    TEST_ASSERT_EQUAL(BLEH_ST_IDLE, C.state);
    assert_body_stream(482, sizeof(BIG));
    TEST_ASSERT_EQUAL_UINT32(sizeof(BIG), C.ctr.bytes_out);
    TEST_ASSERT_EQUAL(1, F.close_calls);
}

static void test_indicate_mode_needs_no_credit(void)
{
    reset_all();
    big_init();
    F.rsp = BIG;
    F.rsp_len = sizeof(BIG);
    F.len = sizeof(BIG);
    /* reset_all set indications, MTU 517 */
    feed_req(9, "{\"m\":\"GET\",\"p\":\"/api/fs/download?path=/data/c\"}", 0);
    TEST_ASSERT_EQUAL_UINT32(0, C.out_window);
    TEST_ASSERT_EQUAL(BLEH_FRAME_MAX, C.out_frame);
    drain(0);
    TEST_ASSERT_EQUAL(BLEH_ST_IDLE, C.state);
    /* 9 x 4096 + 3136 = 10 frames + LAST */
    TEST_ASSERT_EQUAL(10 + 1, count_type(BLEH_T_RSP_BODY));
    assert_body_stream(BLEH_FRAME_MAX, sizeof(BIG));
    TEST_ASSERT_EQUAL_UINT32(0, C.ctr.credit_stalls);
}

static void test_req_body_hole_detected(void)
{
    reset_all();
    uint8_t d[100] = { 1 };

    feed_req(10, "{\"m\":\"POST\",\"p\":\"/api/fs/upload\",\"len\":300}", 0);
    feed_body(10, d, 100, false, 0);           /* counter 0 */
    BODY_CTR = 2;                               /* frame 1 never arrived */
    feed_body(10, d, 100, false, 0);
    TEST_ASSERT_EQUAL_STRING("{\"s\":400,\"err\":\"hole\"}", rsp_json(0));
    TEST_ASSERT_EQUAL(BLEH_ST_IDLE, C.state);
    TEST_ASSERT_EQUAL_UINT32(1, C.ctr.holes);
    TEST_ASSERT_EQUAL(1, F.close_calls);
    TEST_ASSERT_EQUAL(100, F.body_len); /* the second frame was refused */

    /* the counter wraps at 16 */
    reset_all();
    feed_req(11, "{\"m\":\"POST\",\"p\":\"/api/fs/upload\",\"len\":1800}", 0);

    for (int i = 0; i < 18; i++)
    {
        feed_body(11, d, 100, i == 17, 0);
    }

    TEST_ASSERT_EQUAL(1800, F.body_len);
    TEST_ASSERT_EQUAL_UINT32(0, C.ctr.holes);
    TEST_ASSERT_EQUAL(1, F.fetch_calls);
}

static void test_credit_timeout_truncates(void)
{
    reset_all();
    big_init();
    F.rsp = BIG;
    F.rsp_len = sizeof(BIG);
    F.len = sizeof(BIG);
    bleh_core_set_link(&C, true, 490);

    feed_req(12, "{\"m\":\"GET\",\"p\":\"/api/fs/download?path=/data/d\"}", 5000);
    drain(5000);
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);
    int n = E_n;

    bleh_core_tick(&C, 5000 + BLEH_IDLE_TIMEOUT_MS);
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);
    bleh_core_tick(&C, 5000 + BLEH_IDLE_TIMEOUT_MS + 1);
    TEST_ASSERT_EQUAL(BLEH_ST_IDLE, C.state);
    TEST_ASSERT_EQUAL(n + 1, E_n);
    TEST_ASSERT_EQUAL(BLEH_T_RSP_BODY, E[E_n - 1].hdr.type);
    TEST_ASSERT_TRUE(E[E_n - 1].hdr.flags & BLEH_F_LAST);
    TEST_ASSERT_EQUAL(0, E[E_n - 1].hdr.len);
    TEST_ASSERT_EQUAL_UINT32(1, C.ctr.timeouts);
    TEST_ASSERT_EQUAL(1, F.close_calls);
}

static void test_abort_and_busy_while_responding(void)
{
    reset_all();
    big_init();
    F.rsp = BIG;
    F.rsp_len = sizeof(BIG);
    F.len = sizeof(BIG);
    bleh_core_set_link(&C, true, 490);

    feed_req(13, "{\"m\":\"GET\",\"p\":\"/api/fs/download?path=/data/e\"}", 0);
    drain(0);
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);

    /* a second request while the download waits for credits: 429, the
       download stays open */
    int n = E_n;
    feed_req(14, "{\"m\":\"GET\",\"p\":\"/api/status\"}", 1);
    TEST_ASSERT_EQUAL(n + 2, E_n);
    TEST_ASSERT_EQUAL(14, E[n].hdr.seq);
    TEST_ASSERT_EQUAL_STRING("{\"s\":429,\"err\":\"busy\"}", rsp_json(n));
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);
    TEST_ASSERT_EQUAL(1, F.open_calls);

    /* ABORT for another seq: ignored; for ours: LAST and idle */
    n = E_n;
    feed(BLEH_T_ABORT, 0, 99, NULL, 0, 2);
    TEST_ASSERT_EQUAL(BLEH_ST_RESPONDING, C.state);
    TEST_ASSERT_EQUAL(n, E_n);
    feed(BLEH_T_ABORT, 0, 13, NULL, 0, 3);
    TEST_ASSERT_EQUAL(BLEH_ST_IDLE, C.state);
    TEST_ASSERT_EQUAL(n + 1, E_n);
    TEST_ASSERT_TRUE(E[E_n - 1].hdr.flags & BLEH_F_LAST);
    TEST_ASSERT_EQUAL(13, E[E_n - 1].hdr.seq);
    TEST_ASSERT_EQUAL(1, F.close_calls);
    TEST_ASSERT_EQUAL_UINT32(2, C.ctr.aborts);
}

static void test_small_mtu_notify_frames(void)
{
    reset_all();
    big_init();
    F.rsp = BIG;
    F.rsp_len = 100;
    F.len = 100;
    bleh_core_set_link(&C, true, 20); /* MTU 23: 12 B of payload per PDU */

    feed_req(15, "{\"m\":\"GET\",\"p\":\"/api/status\"}", 0);
    TEST_ASSERT_EQUAL(12, C.out_frame);
    drain(0);
    TEST_ASSERT_EQUAL(BLEH_ST_IDLE, C.state);
    assert_body_stream(12, 100); /* 8 x 12 + 4, then LAST: 10 frames */
    TEST_ASSERT_EQUAL(10, count_type(BLEH_T_RSP_BODY));
}

/* a request counts as the owner's only on a paired link whose passkey is
   not the factory one (2026-12-04, item A7) */
static void test_link_is_the_owners(void)
{
    TEST_ASSERT_TRUE(bleh_link_is_owners(true, false));
    /* paired with 123456: anybody in radio range can be that phone */
    TEST_ASSERT_FALSE(bleh_link_is_owners(true, true));
    /* connected, not paired (the channel carries nothing then anyway) */
    TEST_ASSERT_FALSE(bleh_link_is_owners(false, false));
    TEST_ASSERT_FALSE(bleh_link_is_owners(false, true));
}

void run_link_tests(void)
{
    RUN_TEST(test_notify_mode_pdu_aligned_frames);
    RUN_TEST(test_notify_window_waits_for_credit);
    RUN_TEST(test_indicate_mode_needs_no_credit);
    RUN_TEST(test_req_body_hole_detected);
    RUN_TEST(test_credit_timeout_truncates);
    RUN_TEST(test_abort_and_busy_while_responding);
    RUN_TEST(test_small_mtu_notify_frames);
    RUN_TEST(test_link_is_the_owners);
}
