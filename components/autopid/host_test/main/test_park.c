/**
 * @file test_park.c
 * @brief The chip parked on a second bus (autopid_park.h, GitHub issue
 *        #1093): when it may park, where, which filter a monitor line
 *        feeds, the line splitter, and when a filter's frame is evaluated.
 *        The frames are a 2012 Volt's single-wire ones (lock state, fob
 *        button, tires) as the chip's monitor prints them.
 */
#include <string.h>

#include "unity.h"

#include "autopid_bus.h"
#include "autopid_park.h"
#include "autopid_private.h"

/* ~1 MB (the 2048-parameter pool): static, never on the task stack */
static ap_config_t s_cfg;
static ap_sched_t s_st;

#define PRM(n) "\"parameters\":[{\"name\":\"" n "\",\"expression\":\"B0\"}]"

static void load(const char *json)
{
    char err[96] = "";

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              ap_config_parse(json, &s_cfg, err, sizeof(err)),
                              err);
    memset(&s_st, 0, sizeof(s_st));
    ap_sched_reset(&s_st, &s_cfg, 0);
    s_st.type_enabled[AP_PID_STD] = true;
    s_st.type_enabled[AP_PID_CUSTOM] = true;
    s_st.type_enabled[AP_PID_SPECIFIC] = true;
}

static void test_park_may(void)
{
    const ap_park_in_t ok = { .on = true, .enabled = true,
                              .paused_voltage = true, .key = 0x8300 };

    TEST_ASSERT_TRUE(ap_park_may(&ok));

    /* each one alone keeps the chip where it is */
    ap_park_in_t in;

    in = ok; in.on = false;           TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.enabled = false;      TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.paused_voltage = false;
    TEST_ASSERT_FALSE(ap_park_may(&in)); /* the chip polls the car's bus */
    in = ok; in.pause_all = true;     TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.busy = true;          TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.client = true;        TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.sleeping = true;      TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.waiters = true;       TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.backoff = true;       TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.key = 0;              TEST_ASSERT_FALSE(ap_park_may(&in));

    /* no row for the chip on the car's bus (2026-11-26, a group's `when`
       shut it, autopid_gate.h): it parks without the pause, and
       pause_mode "all" (a word about the pause) does not stop that */
    in = ok; in.paused_voltage = false; in.quiet = true;
    TEST_ASSERT_TRUE(ap_park_may(&in));
    in.pause_all = true;              TEST_ASSERT_TRUE(ap_park_may(&in));
    in.client = true;                 TEST_ASSERT_FALSE(ap_park_may(&in));
    in = ok; in.paused_voltage = false; in.quiet = true; in.key = 0;
    TEST_ASSERT_FALSE(ap_park_may(&in)); /* no filter of that bus to feed */

    /* the pause and "all": nothing listens, quiet or not */
    in = ok; in.quiet = true; in.pause_all = true;
    TEST_ASSERT_FALSE(ap_park_may(&in));
}

