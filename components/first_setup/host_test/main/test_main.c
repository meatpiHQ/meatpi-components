/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file test_main.c
 * @brief The pure rules of the factory default mode (first_setup_core.c):
 *        the button's two gestures, the window's clock, the two passwords.
 */
#include <string.h>

#include "unity.h"

#include "first_setup_private.h"

#define FACTORY "@meatpi#"

static fs_btn_t s_btn;

void setUp(void)
{
    fs_btn_reset(&s_btn);
}

void tearDown(void)
{
}

/** The button held (or left alone) for @p ms, sampled as the loop samples
 *  it. Returns the last event that was not "none", and counts them. */
static fs_btn_event_t run(bool pressed, uint32_t ms, int *events)
{
    fs_btn_event_t last = FS_BTN_NONE;

    for (uint32_t t = 0; t < ms; t += FS_TICK_MS)
    {
        fs_btn_event_t ev = fs_btn_step(&s_btn, pressed, FS_TICK_MS);

        if (ev != FS_BTN_NONE)
        {
            last = ev;

            if (events != NULL)
            {
                (*events)++;
            }
        }
    }

    return last;
}

/* ---- the button --------------------------------------------------------------- */

static void test_button_left_alone(void)
{
    int events = 0;

    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(false, 60000, &events));
    TEST_ASSERT_EQUAL(0, events);
}

static void test_button_hold_opens_once(void)
{
    int events = 0;

    /* not before the five seconds are over */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, FS_HOLD_MS - FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(0, events);

    /* at five seconds, while the button is still down */
    TEST_ASSERT_EQUAL(FS_BTN_HOLD, run(true, FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(1, events);

    /* held on for a minute: no second hold */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, 60000, &events));
    TEST_ASSERT_EQUAL(1, events);

    /* and letting go is no press: the hand that opened the window must not
       confirm anything by releasing the button */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(false, 1000, &events));
    TEST_ASSERT_EQUAL(1, events);

    /* the next hold counts again */
    TEST_ASSERT_EQUAL(FS_BTN_HOLD, run(true, FS_HOLD_MS, &events));
    TEST_ASSERT_EQUAL(2, events);
}

static void test_button_short_press(void)
{
    int events = 0;

    /* a press of 300 ms: nothing while it is down, the event at the release */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, 300, &events));
    TEST_ASSERT_EQUAL(FS_BTN_PRESS, run(false, FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(1, events);

    /* the shortest and the longest that count */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, FS_PRESS_MIN_MS, &events));
    TEST_ASSERT_EQUAL(FS_BTN_PRESS, run(false, FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, FS_PRESS_MAX_MS, &events));
    TEST_ASSERT_EQUAL(FS_BTN_PRESS, run(false, FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(3, events);
}

static void test_button_glitch_and_long_press_are_nothing(void)
{
    int events = 0;

    /* one sample low: a glitch */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(false, 500, &events));

    /* 3 s: too long for a press, too short for a hold */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, 3000, &events));
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(false, 500, &events));

    /* 4.95 s and let go: neither */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, FS_HOLD_MS - FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(false, 500, &events));
    TEST_ASSERT_EQUAL(0, events);
}

static void test_button_bounce_does_not_add_up(void)
{
    int events = 0;

    /* down 4 s, up for one sample, down 4 s: two holds that were not held */
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, 4000, &events));
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(false, FS_TICK_MS, &events));
    TEST_ASSERT_EQUAL(FS_BTN_NONE, run(true, 4000, &events));
    TEST_ASSERT_EQUAL(0, events);
}

static void test_button_held_for_good_does_not_wrap(void)
{
    fs_btn_t b = { .down_ms = UINT32_MAX - 10u, .fired = true };

    TEST_ASSERT_EQUAL(FS_BTN_NONE, fs_btn_step(&b, true, FS_TICK_MS));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, b.down_ms);
    TEST_ASSERT_EQUAL(FS_BTN_NONE, fs_btn_step(&b, true, FS_TICK_MS));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, b.down_ms);
    TEST_ASSERT_TRUE(b.fired);
}

/* ---- the window ------------------------------------------------------------------ */

