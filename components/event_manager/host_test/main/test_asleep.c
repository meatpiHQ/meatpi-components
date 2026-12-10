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
 * @file test_asleep.c
 * @brief Host tests of rules while the unit sleeps (2026-12-10): the two
 *        rule keys, their check against an action's class, the floor under
 *        a rule's cooldown, the gate, and the store of kept actions
 *        (event_manager_defer.c).
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "event_manager_private.h"

static em_rule_t s_r[4];
static em_defer_store_t s_store;

static int parse(const char *json, char *err, size_t err_len)
{
    cJSON *arr = cJSON_Parse(json);
    int count = 0;

    TEST_ASSERT_NOT_NULL(arr);

    esp_err_t rc = em_rules_parse(arr, s_r, 4, &count, err, err_len);

    cJSON_Delete(arr);
    return (rc == ESP_OK) ? count : -1;
}

/* the registry of the tests: a class per action name */
static int class_of(const char *action)
{
    if (strcmp(action, "log.note") == 0)      return EM_ASLEEP_LOCAL;
    if (strcmp(action, "mqtt.publish") == 0)  return EM_ASLEEP_NET;
    if (strcmp(action, "obd.request") == 0)   return EM_ASLEEP_CAR;
    if (strcmp(action, "autopid.group") == 0) return EM_ASLEEP_NO;

    return -1;
}

static em_event_t ev_low(double volts)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "battery");
    snprintf(ev.name, sizeof(ev.name), "low");
    ev.ts_us = 5;
    ev.kv[0] = (em_kv_t){ .key = "volts", .type = EM_VAL_F64 };
    ev.kv[0].v.f64 = volts;
    ev.kv[1] = (em_kv_t){ .key = "why", .type = EM_VAL_STR };
    snprintf(ev.kv[1].v.str, EM_STR_MAX, "parked");
    ev.kv[2] = (em_kv_t){ .key = "n", .type = EM_VAL_I64 };
    ev.kv[2].v.i64 = -7;
    ev.kv[3] = (em_kv_t){ .key = "ok", .type = EM_VAL_BOOL };
    ev.kv[3].v.b = true;
    ev.n = 4;
    return ev;
}

/* ---- the rule keys ------------------------------------------------------------ */

static void test_keys_default_off(void)
{
    char err[96] = "";

    /* a rule from before the keys existed: an awake-only rule */
    TEST_ASSERT_EQUAL(1, parse("[{\"name\":\"a\",\"on\":\"battery.low\","
                               "\"do\":\"mqtt.publish\"}]", err, sizeof(err)));
    TEST_ASSERT_FALSE(s_r[0].asleep);
    TEST_ASSERT_FALSE(s_r[0].wake_car);

    TEST_ASSERT_EQUAL(1, parse("[{\"name\":\"a\",\"on\":\"battery.low\","
                               "\"do\":\"obd.request\",\"asleep\":true,"
                               "\"wake_car\":true}]", err, sizeof(err)));
    TEST_ASSERT_TRUE(s_r[0].asleep);
    TEST_ASSERT_TRUE(s_r[0].wake_car);

    /* only a JSON true switches one on */
    TEST_ASSERT_EQUAL(1, parse("[{\"name\":\"a\",\"on\":\"battery.low\","
                               "\"do\":\"mqtt.publish\",\"asleep\":1,"
                               "\"wake_car\":\"yes\"}]", err, sizeof(err)));
    TEST_ASSERT_FALSE(s_r[0].asleep);
    TEST_ASSERT_FALSE(s_r[0].wake_car);
}

static esp_err_t check(const char *action, bool asleep, bool wake_car,
                       bool undo, char *err, size_t err_len)
{
    em_rule_t r = { 0 };

    snprintf(r.name, sizeof(r.name), "rule1");
    snprintf(r.action, sizeof(r.action), "%s", action);
    r.asleep = asleep;
    r.wake_car = wake_car;
    r.undo = undo;
    err[0] = '\0';
    return em_rules_validate_asleep(&r, 1, class_of, err, err_len);
}

