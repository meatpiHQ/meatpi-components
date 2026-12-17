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
 * @file test_hold.c
 * @brief A while-rule's hold_s and fresh_s (2026-12-03, GitHub issue
 *        #1048: a group polled only while the car says so is a while-rule
 *        on autopid.group). hold_s: the undo waits after the conditions
 *        stop holding, and does not come when they hold again meanwhile,
 *        between events too. fresh_s: a live value older than that does
 *        not hold; a provider that does not say counts as fresh.
 *        2026-12-11: the rule the issue prescribes with its own trigger
 *        (autopid.param, which is announced on a change only): let go
 *        for an old value it takes hold again when the value is back as
 *        it was, and one event's "no" does not outlive a live value
 *        that is good again.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "event_manager_private.h"

#define S(x) ((int64_t)(x) * 1000000)

static em_rule_t s_r[EM_RULES_MAX];
static int s_n;
static char s_err[96];

static esp_err_t parse(const char *json)
{
    cJSON *root = cJSON_Parse(json);

    s_err[0] = '\0';
    esp_err_t rc = em_rules_parse(root, s_r, EM_RULES_MAX, &s_n, s_err,
                                  sizeof(s_err));

    cJSON_Delete(root);
    return rc;
}

static em_event_t ev_param(const char *param, double value)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "autopid");
    snprintf(ev.name, sizeof(ev.name), "param");
    ev.kv[0] = (em_kv_t){ .key = "param", .type = EM_VAL_STR };
    snprintf(ev.kv[0].v.str, EM_STR_MAX, "%s", param);
    ev.kv[1] = (em_kv_t){ .key = "value", .type = EM_VAL_F64 };
    ev.kv[1].v.f64 = value;
    ev.n = 2;
    return ev;
}

static em_event_t ev_tick(void)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "timer");
    snprintf(ev.name, sizeof(ev.name), "tick");
    ev.kv[0] = (em_kv_t){ .key = "timer", .type = EM_VAL_STR };
    snprintf(ev.kv[0].v.str, EM_STR_MAX, "beat");
    ev.n = 1;
    return ev;
}

/* a live power mode and its age; s_age_ok false = the provider does not
   say */
static const char *s_mode = "1";
static uint32_t s_age_ms;
static bool s_age_ok = true;

static esp_err_t resolve(const char *name, char *out, size_t len)
{
    if (strcmp(name, "autopid.SW_PWRMODE") == 0)
    {
        snprintf(out, len, "%s", s_mode);
        return ESP_OK;
    }

    return ESP_ERR_NOT_FOUND;
}

static esp_err_t age(const char *name, uint32_t *age_ms)
{
    if (!s_age_ok || strcmp(name, "autopid.SW_PWRMODE") != 0)
    {
        return ESP_ERR_NOT_SUPPORTED;
    }

    *age_ms = s_age_ms;
    return ESP_OK;
}

/* the engine's event pass for rule 0: decide, and applied on a RUN */
static em_step_t step(em_rule_state_t *st, const em_event_t *ev,
                      const char *sel, int64_t now)
{
    em_step_t s = em_rule_decide(&s_r[0], st, ev, sel, now, resolve, NULL);

    if (s == EM_STEP_RUN)
    {
        em_rule_applied(&s_r[0], st);
    }

    return s;
}

