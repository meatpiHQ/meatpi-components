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
 * @file test_status.c
 * @brief The LED's status table (2026-12-15): validation (every refusal with
 *        its exact sentence), the load, the pick (row order, an always row, a
 *        bad row skipped, no match), what the arbiter is asked to do, and the
 *        body of POST /api/led/try. The `when` judge is a stub: a condition
 *        {"t":true|false} holds or not, {"bad":..} does not parse.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "led_manager_status_core.h"

#define MODE_ERR "mode must be one of off, solid, blink_slow, blink_fast, breathe"

static esp_err_t judge(const cJSON *when, bool *out, char *err, size_t len)
{
    const cJSON *c = NULL;

    *out = true;
    cJSON_ArrayForEach(c, when)
    {
        if (cJSON_GetObjectItemCaseSensitive(c, "bad") != NULL)
        {
            snprintf(err, len, "condition 1: no \"value\"");
            return ESP_ERR_INVALID_ARG;
        }
        if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(c, "t")))
        {
            *out = false;
        }
    }
    return ESP_OK;
}

static cJSON *parse(const char *json)
{
    cJSON *j = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL(j);
    return j;
}

#define ROW(name, when, extra) \
    "{\"name\":\"" name "\",\"when\":" when ",\"r\":1,\"g\":2,\"b\":3," extra "}"
#define SOLID "\"mode\":\"solid\""

