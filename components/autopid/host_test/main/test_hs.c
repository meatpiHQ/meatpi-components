/**
 * @file test_hs.c
 * @brief The car's own bus's filters read by WiCAN's CAN interface
 *        (autopid_hs.h, GitHub issue #1109): which filters it feeds, the
 *        one subscription per id width, the filter a frame feeds, and when
 *        a frame is evaluated. The ids are a 2012 Volt's (the odometer
 *        broadcast 0x120 on the car's bus, single-wire frames beside it).
 */
#include <string.h>

#include "unity.h"

#include "autopid_bus.h"
#include "autopid_hs.h"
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

/* the subscription lets every wanted id through */
static bool passes(uint32_t id, uint32_t filter, uint32_t mask)
{
    return (id & mask) == filter;
}

static void test_hs_which_filters(void)
{
    /* the odometer (no bus = the car's own), the same written out, a
       single-wire frame, one that is off, one on the car's bus 29-bit */
    load("{\"filters\":["
         "{\"frame_id\":288," PRM("odo") "},"
         "{\"frame_id\":296,\"bus\":\"obd\"," PRM("gear") "},"
         "{\"frame_id\":275873856,\"bus\":\"sw\",\"ext\":true," PRM("lock") "},"
         "{\"frame_id\":801,\"enabled\":false," PRM("off") "},"
         "{\"frame_id\":419360256,\"ext\":true," PRM("j") "}]}");

    TEST_ASSERT_TRUE(ap_hs_filter(&s_cfg, &s_st, 0));
    TEST_ASSERT_TRUE(ap_hs_filter(&s_cfg, &s_st, 1));
    TEST_ASSERT_FALSE(ap_hs_filter(&s_cfg, &s_st, 2)); /* single-wire */
    TEST_ASSERT_FALSE(ap_hs_filter(&s_cfg, &s_st, 3)); /* off */
    TEST_ASSERT_TRUE(ap_hs_filter(&s_cfg, &s_st, 4));

    /* 11-bit: 0x120 and 0x128 share all bits but 0x008 */
    uint32_t filter = 0, mask = 0;

    TEST_ASSERT_TRUE(ap_hs_mask(&s_cfg, &s_st, false, &filter, &mask));
    TEST_ASSERT_EQUAL_HEX32(0x7F7, mask);
    TEST_ASSERT_EQUAL_HEX32(0x120, filter);
    TEST_ASSERT_TRUE(passes(0x120, filter, mask));
    TEST_ASSERT_TRUE(passes(0x128, filter, mask));
    TEST_ASSERT_FALSE(passes(0x7E8, filter, mask)); /* a reply: not ours */
    TEST_ASSERT_FALSE(passes(0x321, filter, mask)); /* the one that is off */

    /* 29-bit: the one of the car's bus alone, not the single-wire one */
    TEST_ASSERT_TRUE(ap_hs_mask(&s_cfg, &s_st, true, &filter, &mask));
    TEST_ASSERT_EQUAL_HEX32(0x1FFFFFFF, mask);
    TEST_ASSERT_EQUAL_HEX32(419360256, filter);

    /* the frame's filter, by id and width */
    TEST_ASSERT_EQUAL(0, ap_hs_match(&s_cfg, &s_st, 0x120, false, 0));
    TEST_ASSERT_EQUAL(1, ap_hs_match(&s_cfg, &s_st, 0x128, false, 0));
    TEST_ASSERT_EQUAL(-1, ap_hs_match(&s_cfg, &s_st, 0x120, false, 1));
    TEST_ASSERT_EQUAL(-1, ap_hs_match(&s_cfg, &s_st, 0x120, true, 0));
    TEST_ASSERT_EQUAL(-1, ap_hs_match(&s_cfg, &s_st, 0x321, false, 0));
    TEST_ASSERT_EQUAL(-1, ap_hs_match(&s_cfg, &s_st, 275873856, true, 0));
    TEST_ASSERT_EQUAL(4, ap_hs_match(&s_cfg, &s_st, 419360256, true, 0));
}

static void test_hs_nothing_to_feed(void)
{
    uint32_t filter = 1, mask = 1;

    /* only single-wire filters: no subscription of either width */
    load("{\"filters\":["
         "{\"frame_id\":275873856,\"bus\":\"sw\",\"ext\":true," PRM("lock") "}"
         "]}");
    TEST_ASSERT_FALSE(ap_hs_mask(&s_cfg, &s_st, false, &filter, &mask));
    TEST_ASSERT_FALSE(ap_hs_mask(&s_cfg, &s_st, true, &filter, &mask));

    /* the odometer's group switched off: none either */
    load("{\"groups\":[{\"name\":\"drive\",\"enabled\":false}],"
         "\"filters\":[{\"frame_id\":288,\"group\":\"drive\"," PRM("odo")
         "}]}");
    TEST_ASSERT_FALSE(ap_hs_filter(&s_cfg, &s_st, 0));
    TEST_ASSERT_FALSE(ap_hs_mask(&s_cfg, &s_st, false, &filter, &mask));
    TEST_ASSERT_EQUAL(-1, ap_hs_match(&s_cfg, &s_st, 0x120, false, 0));

    /* one id alone: every bit of it */
    load("{\"filters\":[{\"frame_id\":288," PRM("odo") "}]}");
    TEST_ASSERT_TRUE(ap_hs_mask(&s_cfg, &s_st, false, &filter, &mask));
    TEST_ASSERT_EQUAL_HEX32(0x7FF, mask);
    TEST_ASSERT_EQUAL_HEX32(0x120, filter);
}

static void test_hs_due(void)
{
    ap_hs_seen_t seen = { 0 };
    const uint8_t locked[] = { 0x00, 0x82 }, unlocked[] = { 0x00, 0x86 };
    int64_t t = 1000000;

    /* the first frame, then the same bytes four times a second: once a
       second (period 0) */
    TEST_ASSERT_TRUE(ap_hs_due(&seen, locked, 2, 0, t));
    TEST_ASSERT_FALSE(ap_hs_due(&seen, locked, 2, 0, t + 250000));
    TEST_ASSERT_FALSE(ap_hs_due(&seen, locked, 2, 0, t + 999999));
    TEST_ASSERT_TRUE(ap_hs_due(&seen, locked, 2, 0, t + 1000000));

    /* a change goes out at once, whatever the period */
    TEST_ASSERT_TRUE(ap_hs_due(&seen, unlocked, 2, 45000, t + 1000001));
    TEST_ASSERT_FALSE(ap_hs_due(&seen, unlocked, 2, 45000, t + 30000000));
    TEST_ASSERT_TRUE(ap_hs_due(&seen, unlocked, 2, 45000, t + 46000001));

    /* fewer bytes is a change too */
    TEST_ASSERT_TRUE(ap_hs_due(&seen, unlocked, 1, 45000, t + 46000002));
}

void run_hs_tests(void)
{
    RUN_TEST(test_hs_which_filters);
    RUN_TEST(test_hs_nothing_to_feed);
    RUN_TEST(test_hs_due);
}
