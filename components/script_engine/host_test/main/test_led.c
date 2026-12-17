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
 * @file test_led.c
 * @brief led(r, g, b[, mode]) argument rules (2026-12-15): the colour
 *        bounds, every mode word, and each refusal with its exact sentence.
 */
#include <string.h>

#include "unity.h"

#include "script_engine_led_core.h"

void test_led_modes(void)
{
    se_led_mode_t m = SE_LED_OFF;

    TEST_ASSERT_NULL(se_led_check(0, 255, 0, NULL, &m));
    TEST_ASSERT_EQUAL(SE_LED_SOLID, m);
    TEST_ASSERT_NULL(se_led_check(0, 255, 0, "solid", &m));
    TEST_ASSERT_EQUAL(SE_LED_SOLID, m);
    TEST_ASSERT_NULL(se_led_check(1, 2, 3, "off", &m));
    TEST_ASSERT_EQUAL(SE_LED_OFF, m);
    TEST_ASSERT_NULL(se_led_check(255, 100, 0, "blink_slow", &m));
    TEST_ASSERT_EQUAL(SE_LED_BLINK_SLOW, m);
    TEST_ASSERT_NULL(se_led_check(255, 0, 0, "blink_fast", &m));
    TEST_ASSERT_EQUAL(SE_LED_BLINK_FAST, m);
}

void test_led_bounds(void)
{
    se_led_mode_t m = SE_LED_SOLID;

    TEST_ASSERT_NULL(se_led_check(0, 0, 0, NULL, &m));
    TEST_ASSERT_NULL(se_led_check(255, 255, 255, NULL, &m));
}

void test_led_refusals(void)
{
    se_led_mode_t m = SE_LED_SOLID;

    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): r must be 0..255",
                             se_led_check(256, 0, 0, NULL, &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): r must be 0..255",
                             se_led_check(-1, 0, 0, NULL, &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): g must be 0..255",
                             se_led_check(0, 256, 0, NULL, &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): g must be 0..255",
                             se_led_check(0, -1, 0, NULL, &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): b must be 0..255",
                             se_led_check(0, 0, 256, NULL, &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): b must be 0..255",
                             se_led_check(0, 0, -1, NULL, &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): mode must be solid, off, "
                             "blink_slow or blink_fast",
                             se_led_check(0, 0, 0, "breathe", &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): mode must be solid, off, "
                             "blink_slow or blink_fast",
                             se_led_check(0, 0, 0, "", &m));
    TEST_ASSERT_EQUAL_STRING("led(r, g, b[, mode]): mode must be solid, off, "
                             "blink_slow or blink_fast",
                             se_led_check(0, 0, 0, "SOLID", &m));
}
