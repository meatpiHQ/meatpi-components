/**
 * @file test_alert.c
 * @brief Host tests of the battery alerts and the short wake (2026-12-10):
 *        the low-battery warning's tracker, the guards of a wake that is
 *        asked for, the record that carries a sleep across the wake's
 *        restart, the short wake's decision, and what a settings document
 *        from before v5 gets (sleep_manager_alert.c).
 */
#include <string.h>

#include "unity.h"

#include "sleep_manager_private.h"

static sm_cfg_t s_cfg;

static void fresh(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.sleep_v = 13.1f;
    s_cfg.wake_v = 13.2f;
    s_cfg.wake_hold_ms = 500;
    s_cfg.delay_ms = 300000;
    s_cfg.interval_ms = 1800000;
    s_cfg.alert = true;
    s_cfg.alert_v = 12.1f;
    s_cfg.car_v = 12.2f;
    s_cfg.gap_ms = 1800000;
}

/* ---- the settings' migrations (the two older ones came over from
        test_main.c on 2026-12-10) ------------------------------------------ */

/* v3 -> v4: a document without wake_delay_ms gets the default; one that
   has it, or a current document, is left alone */
static void test_migrated_wake_delay_ms(void)
{
    TEST_ASSERT_EQUAL_INT(500, sm_migrated_wake_delay_ms(3, false));
    TEST_ASSERT_EQUAL_INT(500, sm_migrated_wake_delay_ms(1, false));
    TEST_ASSERT_EQUAL_INT(0, sm_migrated_wake_delay_ms(3, true));
    TEST_ASSERT_EQUAL_INT(0, sm_migrated_wake_delay_ms(4, false));
}

/* v2 -> v3: every historical document gets the band it had (sleep + 100),
   kept inside the new field's range */
static void test_migrated_wake_mv(void)
{
    TEST_ASSERT_EQUAL_INT(13200, sm_migrated_wake_mv(13100, 12100, 15000));
    TEST_ASSERT_EQUAL_INT(12100, sm_migrated_wake_mv(12000, 12100, 15000));
    TEST_ASSERT_EQUAL_INT(14100, sm_migrated_wake_mv(14000, 12100, 15000));
    /* a v1 document is clamped to the v2 ranges first; the rule still
       stays inside the field's range if it were not */
    TEST_ASSERT_EQUAL_INT(12100, sm_migrated_wake_mv(11000, 12100, 15000));
    TEST_ASSERT_EQUAL_INT(15000, sm_migrated_wake_mv(15500, 12100, 15000));
}

static void test_migrated_v5(void)
{
    const char *key = NULL;
    int value = -1;
    bool is_bool = false;

    /* a document of v4, or of any version before it, gets the four keys */
    TEST_ASSERT_TRUE(sm_migrated_v5(4, 0, &key, &value, &is_bool));
    TEST_ASSERT_EQUAL_STRING("batt_alert", key);
    TEST_ASSERT_TRUE(is_bool);
    TEST_ASSERT_EQUAL_INT(0, value);   /* off: a sleep feature ships off */
    TEST_ASSERT_TRUE(sm_migrated_v5(1, 1, &key, &value, &is_bool));
    TEST_ASSERT_EQUAL_STRING("batt_alert_mv", key);
    TEST_ASSERT_FALSE(is_bool);
    TEST_ASSERT_EQUAL_INT(12100, value);
    TEST_ASSERT_TRUE(sm_migrated_v5(4, 2, &key, &value, &is_bool));
    TEST_ASSERT_EQUAL_STRING("wake_gap_min", key);
    TEST_ASSERT_EQUAL_INT(30, value);
    TEST_ASSERT_TRUE(sm_migrated_v5(4, 3, &key, &value, &is_bool));
    TEST_ASSERT_EQUAL_STRING("car_wake_mv", key);
    TEST_ASSERT_EQUAL_INT(12200, value);
    TEST_ASSERT_FALSE(sm_migrated_v5(4, 4, &key, &value, &is_bool));
    TEST_ASSERT_FALSE(sm_migrated_v5(4, -1, &key, &value, &is_bool));

    /* a document that is v5 already has them */
    TEST_ASSERT_FALSE(sm_migrated_v5(5, 0, &key, &value, &is_bool));
}