static void test_validate_against_the_class(void)
{
    char err[96];

    /* without the switch every action passes, whatever its class */
    TEST_ASSERT_EQUAL(ESP_OK, check("autopid.group", false, false, true,
                                    err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, check("obd.request", false, false, false,
                                    err, sizeof(err)));

    TEST_ASSERT_EQUAL(ESP_OK, check("log.note", true, false, false,
                                    err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, check("mqtt.publish", true, false, false,
                                    err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, check("obd.request", true, true, false,
                                    err, sizeof(err)));

    /* an action that is of no use asleep */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      check("autopid.group", true, false, false, err,
                            sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "rule1"));
    TEST_ASSERT_NOT_NULL(strstr(err, "cannot run while asleep"));

    /* the car needs the second switch */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      check("obd.request", true, false, false, err,
                            sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "wake_car needed"));

    /* the second switch alone, or on an action that is not the car's */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      check("obd.request", false, true, false, err,
                            sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "wake_car needs asleep"));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      check("mqtt.publish", true, true, false, err,
                            sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "does not reach the car"));

    /* a while-rule does not run asleep */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      check("log.note", true, false, true, err, sizeof(err)));

    /* an unknown action is somebody else's finding */
    TEST_ASSERT_EQUAL(ESP_OK, check("no.such", true, true, false, err,
                                    sizeof(err)));
}

/* ---- once a minute at most ---------------------------------------------------- */

static void test_cooldown_floor(void)
{
    char err[96] = "";
    em_rule_state_t st = { 0 };
    em_event_t ev = ev_low(12.0);
    bool sup = false;

    TEST_ASSERT_EQUAL(1, parse("[{\"name\":\"a\",\"on\":\"battery.low\","
                               "\"do\":\"log.note\",\"asleep\":true}]",
                               err, sizeof(err)));

    int64_t t0 = 1000000;

    TEST_ASSERT_EQUAL(EM_STEP_RUN,
                      em_rule_decide_min(&s_r[0], &st, &ev, "battery.low", t0,
                                         NULL, &sup, EM_ASLEEP_GAP_MS));
    /* 59 s later: held, and counted as suppressed */
    TEST_ASSERT_EQUAL(EM_STEP_NONE,
                      em_rule_decide_min(&s_r[0], &st, &ev, "battery.low",
                                         t0 + 59000000LL, NULL, &sup,
                                         EM_ASLEEP_GAP_MS));
    TEST_ASSERT_TRUE(sup);
    TEST_ASSERT_EQUAL(EM_STEP_RUN,
                      em_rule_decide_min(&s_r[0], &st, &ev, "battery.low",
                                         t0 + 60000000LL, NULL, &sup,
                                         EM_ASLEEP_GAP_MS));

    /* the rule's own cooldown rules when it is the longer one */
    s_r[0].cooldown_ms = 300000;
    TEST_ASSERT_EQUAL(EM_STEP_NONE,
                      em_rule_decide_min(&s_r[0], &st, &ev, "battery.low",
                                         t0 + 200000000LL, NULL, &sup,
                                         EM_ASLEEP_GAP_MS));
    TEST_ASSERT_EQUAL(EM_STEP_RUN,
                      em_rule_decide_min(&s_r[0], &st, &ev, "battery.low",
                                         t0 + 360000000LL, NULL, &sup,
                                         EM_ASLEEP_GAP_MS));

    /* awake nothing changed: no floor */
    s_r[0].cooldown_ms = 0;
    TEST_ASSERT_EQUAL(EM_STEP_RUN,
                      em_rule_decide(&s_r[0], &st, &ev, "battery.low",
                                     t0 + 360000001LL, NULL, &sup));
}

/* ---- the gate ------------------------------------------------------------------ */

static em_gate_t gate(event_manager_mode_t mode, bool car, bool asleep,
                      bool wake_car, em_asleep_t cls, em_out_t out)
{
    em_rule_t r = { 0 };

    r.asleep = asleep;
    r.wake_car = wake_car;
    return em_asleep_gate(mode, car, &r, cls, out);
}

