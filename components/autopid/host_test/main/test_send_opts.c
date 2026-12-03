/**
 * @file test_send_opts.c
 * @brief can.send's request options (autopid_send.h), out of test_send.c
 *        for its 700 lines (2026-12-02): `listen_ms` (2026-11-28, the chip
 *        listening after the last frame) and `wait_ms` (2026-12-02, the
 *        chip's wait for each frame's answer).
 */
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "autopid_private.h"
#include "autopid_send.h"

static ap_send_req_t s_req;
static char s_err[200];

static bool parse(const char *json)
{
    cJSON *o = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL_MESSAGE(o, json);
    s_err[0] = '\0';

    bool ok = ap_send_parse(o, &s_req, s_err, sizeof(s_err));

    cJSON_Delete(o);
    return ok;
}

/* 2026-11-28: listen_ms, the chip listening after the last frame (a lock's
   state is a broadcast sent once, about 100-500 ms after the command) */
static void test_send_listen_ms(void)
{
    /* the car's lock sequence as one request, with its listen */
    TEST_ASSERT_TRUE_MESSAGE(
        parse("{\"bus\":\"sw\",\"listen_ms\":2000,\"frames\":["
              "{\"id\":\"100\",\"data\":\"00\",\"wake\":true,"
              "\"gap_ms\":300},"
              "{\"id\":\"1024E097\",\"data\":\"0001FF\"}]}"),
        s_err);
    TEST_ASSERT_EQUAL(2000, s_req.listen_ms);
    TEST_ASSERT_EQUAL(2, s_req.n);

    /* the single-frame form, ms and ch, the bounds; 0 = none */
    TEST_ASSERT_TRUE(parse("{\"bus\":\"ms\",\"id\":\"7DF\",\"data\":\"01\","
                           "\"listen_ms\":5000}"));
    TEST_ASSERT_EQUAL(5000, s_req.listen_ms);
    TEST_ASSERT_TRUE(parse("{\"bus\":\"ch\",\"id\":\"7DF\",\"data\":\"01\","
                           "\"listen_ms\":1}"));
    TEST_ASSERT_EQUAL(1, s_req.listen_ms);
    TEST_ASSERT_TRUE(parse("{\"bus\":\"sw\",\"id\":\"100\",\"data\":\"00\"}"));
    TEST_ASSERT_EQUAL(0, s_req.listen_ms);

    /* 0 is "none" on every bus, can and obd too */
    TEST_ASSERT_TRUE(parse("{\"bus\":\"can\",\"id\":\"7DF\",\"data\":\"01\","
                           "\"listen_ms\":0}"));
    TEST_ASSERT_EQUAL(0, s_req.listen_ms);

    /* out of range, not a number, a bus the park does not listen on */
    const char *refused[] =
    {
        "{\"bus\":\"sw\",\"id\":\"100\",\"data\":\"00\",\"listen_ms\":5001}",
        "{\"bus\":\"sw\",\"id\":\"100\",\"data\":\"00\",\"listen_ms\":-1}",
        "{\"bus\":\"sw\",\"id\":\"100\",\"data\":\"00\",\"listen_ms\":\"2000\"}",
        "{\"bus\":\"can\",\"id\":\"7DF\",\"data\":\"01\",\"listen_ms\":500}",
        "{\"bus\":\"obd\",\"id\":\"7DF\",\"data\":\"01\",\"listen_ms\":500}",
        "{\"bus\":\"sw\",\"id\":\"100\",\"data\":\"00\",\"listen_ms\":0.5}",
        "{\"bus\":\"sw\",\"id\":\"100\",\"data\":\"00\",\"listen_ms\":200.5}",
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
    {
        TEST_ASSERT_FALSE_MESSAGE(parse(refused[i]), refused[i]);
        TEST_ASSERT_EQUAL_STRING("listen_ms needs bus ms, sw or ch, and whole "
                                 "ms 0 to 5000", s_err);
    }

    /* a key of the request, not of a frame */
    TEST_ASSERT_FALSE(parse("{\"bus\":\"sw\",\"frames\":["
                            "{\"id\":\"100\",\"data\":\"00\","
                            "\"listen_ms\":500}]}"));
    TEST_ASSERT_NOT_NULL(strstr(s_err, "frame 1: unknown key \"listen_ms\""));
}

/* 2026-12-02: wait_ms, how long the chip waits for each frame's answer (a
   GM body control module read after a remote command said NO DATA in the
   setup's 100 ms) */
static void test_send_wait_ms(void)
{
    /* the read of the issue: one frame through the chip on the car's bus */
    TEST_ASSERT_TRUE_MESSAGE(
        parse("{\"bus\":\"obd\",\"id\":\"241\","
              "\"data\":\"0322809000000000\",\"wait_ms\":300}"), s_err);
    TEST_ASSERT_EQUAL(300, s_req.wait_ms);

    /* the frames form, the other chip buses, the bounds; 0 or absent = none */
    TEST_ASSERT_TRUE(parse("{\"bus\":\"sw\",\"wait_ms\":1020,\"frames\":["
                           "{\"id\":\"100\",\"data\":\"00\"}]}"));
    TEST_ASSERT_EQUAL(1020, s_req.wait_ms);
    TEST_ASSERT_TRUE(parse("{\"bus\":\"ms\",\"id\":\"7DF\",\"data\":\"01\","
                           "\"wait_ms\":4}"));
    TEST_ASSERT_EQUAL(4, s_req.wait_ms);
    TEST_ASSERT_TRUE(parse("{\"bus\":\"ch\",\"id\":\"7DF\",\"data\":\"01\"}"));
    TEST_ASSERT_EQUAL(0, s_req.wait_ms);
    TEST_ASSERT_TRUE(parse("{\"bus\":\"can\",\"id\":\"7DF\",\"data\":\"01\","
                           "\"wait_ms\":0}"));
    TEST_ASSERT_EQUAL(0, s_req.wait_ms);

    const char *refused[] =
    {
        "{\"bus\":\"obd\",\"id\":\"7DF\",\"data\":\"01\",\"wait_ms\":1021}",
        "{\"bus\":\"obd\",\"id\":\"7DF\",\"data\":\"01\",\"wait_ms\":3}",
        "{\"bus\":\"obd\",\"id\":\"7DF\",\"data\":\"01\",\"wait_ms\":-4}",
        "{\"bus\":\"obd\",\"id\":\"7DF\",\"data\":\"01\",\"wait_ms\":\"300\"}",
        "{\"bus\":\"can\",\"id\":\"7DF\",\"data\":\"01\",\"wait_ms\":300}",
        "{\"bus\":\"obd\",\"id\":\"7DF\",\"data\":\"01\",\"wait_ms\":4.9}",
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
    {
        TEST_ASSERT_FALSE_MESSAGE(parse(refused[i]), refused[i]);
        TEST_ASSERT_EQUAL_STRING("wait_ms needs bus obd, ms, sw or ch, and whole "
                                 "ms 4 to 1020 (the chip waits in 4 ms steps)",
                                 s_err);
    }

    /* a key of the request, not of a frame */
    TEST_ASSERT_FALSE(parse("{\"bus\":\"sw\",\"frames\":["
                            "{\"id\":\"100\",\"data\":\"00\","
                            "\"wait_ms\":300}]}"));
    TEST_ASSERT_NOT_NULL(strstr(s_err, "frame 1: unknown key \"wait_ms\""));

    /* the word: 4 ms steps rounded up, never shorter than asked */
    char w[12];

    TEST_ASSERT_EQUAL(6, ap_send_wait_word(300, w, sizeof(w)));
    TEST_ASSERT_EQUAL_STRING("ATST4B", w);
    (void)ap_send_wait_word(100, w, sizeof(w));
    TEST_ASSERT_EQUAL_STRING("ATST19", w); /* the setup's own */
    (void)ap_send_wait_word(301, w, sizeof(w));
    TEST_ASSERT_EQUAL_STRING("ATST4C", w);
    (void)ap_send_wait_word(4, w, sizeof(w));
    TEST_ASSERT_EQUAL_STRING("ATST01", w);
    (void)ap_send_wait_word(1020, w, sizeof(w));
    TEST_ASSERT_EQUAL_STRING("ATSTFF", w);
    TEST_ASSERT_EQUAL(0, ap_send_wait_word(300, w, 6)); /* no room */

    /* a RAM word the restore undoes, as the setup's ATST19 */
    TEST_ASSERT_EQUAL(ap_chain_sets("ATST19"), ap_chain_sets("ATST4B"));
}

void run_send_opts_tests(void)
{
    RUN_TEST(test_send_listen_ms);
    RUN_TEST(test_send_wait_ms);
}