static void test_hold_fresh_parse(void)
{
    /* accepted: whole seconds, hold with undo, fresh with a live value */
    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, parse("[{\"name\":\"drive\",\"on\":\"timer.tick\","
        "\"when\":[{\"value\":\"${autopid.SW_PWRMODE}\",\"op\":\">=\",\"val\":1}],"
        "\"do\":\"autopid.group\",\"with\":{\"group\":\"drive\",\"enabled\":true},"
        "\"undo\":true,\"hold_s\":60,\"fresh_s\":120}]"), s_err);
    TEST_ASSERT_EQUAL_UINT32(60000, s_r[0].hold_ms);
    TEST_ASSERT_EQUAL_UINT32(120000, s_r[0].fresh_ms);

    /* absent and 0: none, as before */
    TEST_ASSERT_EQUAL(ESP_OK, parse("[{\"name\":\"a\",\"on\":\"timer.tick\","
        "\"do\":\"log.note\",\"hold_s\":0}]"));
    TEST_ASSERT_EQUAL_UINT32(0, s_r[0].hold_ms);
    TEST_ASSERT_EQUAL_UINT32(0, s_r[0].fresh_ms);

    static const struct
    {
        const char *json;
        const char *err;
    } BAD[] =
    {
        /* a hold needs a while rule: a plain rule has no undo to delay */
        { "[{\"name\":\"a\",\"on\":\"timer.tick\",\"do\":\"log.note\","
          "\"hold_s\":60}]", "rules[0]: hold_s needs undo (a while rule)" },
        /* fresh_s with no live value to age */
        { "[{\"name\":\"a\",\"on\":\"autopid.param\",\"when\":[{\"key\":\"value\","
          "\"op\":\">\",\"val\":1}],\"do\":\"autopid.group\",\"undo\":true,"
          "\"fresh_s\":60}]",
          "rules[0]: fresh_s needs a condition on a live value (${...})" },
        { "[{\"name\":\"a\",\"on\":\"timer.tick\",\"do\":\"autopid.group\","
          "\"undo\":true,\"hold_s\":-1}]", "rules[0]: hold_s 0..86400 (whole s)" },
        { "[{\"name\":\"a\",\"on\":\"timer.tick\",\"do\":\"autopid.group\","
          "\"undo\":true,\"hold_s\":1.5}]", "rules[0]: hold_s 0..86400 (whole s)" },
        { "[{\"name\":\"a\",\"on\":\"timer.tick\",\"do\":\"autopid.group\","
          "\"undo\":true,\"hold_s\":86401}]", "rules[0]: hold_s 0..86400 (whole s)" },
        { "[{\"name\":\"a\",\"on\":\"timer.tick\",\"do\":\"autopid.group\","
          "\"undo\":true,\"hold_s\":\"60\"}]", "rules[0]: hold_s 0..86400 (whole s)" },
        { "[{\"name\":\"a\",\"on\":\"timer.tick\",\"when\":[{\"value\":"
          "\"${autopid.SW_PWRMODE}\",\"op\":\">=\",\"val\":1}],\"do\":\"log.note\","
          "\"fresh_s\":-5}]", "rules[0]: fresh_s 0..86400 (whole s)" },
    };

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG, parse(BAD[i].json),
                                  BAD[i].json);
        TEST_ASSERT_EQUAL_STRING(BAD[i].err, s_err);
    }
}

/* the car's power mode as the trigger's own field: off starts the hold,
   on again cancels it, the 1 s re-check ends it when it runs out */
static void test_hold_on_a_trigger_field(void)
{
    em_rule_state_t st;
    em_event_t on = ev_param("SW_PWRMODE", 1), off = ev_param("SW_PWRMODE", 0);
    const char *sel = "autopid.param";

    memset(&st, 0, sizeof(st));
    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, parse("[{\"name\":\"drive\",\"on\":\"autopid.param\","
        "\"match\":{\"param\":\"SW_PWRMODE\"},"
        "\"when\":[{\"key\":\"value\",\"op\":\">=\",\"val\":1}],"
        "\"do\":\"autopid.group\",\"undo\":true,\"hold_s\":60}]"), s_err);

    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(0)));
    TEST_ASSERT_TRUE(st.active);

    /* off: no undo yet, the hold runs */
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &off, sel, S(10)));
    TEST_ASSERT_TRUE(st.active);
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(40), resolve));

    /* on again within the hold: nothing runs, the hold is cancelled */
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &on, sel, S(45)));
    TEST_ASSERT_EQUAL_INT64(0, st.release_us);
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(200), resolve));

    /* off again: a full hold from here, the re-check ends it, once */
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &off, sel, S(300)));
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(359), resolve));
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(360), resolve));
    TEST_ASSERT_FALSE(st.active);
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(361), resolve));

    /* an off event after the hold ran out ends it there too */
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(400)));
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &off, sel, S(410)));
    TEST_ASSERT_EQUAL(EM_STEP_UNDO, step(&st, &off, sel, S(470)));
    TEST_ASSERT_FALSE(st.active);

    /* hold_s 0: the undo at once, as before */
    TEST_ASSERT_EQUAL(ESP_OK, parse("[{\"name\":\"drive\",\"on\":\"autopid.param\","
        "\"when\":[{\"key\":\"value\",\"op\":\">=\",\"val\":1}],"
        "\"do\":\"autopid.group\",\"undo\":true}]"));
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(0)));
    TEST_ASSERT_EQUAL(EM_STEP_UNDO, step(&st, &off, sel, S(1)));
}