static void test_gate(void)
{
    /* awake: as ever, the switch and the output are not asked */
    TEST_ASSERT_EQUAL(EM_GATE_RUN, gate(EVENT_MANAGER_AWAKE, false, false,
                                        false, EM_ASLEEP_NO, EM_OUT_OFF));

    /* asleep: no switch, no run */
    TEST_ASSERT_EQUAL(EM_GATE_SKIP, gate(EVENT_MANAGER_ASLEEP, false, false,
                                         false, EM_ASLEEP_LOCAL, EM_OUT_READY));
    TEST_ASSERT_EQUAL(EM_GATE_SKIP, gate(EVENT_MANAGER_ASLEEP, false, true,
                                         false, EM_ASLEEP_NO, EM_OUT_READY));
    TEST_ASSERT_EQUAL(EM_GATE_RUN, gate(EVENT_MANAGER_ASLEEP, false, true,
                                        false, EM_ASLEEP_LOCAL, EM_OUT_WAIT));
    /* the network is off by design: kept, whatever the output says... */
    TEST_ASSERT_EQUAL(EM_GATE_KEEP, gate(EVENT_MANAGER_ASLEEP, false, true,
                                         false, EM_ASLEEP_NET, EM_OUT_WAIT));
    TEST_ASSERT_EQUAL(EM_GATE_KEEP, gate(EVENT_MANAGER_ASLEEP, false, true,
                                         false, EM_ASLEEP_NET, EM_OUT_READY));
    /* ...unless it is not set up at all */
    TEST_ASSERT_EQUAL(EM_GATE_DROP, gate(EVENT_MANAGER_ASLEEP, false, true,
                                         false, EM_ASLEEP_NET, EM_OUT_OFF));
    TEST_ASSERT_EQUAL(EM_GATE_KEEP, gate(EVENT_MANAGER_ASLEEP, false, true,
                                         true, EM_ASLEEP_CAR, EM_OUT_WAIT));
    /* a car rule that lost its second switch (a config from elsewhere) */
    TEST_ASSERT_EQUAL(EM_GATE_DROP, gate(EVENT_MANAGER_ASLEEP, false, true,
                                         false, EM_ASLEEP_CAR, EM_OUT_READY));

    /* awake only to send */
    TEST_ASSERT_EQUAL(EM_GATE_SKIP, gate(EVENT_MANAGER_SHORT_WAKE, true,
                                         false, false, EM_ASLEEP_NET,
                                         EM_OUT_READY));
    TEST_ASSERT_EQUAL(EM_GATE_RUN, gate(EVENT_MANAGER_SHORT_WAKE, false, true,
                                        false, EM_ASLEEP_NET, EM_OUT_READY));
    TEST_ASSERT_EQUAL(EM_GATE_KEEP, gate(EVENT_MANAGER_SHORT_WAKE, false,
                                         true, false, EM_ASLEEP_NET,
                                         EM_OUT_WAIT));
    TEST_ASSERT_EQUAL(EM_GATE_RUN, gate(EVENT_MANAGER_SHORT_WAKE, true, true,
                                        true, EM_ASLEEP_CAR, EM_OUT_READY));
    /* a wake that was not granted for the car never reaches it */
    TEST_ASSERT_EQUAL(EM_GATE_DROP, gate(EVENT_MANAGER_SHORT_WAKE, false,
                                         true, true, EM_ASLEEP_CAR,
                                         EM_OUT_READY));
}

/* ---- the store of kept actions --------------------------------------------- */

