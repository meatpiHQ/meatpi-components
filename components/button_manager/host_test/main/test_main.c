/**
 * @file test_main.c
 * @brief Host tests for the pure press state machine: hold threshold,
 *        one-shot per press, release re-arm, bounce resets the count.
 *        Expected output: 6 Tests 0 Failures 0 Ignored.
 */
#include "unity.h"

#include "button_manager_private.h"

static btn_press_t s_p;

void setUp(void)
{
    btn_press_reset(&s_p);
}

void tearDown(void)
{
}

static void test_short_press_never_fires(void)
{
    for (int i = 0; i < 4; i++)
    {
        TEST_ASSERT_FALSE(btn_press_step(&s_p, true, 5));
    }

    TEST_ASSERT_FALSE(btn_press_step(&s_p, false, 5)); /* released */
}

static void test_hold_fires_at_threshold(void)
{
    for (int i = 0; i < 4; i++)
    {
        TEST_ASSERT_FALSE(btn_press_step(&s_p, true, 5));
    }

    TEST_ASSERT_TRUE(btn_press_step(&s_p, true, 5)); /* 5th tick */
}

static void test_one_shot_while_held(void)
{
    for (int i = 0; i < 5; i++)
    {
        btn_press_step(&s_p, true, 5);
    }

    /* keep holding well past the threshold: never re-fires */
    for (int i = 0; i < 30; i++)
    {
        TEST_ASSERT_FALSE(btn_press_step(&s_p, true, 5));
    }
}

static void test_release_rearms(void)
{
    for (int i = 0; i < 5; i++)
    {
        btn_press_step(&s_p, true, 5);
    }

    TEST_ASSERT_FALSE(btn_press_step(&s_p, false, 5));

    for (int i = 0; i < 4; i++)
    {
        TEST_ASSERT_FALSE(btn_press_step(&s_p, true, 5));
    }

    TEST_ASSERT_TRUE(btn_press_step(&s_p, true, 5)); /* second press */
}

static void test_bounce_resets_count(void)
{
    for (int i = 0; i < 4; i++)
    {
        btn_press_step(&s_p, true, 5);
    }

    btn_press_step(&s_p, false, 5); /* blip */

    for (int i = 0; i < 4; i++)
    {
        TEST_ASSERT_FALSE(btn_press_step(&s_p, true, 5));
    }

    TEST_ASSERT_TRUE(btn_press_step(&s_p, true, 5));
}

static void test_threshold_one_tick(void)
{
    TEST_ASSERT_TRUE(btn_press_step(&s_p, true, 1));
    TEST_ASSERT_FALSE(btn_press_step(&s_p, true, 1));
}

/* ---- the short press (2026-12-05): hold 100 ticks, short = 2 to 30 ---------- */

static btn_event_t feed(bool pressed)
{
    return btn_press_event(&s_p, pressed, 100, 2, 30);
}

/* a press of some ticks is a short press at its release, once */
static void test_short_press_fires_at_the_release(void)
{
    for (int i = 0; i < 5; i++)
    {
        TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(true));
    }

    TEST_ASSERT_EQUAL(BTN_EVENT_SHORT, feed(false));
    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(false));
    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(false));
}

/* the two ends of what counts: one tick is a glitch, 2 and 30 are presses,
   31 is a hold that was given up */
static void test_short_press_bounds(void)
{
    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(true));
    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(false)); /* 1 tick */

    feed(true);
    feed(true);
    TEST_ASSERT_EQUAL(BTN_EVENT_SHORT, feed(false)); /* 2 ticks */

    for (int i = 0; i < 30; i++)
    {
        TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(true));
    }

    TEST_ASSERT_EQUAL(BTN_EVENT_SHORT, feed(false)); /* 30 ticks */

    for (int i = 0; i < 31; i++)
    {
        TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(true));
    }

    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(false)); /* 31 ticks */
    /* a button that was never down lets nothing go */
    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(false));
}

/* the hold is the long press, once, and its release is no short press */
static void test_long_press_and_its_release(void)
{
    for (int i = 0; i < 99; i++)
    {
        TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(true));
    }

    TEST_ASSERT_EQUAL(BTN_EVENT_LONG, feed(true)); /* the 100th tick */

    for (int i = 0; i < 50; i++)
    {
        TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(true));
    }

    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(false));
    /* ... and the button is armed again for both */
    feed(true);
    feed(true);
    feed(true);
    TEST_ASSERT_EQUAL(BTN_EVENT_SHORT, feed(false));
}

/* two presses in a row are two short presses; a bounce inside a press
   makes two halves, each judged by its own length */
static void test_two_presses_and_a_bounce(void)
{
    feed(true);
    feed(true);
    TEST_ASSERT_EQUAL(BTN_EVENT_SHORT, feed(false));
    feed(true);
    feed(true);
    feed(true);
    TEST_ASSERT_EQUAL(BTN_EVENT_SHORT, feed(false));

    feed(true);
    TEST_ASSERT_EQUAL(BTN_EVENT_NONE, feed(false)); /* 1 tick: a glitch */
    feed(true);
    feed(true);
    TEST_ASSERT_EQUAL(BTN_EVENT_SHORT, feed(false));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_short_press_fires_at_the_release);
    RUN_TEST(test_short_press_bounds);
    RUN_TEST(test_long_press_and_its_release);
    RUN_TEST(test_two_presses_and_a_bounce);
    RUN_TEST(test_short_press_never_fires);
    RUN_TEST(test_hold_fires_at_threshold);
    RUN_TEST(test_one_shot_while_held);
    RUN_TEST(test_release_rearms);
    RUN_TEST(test_bounce_resets_count);
    RUN_TEST(test_threshold_one_tick);
    UNITY_END();
}