/* ---- the low-battery warning --------------------------------------------- */

static void test_alert_once_per_fall(void)
{
    sm_alert_t a;

    sm_alert_init(&a, false);

    /* above the level: nothing */
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.5f, 0));
    /* under it: the hold of a minute runs */
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.05f, 1000));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.05f, 60999));
    TEST_ASSERT_EQUAL(SM_ALERT_LOW, sm_alert_eval(&a, 12.1f, 12.04f, 61000));
    TEST_ASSERT_TRUE(a.said);

    /* said: hours under the level say nothing more */
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 11.95f, 7200000));
    /* back above the level, not by the margin: still the same fall */
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.3f, 7201000));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.0f, 7400000));

    /* recovered by the margin: armed again, told once */
    TEST_ASSERT_EQUAL(SM_ALERT_OK, sm_alert_eval(&a, 12.1f, 12.45f, 8000000));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.45f, 8001000));
    TEST_ASSERT_FALSE(a.said);

    /* the next fall is said again */
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.0f, 9000000));
    TEST_ASSERT_EQUAL(SM_ALERT_LOW, sm_alert_eval(&a, 12.1f, 12.0f, 9060000));
}

static void test_alert_a_dip_is_not_a_fall(void)
{
    sm_alert_t a;

    sm_alert_init(&a, false);

    /* a starter pulls the battery down for seconds: the hold starts over
       with every reading at or above the level */
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 10.2f, 0));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 10.5f, 3000));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.1f, 5000));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.0f, 59000));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.0f, 118999));
    TEST_ASSERT_EQUAL(SM_ALERT_LOW, sm_alert_eval(&a, 12.1f, 12.0f, 119000));

    /* the clock's wrap is a deadline like any other */
    sm_alert_init(&a, false);
    TEST_ASSERT_EQUAL(SM_ALERT_NONE,
                      sm_alert_eval(&a, 12.1f, 12.0f, 0xFFFFF000u));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE,
                      sm_alert_eval(&a, 12.1f, 12.0f, 0xFFFFF000u + 59999u));
    TEST_ASSERT_EQUAL(SM_ALERT_LOW,
                      sm_alert_eval(&a, 12.1f, 12.0f, 0xFFFFF000u + 60000u));
}

static void test_alert_said_survives_a_wake(void)
{
    sm_alert_t a;

    /* the boot of a wake starts with what the record kept: not said again */
    sm_alert_init(&a, true);
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.0f, 0));
    TEST_ASSERT_EQUAL(SM_ALERT_NONE, sm_alert_eval(&a, 12.1f, 12.0f, 600000));
    TEST_ASSERT_EQUAL(SM_ALERT_OK, sm_alert_eval(&a, 12.1f, 12.45f, 601000));
}

/* ---- the wake that is asked for ----------------------------------------- */

static void test_wake_first_at_once_then_the_gap(void)
{
    sm_wake_t w;

    fresh();
    sm_wake_init(&w);
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.5f, 1000));

    /* the first of a sleep: at once */
    TEST_ASSERT_EQUAL(ESP_OK, sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 12.5f, 1000));
    TEST_ASSERT_EQUAL(SM_WAKE_NET, sm_wake_due(&w, &s_cfg, 12.5f, 1000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.5f, 2000)); /* given */

    /* the boot of that short wake sleeps again at 20 s: the gap runs */
    sm_wake_init(&w);
    sm_wake_resumed(&w, &s_cfg, 20000);
    TEST_ASSERT_EQUAL(ESP_OK, sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 12.5f, 30000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.5f, 30000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.5f, 20000 + 1799999));
    TEST_ASSERT_EQUAL(SM_WAKE_NET,
                      sm_wake_due(&w, &s_cfg, 12.5f, 20000 + 1800000));
}