static void test_park_where_and_which_filter(void)
{
    /* lock state and fob button on single-wire, the odometer on the car's
       own bus, a single-wire filter that is off, one on MS CAN */
    load("{\"filters\":["
         "{\"frame_id\":288," PRM("odo") "},"
         "{\"frame_id\":275873856,\"bus\":\"sw\",\"ext\":true," PRM("lock") "},"
         "{\"frame_id\":270925888,\"bus\":\"sw\",\"ext\":true," PRM("fob") "},"
         "{\"frame_id\":272449600,\"bus\":\"sw\",\"ext\":true,"
         "\"enabled\":false," PRM("tire") "},"
         "{\"frame_id\":1234,\"bus\":\"ms\"," PRM("door") "}]}");

    uint16_t sw = ap_park_bus_key(&s_cfg, &s_st, AP_BUS_SW);

    TEST_ASSERT_EQUAL_HEX16(AP_BUS_KEY(AP_BUS_SW, 0) | AP_BUS_KEY_EXT, sw);
    TEST_ASSERT_EQUAL_HEX16(AP_BUS_KEY(AP_BUS_MS, 0),
                            ap_park_bus_key(&s_cfg, &s_st, AP_BUS_MS));
    TEST_ASSERT_EQUAL_HEX16(0, ap_park_bus_key(&s_cfg, &s_st, AP_BUS_CH));
    TEST_ASSERT_EQUAL_HEX16(0, ap_park_bus_key(&s_cfg, &s_st, AP_BUS_OBD));

    uint8_t d[AP_PAYLOAD_MAX];
    size_t n = 0;
    const char *lock = "10718040 00 86";
    const char *fob = "10 26 00 40 04"; /* the id split into byte tokens */

    /* the lock frame feeds the lock filter, B0 = the first data byte */
    TEST_ASSERT_EQUAL(1, ap_park_match(&s_cfg, &s_st, sw, lock, strlen(lock),
                                       0, d, sizeof(d), &n));
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL_HEX8(0x86, d[1]);
    TEST_ASSERT_EQUAL(-1, ap_park_match(&s_cfg, &s_st, sw, lock, strlen(lock),
                                        2, d, sizeof(d), &n));
    TEST_ASSERT_EQUAL(2, ap_park_match(&s_cfg, &s_st, sw, fob, strlen(fob), 0,
                                       d, sizeof(d), &n));
    TEST_ASSERT_EQUAL_HEX8(0x04, d[0]);

    /* a filter that is off, one of the car's bus, an id nobody wants,
       chip lines, a key of no park: nothing */
    const char *tire = "103D4040 24 24 3A 3C 3B 41";
    const char *odo = "120 00 B0 C9 69 00";

    TEST_ASSERT_EQUAL(-1, ap_park_match(&s_cfg, &s_st, sw, tire, strlen(tire),
                                        0, d, sizeof(d), &n));
    TEST_ASSERT_EQUAL(-1, ap_park_match(&s_cfg, &s_st, sw, odo, strlen(odo),
                                        0, d, sizeof(d), &n));
    TEST_ASSERT_EQUAL(-1, ap_park_match(&s_cfg, &s_st, sw, "10AAAAAA 01", 11,
                                        0, d, sizeof(d), &n));
    TEST_ASSERT_EQUAL(-1, ap_park_match(&s_cfg, &s_st, sw, "STOPPED", 7, 0, d,
                                        sizeof(d), &n));
    TEST_ASSERT_EQUAL(-1, ap_park_match(&s_cfg, &s_st, 0, lock, strlen(lock),
                                        0, d, sizeof(d), &n));

    /* the group of the single-wire filters switched off: no park there */
    load("{\"groups\":[{\"name\":\"locks\",\"enabled\":false}],"
         "\"filters\":["
         "{\"frame_id\":275873856,\"bus\":\"sw\",\"ext\":true,"
         "\"group\":\"locks\"," PRM("lock") "}]}");
    TEST_ASSERT_EQUAL_HEX16(0, ap_park_bus_key(&s_cfg, &s_st, AP_BUS_SW));
    TEST_ASSERT_EQUAL(-1, ap_park_match(&s_cfg, &s_st,
                                        AP_BUS_KEY(AP_BUS_SW, 0) |
                                            AP_BUS_KEY_EXT,
                                        lock, strlen(lock), 0, d, sizeof(d),
                                        &n));
}

