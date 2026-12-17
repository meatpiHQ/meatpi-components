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
 * @file test_bright.c
 * @brief The global LED brightness (2026-12-16): the scaling of a channel
 *        (100 % unchanged, the rounding, a lit channel never 0, 0 stays 0,
 *        out-of-range percent cut) and the setting's validation with its
 *        exact sentence.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "led_manager_bright_core.h"

#define BRIGHT_ERR "brightness must be 1..100 (percent)"

static void test_bright_full_is_unchanged(void)
{
    for (int c = 0; c < 256; c++)
    {
        TEST_ASSERT_EQUAL_UINT8((uint8_t)c, lm_bright_scale((uint8_t)c, 100));
    }
}

static void test_bright_scales_and_rounds(void)
{
    TEST_ASSERT_EQUAL_UINT8(128, lm_bright_scale(255, 50)); /* 127.5 up */
    TEST_ASSERT_EQUAL_UINT8(26, lm_bright_scale(255, 10));  /* 25.5 up  */
    TEST_ASSERT_EQUAL_UINT8(204, lm_bright_scale(255, 80));
    TEST_ASSERT_EQUAL_UINT8(100, lm_bright_scale(200, 50));
    TEST_ASSERT_EQUAL_UINT8(51, lm_bright_scale(204, 25));  /* exact    */
    TEST_ASSERT_EQUAL_UINT8(3, lm_bright_scale(255, 1));    /* 2.55     */
}

static void test_bright_lit_channel_never_zero(void)
{
    TEST_ASSERT_EQUAL_UINT8(1, lm_bright_scale(1, 1));
    TEST_ASSERT_EQUAL_UINT8(1, lm_bright_scale(1, 49));  /* 0.49 -> 0 -> 1 */
    TEST_ASSERT_EQUAL_UINT8(1, lm_bright_scale(10, 1));  /* 0.1  -> 0 -> 1 */
    TEST_ASSERT_EQUAL_UINT8(1, lm_bright_scale(49, 1));  /* 0.49 -> 0 -> 1 */
    TEST_ASSERT_EQUAL_UINT8(1, lm_bright_scale(50, 1));  /* 0.5 rounds up  */

    for (int c = 1; c < 256; c++)
    {
        for (int p = 1; p <= 100; p++)
        {
            TEST_ASSERT_TRUE(lm_bright_scale((uint8_t)c, p) >= 1);
        }
    }
}

static void test_bright_zero_stays_zero(void)
{
    for (int p = 1; p <= 100; p++)
    {
        TEST_ASSERT_EQUAL_UINT8(0, lm_bright_scale(0, p));
    }
}

static void test_bright_out_of_range_percent_is_cut(void)
{
    TEST_ASSERT_EQUAL_UINT8(lm_bright_scale(200, 1), lm_bright_scale(200, 0));
    TEST_ASSERT_EQUAL_UINT8(lm_bright_scale(200, 1), lm_bright_scale(200, -5));
    TEST_ASSERT_EQUAL_UINT8(200, lm_bright_scale(200, 101));
    TEST_ASSERT_EQUAL_UINT8(200, lm_bright_scale(200, 5000));
}

static void test_bright_never_brighter_with_less_percent(void)
{
    for (int c = 0; c < 256; c++)
    {
        for (int p = 1; p < 100; p++)
        {
            TEST_ASSERT_TRUE(lm_bright_scale((uint8_t)c, p) <=
                             lm_bright_scale((uint8_t)c, p + 1));
        }
    }
}

static esp_err_t check_json(const char *json, char *err, size_t len)
{
    cJSON *o = cJSON_Parse(json);
    esp_err_t rc;

    TEST_ASSERT_NOT_NULL(o);
    err[0] = '\0';
    rc = lm_bright_check(o, err, len);
    cJSON_Delete(o);
    return rc;
}

static void test_bright_check_accepts(void)
{
    char err[64];

    TEST_ASSERT_EQUAL(ESP_OK, check_json("{}", err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, check_json("{\"brightness\":1}", err,
                                         sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, check_json("{\"brightness\":50}", err,
                                         sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, check_json("{\"brightness\":100}", err,
                                         sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, check_json("{\"brightness\":100.0}", err,
                                         sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("", err);
}

static void test_bright_check_refuses_with_its_sentence(void)
{
    static const char *const BAD[] =
    {
        "{\"brightness\":0}", "{\"brightness\":101}", "{\"brightness\":-1}",
        "{\"brightness\":50.5}", "{\"brightness\":\"50\"}",
        "{\"brightness\":true}", "{\"brightness\":null}",
        "{\"brightness\":100000000000}",
    };
    char err[64];

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG,
                                  check_json(BAD[i], err, sizeof(err)),
                                  BAD[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(BRIGHT_ERR, err, BAD[i]);
    }
}

static void test_bright_constants(void)
{
    TEST_ASSERT_EQUAL_INT(1, LM_BRIGHT_MIN);
    TEST_ASSERT_EQUAL_INT(100, LM_BRIGHT_MAX);
    TEST_ASSERT_EQUAL_INT(100, LM_BRIGHT_DEFAULT);
}

void run_bright_tests(void)
{
    RUN_TEST(test_bright_full_is_unchanged);
    RUN_TEST(test_bright_scales_and_rounds);
    RUN_TEST(test_bright_lit_channel_never_zero);
    RUN_TEST(test_bright_zero_stays_zero);
    RUN_TEST(test_bright_out_of_range_percent_is_cut);
    RUN_TEST(test_bright_never_brighter_with_less_percent);
    RUN_TEST(test_bright_check_accepts);
    RUN_TEST(test_bright_check_refuses_with_its_sentence);
    RUN_TEST(test_bright_constants);
}