static void test_wake_floor(void)
{
    sm_wake_t w;

    fresh();
    sm_wake_init(&w);

    /* at or under the floor nothing is accepted */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 11.90f, 0));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET | SM_WAKE_CAR, 11.5f, 0));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 11.5f, 1000));

    /* accepted above it, and the battery falls while the gap runs: no wake,
       and nothing is left waiting */
    sm_wake_resumed(&w, &s_cfg, 0);
    TEST_ASSERT_EQUAL(ESP_OK, sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 12.0f, 1000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 11.89f, 600000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.5f, 1800000));
}

static void test_wake_last_word(void)
{
    sm_wake_t w;

    fresh();
    sm_wake_init(&w);
    sm_wake_resumed(&w, &s_cfg, 0);    /* a short wake 10 min ago */

    /* the protection's notice opens 10 s in which one wake may be asked
       for under the floor; it passes the gap */
    sm_wake_window(&w, 600000);
    TEST_ASSERT_EQUAL(ESP_OK, sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 11.85f, 601000));
    TEST_ASSERT_EQUAL(SM_WAKE_NET | SM_WAKE_LAST,
                      sm_wake_due(&w, &s_cfg, 11.85f, 601000));
    /* once: the window is closed with the wake */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 11.85f, 602000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 11.85f, 603000));

    /* nobody asked inside the window: it closes by itself */
    sm_wake_init(&w);
    sm_wake_window(&w, 1000);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 11.85f, 11000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 11.85f, 12000));

    /* the car is never woken under the floor, window or not */
    sm_wake_init(&w);
    sm_wake_window(&w, 1000);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_CAR, 11.85f, 2000));
    TEST_ASSERT_EQUAL(ESP_OK,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET | SM_WAKE_CAR, 11.85f,
                                  2000));
    TEST_ASSERT_EQUAL(SM_WAKE_NET | SM_WAKE_LAST,
                      sm_wake_due(&w, &s_cfg, 11.85f, 2000));
}

static void test_wake_car_voltage(void)
{
    sm_wake_t w;

    fresh();
    sm_wake_init(&w);

    /* under car_wake_mv a wake for the car alone is refused */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_CAR, 12.19f, 0));
    /* with the network asked too, the network part stands */
    TEST_ASSERT_EQUAL(ESP_OK,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET | SM_WAKE_CAR, 12.19f, 0));
    TEST_ASSERT_EQUAL(SM_WAKE_NET, sm_wake_due(&w, &s_cfg, 12.19f, 0));

    /* at the voltage: the car's wake */
    TEST_ASSERT_EQUAL(ESP_OK, sm_wake_ask(&w, &s_cfg, SM_WAKE_CAR, 12.2f, 1000));
    TEST_ASSERT_EQUAL(SM_WAKE_CAR, sm_wake_due(&w, &s_cfg, 12.2f, 1000));

    /* accepted, and the battery falls under it while the gap runs: the car
       is dropped at the wake, and a wake that was the car's alone is off */
    sm_wake_init(&w);
    sm_wake_resumed(&w, &s_cfg, 0);
    TEST_ASSERT_EQUAL(ESP_OK, sm_wake_ask(&w, &s_cfg, SM_WAKE_CAR, 12.4f, 1000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.1f, 1800000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.6f, 1900000));

    /* unknown bits are nobody's */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, 0x40u, 12.6f, 0));
}

/* The review's finding (2026-12-10): a deadline that had passed was left
   standing, and the 32-bit clock read it as ahead again 24.86 days later. */
static void test_wake_deadlines_do_not_come_back(void)
{
    const uint32_t DAY = 86400000u;
    sm_wake_t w;

    fresh();

    /* a car parked for weeks: one short wake on day 2, a low battery on
       day 30. The state task's pass (every 2 s; an hour here) in between. */
    sm_wake_init(&w);
    sm_wake_resumed(&w, &s_cfg, 2u * DAY);

    for (uint32_t t = 2u * DAY; t < 30u * DAY; t += 3600000u)
    {
        TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.5f, t));
    }

    TEST_ASSERT_FALSE(w.gap);
    TEST_ASSERT_EQUAL(ESP_OK,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 12.0f, 30u * DAY));
    TEST_ASSERT_EQUAL(SM_WAKE_NET, sm_wake_due(&w, &s_cfg, 12.0f, 30u * DAY));

    /* the protection's notice, and nobody asked within its 10 s: 25 days
       later an ask under the floor is not "the one wake" */
    sm_wake_init(&w);
    sm_wake_window(&w, 1000);
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 11.85f, 12000)); /* a pass */
    TEST_ASSERT_FALSE(w.window);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 11.85f,
                                  1000u + 25u * DAY));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 11.85f, 2000u + 25u * DAY));
}

