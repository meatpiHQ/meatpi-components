/**
 * @file test_main.c
 * @brief Host tests for led_manager's pure indication arbiter: highest
 *        occupied priority wins, clear falls back, replace-in-place,
 *        bounds. Expected output: 7 Tests 0 Failures 0 Ignored.
 */
#include "unity.h"

#include "led_manager.h"
#include "led_manager_private.h"

static lm_arbiter_t s_a;

void setUp(void)
{
    lm_arbiter_reset(&s_a);
}

void tearDown(void)
{
}

static const led_manager_state_t BLUE =
    { .mode = LED_MANAGER_SOLID, .b = 60 };
static const led_manager_state_t RED_FAST =
    { .mode = LED_MANAGER_BLINK_FAST, .r = 255 };
static const led_manager_state_t GREEN =
    { .mode = LED_MANAGER_SOLID, .g = 100 };

static void test_empty_is_off(void)
{
    led_manager_state_t out;

    TEST_ASSERT_EQUAL_INT(-1, lm_arbiter_active(&s_a, &out));
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_OFF, out.mode);
}

static void test_idle_shows(void)
{
    led_manager_state_t out;

    TEST_ASSERT_EQUAL(ESP_OK,
                      lm_arbiter_set(&s_a, LED_MANAGER_PRIO_IDLE, &BLUE));
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_IDLE,
                          lm_arbiter_active(&s_a, &out));
    TEST_ASSERT_EQUAL_UINT8(60, out.b);
}

static void test_higher_priority_wins(void)
{
    led_manager_state_t out;

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_IDLE, &BLUE);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_CRITICAL, &RED_FAST);
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_CRITICAL,
                          lm_arbiter_active(&s_a, &out));
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_BLINK_FAST, out.mode);
    TEST_ASSERT_EQUAL_UINT8(255, out.r);
}

static void test_clear_falls_back(void)
{
    led_manager_state_t out;

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_IDLE, &BLUE);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_STATUS, &GREEN);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_CRITICAL, &RED_FAST);
    lm_arbiter_clear(&s_a, LED_MANAGER_PRIO_CRITICAL);
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_STATUS,
                          lm_arbiter_active(&s_a, &out));
    TEST_ASSERT_EQUAL_UINT8(100, out.g);
    lm_arbiter_clear(&s_a, LED_MANAGER_PRIO_STATUS);
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_IDLE,
                          lm_arbiter_active(&s_a, &out));
}

static void test_replace_in_place(void)
{
    led_manager_state_t out;

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &GREEN);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &RED_FAST);
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_ALERT,
                          lm_arbiter_active(&s_a, &out));
    TEST_ASSERT_EQUAL_UINT8(255, out.r);
    TEST_ASSERT_EQUAL_UINT8(0, out.g);
}

static void test_bounds(void)
{
    led_manager_state_t bad = { .mode = (led_manager_mode_t)99 };

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_arbiter_set(&s_a, -1, &BLUE));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_arbiter_set(&s_a, LED_MANAGER_PRIO_COUNT, &BLUE));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_arbiter_set(&s_a, 0, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, lm_arbiter_set(&s_a, 0, &bad));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_arbiter_clear(&s_a, LED_MANAGER_PRIO_COUNT));
}

static void test_every_mode_is_taken(void)
{
    led_manager_state_t out;

    /* the last mode of the enum (breathe, 2026-10-05) is a mode like the
       others, and the one after it is none */
    for (int mode = LED_MANAGER_OFF; mode <= LED_MANAGER_BREATHE; mode++)
    {
        led_manager_state_t st =
            { .mode = (led_manager_mode_t)mode, .r = 255 };

        TEST_ASSERT_EQUAL(ESP_OK,
                          lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &st));
        TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_ALERT,
                              lm_arbiter_active(&s_a, &out));
        TEST_ASSERT_EQUAL_INT(mode, out.mode);
    }

    led_manager_state_t bad =
        { .mode = (led_manager_mode_t)(LED_MANAGER_BREATHE + 1) };

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &bad));
}

/* 2026-12-15: a timed preview over ALERT gives back what it found */
static bool alert_is(const led_manager_state_t *want)
{
    led_manager_state_t out;

    return lm_arbiter_active(&s_a, &out) == LED_MANAGER_PRIO_ALERT &&
           out.mode == want->mode && out.r == want->r && out.g == want->g &&
           out.b == want->b;
}

static void test_preview_over_nothing(void)
{
    lm_preview_t tok = { 0 };
    led_manager_state_t out;

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_IDLE, &BLUE);
    TEST_ASSERT_EQUAL(ESP_OK, lm_arbiter_preview_begin(&s_a, &GREEN, &tok));
    TEST_ASSERT_TRUE(alert_is(&GREEN));
    TEST_ASSERT_TRUE(lm_arbiter_preview_end(&s_a, &tok));
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_IDLE, lm_arbiter_active(&s_a, &out));
    TEST_ASSERT_FALSE(tok.live);
    TEST_ASSERT_FALSE(lm_arbiter_preview_end(&s_a, &tok)); /* spent */
}