static void test_park_lines(void)
{
    ap_park_lines_t st;
    size_t used = 0;
    bool prompt = false;
    const char *two = "10718040 00 86\r10260040 04\r";

    ap_park_lines_init(&st);

    /* two lines in one chunk: one at a time, the rest fed again */
    TEST_ASSERT_TRUE(ap_park_lines_feed(&st, (const uint8_t *)two,
                                        strlen(two), &used, &prompt));
    TEST_ASSERT_EQUAL_STRING("10718040 00 86", st.line);
    TEST_ASSERT_EQUAL(14, st.n);
    TEST_ASSERT_EQUAL(15, used);
    TEST_ASSERT_TRUE(ap_park_lines_feed(&st, (const uint8_t *)two + used,
                                        strlen(two) - used, &used, &prompt));
    TEST_ASSERT_EQUAL_STRING("10260040 04", st.line);
    TEST_ASSERT_FALSE(prompt);

    /* a line cut across chunks, CR LF, a blank line */
    TEST_ASSERT_FALSE(ap_park_lines_feed(&st, (const uint8_t *)"103D40", 6,
                                         &used, &prompt));
    TEST_ASSERT_EQUAL(6, used);
    TEST_ASSERT_TRUE(ap_park_lines_feed(&st, (const uint8_t *)"40 24\r\n", 7,
                                        &used, &prompt));
    TEST_ASSERT_EQUAL_STRING("103D4040 24", st.line);
    TEST_ASSERT_FALSE(ap_park_lines_feed(&st, (const uint8_t *)"\n\r\n", 3,
                                         &used, &prompt));

    /* the monitor stopped: STOPPED, then the prompt */
    const char *stop = "STOPPED\r\r>";

    TEST_ASSERT_TRUE(ap_park_lines_feed(&st, (const uint8_t *)stop,
                                        strlen(stop), &used, &prompt));
    TEST_ASSERT_EQUAL_STRING("STOPPED", st.line);
    TEST_ASSERT_FALSE(ap_park_lines_feed(&st, (const uint8_t *)stop + used,
                                         strlen(stop) - used, &used,
                                         &prompt));
    TEST_ASSERT_TRUE(prompt);

    /* a line longer than any frame is dropped whole; the next one reads */
    char longl[400];

    memset(longl, 'A', sizeof(longl));
    longl[sizeof(longl) - 1] = '\r';
    prompt = false;
    TEST_ASSERT_FALSE(ap_park_lines_feed(&st, (const uint8_t *)longl,
                                         sizeof(longl), &used, &prompt));
    TEST_ASSERT_TRUE(ap_park_lines_feed(&st, (const uint8_t *)"120 01\r", 7,
                                        &used, &prompt));
    TEST_ASSERT_EQUAL_STRING("120 01", st.line);
    TEST_ASSERT_FALSE(prompt);
}

static void test_park_due(void)
{
    ap_park_seen_t seen = { 0 };
    const uint8_t locked[] = { 0x00, 0x82 }, unlocked[] = { 0x00, 0x86 };
    int64_t t = 1000000;

    /* the first frame, then the same bytes four times a second: once a
       second (period 0) */
    TEST_ASSERT_TRUE(ap_park_due(&seen, locked, 2, 0, t));
    TEST_ASSERT_FALSE(ap_park_due(&seen, locked, 2, 0, t + 250000));
    TEST_ASSERT_FALSE(ap_park_due(&seen, locked, 2, 0, t + 999999));
    TEST_ASSERT_TRUE(ap_park_due(&seen, locked, 2, 0, t + 1000000));

    /* a change goes out at once, whatever the period */
    TEST_ASSERT_TRUE(ap_park_due(&seen, unlocked, 2, 45000, t + 1000001));
    TEST_ASSERT_FALSE(ap_park_due(&seen, unlocked, 2, 45000, t + 30000000));
    TEST_ASSERT_TRUE(ap_park_due(&seen, unlocked, 2, 45000, t + 46000001));

    /* fewer bytes is a change too */
    TEST_ASSERT_TRUE(ap_park_due(&seen, unlocked, 1, 45000, t + 46000002));
}

/* 2026-11-25, after GitHub issue #1078: an app that writes while the park
   holds the chip's turn waits in the driver, and the park ends for it */
static void test_park_app_waits(void)
{
    /* the app wrote a moment ago, or its monitor runs (0): hand over */
    TEST_ASSERT_TRUE(ap_park_app_waits(true, true, 5));
    TEST_ASSERT_TRUE(ap_park_app_waits(true, true, 0));
    TEST_ASSERT_TRUE(ap_park_app_waits(true, true, AP_CLIENT_YIELD_MS - 1));

    /* no app inside its hold: listen on */
    TEST_ASSERT_FALSE(ap_park_app_waits(true, true, AP_CLIENT_YIELD_MS));
    TEST_ASSERT_FALSE(ap_park_app_waits(true, true, UINT32_MAX));

    /* no turn: the app's byte is on the wire, the monitor ends by itself;
       no client clock: no app to wait for */
    TEST_ASSERT_FALSE(ap_park_app_waits(false, true, 5));
    TEST_ASSERT_FALSE(ap_park_app_waits(true, false, 5));
}

void run_park_tests(void)
{
    RUN_TEST(test_park_may);
    RUN_TEST(test_park_where_and_which_filter);
    RUN_TEST(test_park_lines);
    RUN_TEST(test_park_due);
    RUN_TEST(test_park_app_waits);
}