/* "One wake, then silence": once the protection has acted nothing wakes the
   unit until the battery is back, whatever a reading says in between. */
static void test_wake_nothing_after_the_protection(void)
{
    sm_wake_t w;

    fresh();

    /* it acted while the unit slept; the reading stands in the floor's
       hysteresis by then (11.93 V): the wake asked for now is still the one */
    sm_wake_init(&w);
    sm_wake_shut(&w, true);
    sm_wake_window(&w, 1000);
    TEST_ASSERT_EQUAL(ESP_OK,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 11.93f, 2000));
    TEST_ASSERT_EQUAL(SM_WAKE_NET | SM_WAKE_LAST,
                      sm_wake_due(&w, &s_cfg, 11.93f, 2000));

    /* nothing more, at 11.93 V and at a reading over the car's level */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 11.93f, 20000));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET | SM_WAKE_CAR, 12.6f,
                                  30000));
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.6f, 31000));

    /* a wake that was accepted before the protection acted is dropped ... */
    sm_wake_init(&w);
    sm_wake_resumed(&w, &s_cfg, 0);
    TEST_ASSERT_EQUAL(ESP_OK, sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 12.0f, 1000));
    sm_wake_shut(&w, true);
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 11.93f, 1800000));

    /* ... and stays dropped when the battery is back; a new one counts */
    sm_wake_shut(&w, false);
    TEST_ASSERT_EQUAL(0, sm_wake_due(&w, &s_cfg, 12.6f, 1900000));
    TEST_ASSERT_EQUAL(ESP_OK,
                      sm_wake_ask(&w, &s_cfg, SM_WAKE_NET, 12.6f, 1900000));
    TEST_ASSERT_EQUAL(SM_WAKE_NET, sm_wake_due(&w, &s_cfg, 12.6f, 1900000));
}

/* ---- the record ------------------------------------------------------------ */

/* What was said stays said across a short wake's restart: the low-battery
   warning, and the protection (beside its note in NVS, should that write
   have failed) with its reading. */
static void test_resume_keeps_what_was_said(void)
{
    sm_resume_t r;
    sm_policy_t p;

    fresh();
    sm_policy_init(&p);
    p.state = SLEEP_MANAGER_SLEEPING;
    sm_resume_clear(&r);
    r.flags = SM_RES_LOW_SAID | SM_RES_PROTECT_SAID | SM_RES_CAR | SM_RES_LAST;
    r.protect_mv = 11760;
    sm_resume_seal(&r);
    sm_resume_save(&r, &p, SM_WAKE_NET, sm_cause_index("delay"), 5000);
    TEST_ASSERT_TRUE(sm_resume_valid(&r));
    TEST_ASSERT_EQUAL(SM_RES_SHORT | SM_RES_LOW_SAID | SM_RES_PROTECT_SAID,
                      r.flags & (SM_RES_SHORT | SM_RES_LOW_SAID |
                                 SM_RES_PROTECT_SAID | SM_RES_CAR |
                                 SM_RES_LAST));
    TEST_ASSERT_EQUAL(11760, r.protect_mv);

    /* a record of the layout before (version 1) is not read */
    r.version = 1;
    TEST_ASSERT_FALSE(sm_resume_valid(&r));
}

