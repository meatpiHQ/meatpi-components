/**
 * @file test_requests.c
 * @brief Host tests for a client's requests (2026-12-01, Ali: Home
 *        Assistant and apps keep the device awake, put it to sleep, and
 *        put it to sleep with a wake time): the keep-awake lease over the
 *        sleep delay (and not over the critical floor), the sleep that is
 *        asked for, its wake time, the wake by voltage that has to be armed
 *        by a drop first, the refusal without a wake time, and the text of
 *        who asked.
 */
#include <string.h>

#include "unity.h"

#include "sleep_manager_private.h"

/* the legacy pair: sleep 13.1 V, wake 13.2 V, 1 s hold, 3 min delay */
static sm_cfg_t s_cfg;
static sm_policy_t s_p;

static void fresh(void)
{
    s_cfg.sleep_v = 13.1f;
    s_cfg.wake_v = 13.2f;
    s_cfg.wake_hold_ms = 1000;
    s_cfg.delay_ms = 180000;
    s_cfg.periodic = false;
    s_cfg.interval_ms = 1800000;
    sm_policy_init(&s_p);
}

/* the countdown a status read would report, with the floor as given */
static void expect_pending(sleep_manager_pending_t cause, uint32_t in_s,
                           const sm_critical_t *c, uint32_t now)
{
    uint32_t deadline = now;
    uint32_t got_s = 0;
    sleep_manager_pending_t got =
        sm_pending_eval(&s_p, true, c, now, &deadline);

    TEST_ASSERT_EQUAL_INT(cause, got);
    TEST_ASSERT_EQUAL_INT(cause, sm_pending_unpack(sm_pending_pack(got, deadline),
                                                   now, &got_s));
    TEST_ASSERT_EQUAL_UINT32(in_s, got_s);
}

/* the lease runs past the sleep delay: the entry waits for its end, and the
   countdown names that end */
static void test_keep_awake_holds_the_sleep_delay(void)
{
    sm_critical_t c;

    fresh();
    sm_critical_init(&c);
    sm_policy_eval(&s_p, &s_cfg, 12.4f, 1000);      /* delay ends at 181 s */
    sm_keep_set(&s_p, 2000, 600000, true);                /* lease ends at 602 s */
    expect_pending(SLEEP_MANAGER_PENDING_DELAY, 600, &c, 2000);

    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 181001));
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_LOW_VOLTAGE, s_p.state);
    expect_pending(SLEEP_MANAGER_PENDING_DELAY, 402, &c, 200000);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 601000));
    TEST_ASSERT_EQUAL_INT(SM_ACT_ENTER_SLEEP,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 602001));
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_SLEEPING, s_p.state);
    TEST_ASSERT_FALSE(s_p.keep); /* over with the entry */
}

/* a lease that ends before the sleep delay changes nothing */
static void test_keep_awake_shorter_than_the_delay(void)
{
    sm_critical_t c;

    fresh();
    sm_critical_init(&c);
    sm_policy_eval(&s_p, &s_cfg, 12.4f, 1000);
    sm_keep_set(&s_p, 2000, 60000, true);
    expect_pending(SLEEP_MANAGER_PENDING_DELAY, 179, &c, 2000);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 180000));
    TEST_ASSERT_EQUAL_INT(SM_ACT_ENTER_SLEEP,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 181001));
}

/* asked for ahead of time, on a healthy battery: nothing counts until the
   battery drops, then the lease holds the delay it outlasts */
static void test_keep_awake_set_on_a_healthy_battery(void)
{
    sm_critical_t c;

    fresh();
    sm_critical_init(&c);
    sm_policy_eval(&s_p, &s_cfg, 14.0f, 0);
    sm_keep_set(&s_p, 0, 3600000, true);
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_NORMAL, s_p.state);
    expect_pending(SLEEP_MANAGER_PENDING_NONE, 0, &c, 1000);

    sm_policy_eval(&s_p, &s_cfg, 12.4f, 600000);   /* engine off at 10 min */
    expect_pending(SLEEP_MANAGER_PENDING_DELAY, 3000, &c, 600000);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 3599000));
    TEST_ASSERT_EQUAL_INT(SM_ACT_ENTER_SLEEP,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 3600001));
}