static void test_window_closes_after_three_minutes_without_a_request(void)
{
    fs_window_t w;

    fs_window_open(&w, 1000);
    TEST_ASSERT_EQUAL_UINT32(FS_WINDOW_IDLE_S, fs_window_left_s(&w, 1000));
    TEST_ASSERT_EQUAL_UINT32(1, fs_window_left_s(&w, 1000 + FS_WINDOW_IDLE_S - 1));
    TEST_ASSERT_EQUAL_UINT32(0, fs_window_left_s(&w, 1000 + FS_WINDOW_IDLE_S));
    TEST_ASSERT_EQUAL_UINT32(0, fs_window_left_s(&w, 1000 + 86400));
}

static void test_window_a_request_starts_the_three_minutes_again(void)
{
    fs_window_t w;

    fs_window_open(&w, 1000);
    fs_window_request(&w, 1100);
    TEST_ASSERT_EQUAL_UINT32(FS_WINDOW_IDLE_S, fs_window_left_s(&w, 1100));
    TEST_ASSERT_EQUAL_UINT32(80, fs_window_left_s(&w, 1200));
    TEST_ASSERT_EQUAL_UINT32(0, fs_window_left_s(&w, 1100 + FS_WINDOW_IDLE_S));
}

static void test_window_ten_minutes_at_most(void)
{
    fs_window_t w;

    fs_window_open(&w, 1000);

    /* a page that asks every two seconds for good */
    for (uint32_t t = 1000; t < 1000 + FS_WINDOW_CAP_S; t += 2)
    {
        fs_window_request(&w, t);
        TEST_ASSERT_TRUE(fs_window_left_s(&w, t) > 0);
    }

    /* near the end the cap is what is left, not the three minutes */
    fs_window_request(&w, 1000 + FS_WINDOW_CAP_S - 30);
    TEST_ASSERT_EQUAL_UINT32(30, fs_window_left_s(&w, 1000 + FS_WINDOW_CAP_S - 30));

    fs_window_request(&w, 1000 + FS_WINDOW_CAP_S);
    TEST_ASSERT_EQUAL_UINT32(0, fs_window_left_s(&w, 1000 + FS_WINDOW_CAP_S));
    fs_window_request(&w, 1000 + FS_WINDOW_CAP_S + 5);
    TEST_ASSERT_EQUAL_UINT32(0, fs_window_left_s(&w, 1000 + FS_WINDOW_CAP_S + 5));
}

static void test_window_a_clock_that_ran_backwards_closes_it(void)
{
    fs_window_t w;

    fs_window_open(&w, 1000);
    TEST_ASSERT_EQUAL_UINT32(0, fs_window_left_s(&w, 999));
    fs_window_request(&w, 1050);
    TEST_ASSERT_EQUAL_UINT32(0, fs_window_left_s(&w, 1049));
}

/* ---- the passwords ----------------------------------------------------------------- */

static void test_ap_password_rule(void)
{
    char longest[FS_AP_PW_MAX + 2];

    TEST_ASSERT_NULL(fs_ap_password_reason("12345678", FACTORY));
    TEST_ASSERT_NULL(fs_ap_password_reason("correct horse battery", FACTORY));
    TEST_ASSERT_NULL(fs_ap_password_reason("a b~c!d\"e'f", FACTORY));

    TEST_ASSERT_NOT_NULL(fs_ap_password_reason(NULL, FACTORY));
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason("", FACTORY));
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason("1234567", FACTORY));

    /* the factory password itself, whatever its length says */
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason(FACTORY, FACTORY));
    TEST_ASSERT_NOT_NULL(strstr(fs_ap_password_reason(FACTORY, FACTORY),
                                "factory password"));
    /* a near miss is a password of its own */
    TEST_ASSERT_NULL(fs_ap_password_reason("@meatpi#1", FACTORY));
    TEST_ASSERT_NULL(fs_ap_password_reason("@Meatpi#", FACTORY));

    /* 63 characters are a passphrase, 64 are not */
    memset(longest, 'a', sizeof(longest));
    longest[FS_AP_PW_MAX] = '\0';
    TEST_ASSERT_NULL(fs_ap_password_reason(longest, FACTORY));
    longest[FS_AP_PW_MAX] = 'a';
    longest[FS_AP_PW_MAX + 1] = '\0';
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason(longest, FACTORY));

    /* a passphrase is plain ASCII: no control character, nothing above */
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason("tab\tinside1", FACTORY));
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason("line\ninside1", FACTORY));
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason("del\x7Finside1", FACTORY));
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason("p\xC3\xA4ssw\xC3\xB6rt", FACTORY));

    /* no factory password given: the other rules stand */
    TEST_ASSERT_NULL(fs_ap_password_reason(FACTORY, NULL));
    TEST_ASSERT_NOT_NULL(fs_ap_password_reason("short", NULL));
}