static void test_resume_record(void)
{
    sm_resume_t r;
    sm_policy_t p;
    sm_policy_t back;

    fresh();
    memset(&r, 0x5A, sizeof(r));    /* RTC memory after a power-on */
    TEST_ASSERT_FALSE(sm_resume_valid(&r));
    sm_resume_clear(&r);
    TEST_ASSERT_TRUE(sm_resume_valid(&r));
    TEST_ASSERT_EQUAL(0, r.flags);

    /* a sleep that was asked for with a wake time, 10 min in: 50 min are
       left of the hour, 20 of the check-in; the low warning was given */
    sm_policy_init(&p);
    p.state = SLEEP_MANAGER_SLEEPING;
    p.timed = true;
    p.t_wake = 3600000;
    p.t_periodic = 1800000;
    p.volt_armed = false;
    r.flags = SM_RES_LOW_SAID;
    sm_resume_seal(&r);
    sm_resume_save(&r, &p, SM_WAKE_NET | SM_WAKE_CAR, sm_cause_index("request"),
                   600000);
    TEST_ASSERT_TRUE(sm_resume_valid(&r));
    TEST_ASSERT_EQUAL(SM_RES_SHORT | SM_RES_CAR | SM_RES_TIMED | SM_RES_LOW_SAID,
                      r.flags);
    TEST_ASSERT_EQUAL(3000, r.timed_left_s);
    TEST_ASSERT_EQUAL(1200, r.periodic_left_s);
    TEST_ASSERT_EQUAL(1, r.wakes);
    TEST_ASSERT_EQUAL_STRING("request", sm_cause_name(r.cause));

    /* the short wake took 25 s of its boot: the sleep goes on with what is
       left, less those 25 s */
    sm_policy_init(&back);
    sm_resume_policy(&r, &back, &s_cfg, 25000);
    TEST_ASSERT_EQUAL(SLEEP_MANAGER_SLEEPING, back.state);
    TEST_ASSERT_TRUE(back.timed);
    TEST_ASSERT_EQUAL(25000 + 3000000 - 25000, back.t_wake);
    TEST_ASSERT_EQUAL(25000 + 1200000 - 25000, back.t_periodic);
    TEST_ASSERT_FALSE(back.volt_armed);
    TEST_ASSERT_FALSE(back.keep);

    /* a deadline that had passed at the wake is due at once, not in 49 days */
    p.timed = false;
    p.t_periodic = 500000;
    p.volt_armed = true;
    sm_resume_save(&r, &p, SM_WAKE_NET | SM_WAKE_LAST, sm_cause_index("delay"),
                   600000);
    TEST_ASSERT_EQUAL(SM_RES_SHORT | SM_RES_LAST | SM_RES_VOLT_ARMED |
                      SM_RES_LOW_SAID, r.flags);
    TEST_ASSERT_EQUAL(0, r.periodic_left_s);
    TEST_ASSERT_EQUAL(2, r.wakes);
    sm_resume_policy(&r, &back, &s_cfg, 30000);
    TEST_ASSERT_FALSE(back.timed);
    TEST_ASSERT_EQUAL(30000, back.t_periodic);
    TEST_ASSERT_TRUE(back.volt_armed);

    /* one flipped bit: not a record */
    r.timed_left_s ^= 1u;
    TEST_ASSERT_FALSE(sm_resume_valid(&r));
    r.timed_left_s ^= 1u;
    r.version++;
    TEST_ASSERT_FALSE(sm_resume_valid(&r));
}

static void test_cause_words(void)
{
    static const char *const WORDS[] =
        { "delay", "critical", "request", "guard", "test" };

    for (uint8_t i = 0; i < 5; i++)
    {
        TEST_ASSERT_EQUAL(i, sm_cause_index(WORDS[i]));
        TEST_ASSERT_EQUAL_STRING(WORDS[i], sm_cause_name(i));
    }

    TEST_ASSERT_EQUAL(0, sm_cause_index("nonsense"));
    TEST_ASSERT_EQUAL(0, sm_cause_index(NULL));
    TEST_ASSERT_EQUAL_STRING("delay", sm_cause_name(200));
}

/* ---- the short wake --------------------------------------------------------- */