/* ended by its owner: the sleep delay is the rule again, at once when it
   has run out meanwhile, at its own time when it has not */
static void test_keep_awake_end_gives_the_delay_back(void)
{
    sm_critical_t c;

    fresh();
    sm_critical_init(&c);
    sm_policy_eval(&s_p, &s_cfg, 12.4f, 0);         /* delay ends at 180 s */
    sm_keep_set(&s_p, 0, 3600000, true);
    sm_policy_eval(&s_p, &s_cfg, 12.4f, 400000);
    sm_keep_end(&s_p);
    expect_pending(SLEEP_MANAGER_PENDING_DELAY, 0, &c, 400000);
    TEST_ASSERT_EQUAL_INT(SM_ACT_ENTER_SLEEP,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 401000));

    fresh();
    sm_policy_eval(&s_p, &s_cfg, 12.4f, 0);
    sm_keep_set(&s_p, 0, 3600000, true);
    sm_keep_end(&s_p);
    expect_pending(SLEEP_MANAGER_PENDING_DELAY, 170, &c, 10000);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 179000));
    TEST_ASSERT_EQUAL_INT(SM_ACT_ENTER_SLEEP,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 180001));
}

/* it ends by itself: what is left counts down, the end is told once, and a
   new request replaces the lease (shorter too) */
static void test_keep_awake_runs_out_and_is_replaced(void)
{
    fresh();
    TEST_ASSERT_EQUAL_UINT32(0, sm_keep_left_ms(&s_p, 0));
    TEST_ASSERT_FALSE(sm_keep_expired(&s_p, 0));

    sm_keep_set(&s_p, 1000, 600000, true);
    TEST_ASSERT_EQUAL_UINT32(600000, sm_keep_left_ms(&s_p, 1000));
    TEST_ASSERT_EQUAL_UINT32(1000, sm_keep_left_ms(&s_p, 600000));
    TEST_ASSERT_FALSE(sm_keep_expired(&s_p, 600999));

    sm_keep_set(&s_p, 2000, 60000, true);                 /* renewed, shorter */
    TEST_ASSERT_EQUAL_UINT32(60000, sm_keep_left_ms(&s_p, 2000));
    TEST_ASSERT_FALSE(sm_keep_expired(&s_p, 61999));
    TEST_ASSERT_TRUE(sm_keep_expired(&s_p, 62000));
    TEST_ASSERT_FALSE(sm_keep_expired(&s_p, 62001)); /* once */
    TEST_ASSERT_EQUAL_UINT32(0, sm_keep_left_ms(&s_p, 62001));
}

/* Ali: "low battery always wins". Under the critical floor the lease holds
   the sleep delay and nothing else: the floor trips at its own time and the
   countdown names it */
static void test_keep_awake_does_not_move_the_floor(void)
{
    sm_critical_t c;

    fresh();
    s_cfg.delay_ms = 60000;
    sm_critical_init(&c);
    sm_policy_eval(&s_p, &s_cfg, 11.55f, 0);
    sm_critical_eval(&c, 11.55f, 0);                /* trips at 300 s */
    sm_keep_set(&s_p, 0, 3600000, true);
    expect_pending(SLEEP_MANAGER_PENDING_CRITICAL, 300, &c, 0);

    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 11.55f, 61000));
    TEST_ASSERT_FALSE(sm_critical_eval(&c, 11.55f, 299000));
    expect_pending(SLEEP_MANAGER_PENDING_CRITICAL, 1, &c, 299000);
    TEST_ASSERT_EQUAL_UINT32(300000, c.t_trip);
    TEST_ASSERT_TRUE(sm_critical_eval(&c, 11.55f, 300000));
}