/* a live value: the hold between events, and fresh_s */
static void test_hold_and_fresh_on_a_live_value(void)
{
    em_rule_state_t st;
    em_event_t tick = ev_tick();
    const char *sel = "timer.tick";

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, parse("[{\"name\":\"drive\",\"on\":\"timer.tick\","
        "\"when\":[{\"value\":\"${autopid.SW_PWRMODE}\",\"op\":\">=\",\"val\":1}],"
        "\"do\":\"autopid.group\",\"undo\":true,\"hold_s\":30,\"fresh_s\":120}]"), s_err);
    em_eval_set_age_reader(age);
    memset(&st, 0, sizeof(st));
    s_mode = "1";
    s_age_ok = true;
    s_age_ms = 5000;

    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &tick, sel, S(0)));

    /* the value drops between events: the hold, then the undo */
    s_mode = "0";
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(1), resolve));
    s_mode = "1";
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(20), resolve)); /* back */
    TEST_ASSERT_EQUAL_INT64(0, st.release_us);
    s_mode = "0";
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(40), resolve));
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(70), resolve));

    /* an "on" older than fresh_s holds nothing: the bus went quiet */
    memset(&st, 0, sizeof(st));
    s_mode = "1";
    s_age_ms = 121000;
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &tick, sel, S(100)));
    s_age_ms = 120000; /* at the limit: still fresh */
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &tick, sel, S(101)));

    /* it ages out while active: the hold, then the undo */
    s_age_ms = 125000;
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(102), resolve));
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(132), resolve));

    /* a provider that does not say, or no age reader: fresh */
    memset(&st, 0, sizeof(st));
    s_age_ok = false;
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &tick, sel, S(200)));
    memset(&st, 0, sizeof(st));
    s_age_ok = true;
    em_eval_set_age_reader(NULL);
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &tick, sel, S(300)));
}

/* no hold_s (2026-12-03): the value ages past fresh_s between events and
   the undo is due at once */
static void test_fresh_without_hold_undoes_at_once(void)
{
    em_rule_state_t st;
    em_event_t tick = ev_tick();

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, parse("[{\"name\":\"drive\",\"on\":\"timer.tick\","
        "\"when\":[{\"value\":\"${autopid.SW_PWRMODE}\",\"op\":\">=\",\"val\":1}],"
        "\"do\":\"autopid.group\",\"undo\":true,\"fresh_s\":120}]"), s_err);
    em_eval_set_age_reader(age);
    memset(&st, 0, sizeof(st));
    s_mode = "1";
    s_age_ok = true;
    s_age_ms = 5000;
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &tick, "timer.tick", S(0)));
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(1), resolve));
    s_age_ms = 125000;
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(2), resolve));
    em_eval_set_age_reader(NULL);
}

/* the rule of the issue, with the trigger it prescribes: the value's own
   announcement, which comes when the value CHANGES */
static void parse_drive_rule(int cooldown_ms)
{
    char json[512];

    snprintf(json, sizeof(json),
             "[{\"name\":\"drive\",\"on\":\"autopid.param\","
             "\"match\":{\"param\":\"SW_PWRMODE\"},"
             "\"when\":[{\"value\":\"${autopid.SW_PWRMODE}\",\"op\":\">=\",\"val\":1}],"
             "\"do\":\"autopid.group\",\"with\":{\"group\":\"drive\",\"enabled\":true},"
             "\"undo\":true,\"hold_s\":60,\"fresh_s\":120,\"cooldown_ms\":%d}]",
             cooldown_ms);
    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, parse(json), s_err);
    em_eval_set_age_reader(age);
    s_age_ok = true;
}

/* what the dispatcher's pass between events does for rule 0 */
static bool pass_rearms(em_rule_state_t *st, int64_t now)
{
    if (em_rule_rearm(&s_r[0], st, now, resolve))
    {
        em_rule_applied(&s_r[0], st);
        return true;
    }

    return false;
}

