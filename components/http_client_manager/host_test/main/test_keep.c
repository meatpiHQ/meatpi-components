/**
 * @file test_keep.c
 * @brief Host tests for a connection that stays open between two requests
 *        (http_client_manager_keep_core.c): what it is for, when it may
 *        carry the next request, when it is held, the pause after two that
 *        were dead without a word, and the time a second try gets.
 */
#include <string.h>

#include "unity.h"

#include "http_client_manager.h"
#include "http_client_manager_private.h"

#define US(ms) ((int64_t)(ms) * 1000)

static http_client_request_t a_push(void)
{
    static const char *const GZIP[] = { "Content-Encoding: gzip" };
    http_client_request_t r =
    {
        .url = "https://ha.example.com/api/webhook/abc",
        .method = HTTP_CLIENT_POST,
        .content_type = "application/json",
        .extra_headers = GZIP,
        .extra_header_count = 1,
        .cert_set = "home",
    };

    return r;
}

/* the body, its length, the time allowed and the room for a reply change
   from push to push: none of them is what a connection is for */
void test_keep_print_same_for_the_next_push(void)
{
    http_client_request_t a = a_push();
    http_client_request_t b = a_push();
    http_client_keep_t slot = { 0 };

    b.body = "{}";
    b.body_len = 2;
    b.timeout_ms = 3000;
    b.max_response = 2049;
    b.keep = &slot;
    TEST_ASSERT_TRUE(hc_keep_print(&a, 7) == hc_keep_print(&b, 7));
}

void test_keep_print_tells_connections_apart(void)
{
    const http_client_request_t base = a_push();
    const uint64_t p = hc_keep_print(&base, 7);
    static const char *const OTHER[] = { "X-Car: 1" };
    http_client_auth_t bearer = { .bearer_token = "t1" };
    http_client_auth_t bearer2 = { .bearer_token = "t2" };
    http_client_auth_t basic = { .basic_username = "t1" };
    http_client_request_t r = base;

    r.url = "https://ha.example.com/api/webhook/abd";
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));
    r = base;
    r.method = HTTP_CLIENT_PUT;
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));
    r = base;
    r.cert_set = NULL;
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));
    r = base;
    r.skip_common_name = true;
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));
    r = base;
    r.ca_pem = "pem";
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));
    r = base;
    r.content_type = "text/plain";
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));
    r = base;
    r.extra_headers = OTHER;
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));
    r = base;
    r.extra_header_count = 0;
    TEST_ASSERT_FALSE(p == hc_keep_print(&r, 7));

    /* the set's files changed: the same name, another CA */
    TEST_ASSERT_FALSE(p == hc_keep_print(&base, 8));

    /* a credential, and the same text in another field */
    r = base;
    r.auth = &bearer;

    const uint64_t pb = hc_keep_print(&r, 7);

    TEST_ASSERT_FALSE(p == pb);
    r.auth = &bearer2;
    TEST_ASSERT_FALSE(pb == hc_keep_print(&r, 7));
    r.auth = &basic;
    TEST_ASSERT_FALSE(pb == hc_keep_print(&r, 7));

    /* no set and an empty name are the same thing */
    http_client_request_t n = base;

    n.cert_set = NULL;
    r = base;
    r.cert_set = "";
    TEST_ASSERT_TRUE(hc_keep_print(&n, 0) == hc_keep_print(&r, 0));
}

void test_keep_usable(void)
{
    int dummy;
    http_client_keep_t k = { .client = &dummy, .print = 11, .net = 5,
                             .used_us = US(1000) };

    TEST_ASSERT_TRUE(hc_keep_usable(&k, 11, 5, US(1010)));
    /* a push every 60 s, a lap of a second late: still the same one */
    TEST_ASSERT_TRUE(hc_keep_usable(
        &k, 11, 5, US(1000 + (HTTP_CLIENT_KEEP_PERIOD_MAX_S + 1) * 1000)));
    TEST_ASSERT_TRUE(hc_keep_usable(&k, 11, 5, US(1000 + HC_KEEP_IDLE_MS)));
    TEST_ASSERT_FALSE(hc_keep_usable(&k, 11, 5,
                                     US(1001 + HC_KEEP_IDLE_MS)));
    /* another address, another network, its own address gone */
    TEST_ASSERT_FALSE(hc_keep_usable(&k, 12, 5, US(1010)));
    TEST_ASSERT_FALSE(hc_keep_usable(&k, 11, 6, US(1010)));
    TEST_ASSERT_FALSE(hc_keep_usable(&k, 11, 0, US(1010)));
    k.net = 0; /* the network could not be read when it was opened */
    TEST_ASSERT_FALSE(hc_keep_usable(&k, 11, 0, US(1010)));
    k.net = 5;
    k.client = NULL;
    TEST_ASSERT_FALSE(hc_keep_usable(&k, 11, 5, US(1010)));
}