/* the lease counts across the clock wrap */
static void test_keep_awake_clock_wrap_safe(void)
{
    sm_critical_t c;
    uint32_t t0 = 0xFFFFFFFFu - 30000u;

    fresh();
    sm_critical_init(&c);
    sm_policy_eval(&s_p, &s_cfg, 12.4f, t0);        /* t_low = t0 + 180 s */
    sm_keep_set(&s_p, t0, 86400000u, true);               /* 24 h, wrapped      */
    expect_pending(SLEEP_MANAGER_PENDING_DELAY, 86400, &c, t0);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, t0 + 86399000u));
    TEST_ASSERT_FALSE(sm_keep_expired(&s_p, t0 + 86399000u));
    TEST_ASSERT_EQUAL_INT(SM_ACT_ENTER_SLEEP,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, t0 + 86400001u));
}

/* Ali: a request without a wake time is refused while the battery is not
   under the wake voltage: nothing would wake the device. "Under" is 0.1 V
   under, where a rise back above it is a real one */
static void test_request_needs_a_wake_time_above_the_wake_voltage(void)
{
    fresh();
    TEST_ASSERT_EQUAL_INT(SM_REQ_NEEDS_WAKE_TIME,
                          sm_request_check(&s_p, &s_cfg, 14.0f, false));
    TEST_ASSERT_EQUAL_INT(SM_REQ_NEEDS_WAKE_TIME,
                          sm_request_check(&s_p, &s_cfg, 13.15f, false));
    TEST_ASSERT_EQUAL_INT(SM_REQ_OK,
                          sm_request_check(&s_p, &s_cfg, 13.05f, false));
    TEST_ASSERT_EQUAL_INT(SM_REQ_OK,
                          sm_request_check(&s_p, &s_cfg, 12.4f, false));
    TEST_ASSERT_EQUAL_INT(SM_REQ_OK,
                          sm_request_check(&s_p, &s_cfg, 14.0f, true));

    /* a wide band: a full battery at rest is under the wake voltage */
    s_cfg.sleep_v = 12.8f;
    s_cfg.wake_v = 13.5f;
    TEST_ASSERT_EQUAL_INT(SM_REQ_OK,
                          sm_request_check(&s_p, &s_cfg, 12.9f, false));

    s_p.state = SLEEP_MANAGER_SLEEPING;
    TEST_ASSERT_EQUAL_INT(SM_REQ_ASLEEP,
                          sm_request_check(&s_p, &s_cfg, 12.4f, true));
    s_p.state = SLEEP_MANAGER_WAKE_PENDING;
    TEST_ASSERT_EQUAL_INT(SM_REQ_ASLEEP,
                          sm_request_check(&s_p, &s_cfg, 12.4f, false));
}

/* asked for on a parked car: asleep at once, with sleep disabled too (the
   ladder never ran), and the next engine start wakes it as any sleep */
static void test_requested_sleep_wakes_by_voltage(void)
{
    fresh();
    sm_request_enter(&s_p, &s_cfg, 12.4f, 5000, 0);
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_SLEEPING, s_p.state);
    TEST_ASSERT_TRUE(s_p.volt_armed);
    TEST_ASSERT_FALSE(s_p.timed);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 3600000));
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 14.1f, 3601000));
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_WAKE_PENDING, s_p.state);
    TEST_ASSERT_EQUAL_INT(SM_ACT_WAKE_REBOOT,
                          sm_policy_eval(&s_p, &s_cfg, 14.1f, 3602500));
}

/* asked for with the engine running: the voltage that is already high does
   not wake it; it has to drop first, then the next rise wakes */
static void test_requested_sleep_above_the_wake_voltage_waits_for_a_drop(void)
{
    fresh();
    sm_request_enter(&s_p, &s_cfg, 14.0f, 0, 3600000);
    TEST_ASSERT_FALSE(s_p.volt_armed);

    for (uint32_t t = 2000; t < 100000; t += 2000)
    {
        TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                              sm_policy_eval(&s_p, &s_cfg, 14.0f, t));
        TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_SLEEPING, s_p.state);
    }

    /* the band just under the wake voltage does not arm it */
    sm_policy_eval(&s_p, &s_cfg, 13.15f, 100000);
    TEST_ASSERT_FALSE(s_p.volt_armed);
    sm_policy_eval(&s_p, &s_cfg, 14.0f, 102000);
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_SLEEPING, s_p.state);

    sm_policy_eval(&s_p, &s_cfg, 12.5f, 200000);    /* engine off */
    TEST_ASSERT_TRUE(s_p.volt_armed);
    sm_policy_eval(&s_p, &s_cfg, 14.0f, 300000);    /* started again */
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_WAKE_PENDING, s_p.state);
    TEST_ASSERT_EQUAL_INT(SM_ACT_WAKE_REBOOT,
                          sm_policy_eval(&s_p, &s_cfg, 14.0f, 301500));
}