static void test_let_go_for_an_old_value_takes_hold_again(void)
{
    em_rule_state_t st;
    em_event_t on = ev_param("SW_PWRMODE", 1);
    const char *sel = "autopid.param";

    parse_drive_rule(0);
    TEST_ASSERT_TRUE(em_rule_all_live(&s_r[0]));
    memset(&st, 0, sizeof(st));
    s_mode = "1";
    s_age_ms = 100;

    /* the car is on: the value's first announcement applies the rule */
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(0)));
    TEST_ASSERT_TRUE(st.active);
    TEST_ASSERT_FALSE(pass_rearms(&st, S(1)));      /* active: nothing to do */

    /* the bus goes quiet with 1 as the last value: old after 120 s, the
       hold of 60 s, then the undo */
    s_age_ms = 121000;
    TEST_ASSERT_EQUAL(EM_LIVE_STALE, em_rule_live(&s_r[0], &st, resolve));
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(121), resolve));
    TEST_ASSERT_FALSE(pass_rearms(&st, S(122)));    /* still active */
    s_age_ms = 182000;
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(182), resolve));
    TEST_ASSERT_FALSE(st.active);
    TEST_ASSERT_TRUE(st.let_go_stale);

    /* still quiet: it waits */
    s_age_ms = 300000;
    TEST_ASSERT_FALSE(pass_rearms(&st, S(300)));
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(300), resolve));

    /* the car wakes and sends 1 again. The same number as the last one
       announced: NO event comes. Until 2026-12-11 the rule stayed off
       until the value took another number */
    s_age_ms = 400;
    TEST_ASSERT_EQUAL(EM_LIVE_HOLDS, em_rule_live(&s_r[0], &st, resolve));
    TEST_ASSERT_TRUE(pass_rearms(&st, S(400)));
    TEST_ASSERT_TRUE(st.active);
    TEST_ASSERT_FALSE(st.let_go_stale);
    TEST_ASSERT_FALSE(pass_rearms(&st, S(401)));    /* once */
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(401), resolve));

    /* let go for an old value again, and the value comes back as 0: the
       car is off, nothing takes hold, and the wait for the old value ends
       (a later 1 is a change, announced, and applies the rule itself) */
    s_age_ms = 121000;
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(600), resolve));
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(661), resolve));
    TEST_ASSERT_TRUE(st.let_go_stale);
    s_mode = "0";
    s_age_ms = 300;
    TEST_ASSERT_EQUAL(EM_LIVE_FAILS, em_rule_live(&s_r[0], &st, resolve));
    TEST_ASSERT_FALSE(pass_rearms(&st, S(700)));
    TEST_ASSERT_FALSE(st.let_go_stale);
    s_mode = "1";
    TEST_ASSERT_FALSE(pass_rearms(&st, S(701)));    /* the event's turn */
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(702)));
    TEST_ASSERT_TRUE(st.active);
}

static void test_let_go_for_its_value_is_not_taken_up_between_events(void)
{
    em_rule_state_t st;
    em_event_t on = ev_param("SW_PWRMODE", 1);
    em_event_t off = ev_param("SW_PWRMODE", 0);
    const char *sel = "autopid.param";

    /* undone because the value said so (an event, then the hold): only
       an event applies the rule again, whatever the value is meanwhile */
    parse_drive_rule(0);
    memset(&st, 0, sizeof(st));
    s_mode = "1";
    s_age_ms = 100;
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(0)));
    s_mode = "0";
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &off, sel, S(10)));
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(71), resolve));
    TEST_ASSERT_FALSE(st.active);
    TEST_ASSERT_FALSE(st.let_go_stale);
    s_mode = "1";
    TEST_ASSERT_FALSE(pass_rearms(&st, S(80)));

    /* a rule that never took hold is not taken up either */
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_FALSE(pass_rearms(&st, S(90)));

    /* the cooldown counts for the pass as it does for an event */
    parse_drive_rule(600000);
    memset(&st, 0, sizeof(st));
    s_age_ms = 100;
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(1000)));
    s_age_ms = 121000;
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(1121), resolve));
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(1182), resolve));
    s_age_ms = 100;
    TEST_ASSERT_FALSE(pass_rearms(&st, S(1200)));   /* 200 s after the fire */
    TEST_ASSERT_TRUE(st.let_go_stale);              /* still looked for */
    TEST_ASSERT_TRUE(pass_rearms(&st, S(1601)));

    /* a disabled rule, and a plain rule (no undo), are left alone */
    s_r[0].enabled = false;
    st.active = false;
    st.let_go_stale = true;
    TEST_ASSERT_FALSE(pass_rearms(&st, S(3000)));
    s_r[0].enabled = true;
    s_r[0].undo = false;
    TEST_ASSERT_FALSE(pass_rearms(&st, S(3000)));
}

