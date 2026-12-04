/**
 * @file test_hold.c
 * @brief A while-rule's hold_s and fresh_s (2026-12-03, GitHub issue
 *        #1048: a group polled only while the car says so is a while-rule
 *        on autopid.group). hold_s: the undo waits after the conditions
 *        stop holding, and does not come when they hold again meanwhile,
 *        between events too. fresh_s: a live value older than that does
 *        not hold; a provider that does not say counts as fresh.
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
    } BAD[] = {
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

void run_hold_tests(void)
{
    RUN_TEST(test_hold_fresh_parse);
    RUN_TEST(test_hold_on_a_trigger_field);
    RUN_TEST(test_hold_and_fresh_on_a_live_value);
    RUN_TEST(test_fresh_without_hold_undoes_at_once);
}