static void test_admin_password_rule(void)
{
    char longest[FS_ADMIN_PW_MAX + 2];

    TEST_ASSERT_NULL(fs_admin_password_reason("12345678", FACTORY));
    TEST_ASSERT_NULL(fs_admin_password_reason("p\xC3\xA4ssw\xC3\xB6rt", FACTORY));

    TEST_ASSERT_NOT_NULL(fs_admin_password_reason(NULL, FACTORY));
    TEST_ASSERT_NOT_NULL(fs_admin_password_reason("", FACTORY));
    TEST_ASSERT_NOT_NULL(fs_admin_password_reason("1234567", FACTORY));

    /* the public password must not become the admin password either */
    TEST_ASSERT_NOT_NULL(fs_admin_password_reason(FACTORY, FACTORY));
    TEST_ASSERT_NULL(fs_admin_password_reason(FACTORY, NULL));

    memset(longest, 'a', sizeof(longest));
    longest[FS_ADMIN_PW_MAX] = '\0';
    TEST_ASSERT_NULL(fs_admin_password_reason(longest, FACTORY));
    longest[FS_ADMIN_PW_MAX] = 'a';
    longest[FS_ADMIN_PW_MAX + 1] = '\0';
    TEST_ASSERT_NOT_NULL(fs_admin_password_reason(longest, FACTORY));

    /* each reason names the password it is about: the page has two */
    TEST_ASSERT_NOT_NULL(strstr(fs_admin_password_reason("short", FACTORY), "admin"));
    TEST_ASSERT_NOT_NULL(strstr(fs_ap_password_reason("short", FACTORY), "access point"));
}

static void test_phase_names(void)
{
    TEST_ASSERT_EQUAL_STRING("off", first_setup_phase_name(FIRST_SETUP_OFF));
    TEST_ASSERT_EQUAL_STRING("idle", first_setup_phase_name(FIRST_SETUP_IDLE));
    TEST_ASSERT_EQUAL_STRING("opening", first_setup_phase_name(FIRST_SETUP_OPENING));
    TEST_ASSERT_EQUAL_STRING("open", first_setup_phase_name(FIRST_SETUP_OPEN));
    TEST_ASSERT_EQUAL_STRING("pending", first_setup_phase_name(FIRST_SETUP_PENDING));
    TEST_ASSERT_EQUAL_STRING("stored", first_setup_phase_name(FIRST_SETUP_STORED));
    TEST_ASSERT_EQUAL_STRING("off", first_setup_phase_name((first_setup_phase_t)99));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_button_left_alone);
    RUN_TEST(test_button_hold_opens_once);
    RUN_TEST(test_button_short_press);
    RUN_TEST(test_button_glitch_and_long_press_are_nothing);
    RUN_TEST(test_button_bounce_does_not_add_up);
    RUN_TEST(test_button_held_for_good_does_not_wrap);
    RUN_TEST(test_window_closes_after_three_minutes_without_a_request);
    RUN_TEST(test_window_a_request_starts_the_three_minutes_again);
    RUN_TEST(test_window_ten_minutes_at_most);
    RUN_TEST(test_window_a_clock_that_ran_backwards_closes_it);
    RUN_TEST(test_ap_password_rule);
    RUN_TEST(test_admin_password_rule);
    RUN_TEST(test_phase_names);
    UNITY_END();
}