void test_keep_holds(void)
{
    http_client_keep_t k = { 0 };

    TEST_ASSERT_TRUE(hc_keep_holds(&k, US(1), 200, true, true));
    /* a refusal is an answer like any other */
    TEST_ASSERT_TRUE(hc_keep_holds(&k, US(1), 404, true, true));
    TEST_ASSERT_FALSE(hc_keep_holds(&k, US(1), -1, true, true));
    TEST_ASSERT_FALSE(hc_keep_holds(&k, US(1), 200, false, true));
    TEST_ASSERT_FALSE(hc_keep_holds(&k, US(1), 200, true, false));
    k.pause_until_us = US(500);
    TEST_ASSERT_FALSE(hc_keep_holds(&k, US(499), 200, true, true));
    TEST_ASSERT_TRUE(hc_keep_holds(&k, US(500), 200, true, true));
}

void test_keep_pause_after_two_silent(void)
{
    http_client_keep_t k = { 0 };

    /* one is an accident, and a request that went through clears it */
    TEST_ASSERT_EQUAL_INT(0, hc_keep_note_silent(&k, US(1000)));
    hc_keep_note_reused(&k);
    TEST_ASSERT_EQUAL_INT(0, hc_keep_note_silent(&k, US(2000)));
    TEST_ASSERT_TRUE(hc_keep_holds(&k, US(2000), 200, true, true));

    /* two in a row: a pause, a short one */
    TEST_ASSERT_EQUAL_INT(HC_KEEP_PAUSE_MS, hc_keep_note_silent(&k, US(3000)));
    TEST_ASSERT_FALSE(hc_keep_holds(&k, US(3001), 200, true, true));
    TEST_ASSERT_FALSE(hc_keep_holds(&k, US(2999 + HC_KEEP_PAUSE_MS), 200,
                                    true, true));
    TEST_ASSERT_TRUE(hc_keep_holds(&k, US(3000 + HC_KEEP_PAUSE_MS), 200,
                                   true, true));

    TEST_ASSERT_EQUAL_UINT32(1, k.reused);
}

/* 2026-12-17, over an ESPNetLink: a lost connection and a stall of some
   seconds right after it stopped the holding for ten minutes */
void test_keep_pause_grows_while_they_die(void)
{
    static const int MS[] = { 30000, 60000, 120000, 240000, 480000,
                              HC_KEEP_PAUSE_MAX_MS, HC_KEEP_PAUSE_MAX_MS };
    http_client_keep_t k = { 0 };
    int64_t t = 1000;

    TEST_ASSERT_EQUAL_INT(0, hc_keep_note_silent(&k, US(t)));

    /* a network that drops idle ones: each trial after a pause is dead */
    for (size_t i = 0; i < sizeof(MS) / sizeof(MS[0]); i++)
    {
        TEST_ASSERT_EQUAL_INT(MS[i], hc_keep_note_silent(&k, US(t)));
        TEST_ASSERT_FALSE(hc_keep_holds(&k, US(t + MS[i] - 1), 200, true,
                                        true));
        t += MS[i];
        TEST_ASSERT_TRUE(hc_keep_holds(&k, US(t), 200, true, true));
    }

    for (int i = 0; i < 300; i++)
    {
        TEST_ASSERT_EQUAL_INT(HC_KEEP_PAUSE_MAX_MS,
                              hc_keep_note_silent(&k, US(t)));
    }

    /* one that lives: it was a stall, and the next count starts over */
    hc_keep_note_reused(&k);
    TEST_ASSERT_EQUAL_INT(0, hc_keep_note_silent(&k, US(t)));
    TEST_ASSERT_EQUAL_INT(HC_KEEP_PAUSE_MS, hc_keep_note_silent(&k, US(t)));
}