static void test_store_envelope(void)
{
    memset(&s_store, 0xA5, sizeof(s_store)); /* PSRAM after a cold start */
    TEST_ASSERT_FALSE(em_defer_valid(&s_store));

    em_defer_reset(&s_store);
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));
    TEST_ASSERT_EQUAL(0, em_defer_count(&s_store));

    em_event_t ev = ev_low(11.8);

    TEST_ASSERT_EQUAL(0, em_defer_put(&s_store, "r1", "mqtt.publish",
                                      EM_ASLEEP_NET, "{\"topic\":\"t\"}", &ev,
                                      NULL));
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));

    /* one flipped bit in an entry, in the age counter, a layout of another
       size: each is caught */
    s_store.e[0].with[3] ^= 0x01;
    TEST_ASSERT_FALSE(em_defer_valid(&s_store));
    s_store.e[0].with[3] ^= 0x01;
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));
    s_store.next_seq ^= 0x0100;
    TEST_ASSERT_FALSE(em_defer_valid(&s_store));
    s_store.next_seq ^= 0x0100;
    s_store.size--;
    TEST_ASSERT_FALSE(em_defer_valid(&s_store));
    s_store.size++;
    s_store.version++;
    TEST_ASSERT_FALSE(em_defer_valid(&s_store));
}

static void test_store_keeps_the_trigger(void)
{
    em_event_t ev = ev_low(11.83);
    em_event_t back;

    em_defer_reset(&s_store);

    int slot = em_defer_put(&s_store, "low_alert", "mqtt.publish",
                            EM_ASLEEP_NET, "{\"topic\":\"~/events\"}", &ev,
                            NULL);

    TEST_ASSERT_EQUAL(0, slot);

    /* the trigger's own memory is gone by the time a later boot reads it */
    memset(&ev, 0, sizeof(ev));
    em_defer_event(&s_store.e[slot], &back);

    TEST_ASSERT_EQUAL_STRING("battery", back.source);
    TEST_ASSERT_EQUAL_STRING("low", back.name);
    TEST_ASSERT_EQUAL(4, back.n);
    TEST_ASSERT_EQUAL_STRING("volts", back.kv[0].key);
    TEST_ASSERT_EQUAL(EM_VAL_F64, back.kv[0].type);
    TEST_ASSERT_EQUAL_DOUBLE(11.83, back.kv[0].v.f64);
    TEST_ASSERT_EQUAL_STRING("parked", back.kv[1].v.str);
    TEST_ASSERT_EQUAL(-7, back.kv[2].v.i64);
    TEST_ASSERT_TRUE(back.kv[3].v.b);
    /* the keys are the record's own text, not pointers of the boot before */
    TEST_ASSERT_EQUAL_PTR(s_store.e[slot].kv[0].key, back.kv[0].key);
    TEST_ASSERT_EQUAL_STRING("mqtt.publish", s_store.e[slot].action);
    TEST_ASSERT_EQUAL_STRING("{\"topic\":\"~/events\"}", s_store.e[slot].with);
}

static void test_store_one_entry_per_rule(void)
{
    em_event_t ev = ev_low(12.0);
    bool evicted = true;

    em_defer_reset(&s_store);
    TEST_ASSERT_EQUAL(0, em_defer_put(&s_store, "a", "mqtt.publish",
                                      EM_ASLEEP_NET, "{\"n\":1}", &ev,
                                      &evicted));
    TEST_ASSERT_FALSE(evicted);
    TEST_ASSERT_EQUAL(1, em_defer_put(&s_store, "b", "mqtt.publish",
                                      EM_ASLEEP_NET, "{\"n\":2}", &ev, NULL));
    s_store.e[0].asks = 2;
    em_defer_seal(&s_store);

    /* the rule fires again: its entry carries the newest, with the wakes
       the last one has cost (the budget is the rule's, not the firing's) */
    TEST_ASSERT_EQUAL(0, em_defer_put(&s_store, "a", "mqtt.publish",
                                      EM_ASLEEP_NET, "{\"n\":3}", &ev, NULL));
    TEST_ASSERT_EQUAL(2, em_defer_count(&s_store));
    TEST_ASSERT_EQUAL_STRING("{\"n\":3}", s_store.e[0].with);
    TEST_ASSERT_EQUAL(2, s_store.e[0].asks);
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));

    /* a `with` that does not fit is not kept, and nothing changed */
    static char big[EM_DEFER_WITH + 8];

    memset(big, 'x', sizeof(big) - 1);
    TEST_ASSERT_EQUAL(-1, em_defer_put(&s_store, "c", "mqtt.publish",
                                       EM_ASLEEP_NET, big, &ev, NULL));
    TEST_ASSERT_EQUAL(2, em_defer_count(&s_store));

    /* the longest that fits */
    big[EM_DEFER_WITH - 1] = '\0';
    TEST_ASSERT_EQUAL(2, em_defer_put(&s_store, "c", "mqtt.publish",
                                      EM_ASLEEP_NET, big, &ev, NULL));
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));
}

