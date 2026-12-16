/**
 * @file test_main.c
 * @brief Host tests for imu_manager's pure layers: the activity state
 *        machine (SMD debounce, stationary timeout, tick-clock wrap),
 *        the WOM publish throttle, the chip's link state (lost after
 *        five failed polls in a row, asked once per 30 s while lost,
 *        back at the first answer) and the settings migrations
 *        (v1 WoM-only / v2 SMD-only -> v3 both).
 *        Expected output: 15 Tests 0 Failures 0 Ignored.
 */
#include "unity.h"

#include "cJSON.h"

#include "imu_manager_private.h"

#define STATIONARY 0
#define ACTIVE     1

static imu_policy_t s_p;

void setUp(void)
{
    imu_policy_init(&s_p, 3000, 500, 1000);
}

void tearDown(void)
{
}

static void test_starts_stationary(void)
{
    TEST_ASSERT_EQUAL_INT(STATIONARY, imu_policy_on_tick(&s_p, 1200));
}

static void test_motion_goes_active(void)
{
    TEST_ASSERT_EQUAL_INT(ACTIVE, imu_policy_on_motion(&s_p, 2000));
    TEST_ASSERT_EQUAL_INT(ACTIVE, imu_policy_on_tick(&s_p, 2200));
}

static void test_stationary_after_timeout(void)
{
    imu_policy_on_motion(&s_p, 2000);
    TEST_ASSERT_EQUAL_INT(ACTIVE, imu_policy_on_tick(&s_p, 4999));
    TEST_ASSERT_EQUAL_INT(STATIONARY, imu_policy_on_tick(&s_p, 5000));
}

static void test_motion_extends_active(void)
{
    imu_policy_on_motion(&s_p, 2000);
    imu_policy_on_motion(&s_p, 4500); /* re-arms the timeout */
    TEST_ASSERT_EQUAL_INT(ACTIVE, imu_policy_on_tick(&s_p, 7499));
    TEST_ASSERT_EQUAL_INT(STATIONARY, imu_policy_on_tick(&s_p, 7500));
}

static void test_tick_clock_wrap(void)
{
    /* motion just before uint32 wrap; timeout expires just after */
    imu_policy_on_motion(&s_p, 0xFFFFFC00u);
    TEST_ASSERT_EQUAL_INT(ACTIVE, imu_policy_on_tick(&s_p, 0xFFFFFF00u));
    TEST_ASSERT_EQUAL_INT(ACTIVE, imu_policy_on_tick(&s_p, 0x00000100u));
    TEST_ASSERT_EQUAL_INT(STATIONARY, imu_policy_on_tick(&s_p, 0x00000800u));
}

static void test_wom_gate_throttles(void)
{
    /* first WOM always publishes; repeats inside the window are eaten */
    TEST_ASSERT_TRUE(imu_policy_wom_gate(&s_p, 1100));
    TEST_ASSERT_FALSE(imu_policy_wom_gate(&s_p, 1200));
    TEST_ASSERT_FALSE(imu_policy_wom_gate(&s_p, 1599));
    TEST_ASSERT_TRUE(imu_policy_wom_gate(&s_p, 1600));
    TEST_ASSERT_FALSE(imu_policy_wom_gate(&s_p, 1900));
}

static void test_wom_gate_clock_wrap(void)
{
    TEST_ASSERT_TRUE(imu_policy_wom_gate(&s_p, 0xFFFFFF00u));
    TEST_ASSERT_FALSE(imu_policy_wom_gate(&s_p, 0xFFFFFFF0u));
    TEST_ASSERT_TRUE(imu_policy_wom_gate(&s_p, 0x00000200u));
}

/* ---- the chip's link: setUp starts the policy at 1000 ms ------------------- */

static void test_link_lost_after_failures_in_a_row(void)
{
    uint32_t now = 1000;

    for (int i = 1; i < IMU_LINK_LOST_AFTER; i++)
    {
        now += 200;
        TEST_ASSERT_EQUAL_INT(IMU_LINK_SAME,
                              imu_policy_on_poll(&s_p, false, now));
        TEST_ASSERT_TRUE(imu_policy_poll_due(&s_p, now + 200));
    }

    /* said once: the poll that makes it lost, not the ones after it */
    TEST_ASSERT_EQUAL_INT(IMU_LINK_LOST,
                          imu_policy_on_poll(&s_p, false, now + 200));
    TEST_ASSERT_EQUAL_INT(IMU_LINK_SAME,
                          imu_policy_on_poll(&s_p, false, now + 400));
}

static void test_link_an_answer_resets_the_count(void)
{
    /* four failures, an answer, four failures: never five in a row */
    for (int round = 0; round < 2; round++)
    {
        for (int i = 1; i < IMU_LINK_LOST_AFTER; i++)
        {
            TEST_ASSERT_EQUAL_INT(IMU_LINK_SAME,
                                  imu_policy_on_poll(&s_p, false, 1200));
        }

        TEST_ASSERT_EQUAL_INT(IMU_LINK_SAME,
                              imu_policy_on_poll(&s_p, true, 1400));
    }

    TEST_ASSERT_TRUE(imu_policy_poll_due(&s_p, 1400));
}

static void lose_the_link(uint32_t at_ms)
{
    for (int i = 1; i < IMU_LINK_LOST_AFTER; i++)
    {
        imu_policy_on_poll(&s_p, false, at_ms);
    }

    TEST_ASSERT_EQUAL_INT(IMU_LINK_LOST,
                          imu_policy_on_poll(&s_p, false, at_ms));
}