/* the pause belongs to the network and the address it was learned on */
void test_keep_pause_stays_where_it_was_learned(void)
{
    http_client_keep_t k = { .print = 7, .net = 1 };

    TEST_ASSERT_EQUAL_INT(0, hc_keep_note_silent(&k, US(1000)));
    TEST_ASSERT_EQUAL_INT(HC_KEEP_PAUSE_MS, hc_keep_note_silent(&k, US(2000)));

    hc_keep_note_where(&k, 7, 1);
    TEST_ASSERT_FALSE(hc_keep_holds(&k, US(3000), 200, true, true));

    /* home again: another network */
    hc_keep_note_where(&k, 7, 2);
    TEST_ASSERT_TRUE(hc_keep_holds(&k, US(3000), 200, true, true));

    /* another address on the same one; a single strike goes too */
    TEST_ASSERT_EQUAL_INT(0, hc_keep_note_silent(&k, US(4000)));
    hc_keep_note_where(&k, 8, 1);
    TEST_ASSERT_EQUAL_INT(0, hc_keep_note_silent(&k, US(5000)));
}

/* what a caller may count on: a server that keeps its connections */
void test_keep_lasting(void)
{
    http_client_keep_t k = { 0 };
    int open;

    /* the first one: not known yet */
    hc_keep_note_opened(&k);
    k.client = &open;
    TEST_ASSERT_FALSE(hc_keep_lasting(&k));
    hc_keep_note_reused(&k);
    TEST_ASSERT_TRUE(hc_keep_lasting(&k));

    /* the next request needed a new one, however good the last one was */
    hc_keep_note_opened(&k);
    TEST_ASSERT_FALSE(hc_keep_lasting(&k));
    TEST_ASSERT_EQUAL_UINT32(2, k.opened);

    /* none held */
    hc_keep_note_reused(&k);
    k.client = NULL;
    TEST_ASSERT_FALSE(hc_keep_lasting(&k));
}

void test_keep_times(void)
{
    /* a webhook push (6 s), the sleep entry's last one (what is left) */
    TEST_ASSERT_EQUAL_INT(2000, hc_keep_ack_ms(6000, 40));
    TEST_ASSERT_EQUAL_INT(2000, hc_keep_ack_ms(10000, 0));
    TEST_ASSERT_EQUAL_INT(1000, hc_keep_ack_ms(3000, 40));
    TEST_ASSERT_EQUAL_INT(100, hc_keep_ack_ms(300, 0));

    TEST_ASSERT_EQUAL_INT(4000, hc_keep_left_ms(6000, US(2000)));
    TEST_ASSERT_EQUAL_INT(5999, hc_keep_left_ms(6000, US(1)));
    TEST_ASSERT_EQUAL_INT(HC_KEEP_LEFT_MIN_MS,
                          hc_keep_left_ms(6000, US(5900)));
    TEST_ASSERT_EQUAL_INT(HC_KEEP_LEFT_MIN_MS,
                          hc_keep_left_ms(6000, US(60000)));
    /* a clock that went back gives no more than the request had */
    TEST_ASSERT_EQUAL_INT(6000, hc_keep_left_ms(6000, US(-5000)));
}

/* 2026-12-17, over an ESPNetLink: a reply takes a second there, and a fixed
   wait of two called a connection dead that was only slow */
void test_keep_slow_network(void)
{
    http_client_keep_t k = { 0 };

    /* LTE: longer than at home, and time left for the second try */
    TEST_ASSERT_EQUAL_INT(2880, hc_keep_ack_ms(6000, 960));
    TEST_ASSERT_EQUAL_INT(3000, hc_keep_ack_ms(6000, 1300));
    TEST_ASSERT_EQUAL_INT(3000, hc_keep_ack_ms(6000, UINT16_MAX));
    TEST_ASSERT_EQUAL_INT(500, hc_keep_ack_ms(1000, 960));

    /* the first reply counts at once, a slower one too */
    hc_keep_note_reply(&k, 960);
    TEST_ASSERT_EQUAL_UINT16(960, k.reply_ms);
    hc_keep_note_reply(&k, 1400);
    TEST_ASSERT_EQUAL_UINT16(1400, k.reply_ms);

    /* one quick reply does not make the network quick, many do */
    hc_keep_note_reply(&k, 1000);
    TEST_ASSERT_EQUAL_UINT16(1300, k.reply_ms);

    for (int i = 0; i < 40; i++)
    {
        hc_keep_note_reply(&k, 20);
    }

    TEST_ASSERT_EQUAL_UINT16(20, k.reply_ms);

    /* no sum runs over */
    hc_keep_note_reply(&k, -5);
    TEST_ASSERT_EQUAL_UINT16(15, k.reply_ms);
    hc_keep_note_reply(&k, 1000000);
    TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, k.reply_ms);
}