static void test_store_full_gives_up_the_oldest(void)
{
    em_event_t ev = ev_low(12.0);
    char name[8];
    bool evicted = false;

    em_defer_reset(&s_store);

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        snprintf(name, sizeof(name), "r%d", i);
        TEST_ASSERT_EQUAL(i, em_defer_put(&s_store, name, "mqtt.publish",
                                          EM_ASLEEP_NET, "{}", &ev, &evicted));
        TEST_ASSERT_FALSE(evicted);
    }

    /* r0 fires again: it is the newest now, r1 the oldest */
    TEST_ASSERT_EQUAL(0, em_defer_put(&s_store, "r0", "mqtt.publish",
                                      EM_ASLEEP_NET, "{}", &ev, &evicted));
    TEST_ASSERT_FALSE(evicted);

    TEST_ASSERT_EQUAL(1, em_defer_put(&s_store, "new", "mqtt.publish",
                                      EM_ASLEEP_NET, "{}", &ev, &evicted));
    TEST_ASSERT_TRUE(evicted);
    TEST_ASSERT_EQUAL_STRING("new", s_store.e[1].rule);
    TEST_ASSERT_EQUAL(EM_DEFER_MAX, em_defer_count(&s_store));

    /* a freed slot is used before anything is given up */
    em_defer_take(&s_store, 5);
    TEST_ASSERT_EQUAL(5, em_defer_put(&s_store, "again", "mqtt.publish",
                                      EM_ASLEEP_NET, "{}", &ev, &evicted));
    TEST_ASSERT_FALSE(evicted);

    /* the age counter wraps: the oldest is still found */
    em_defer_reset(&s_store);
    s_store.next_seq = 0xFFFC;
    em_defer_seal(&s_store);

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        snprintf(name, sizeof(name), "w%d", i);
        (void)em_defer_put(&s_store, name, "mqtt.publish", EM_ASLEEP_NET,
                           "{}", &ev, NULL);
    }

    TEST_ASSERT_EQUAL(0, em_defer_put(&s_store, "late", "mqtt.publish",
                                      EM_ASLEEP_NET, "{}", &ev, &evicted));
    TEST_ASSERT_TRUE(evicted);
}