/* the wake time: counted from the entry, whatever the voltage does not do */
static void test_requested_sleep_wakes_at_its_time(void)
{
    fresh();
    sm_request_enter(&s_p, &s_cfg, 14.0f, 10000, 600000);
    TEST_ASSERT_TRUE(s_p.timed);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 14.0f, 609000));
    TEST_ASSERT_EQUAL_INT(SM_ACT_TIMED_WAKE,
                          sm_policy_eval(&s_p, &s_cfg, 14.0f, 610000));

    fresh();                                        /* a parked car */
    sm_request_enter(&s_p, &s_cfg, 12.4f, 10000, 30000);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 39000));
    TEST_ASSERT_EQUAL_INT(SM_ACT_TIMED_WAKE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 40001));
}

/* a battery under the critical floor is not woken for a timer (the periodic
   check-in's rule): the wake waits until it reads above the floor */
static void test_timed_wake_waits_under_the_critical_floor(void)
{
    fresh();
    sm_request_enter(&s_p, &s_cfg, 11.5f, 0, 600000);

    for (uint32_t t = 600000; t < 900000; t += 2000)
    {
        TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                              sm_policy_eval(&s_p, &s_cfg, 11.5f, t));
    }

    TEST_ASSERT_EQUAL_INT(SM_ACT_TIMED_WAKE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 900000));
}

/* the longest wake time, seven days, across the clock wrap */
static void test_timed_wake_clock_wrap_safe(void)
{
    uint32_t t0 = 0xFFFFFFFFu - 60000u;

    fresh();
    sm_request_enter(&s_p, &s_cfg, 12.4f, t0, SM_WAKE_AFTER_MAX_S * 1000u);
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, t0 + 2000u));
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f,
                                         t0 + 604799000u));
    TEST_ASSERT_EQUAL_INT(SM_ACT_TIMED_WAKE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f,
                                         t0 + 604800001u));
}

/* an explicit sleep ends a lease; a sleep the ladder or the floor began is
   not one that was asked for: it wakes by voltage at once and has no timer */
static void test_request_ends_a_lease_and_other_sleeps_are_untouched(void)
{
    fresh();
    sm_keep_set(&s_p, 0, 3600000, true);
    sm_request_enter(&s_p, &s_cfg, 12.4f, 1000, 0);
    TEST_ASSERT_FALSE(s_p.keep);
    TEST_ASSERT_EQUAL_UINT32(0, sm_keep_left_ms(&s_p, 2000));

    fresh();
    TEST_ASSERT_TRUE(s_p.volt_armed);
    TEST_ASSERT_FALSE(s_p.timed);
    sm_policy_eval(&s_p, &s_cfg, 12.4f, 0);
    TEST_ASSERT_EQUAL_INT(SM_ACT_ENTER_SLEEP,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 180001));
    TEST_ASSERT_EQUAL_INT(SM_ACT_NONE,
                          sm_policy_eval(&s_p, &s_cfg, 12.4f, 99999999u));
    sm_policy_eval(&s_p, &s_cfg, 14.1f, 100000000u);
    TEST_ASSERT_EQUAL_INT(SLEEP_MANAGER_WAKE_PENDING, s_p.state);
}

/* who asked goes into a log line and into JSON as it is: only what is safe
   there is kept */