static void refused(const char *json, const char *sentence)
{
    char err[LM_STATUS_ERR_LEN * 2] = "";
    cJSON *j = parse(json);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_status_validate(j, judge, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING(sentence, err);
    cJSON_Delete(j);
}

static void test_modes(void)
{
    led_manager_mode_t m = LED_MANAGER_OFF;

    TEST_ASSERT_TRUE(lm_status_mode_parse("breathe", &m));
    TEST_ASSERT_EQUAL(LED_MANAGER_BREATHE, m);
    TEST_ASSERT_TRUE(lm_status_mode_parse("blink_fast", &m));
    TEST_ASSERT_EQUAL(LED_MANAGER_BLINK_FAST, m);
    TEST_ASSERT_TRUE(lm_status_mode_parse("off", &m));
    TEST_ASSERT_EQUAL(LED_MANAGER_OFF, m);
    TEST_ASSERT_FALSE(lm_status_mode_parse("Solid", &m));
    TEST_ASSERT_FALSE(lm_status_mode_parse(NULL, &m));
    TEST_ASSERT_EQUAL_STRING("blink_slow",
                             lm_status_mode_name(LED_MANAGER_BLINK_SLOW));
    TEST_ASSERT_EQUAL_STRING("solid", lm_status_mode_name(LED_MANAGER_SOLID));
    TEST_ASSERT_EQUAL_STRING("off", lm_status_mode_name((led_manager_mode_t)99));
}

static void test_validate_accepts(void)
{
    char err[LM_STATUS_ERR_LEN] = "";
    char rows[1200] = "[";
    cJSON *j = parse("[" ROW("Online", "[{\"t\":true}]", SOLID) ","
                     ROW("Offline", "[]", "\"mode\":\"blink_fast\"") "]");

    TEST_ASSERT_EQUAL(ESP_OK, lm_status_validate(j, judge, err, sizeof(err)));
    cJSON_Delete(j);
    j = parse("[]");                              /* no rows: nothing shown */
    TEST_ASSERT_EQUAL(ESP_OK, lm_status_validate(j, judge, err, sizeof(err)));
    cJSON_Delete(j);

    /* 8 rows, and a 24-character name, are the limits */
    for (int i = 0; i < LM_STATUS_ROWS_MAX; i++)
    {
        strcat(rows, (i > 0) ? "," : "");
        strcat(rows, ROW("123456789012345678901234", "[]", SOLID));
    }
    strcat(rows, "]");
    j = parse(rows);
    TEST_ASSERT_EQUAL(ESP_OK, lm_status_validate(j, judge, err, sizeof(err)));
    cJSON_Delete(j);
}

static void test_validate_refusals(void)
{
    refused("{}", "status must be an array of rows");
    refused("[1]", "status row 1: must be an object");
    refused("[" ROW("a", "[]", SOLID) "," ROW("b", "[]", SOLID) ","
            ROW("c", "[]", SOLID) "," ROW("d", "[]", SOLID) ","
            ROW("e", "[]", SOLID) "," ROW("f", "[]", SOLID) ","
            ROW("g", "[]", SOLID) "," ROW("h", "[]", SOLID) ","
            ROW("i", "[]", SOLID) "]", "status holds at most 8 rows");
    refused("[" ROW("", "[]", SOLID) "]",
            "status row 1: name must be 1..24 characters");
    refused("[" ROW("1234567890123456789012345", "[]", SOLID) "]",
            "status row 1: name must be 1..24 characters");
    refused("[{\"when\":[],\"r\":1,\"g\":2,\"b\":3,\"mode\":\"solid\"}]",
            "status row 1: name must be 1..24 characters");
    refused("[" ROW("a", "[]", SOLID) ",{\"name\":\"Wi-Fi, no VPN\","
            "\"when\":[],\"r\":256,\"g\":2,\"b\":3,\"mode\":\"solid\"}]",
            "status row 2 (Wi-Fi, no VPN): r must be 0..255");
    refused("[{\"name\":\"x\",\"when\":[],\"r\":1,\"g\":-1,\"b\":3,"
            "\"mode\":\"solid\"}]", "status row 1 (x): g must be 0..255");
    refused("[{\"name\":\"x\",\"when\":[],\"r\":1,\"g\":2,\"b\":1.5,"
            "\"mode\":\"solid\"}]", "status row 1 (x): b must be 0..255");
    refused("[{\"name\":\"x\",\"when\":[],\"r\":\"1\",\"g\":2,\"b\":3,"
            "\"mode\":\"solid\"}]", "status row 1 (x): r must be 0..255");
    refused("[{\"name\":\"x\",\"when\":[],\"g\":2,\"b\":3,\"mode\":\"solid\"}]",
            "status row 1 (x): r must be 0..255");
    refused("[" ROW("x", "[]", "\"mode\":\"sparkle\"") "]",
            "status row 1 (x): " MODE_ERR);
    refused("[" ROW("x", "[]", "\"z\":1") "]", "status row 1 (x): " MODE_ERR);
    refused("[" ROW("x", "{}", SOLID) "]",
            "status row 1 (x): when must be an array of conditions "
            "([] = always)");
    refused("[" ROW("a", "[]", SOLID) "," ROW("a", "[]", SOLID) ","
            ROW("Net", "[{\"bad\":1}]", SOLID) "]",
            "status row 3 (Net): when: condition 1: no \"value\"");
}

/* 2026-12-15: a status row has no trigger event: refused at save */
static void test_validate_refuses_trigger_conditions(void)
{
    refused("[" ROW("Gps", "[{\"key\":\"speed\",\"op\":\">\",\"val\":1}]", SOLID) "]",
            "status row 1 (Gps): when: a status row reads values (${...}); "
            "\"key\" conditions need a trigger event");
    refused("[" ROW("a", "[]", SOLID) ","
            ROW("Flap", "[{\"t\":true},{\"value\":\"${status.wifi}\","
                "\"op\":\"changed\"}]", SOLID) "]",
            "status row 2 (Flap): when: a status row reads values (${...}); "
            "\"changed\" needs a trigger event");
    /* a value condition with an ordinary operator is fine */
    cJSON *ok = parse("[" ROW("Up", "[{\"value\":\"${status.wifi}\","
                              "\"op\":\"==\",\"val\":true,\"t\":true}]", SOLID) "]");
    char err[LM_STATUS_ERR_LEN] = "";

    TEST_ASSERT_EQUAL(ESP_OK, lm_status_validate(ok, judge, err, sizeof(err)));
    cJSON_Delete(ok);
}

static lm_status_table_t s_tab;

static void load(const char *json)
{
    cJSON *j = parse(json);

    TEST_ASSERT_EQUAL(ESP_OK, lm_status_load(&s_tab, j));
    cJSON_Delete(j);
}

static void test_load(void)
{
    cJSON *bad;

    load("[" ROW("A", "[{\"t\":true}]", SOLID) ","
         ROW("B", "[]", "\"mode\":\"breathe\"") "]");
    TEST_ASSERT_EQUAL(2, s_tab.n);
    TEST_ASSERT_EQUAL_STRING("A", s_tab.row[0].name);
    TEST_ASSERT_EQUAL(LED_MANAGER_BREATHE, s_tab.row[1].st.mode);
    TEST_ASSERT_EQUAL_UINT8(1, s_tab.row[1].st.r);
    TEST_ASSERT_EQUAL_UINT8(3, s_tab.row[1].st.b);
    TEST_ASSERT_EQUAL(1, cJSON_GetArraySize(s_tab.row[0].when));

    /* a reload replaces, an unusable row refuses and leaves nothing behind */
    bad = parse("[{\"name\":\"x\"}]");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, lm_status_load(&s_tab, bad));
    TEST_ASSERT_EQUAL(0, s_tab.n);
    cJSON_Delete(bad);
    lm_status_free(&s_tab);
}