static void test_store_asks(void)
{
    em_event_t ev = ev_low(12.0);
    bool car = true;

    bool net = true;

    em_defer_reset(&s_store);
    TEST_ASSERT_FALSE(em_defer_wants_wake(&s_store, &net, &car));
    TEST_ASSERT_FALSE(net);
    TEST_ASSERT_FALSE(car);

    (void)em_defer_put(&s_store, "net", "mqtt.publish", EM_ASLEEP_NET, "{}",
                       &ev, NULL);
    TEST_ASSERT_TRUE(em_defer_wants_wake(&s_store, &net, &car));
    TEST_ASSERT_TRUE(net);
    TEST_ASSERT_FALSE(car);

    (void)em_defer_put(&s_store, "car", "obd.request", EM_ASLEEP_CAR, "{}",
                       &ev, NULL);
    TEST_ASSERT_TRUE(em_defer_wants_wake(&s_store, &net, &car));
    TEST_ASSERT_TRUE(net);
    TEST_ASSERT_TRUE(car);

    /* three short wakes that did not deliver: then no more asking, and the
       entries are still there for a wake of any kind */
    for (int i = 0; i < EM_DEFER_ASKS_MAX; i++)
    {
        TEST_ASSERT_TRUE(em_defer_wants_wake(&s_store, NULL, NULL));
        TEST_ASSERT_TRUE(em_defer_asks(&s_store, 0));
        em_defer_wake_end(&s_store, true);
        TEST_ASSERT_TRUE(em_defer_valid(&s_store));
    }

    TEST_ASSERT_FALSE(em_defer_wants_wake(&s_store, &net, &car));
    TEST_ASSERT_FALSE(em_defer_asks(&s_store, 0));
    TEST_ASSERT_EQUAL(2, em_defer_count(&s_store));
    em_defer_wake_end(&s_store, true); /* and it stays at the limit */
    TEST_ASSERT_EQUAL(EM_DEFER_ASKS_MAX, s_store.e[0].asks);

    /* a normal wake that could not deliver: no wake is asked for it */
    em_defer_reset(&s_store);
    (void)em_defer_put(&s_store, "net", "mqtt.publish", EM_ASLEEP_NET, "{}",
                       &ev, NULL);
    em_defer_wake_end(&s_store, false);
    TEST_ASSERT_FALSE(em_defer_wants_wake(&s_store, NULL, NULL));
    TEST_ASSERT_EQUAL(1, em_defer_count(&s_store));

    /* one entry parked (its wake was refused), the other still asks */
    em_defer_reset(&s_store);
    (void)em_defer_put(&s_store, "a", "mqtt.publish", EM_ASLEEP_NET, "{}",
                       &ev, NULL);
    (void)em_defer_put(&s_store, "b", "mqtt.publish", EM_ASLEEP_NET, "{}",
                       &ev, NULL);
    em_defer_park(&s_store, 0);
    TEST_ASSERT_TRUE(em_defer_wants_wake(&s_store, NULL, NULL));
    TEST_ASSERT_FALSE(em_defer_asks(&s_store, 0));
    TEST_ASSERT_TRUE(em_defer_asks(&s_store, 1));
    em_defer_park(&s_store, 1);
    TEST_ASSERT_FALSE(em_defer_wants_wake(&s_store, NULL, NULL));
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));
    TEST_ASSERT_FALSE(em_defer_asks(&s_store, -1));
    TEST_ASSERT_FALSE(em_defer_asks(&s_store, EM_DEFER_MAX));

    /* delivered: gone; a slot out of range is nobody's */
    em_defer_take(&s_store, 0);
    em_defer_take(&s_store, -1);
    em_defer_take(&s_store, EM_DEFER_MAX);
    TEST_ASSERT_EQUAL(1, em_defer_count(&s_store));
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));
}

/* The review's scenario (2026-12-10): a rule on `sleep.state` with the
   broker out of reach fires at the end of every short wake. Its firing is a
   new entry each time; the wakes spent must not start again with it. */
