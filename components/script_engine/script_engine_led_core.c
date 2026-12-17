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
 * @file script_engine_led_core.c
 * @brief led(r, g, b[, mode]) argument rules, the pure part (2026-12-15).
 *        Same colour range and mode words as the rule action led.indicate
 *        (led_manager_events.c); "breathe" is not offered here. A refusal
 *        is the sentence the script's Berry error carries.
 *        Host-tested (host_test/main/test_led.c).
 */
#include <string.h>

#include "script_engine_led_core.h"

const char *se_led_check(long long r, long long g, long long b,
                         const char *mode, se_led_mode_t *mode_out)
{
    if (r < 0 || r > 255)
    {
        return "led(r, g, b[, mode]): r must be 0..255";
    }
    if (g < 0 || g > 255)
    {
        return "led(r, g, b[, mode]): g must be 0..255";
    }
    if (b < 0 || b > 255)
    {
        return "led(r, g, b[, mode]): b must be 0..255";
    }

    se_led_mode_t m = SE_LED_SOLID;

    if (mode == NULL || strcmp(mode, "solid") == 0)
    {
        m = SE_LED_SOLID;
    }
    else if (strcmp(mode, "off") == 0)
    {
        m = SE_LED_OFF;
    }
    else if (strcmp(mode, "blink_slow") == 0)
    {
        m = SE_LED_BLINK_SLOW;
    }
    else if (strcmp(mode, "blink_fast") == 0)
    {
        m = SE_LED_BLINK_FAST;
    }
    else
    {
        return "led(r, g, b[, mode]): mode must be solid, off, blink_slow "
               "or blink_fast";
    }

    *mode_out = m;
    return NULL;
}