static void test_an_events_no_does_not_outlive_a_good_live_value(void)
{
    em_rule_state_t st;
    em_event_t on = ev_param("SW_PWRMODE", 1);
    em_event_t off = ev_param("SW_PWRMODE", 0);
    const char *sel = "autopid.param";

    /* a value sent once a change: 1 to 0 is announced, the 1 that follows
       inside min_event_interval_ms is not (the rate floor drops it), and
       the frame is not sent again. The cache holds 1, young. Until
       2026-12-11 the event's "no" stood, the hold ran out and the group
       went off with the car on */
    parse_drive_rule(0);
    memset(&st, 0, sizeof(st));
    s_mode = "1";
    s_age_ms = 100;
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(0)));
    s_mode = "0";
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &off, sel, S(10)));
    TEST_ASSERT_FALSE(st.ev_failed);            /* the live values judge */
    TEST_ASSERT_TRUE(st.release_us != 0);       /* the hold runs         */
    s_mode = "1";
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(11), resolve));
    TEST_ASSERT_EQUAL_INT64(0, st.release_us);  /* held again            */
    TEST_ASSERT_FALSE(em_rule_recheck(&s_r[0], &st, S(75), resolve));
    TEST_ASSERT_TRUE(st.active);

    /* a condition on the trigger's own field cannot be judged between
       events: there the event's "no" stands, as before */
    TEST_ASSERT_EQUAL(ESP_OK, parse("[{\"name\":\"f\",\"on\":\"autopid.param\","
        "\"when\":[{\"key\":\"value\",\"op\":\">=\",\"val\":1}],"
        "\"do\":\"autopid.group\",\"undo\":true,\"hold_s\":60}]"));
    TEST_ASSERT_FALSE(em_rule_all_live(&s_r[0]));
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_EQUAL(EM_STEP_RUN, step(&st, &on, sel, S(0)));
    TEST_ASSERT_EQUAL(EM_STEP_NONE, step(&st, &off, sel, S(10)));
    TEST_ASSERT_TRUE(st.ev_failed);
    TEST_ASSERT_TRUE(em_rule_recheck(&s_r[0], &st, S(71), resolve));

    /* `changed` cannot be judged between events either; no condition at
       all is not "all live" */
    TEST_ASSERT_EQUAL(ESP_OK, parse("[{\"name\":\"c\",\"on\":\"timer.tick\","
        "\"when\":[{\"value\":\"${autopid.SW_PWRMODE}\",\"op\":\"changed\"}],"
        "\"do\":\"log.note\"}]"));
    TEST_ASSERT_FALSE(em_rule_all_live(&s_r[0]));
    TEST_ASSERT_EQUAL(ESP_OK, parse("[{\"name\":\"n\",\"on\":\"timer.tick\","
        "\"do\":\"log.note\"}]"));
    TEST_ASSERT_FALSE(em_rule_all_live(&s_r[0]));
}

/* test_status.c: the status registry (2026-12-15); run from here because
 * test_main.c is over the line limit and takes no new lines */
void run_status_tests(void);

void run_hold_tests(void)
{
    RUN_TEST(test_hold_fresh_parse);
    RUN_TEST(test_hold_on_a_trigger_field);
    RUN_TEST(test_hold_and_fresh_on_a_live_value);
    RUN_TEST(test_fresh_without_hold_undoes_at_once);
    RUN_TEST(test_let_go_for_an_old_value_takes_hold_again);
    RUN_TEST(test_let_go_for_its_value_is_not_taken_up_between_events);
    RUN_TEST(test_an_events_no_does_not_outlive_a_good_live_value);
    run_status_tests();
}