static void test_store_a_rule_that_fires_at_every_wake_gets_three_wakes(void)
{
    em_event_t ev = ev_low(12.4);
    int wakes = 0;

    em_defer_reset(&s_store);

    /* the first firing comes inside some short wake (mode short_wake, the
       broker not there): kept */
    (void)em_defer_put(&s_store, "on_sleep", "mqtt.publish", EM_ASLEEP_NET,
                       "{\"n\":0}", &ev, NULL);

    for (int round = 1; round <= 10; round++)
    {
        /* asleep again: the wake that just ended has cost one ask */
        em_defer_wake_end(&s_store, true);

        if (!em_defer_wants_wake(&s_store, NULL, NULL))
        {
            break;
        }

        wakes++;                    /* the wake is taken, nothing goes out */

        /* ... and at its end the rule fires again */
        char with[16];

        snprintf(with, sizeof(with), "{\"n\":%d}", round);
        TEST_ASSERT_EQUAL(0, em_defer_put(&s_store, "on_sleep",
                                          "mqtt.publish", EM_ASLEEP_NET, with,
                                          &ev, NULL));
    }

    TEST_ASSERT_EQUAL(EM_DEFER_ASKS_MAX - 1, wakes);
    TEST_ASSERT_EQUAL(1, em_defer_count(&s_store)); /* kept for any wake   */
    TEST_ASSERT_FALSE(em_defer_asks(&s_store, 0));

    /* a firing while it waits does not ask either */
    (void)em_defer_put(&s_store, "on_sleep", "mqtt.publish", EM_ASLEEP_NET,
                       "{}", &ev, NULL);
    TEST_ASSERT_FALSE(em_defer_asks(&s_store, 0));

    /* a normal wake that did not deliver it (no broker on the road), then
       another sleep: the entry waits and asks for nothing ... */
    em_defer_wake_end(&s_store, false);
    TEST_ASSERT_FALSE(em_defer_wants_wake(&s_store, NULL, NULL));
    TEST_ASSERT_EQUAL(1, em_defer_count(&s_store));
    em_defer_wake_end(&s_store, false); /* said twice changes nothing      */
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));

    /* ... but a firing in that sleep has its three wakes again */
    (void)em_defer_put(&s_store, "on_sleep", "mqtt.publish", EM_ASLEEP_NET,
                       "{}", &ev, NULL);
    TEST_ASSERT_TRUE(em_defer_asks(&s_store, 0));
    TEST_ASSERT_EQUAL(0, s_store.e[0].asks);

    /* a refusal parks an entry; the rule's next firing may ask again (the
       battery may be back), with the wakes spent so far */
    em_defer_wake_end(&s_store, true);
    em_defer_park(&s_store, 0);
    (void)em_defer_put(&s_store, "on_sleep", "mqtt.publish", EM_ASLEEP_NET,
                       "{}", &ev, NULL);
    TEST_ASSERT_TRUE(em_defer_asks(&s_store, 0));
    TEST_ASSERT_EQUAL(1, s_store.e[0].asks);

    /* another rule that takes a slot starts at none */
    em_defer_take(&s_store, 0);
    (void)em_defer_put(&s_store, "other", "mqtt.publish", EM_ASLEEP_NET,
                       "{}", &ev, NULL);
    TEST_ASSERT_EQUAL(0, s_store.e[0].asks);
}

/* The car and the network are refused apart: a battery too low for the car
   still carries a wake that only sends. */
static void test_store_refusal_by_class(void)
{
    em_event_t ev = ev_low(12.1);
    bool net = false;
    bool car = false;

    em_defer_reset(&s_store);
    (void)em_defer_put(&s_store, "pub", "mqtt.publish", EM_ASLEEP_NET, "{}",
                       &ev, NULL);
    (void)em_defer_put(&s_store, "ask1", "obd.request", EM_ASLEEP_CAR, "{}",
                       &ev, NULL);
    (void)em_defer_put(&s_store, "ask2", "uds.request", EM_ASLEEP_CAR, "{}",
                       &ev, NULL);

    /* the car is refused: its entries are given up, the publish still asks */
    TEST_ASSERT_EQUAL(2, em_defer_refuse(&s_store, true));
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));
    TEST_ASSERT_EQUAL(1, em_defer_count(&s_store));
    TEST_ASSERT_TRUE(em_defer_wants_wake(&s_store, &net, &car));
    TEST_ASSERT_TRUE(net);
    TEST_ASSERT_FALSE(car);
    TEST_ASSERT_EQUAL(0, s_store.e[0].asks);

    /* the network is refused too (the floor): parked, kept, none given up */
    TEST_ASSERT_EQUAL(0, em_defer_refuse(&s_store, false));
    TEST_ASSERT_EQUAL(1, em_defer_count(&s_store));
    TEST_ASSERT_FALSE(em_defer_wants_wake(&s_store, NULL, NULL));
    TEST_ASSERT_EQUAL(0, em_defer_refuse(&s_store, true)); /* nobody asks  */
    TEST_ASSERT_TRUE(em_defer_valid(&s_store));
}