static void test_pick_order(void)
{
    load("[" ROW("first", "[{\"t\":false}]", SOLID) ","
         ROW("second", "[{\"t\":true},{\"t\":true}]", SOLID) ","
         ROW("third", "[{\"t\":true}]", SOLID) ","
         ROW("always", "[]", SOLID) "]");
    TEST_ASSERT_EQUAL(1, lm_status_pick(&s_tab, judge));   /* top to bottom */
    lm_status_free(&s_tab);

    load("[" ROW("no", "[{\"t\":true},{\"t\":false}]", SOLID) ","
         ROW("always", "[]", SOLID) "]");
    TEST_ASSERT_EQUAL(1, lm_status_pick(&s_tab, judge));   /* the always row */
    lm_status_free(&s_tab);

    load("[" ROW("always", "[]", SOLID) "," ROW("later", "[{\"t\":true}]", SOLID)
         "]");
    TEST_ASSERT_EQUAL(0, lm_status_pick(&s_tab, judge));   /* first wins */
    lm_status_free(&s_tab);
}

static void test_pick_no_match_and_empty(void)
{
    load("[" ROW("a", "[{\"t\":false}]", SOLID) ","
         ROW("b", "[{\"t\":false}]", SOLID) "]");
    TEST_ASSERT_EQUAL(-1, lm_status_pick(&s_tab, judge));
    lm_status_free(&s_tab);
    TEST_ASSERT_EQUAL(-1, lm_status_pick(&s_tab, judge));   /* no rows */
}

static void test_pick_skips_bad_row(void)
{
    load("[" ROW("broken", "[{\"bad\":1}]", SOLID) ","
         ROW("fine", "[{\"t\":true}]", SOLID) "]");
    TEST_ASSERT_EQUAL(1, lm_status_pick(&s_tab, judge));
    TEST_ASSERT_EQUAL_STRING("condition 1: no \"value\"", s_tab.row[0].error);
    TEST_ASSERT_EQUAL_STRING("", s_tab.row[1].error);
    lm_status_free(&s_tab);

    /* a bad row is skipped even when nothing else holds */
    load("[" ROW("broken", "[{\"bad\":1}]", SOLID) "]");
    TEST_ASSERT_EQUAL(-1, lm_status_pick(&s_tab, judge));
    TEST_ASSERT_EQUAL_STRING("condition 1: no \"value\"", s_tab.row[0].error);
    lm_status_free(&s_tab);
}

static void test_decide(void)
{
    lm_status_shown_t shown = { .row = -1 };
    led_manager_state_t out = { 0 };

    load("[" ROW("a", "[]", SOLID) ","
         ROW("b", "[]", "\"mode\":\"blink_slow\"") "]");

    /* nothing shown, nothing matches: nothing to do */
    TEST_ASSERT_EQUAL(LM_STATUS_KEEP, lm_status_decide(&shown, &s_tab, -1, &out));
    TEST_ASSERT_EQUAL(LM_STATUS_SET, lm_status_decide(&shown, &s_tab, 0, &out));
    TEST_ASSERT_EQUAL(LED_MANAGER_SOLID, out.mode);
    TEST_ASSERT_EQUAL_UINT8(2, out.g);
    TEST_ASSERT_EQUAL(LM_STATUS_KEEP, lm_status_decide(&shown, &s_tab, 0, &out));
    TEST_ASSERT_EQUAL(LM_STATUS_SET, lm_status_decide(&shown, &s_tab, 1, &out));
    TEST_ASSERT_EQUAL(LED_MANAGER_BLINK_SLOW, out.mode);

    /* the same row with another colour (the table was reloaded): set again */
    s_tab.row[1].st.r = 200;
    TEST_ASSERT_EQUAL(LM_STATUS_SET, lm_status_decide(&shown, &s_tab, 1, &out));
    TEST_ASSERT_EQUAL_UINT8(200, out.r);
    TEST_ASSERT_EQUAL(LM_STATUS_KEEP, lm_status_decide(&shown, &s_tab, 1, &out));

    /* no match: the layer is released once, then nothing to do */
    TEST_ASSERT_EQUAL(LM_STATUS_CLEAR,
                      lm_status_decide(&shown, &s_tab, -1, &out));
    TEST_ASSERT_EQUAL(LM_STATUS_KEEP, lm_status_decide(&shown, &s_tab, -1, &out));
    TEST_ASSERT_EQUAL(LM_STATUS_SET, lm_status_decide(&shown, &s_tab, 1, &out));

    /* a set that did not reach the chip is marked: asked for again */
    shown.row = -2;
    TEST_ASSERT_EQUAL(LM_STATUS_SET, lm_status_decide(&shown, &s_tab, 1, &out));
    /* a row past the table is no match */
    TEST_ASSERT_EQUAL(LM_STATUS_CLEAR,
                      lm_status_decide(&shown, &s_tab, 5, &out));
    lm_status_free(&s_tab);
}