static void test_preview_restores_existing_alert(void)
{
    lm_preview_t tok = { 0 };

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &RED_FAST);
    TEST_ASSERT_EQUAL(ESP_OK, lm_arbiter_preview_begin(&s_a, &GREEN, &tok));
    TEST_ASSERT_TRUE(alert_is(&GREEN));
    TEST_ASSERT_TRUE(lm_arbiter_preview_end(&s_a, &tok));
    TEST_ASSERT_TRUE(alert_is(&RED_FAST));
}

static void test_preview_alert_set_meanwhile_survives(void)
{
    lm_preview_t tok = { 0 };

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &RED_FAST);
    lm_arbiter_preview_begin(&s_a, &GREEN, &tok);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &BLUE);
    TEST_ASSERT_FALSE(lm_arbiter_preview_end(&s_a, &tok));
    TEST_ASSERT_TRUE(alert_is(&BLUE));
}

static void test_preview_alert_cleared_meanwhile_stays_cleared(void)
{
    lm_preview_t tok = { 0 };
    led_manager_state_t out;

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &RED_FAST);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_IDLE, &BLUE);
    lm_arbiter_preview_begin(&s_a, &GREEN, &tok);
    lm_arbiter_clear(&s_a, LED_MANAGER_PRIO_ALERT);
    TEST_ASSERT_FALSE(lm_arbiter_preview_end(&s_a, &tok));
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_IDLE, lm_arbiter_active(&s_a, &out));
}

static void test_preview_back_to_back(void)
{
    lm_preview_t tok = { 0 };
    led_manager_state_t out;

    /* a second preview over a showing one keeps the first's saved layer */
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &RED_FAST);
    lm_arbiter_preview_begin(&s_a, &GREEN, &tok);
    lm_arbiter_preview_begin(&s_a, &BLUE, &tok);
    TEST_ASSERT_TRUE(alert_is(&BLUE));
    TEST_ASSERT_TRUE(lm_arbiter_preview_end(&s_a, &tok));
    TEST_ASSERT_TRUE(alert_is(&RED_FAST));

    /* ... and over no alert: the end leaves none (not the first preview) */
    lm_arbiter_clear(&s_a, LED_MANAGER_PRIO_ALERT);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_IDLE, &BLUE);
    lm_arbiter_preview_begin(&s_a, &GREEN, &tok);
    lm_arbiter_preview_begin(&s_a, &RED_FAST, &tok);
    TEST_ASSERT_TRUE(lm_arbiter_preview_end(&s_a, &tok));
    TEST_ASSERT_EQUAL_INT(LED_MANAGER_PRIO_IDLE, lm_arbiter_active(&s_a, &out));

    /* a preview after another alert replaced the first one saves THAT alert */
    lm_arbiter_preview_begin(&s_a, &GREEN, &tok);
    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &RED_FAST);
    lm_arbiter_preview_begin(&s_a, &BLUE, &tok);
    TEST_ASSERT_TRUE(lm_arbiter_preview_end(&s_a, &tok));
    TEST_ASSERT_TRUE(alert_is(&RED_FAST));
}

static void test_preview_refuses_a_bad_state(void)
{
    lm_preview_t tok = { 0 };
    led_manager_state_t bad =
        { .mode = (led_manager_mode_t)(LED_MANAGER_BREATHE + 1) };

    lm_arbiter_set(&s_a, LED_MANAGER_PRIO_ALERT, &RED_FAST);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_arbiter_preview_begin(&s_a, &bad, &tok));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_arbiter_preview_begin(&s_a, NULL, &tok));
    TEST_ASSERT_FALSE(tok.live);
    TEST_ASSERT_TRUE(alert_is(&RED_FAST));      /* untouched */
}

void run_status_tests(void);
void run_bright_tests(void);

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_empty_is_off);
    RUN_TEST(test_idle_shows);
    RUN_TEST(test_higher_priority_wins);
    RUN_TEST(test_clear_falls_back);
    RUN_TEST(test_replace_in_place);
    RUN_TEST(test_bounds);
    RUN_TEST(test_every_mode_is_taken);
    RUN_TEST(test_preview_over_nothing);
    RUN_TEST(test_preview_restores_existing_alert);
    RUN_TEST(test_preview_alert_set_meanwhile_survives);
    RUN_TEST(test_preview_alert_cleared_meanwhile_stays_cleared);
    RUN_TEST(test_preview_back_to_back);
    RUN_TEST(test_preview_refuses_a_bad_state);
    run_status_tests();
    run_bright_tests();
    UNITY_END();
}
