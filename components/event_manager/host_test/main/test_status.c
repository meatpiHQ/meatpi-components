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
 * @brief The status providers (2026-12-15): registering (the bounds, every
 *        refusal), the event's exact shape, the edge helper, and a rule's
 *        `when` array judged alone (event_manager_whenx.c) over the
 *        `${status.<id>}` values.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "event_manager_private.h"

static bool s_wifi;
static bool s_vpn;

static bool read_wifi(void)
{
    return s_wifi;
}

static bool read_vpn(void)
{
    return s_vpn;
}

static esp_err_t resolve(const char *name, char *out, size_t len)
{
    const em_status_t *s = NULL;

    if (strncmp(name, "status.", 7) == 0)
    {
        s = em_status_find(name + 7);
    }
    if (s == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    snprintf(out, len, "%s", s->read() ? "true" : "false");
    return ESP_OK;
}

static void test_status_register(void)
{
    em_status_reset();
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("wifi", "Wi-Fi connected", read_wifi));
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("usb_gps", "USB GPS", read_vpn));
    TEST_ASSERT_EQUAL(2, em_status_count());
    TEST_ASSERT_EQUAL_STRING("Wi-Fi connected", em_status_find("wifi")->label);
    TEST_ASSERT_EQUAL_STRING("usb_gps", em_status_at(1)->id);
    TEST_ASSERT_NULL(em_status_at(2));
    TEST_ASSERT_NULL(em_status_at(-1));
    TEST_ASSERT_NULL(em_status_find("vpn"));
    TEST_ASSERT_NULL(em_status_find(NULL));
}