static void test_by_keeps_what_is_printable(void)
{
    char by[SM_BY_LEN];

    sm_by_copy(by, sizeof(by), "Home Assistant 1a2b3c4d");
    TEST_ASSERT_EQUAL_STRING("Home Assistant 1a2b3c4d", by);

    sm_by_copy(by, sizeof(by), "  my-app_1.0  ");
    TEST_ASSERT_EQUAL_STRING("my-app_1.0", by);

    sm_by_copy(by, sizeof(by), "a\"b\\c{d}\n<e>%s");
    TEST_ASSERT_EQUAL_STRING("abcdes", by);

    sm_by_copy(by, sizeof(by), "a name that is far longer than the room");
    TEST_ASSERT_EQUAL_UINT(SM_BY_LEN - 1, strlen(by));
    TEST_ASSERT_EQUAL_STRING("a name that is far long", by);

    sm_by_copy(by, sizeof(by), NULL);
    TEST_ASSERT_EQUAL_STRING("", by);
    sm_by_copy(by, sizeof(by), "\"\"");
    TEST_ASSERT_EQUAL_STRING("", by);
}

/* a lease keeps the car polled unless its owner says no (Ali, 2026-12-01:
   optional, on by default), and that ends with the lease however it ends */
static void test_keep_awake_keeps_the_car_polled(void)
{
    fresh();
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 0)); /* no lease */

    sm_keep_set(&s_p, 1000, 60000, true);
    TEST_ASSERT_TRUE(sm_keep_polls(&s_p, 1000));
    TEST_ASSERT_TRUE(sm_keep_polls(&s_p, 60999));
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 61000)); /* run out, not dropped yet */
    TEST_ASSERT_TRUE(sm_keep_expired(&s_p, 61000));
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 61000));

    /* awake only: the lease runs, the car is left alone */
    sm_keep_set(&s_p, 70000, 60000, false);
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 70001));
    TEST_ASSERT_EQUAL_UINT32(59999, sm_keep_left_ms(&s_p, 70001));

    /* a new call replaces the lease and what it asks for, both ways */
    sm_keep_set(&s_p, 71000, 60000, true);
    TEST_ASSERT_TRUE(sm_keep_polls(&s_p, 71001));
    sm_keep_set(&s_p, 72000, 60000, false);
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 72001));

    /* ended by its owner */
    sm_keep_set(&s_p, 73000, 60000, true);
    sm_keep_end(&s_p);
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 73001));

    /* ended by a sleep that was asked for */
    sm_keep_set(&s_p, 74000, 60000, true);
    sm_request_enter(&s_p, &s_cfg, 12.4f, 75000, 0);
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 75001));

    /* across the clock's wrap */
    fresh();
    sm_keep_set(&s_p, 0xFFFFF000u, 10000, true);
    TEST_ASSERT_TRUE(sm_keep_polls(&s_p, 0x00000100u));
    TEST_ASSERT_FALSE(sm_keep_polls(&s_p, 0x00002000u));
}

void sm_request_tests(void)
{
    RUN_TEST(test_keep_awake_holds_the_sleep_delay);
    RUN_TEST(test_keep_awake_shorter_than_the_delay);
    RUN_TEST(test_keep_awake_set_on_a_healthy_battery);
    RUN_TEST(test_keep_awake_end_gives_the_delay_back);
    RUN_TEST(test_keep_awake_runs_out_and_is_replaced);
    RUN_TEST(test_keep_awake_does_not_move_the_floor);
    RUN_TEST(test_keep_awake_clock_wrap_safe);
    RUN_TEST(test_request_needs_a_wake_time_above_the_wake_voltage);
    RUN_TEST(test_requested_sleep_wakes_by_voltage);
    RUN_TEST(test_requested_sleep_above_the_wake_voltage_waits_for_a_drop);
    RUN_TEST(test_requested_sleep_wakes_at_its_time);
    RUN_TEST(test_timed_wake_waits_under_the_critical_floor);
    RUN_TEST(test_timed_wake_clock_wrap_safe);
    RUN_TEST(test_request_ends_a_lease_and_other_sleeps_are_untouched);
    RUN_TEST(test_by_keeps_what_is_printable);
    RUN_TEST(test_keep_awake_keeps_the_car_polled);
}