static void test_link_lost_is_asked_once_per_retry_period(void)
{
    lose_the_link(2000);

    TEST_ASSERT_FALSE(imu_policy_poll_due(&s_p, 2000));
    TEST_ASSERT_FALSE(imu_policy_poll_due(&s_p, 2200));
    TEST_ASSERT_FALSE(imu_policy_poll_due(&s_p, 2000 + IMU_LINK_RETRY_MS - 1));
    TEST_ASSERT_TRUE(imu_policy_poll_due(&s_p, 2000 + IMU_LINK_RETRY_MS));

    /* a retry that fails starts the next period, and says nothing */
    TEST_ASSERT_EQUAL_INT(
        IMU_LINK_SAME,
        imu_policy_on_poll(&s_p, false, 2000 + IMU_LINK_RETRY_MS));
    TEST_ASSERT_FALSE(
        imu_policy_poll_due(&s_p, 2000 + 2 * IMU_LINK_RETRY_MS - 1));
    TEST_ASSERT_TRUE(
        imu_policy_poll_due(&s_p, 2000 + 2 * IMU_LINK_RETRY_MS));
}

static void test_link_back_at_the_first_answer(void)
{
    lose_the_link(2000);

    uint32_t now = 2000 + IMU_LINK_RETRY_MS;

    TEST_ASSERT_EQUAL_INT(IMU_LINK_BACK, imu_policy_on_poll(&s_p, true, now));

    /* said once, polled at every tick again, and lost again only after
       the full count of failures */
    TEST_ASSERT_EQUAL_INT(IMU_LINK_SAME,
                          imu_policy_on_poll(&s_p, true, now + 200));
    TEST_ASSERT_TRUE(imu_policy_poll_due(&s_p, now + 400));

    for (int i = 1; i < IMU_LINK_LOST_AFTER; i++)
    {
        TEST_ASSERT_EQUAL_INT(IMU_LINK_SAME,
                              imu_policy_on_poll(&s_p, false, now + 600));
    }

    TEST_ASSERT_EQUAL_INT(IMU_LINK_LOST,
                          imu_policy_on_poll(&s_p, false, now + 800));
}

static void test_link_retry_clock_wrap(void)
{
    /* lost just before the uint32 wrap; the retry is due just after */
    uint32_t lost_at = 0xFFFFFFFFu - 1000u;

    lose_the_link(lost_at);
    TEST_ASSERT_FALSE(imu_policy_poll_due(&s_p, 0xFFFFFFFFu));
    TEST_ASSERT_FALSE(imu_policy_poll_due(&s_p, 100u));
    TEST_ASSERT_FALSE(
        imu_policy_poll_due(&s_p, lost_at + IMU_LINK_RETRY_MS - 1u));
    TEST_ASSERT_TRUE(imu_policy_poll_due(&s_p, lost_at + IMU_LINK_RETRY_MS));
}

static void test_link_does_not_touch_the_activity_state(void)
{
    /* the activity state times out on time while the chip is lost */
    imu_policy_on_motion(&s_p, 2000);
    lose_the_link(2400);
    TEST_ASSERT_EQUAL_INT(ACTIVE, imu_policy_on_tick(&s_p, 4999));
    TEST_ASSERT_EQUAL_INT(STATIONARY, imu_policy_on_tick(&s_p, 5000));
}

static void test_migrate_v1_v2_keys_survive(void)
{
    /* v3 runs both detectors, so BOTH historical shapes pass through
     * intact: validation fills the new keys from schema defaults */
    cJSON *v1 = cJSON_Parse("{\"enabled\":true,\"wom_threshold\":8,"
                            "\"stationary_s\":3}");
    cJSON *v2 = cJSON_Parse("{\"enabled\":true,\"smd_sensitivity\":2,"
                            "\"stationary_s\":3}");

    TEST_ASSERT_EQUAL(ESP_OK, imu_settings_migrate(1, v1));
    TEST_ASSERT_EQUAL_INT(8,
        cJSON_GetObjectItemCaseSensitive(v1, "wom_threshold")->valueint);
    TEST_ASSERT_EQUAL(ESP_OK, imu_settings_migrate(2, v2));
    TEST_ASSERT_EQUAL_INT(2,
        cJSON_GetObjectItemCaseSensitive(v2, "smd_sensitivity")->valueint);
    cJSON_Delete(v1);
    cJSON_Delete(v2);
}

static void test_migrate_bad_input(void)
{
    cJSON *s = cJSON_Parse("{\"enabled\":true}");

    TEST_ASSERT_EQUAL(ESP_OK, imu_settings_migrate(3, s));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_VERSION, imu_settings_migrate(0, s));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, imu_settings_migrate(1, NULL));
    cJSON_Delete(s);
}

/* the shaker firmware's pure layers: test_shaker.c */
void run_shaker_tests(void);

/* the live data: level, forward, the car's values (test_car.c) and the
 * frames (test_frame.c) */
void run_car_tests(void);
void run_frame_tests(void);

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_starts_stationary);
    RUN_TEST(test_motion_goes_active);
    RUN_TEST(test_stationary_after_timeout);
    RUN_TEST(test_motion_extends_active);
    RUN_TEST(test_tick_clock_wrap);
    RUN_TEST(test_wom_gate_throttles);
    RUN_TEST(test_wom_gate_clock_wrap);
    RUN_TEST(test_link_lost_after_failures_in_a_row);
    RUN_TEST(test_link_an_answer_resets_the_count);
    RUN_TEST(test_link_lost_is_asked_once_per_retry_period);
    RUN_TEST(test_link_back_at_the_first_answer);
    RUN_TEST(test_link_retry_clock_wrap);
    RUN_TEST(test_link_does_not_touch_the_activity_state);
    RUN_TEST(test_migrate_v1_v2_keys_survive);
    RUN_TEST(test_migrate_bad_input);
    run_car_tests();
    run_frame_tests();
    run_shaker_tests();
    UNITY_END();
}