static void try_refused(const char *json, const char *sentence)
{
    char err[64] = "";
    led_manager_state_t st;
    int sec = 0;
    cJSON *j = parse(json);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      lm_try_parse(j, &st, &sec, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING(sentence, err);
    cJSON_Delete(j);
}

static void test_try_parse(void)
{
    char err[64] = "";
    led_manager_state_t st;
    int sec = 0;
    cJSON *j = parse("{\"r\":255,\"g\":0,\"b\":7}");

    TEST_ASSERT_EQUAL(ESP_OK, lm_try_parse(j, &st, &sec, err, sizeof(err)));
    TEST_ASSERT_EQUAL(LED_MANAGER_SOLID, st.mode);          /* default mode */
    TEST_ASSERT_EQUAL(5, sec);                              /* default 5 s */
    TEST_ASSERT_EQUAL_UINT8(255, st.r);
    TEST_ASSERT_EQUAL_UINT8(7, st.b);
    cJSON_Delete(j);

    j = parse("{\"r\":0,\"g\":0,\"b\":0,\"mode\":\"breathe\",\"seconds\":10}");
    TEST_ASSERT_EQUAL(ESP_OK, lm_try_parse(j, &st, &sec, err, sizeof(err)));
    TEST_ASSERT_EQUAL(LED_MANAGER_BREATHE, st.mode);
    TEST_ASSERT_EQUAL(10, sec);
    cJSON_Delete(j);
    j = parse("{\"r\":0,\"g\":0,\"b\":0,\"seconds\":1}");
    TEST_ASSERT_EQUAL(ESP_OK, lm_try_parse(j, &st, &sec, err, sizeof(err)));
    TEST_ASSERT_EQUAL(1, sec);
    cJSON_Delete(j);

    try_refused("{\"g\":0,\"b\":0}", "r must be 0..255");
    try_refused("{\"r\":0,\"g\":256,\"b\":0}", "g must be 0..255");
    try_refused("{\"r\":0,\"g\":0,\"b\":-1}", "b must be 0..255");
    try_refused("{\"r\":0,\"g\":0,\"b\":0,\"mode\":\"sparkle\"}", MODE_ERR);
    try_refused("{\"r\":0,\"g\":0,\"b\":0,\"mode\":3}", MODE_ERR);
    try_refused("{\"r\":0,\"g\":0,\"b\":0,\"seconds\":0}",
                "seconds must be 1..10");
    try_refused("{\"r\":0,\"g\":0,\"b\":0,\"seconds\":11}",
                "seconds must be 1..10");
    try_refused("{\"r\":0,\"g\":0,\"b\":0,\"seconds\":2.5}",
                "seconds must be 1..10");
    try_refused("{\"r\":0,\"g\":0,\"b\":0,\"seconds\":\"5\"}",
                "seconds must be 1..10");
}

void run_status_tests(void)
{
    RUN_TEST(test_modes);
    RUN_TEST(test_validate_accepts);
    RUN_TEST(test_validate_refusals);
    RUN_TEST(test_validate_refuses_trigger_conditions);
    RUN_TEST(test_load);
    RUN_TEST(test_pick_order);
    RUN_TEST(test_pick_no_match_and_empty);
    RUN_TEST(test_pick_skips_bad_row);
    RUN_TEST(test_decide);
    RUN_TEST(test_try_parse);
}