static void test_short_wake(void)
{
    sm_short_t s = { 0 };

    fresh();

    /* something waits: stay, up to the limit and not past it */
    TEST_ASSERT_EQUAL(SM_SHORT_STAY,
                      sm_short_eval(&s, &s_cfg, true, true, 12.0f, true, false,
                                    1000));
    TEST_ASSERT_EQUAL(SM_SHORT_STAY,
                      sm_short_eval(&s, &s_cfg, true, true, 12.0f, true, false,
                                    44999));
    TEST_ASSERT_EQUAL(SM_SHORT_SLEEP,
                      sm_short_eval(&s, &s_cfg, true, true, 12.0f, true, false,
                                    45000));

    /* nothing waits: back to sleep, but not before everything has started */
    TEST_ASSERT_EQUAL(SM_SHORT_STAY,
                      sm_short_eval(&s, &s_cfg, true, true, 12.0f, false, false,
                                    4999));
    TEST_ASSERT_EQUAL(SM_SHORT_SLEEP,
                      sm_short_eval(&s, &s_cfg, true, true, 12.0f, false, false,
                                    5000));
    /* no reading of the battery changes nothing in that */
    TEST_ASSERT_EQUAL(SM_SHORT_SLEEP,
                      sm_short_eval(&s, &s_cfg, true, false, 0.0f, false, false,
                                    6000));

    /* a client asks to stay awake: a normal wake, at once */
    TEST_ASSERT_EQUAL(SM_SHORT_NORMAL,
                      sm_short_eval(&s, &s_cfg, true, true, 12.0f, false, true,
                                    2000));
}

static void test_short_wake_battery_back(void)
{
    sm_short_t s = { 0 };

    fresh();

    /* at the wake voltage for the wake delay: the wake by voltage */
    TEST_ASSERT_EQUAL(SM_SHORT_STAY,
                      sm_short_eval(&s, &s_cfg, true, true, 13.3f, false, false,
                                    6000));
    TEST_ASSERT_EQUAL(SM_SHORT_STAY,
                      sm_short_eval(&s, &s_cfg, true, true, 13.3f, false, false,
                                    6499));
    TEST_ASSERT_EQUAL(SM_SHORT_NORMAL,
                      sm_short_eval(&s, &s_cfg, true, true, 13.3f, false, false,
                                    6500));

    /* a spike that does not last is no wake */
    memset(&s, 0, sizeof(s));
    TEST_ASSERT_EQUAL(SM_SHORT_STAY,
                      sm_short_eval(&s, &s_cfg, true, true, 13.3f, false, false,
                                    6000));
    TEST_ASSERT_EQUAL(SM_SHORT_SLEEP,
                      sm_short_eval(&s, &s_cfg, true, true, 12.4f, false, false,
                                    6200));

    /* a sleep whose wake by voltage was not armed (asked for with the
       engine running) is not ended by the voltage it began with */
    memset(&s, 0, sizeof(s));
    TEST_ASSERT_EQUAL(SM_SHORT_SLEEP,
                      sm_short_eval(&s, &s_cfg, false, true, 14.1f, false, false,
                                    6000));
}

void sm_alert_tests(void)
{
    RUN_TEST(test_migrated_wake_mv);
    RUN_TEST(test_migrated_wake_delay_ms);
    RUN_TEST(test_migrated_v5);
    RUN_TEST(test_alert_once_per_fall);
    RUN_TEST(test_alert_a_dip_is_not_a_fall);
    RUN_TEST(test_alert_said_survives_a_wake);
    RUN_TEST(test_wake_first_at_once_then_the_gap);
    RUN_TEST(test_wake_floor);
    RUN_TEST(test_wake_last_word);
    RUN_TEST(test_wake_car_voltage);
    RUN_TEST(test_wake_deadlines_do_not_come_back);
    RUN_TEST(test_wake_nothing_after_the_protection);
    RUN_TEST(test_resume_keeps_what_was_said);
    RUN_TEST(test_resume_record);
    RUN_TEST(test_cause_words);
    RUN_TEST(test_short_wake);
    RUN_TEST(test_short_wake_battery_back);
}