/* A kept action that keeps failing ends, and its end never touches another
   firing that has its slot by then. */
static void test_store_tries_and_tickets(void)
{
    em_event_t ev = ev_low(12.5);
    int slot = -1;

    em_defer_reset(&s_store);
    (void)em_defer_put(&s_store, "post", "http.post", EM_ASLEEP_NET, "{}",
                       &ev, NULL);

    for (int i = 0; i < EM_DEFER_TRIES_MAX; i++)
    {
        TEST_ASSERT_TRUE(em_defer_try(&s_store, 0));
        TEST_ASSERT_TRUE(em_defer_valid(&s_store));
    }

    TEST_ASSERT_FALSE(em_defer_try(&s_store, 0));   /* given up by the caller */
    TEST_ASSERT_EQUAL(EM_DEFER_TRIES_MAX, s_store.e[0].tries);
    TEST_ASSERT_FALSE(em_defer_try(&s_store, 1));   /* an empty slot         */
    TEST_ASSERT_FALSE(em_defer_try(&s_store, -1));

    /* a newer firing of the rule: other content, its tries anew */
    (void)em_defer_put(&s_store, "post", "http.post", EM_ASLEEP_NET,
                       "{\"n\":2}", &ev, NULL);
    TEST_ASSERT_EQUAL(0, s_store.e[0].tries);

    /* the ticket of a run names the entry it ran for */
    int ticket = em_kept_ticket(&s_store, 0);

    TEST_ASSERT_TRUE(ticket >= 0);
    TEST_ASSERT_TRUE(em_kept_is(&s_store, ticket, &slot));
    TEST_ASSERT_EQUAL(0, slot);
    TEST_ASSERT_EQUAL(EM_KEPT_NONE, em_kept_ticket(&s_store, 3));
    TEST_ASSERT_EQUAL(EM_KEPT_NONE, em_kept_ticket(&s_store, EM_DEFER_MAX));

    /* while that run is on its way the rule fires again: the slot is the
       same, the entry is another, and the run's end is not its end */
    (void)em_defer_put(&s_store, "post", "http.post", EM_ASLEEP_NET,
                       "{\"n\":3}", &ev, NULL);
    slot = -1;
    TEST_ASSERT_FALSE(em_kept_is(&s_store, ticket, &slot));
    TEST_ASSERT_EQUAL(0, slot);     /* the slot's running mark is still told */

    /* the entry was taken meanwhile: nothing to take */
    ticket = em_kept_ticket(&s_store, 0);
    em_defer_take(&s_store, 0);
    TEST_ASSERT_FALSE(em_kept_is(&s_store, ticket, &slot));
    TEST_ASSERT_FALSE(em_kept_is(&s_store, EM_KEPT_NONE, &slot));

    /* the age counter at its top: the ticket still fits and still tells */
    em_defer_reset(&s_store);
    s_store.next_seq = 0xFFFF;
    em_defer_seal(&s_store);
    (void)em_defer_put(&s_store, "top", "http.post", EM_ASLEEP_NET, "{}", &ev,
                       NULL);
    ticket = em_kept_ticket(&s_store, 0);
    TEST_ASSERT_TRUE(ticket >= 0);
    TEST_ASSERT_TRUE(em_kept_is(&s_store, ticket, &slot));
}

void em_asleep_tests(void)
{
    RUN_TEST(test_keys_default_off);
    RUN_TEST(test_validate_against_the_class);
    RUN_TEST(test_cooldown_floor);
    RUN_TEST(test_gate);
    RUN_TEST(test_store_envelope);
    RUN_TEST(test_store_keeps_the_trigger);
    RUN_TEST(test_store_one_entry_per_rule);
    RUN_TEST(test_store_full_gives_up_the_oldest);
    RUN_TEST(test_store_asks);
    RUN_TEST(test_store_a_rule_that_fires_at_every_wake_gets_three_wakes);
    RUN_TEST(test_store_refusal_by_class);
    RUN_TEST(test_store_tries_and_tickets);
}
