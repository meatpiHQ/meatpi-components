/**
 * @file test_pace.c
 * @brief Host tests for when the next push goes out (ha_webhooks_pace.c,
 *        2026-12-16): as before without a connection that stays open, on
 *        the millisecond with one.
 */
#include "unity.h"

#include "ha_webhooks_private.h"

/** @p pushes of @p push_ms each with the poster's own loop. The time from
 *  the first start to the last. */
static int64_t run(bool kept, uint32_t interval_s, int push_ms, int pushes)
{
    hw_pace_t p = { .interval_s = interval_s };
    int64_t now = 100000;
    int64_t first = 0;
    int64_t last = 0;

    while (pushes > 0)
    {
        now += hw_pace_wait_ms(&p, now);

        if (!hw_pace_due(&p, now))
        {
            continue;
        }

        hw_pace_started(&p, now);
        last = now;
        first = (first == 0) ? now : first;
        now += push_ms;
        p.kept = kept;
        pushes--;
    }

    return last - first;
}

/* GitHub issue 1042: a push every second over https, 1.9 s each */
void test_pace_without_a_kept_connection(void)
{
    /* a second after each push: every 2.9 s, as the bench measured */
    TEST_ASSERT_EQUAL_INT64(100 * 2900, run(false, 1, 1900, 101));
    /* http: the push and a second */
    TEST_ASSERT_EQUAL_INT64(100 * 1050, run(false, 1, 50, 101));
}

void test_pace_with_a_kept_connection(void)
{
    /* the interval, whatever a push takes inside it, and no drift */
    TEST_ASSERT_EQUAL_INT64(3600 * 1000, run(true, 1, 50, 3601));
    TEST_ASSERT_EQUAL_INT64(3600 * 1000, run(true, 1, 975, 3601));
    TEST_ASSERT_EQUAL_INT64(100 * 5000, run(true, 5, 300, 101));
    TEST_ASSERT_EQUAL_INT64(100 * 60000, run(true, 60, 300, 101));
}

/* a push that takes longer than the interval: one after the other, with the
   shortest lap in between, and nothing to catch up on afterwards */
void test_pace_slower_than_the_interval(void)
{
    int64_t took = run(true, 1, 1500, 101);

    TEST_ASSERT_TRUE(took >= 100 * 1500);
    TEST_ASSERT_TRUE(took <= 100 * (1500 + HW_LAP_MIN_MS));

    hw_pace_t p = { .base_ms = 10000, .interval_s = 1, .kept = true };

    hw_pace_started(&p, 14500);
    TEST_ASSERT_EQUAL_INT64(14500, p.base_ms);
    TEST_ASSERT_FALSE(hw_pace_due(&p, 15499));
    TEST_ASSERT_TRUE(hw_pace_due(&p, 15500));
}

/* the first push over https takes 1.9 s (its handshake): the second goes out
   at once, the third a whole second after it and not 0.1 s */
void test_pace_after_a_slow_push(void)
{
    hw_pace_t p = { .base_ms = 10000, .interval_s = 1, .kept = true };

    hw_pace_started(&p, 11920);
    TEST_ASSERT_EQUAL_INT64(11920, p.base_ms);
    TEST_ASSERT_FALSE(hw_pace_due(&p, 12919));

    /* half a period late: from now; less: from when it was due */
    p.base_ms = 10000;
    hw_pace_started(&p, 11500);
    TEST_ASSERT_EQUAL_INT64(11500, p.base_ms);
    p.base_ms = 10000;
    hw_pace_started(&p, 11499);
    TEST_ASSERT_EQUAL_INT64(11000, p.base_ms);
}

void test_pace_asked_for_early(void)
{
    /* a push asked for 2 s into an interval of 10: the next one is 10 s
       after it */
    hw_pace_t p = { .base_ms = 10000, .interval_s = 10, .kept = true };

    hw_pace_started(&p, 12000);
    TEST_ASSERT_EQUAL_INT64(12000, p.base_ms);
    TEST_ASSERT_FALSE(hw_pace_due(&p, 21999));
    TEST_ASSERT_TRUE(hw_pace_due(&p, 22000));
    /* the poster looks every second at least */
    TEST_ASSERT_EQUAL_UINT32(HW_LAP_MS, hw_pace_wait_ms(&p, 12000));
    TEST_ASSERT_EQUAL_UINT32(400, hw_pace_wait_ms(&p, 21600));
    TEST_ASSERT_EQUAL_UINT32(HW_LAP_MIN_MS, hw_pace_wait_ms(&p, 30000));
}

/* the interval changes while one runs (the settings, or Home Assistant): the
   poster hands the new one in with its next lap */
void test_pace_interval_changed(void)
{
    hw_pace_t p = { .base_ms = 10000, .interval_s = 60, .kept = true };

    /* shorter: due at once */
    TEST_ASSERT_FALSE(hw_pace_due(&p, 13000));
    p.interval_s = 1;
    TEST_ASSERT_TRUE(hw_pace_due(&p, 13000));

    /* longer: a lap a second until then. With the last push's interval in
       the wait it was one every 20 ms, for as long as the new one is */
    p.interval_s = 600;

    int64_t now = 10050;
    int laps = 0;

    while (!hw_pace_due(&p, now))
    {
        now += hw_pace_wait_ms(&p, now);
        laps++;
    }

    TEST_ASSERT_EQUAL_INT64(610000, now);
    TEST_ASSERT_EQUAL_INT(600, laps);
}