static void test_status_refusals(void)
{
    em_status_reset();
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("wifi", "Wi-Fi", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      em_status_add("wifi", "again", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, em_status_add(NULL, "x", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, em_status_add("", "x", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, em_status_add("Wifi", "x", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, em_status_add("a.b", "x", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      em_status_add("0123456789abcdef", "x", read_wifi));
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("0123456789abcde", "x", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, em_status_add("a", NULL, read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, em_status_add("a", "", read_wifi));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, em_status_add("a", "x", NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      em_status_add("a", "0123456789012345678901234567890123456789",
                                    read_wifi));
    TEST_ASSERT_EQUAL(ESP_OK,
                      em_status_add("a", "012345678901234567890123456789012345678",
                                    read_wifi));
}

static void test_status_table_full(void)
{
    char id[8];

    em_status_reset();
    for (int i = 0; i < EM_STATUS_MAX; i++)
    {
        snprintf(id, sizeof(id), "s%d", i);
        TEST_ASSERT_EQUAL(ESP_OK, em_status_add(id, "x", read_wifi));
    }
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, em_status_add("more", "x", read_wifi));
    TEST_ASSERT_EQUAL(EM_STATUS_MAX, em_status_count());
}

static void test_status_event_shape(void)
{
    em_event_t ev;

    em_status_fill(&ev, "addon", true);
    TEST_ASSERT_EQUAL_STRING("status", ev.source);
    TEST_ASSERT_EQUAL_STRING("changed", ev.name);
    TEST_ASSERT_EQUAL(2, ev.n);
    TEST_ASSERT_EQUAL_STRING("id", ev.kv[0].key);
    TEST_ASSERT_EQUAL(EM_VAL_STR, ev.kv[0].type);
    TEST_ASSERT_EQUAL_STRING("addon", ev.kv[0].v.str);
    TEST_ASSERT_EQUAL_STRING("ready", ev.kv[1].key);
    TEST_ASSERT_EQUAL(EM_VAL_BOOL, ev.kv[1].type);
    TEST_ASSERT_TRUE(ev.kv[1].v.b);
    em_status_fill(&ev, "wifi", false);
    TEST_ASSERT_FALSE(ev.kv[1].v.b);
}

static bool eval(const char *json, esp_err_t *rc, char *err, size_t len)
{
    cJSON *w = cJSON_Parse(json);
    bool out = false;

    *rc = em_eval_when(w, resolve, &out, err, len);
    cJSON_Delete(w);
    return out;
}

static void test_eval_when_on_status_values(void)
{
    char err[96] = "";
    esp_err_t rc;

    em_status_reset();
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("wifi", "Wi-Fi", read_wifi));
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("vpn", "VPN", read_vpn));

    const char *both =
        "[{\"value\":\"${status.wifi}\",\"op\":\"==\",\"val\":true},"
        "{\"value\":\"${status.vpn}\",\"op\":\"==\",\"val\":false}]";

    s_wifi = true;
    s_vpn = false;
    TEST_ASSERT_TRUE(eval(both, &rc, err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, rc);
    s_vpn = true;
    TEST_ASSERT_FALSE(eval(both, &rc, err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, rc);
    s_wifi = false;
    s_vpn = false;
    TEST_ASSERT_FALSE(eval(both, &rc, err, sizeof(err)));
    TEST_ASSERT_TRUE(eval("[]", &rc, err, sizeof(err)));     /* empty holds */
    TEST_ASSERT_EQUAL(ESP_OK, rc);
    /* a value nobody provides never holds; a trigger field never holds */
    TEST_ASSERT_FALSE(eval(
        "[{\"value\":\"${status.nope}\",\"op\":\"==\",\"val\":true}]", &rc,
        err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, rc);
    TEST_ASSERT_FALSE(eval("[{\"key\":\"x\",\"op\":\"==\",\"val\":1}]", &rc,
                           err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, rc);
}

static void test_eval_when_refusals(void)
{
    char err[96] = "";
    esp_err_t rc;
    bool out = true;

    TEST_ASSERT_FALSE(eval("[{\"value\":\"${a}\",\"op\":\"~=\",\"val\":1}]", &rc,
                           err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, rc);
    TEST_ASSERT_TRUE(strlen(err) > 0);

    cJSON *obj = cJSON_Parse("{}");

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      em_eval_when(obj, resolve, &out, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("when must be an array", err);
    cJSON_Delete(obj);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      em_eval_when(NULL, resolve, &out, err, sizeof(err)));
}

/* 2026-12-15: one reader of the last value (the dispatcher's pass) */
static void test_status_observe_single_reader(void)
{
    bool ready = true;

    em_status_reset();
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("wifi", "Wi-Fi", read_wifi));
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("vpn", "VPN", read_vpn));
    TEST_ASSERT_EQUAL(0, em_status_index("wifi"));
    TEST_ASSERT_EQUAL(1, em_status_index("vpn"));
    TEST_ASSERT_EQUAL(-1, em_status_index("nope"));
    TEST_ASSERT_EQUAL(-1, em_status_index(NULL));

    /* after boot: off and nothing to say; a provider that is on says so once */
    s_wifi = false;
    s_vpn = true;
    TEST_ASSERT_FALSE(em_status_observe(0, &ready));
    TEST_ASSERT_FALSE(ready);
    TEST_ASSERT_TRUE(em_status_observe(1, &ready));
    TEST_ASSERT_TRUE(ready);
    TEST_ASSERT_FALSE(em_status_observe(1, &ready));          /* a repeat */

    /* both directions are edges; a repeat after each is not */
    s_wifi = true;
    TEST_ASSERT_TRUE(em_status_observe(0, &ready));
    TEST_ASSERT_TRUE(ready);
    TEST_ASSERT_FALSE(em_status_observe(0, &ready));
    s_wifi = false;
    TEST_ASSERT_TRUE(em_status_observe(0, &ready));
    TEST_ASSERT_FALSE(ready);
    TEST_ASSERT_FALSE(em_status_observe(0, &ready));

    /* the bounds */
    TEST_ASSERT_FALSE(em_status_observe(-1, &ready));
    TEST_ASSERT_FALSE(em_status_observe(2, &ready));
    TEST_ASSERT_FALSE(em_status_observe(0, NULL));

    /* a table that is rebuilt starts from "off" again */
    em_status_reset();
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("vpn", "VPN", read_vpn));
    s_vpn = false;
    TEST_ASSERT_FALSE(em_status_observe(0, &ready));
}

/* a failed publish puts the old value back: the next pass finds the edge */
static void test_status_failed_publish_is_retried(void)
{
    bool ready = false;

    em_status_reset();
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("wifi", "Wi-Fi", read_wifi));
    s_wifi = true;
    TEST_ASSERT_TRUE(em_status_observe(0, &ready));
    TEST_ASSERT_TRUE(ready);
    em_status_unobserve(0, ready);                  /* the publish failed */
    TEST_ASSERT_TRUE(em_status_observe(0, &ready)); /* found again */
    TEST_ASSERT_TRUE(ready);
    TEST_ASSERT_FALSE(em_status_observe(0, &ready)); /* published: once */

    /* a falling edge that failed to publish is retried the same way */
    s_wifi = false;
    TEST_ASSERT_TRUE(em_status_observe(0, &ready));
    TEST_ASSERT_FALSE(ready);
    em_status_unobserve(0, ready);
    TEST_ASSERT_TRUE(em_status_observe(0, &ready));
    TEST_ASSERT_FALSE(ready);
    TEST_ASSERT_FALSE(em_status_observe(0, &ready));

    /* an unknown index is ignored */
    em_status_unobserve(-1, true);
    em_status_unobserve(5, true);
    TEST_ASSERT_FALSE(em_status_observe(0, &ready));
}

/* the hint of a provider: set by any task, taken once by the dispatcher */
static void test_status_dirty_hint(void)
{
    em_status_reset();
    TEST_ASSERT_FALSE(em_status_dirty());
    TEST_ASSERT_FALSE(em_status_take_dirty());
    em_status_mark_dirty();
    em_status_mark_dirty();
    TEST_ASSERT_TRUE(em_status_dirty());               /* a peek keeps it */
    TEST_ASSERT_TRUE(em_status_take_dirty());
    TEST_ASSERT_FALSE(em_status_take_dirty());         /* once per mark   */
    TEST_ASSERT_FALSE(em_status_dirty());
    em_status_mark_dirty();
    em_status_reset();                                 /* a rebuilt table */
    TEST_ASSERT_FALSE(em_status_dirty());
}

void run_status_tests(void)
{
    RUN_TEST(test_status_register);
    RUN_TEST(test_status_refusals);
    RUN_TEST(test_status_table_full);
    RUN_TEST(test_status_event_shape);
    RUN_TEST(test_status_observe_single_reader);
    RUN_TEST(test_status_failed_publish_is_retried);
    RUN_TEST(test_status_dirty_hint);
    RUN_TEST(test_eval_when_on_status_values);
    RUN_TEST(test_eval_when_refusals);
}
