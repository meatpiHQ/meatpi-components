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

/** @file script_engine_led_core.h  led() argument rules (pure, 2026-12-15). */
#pragma once

typedef enum
{
    SE_LED_SOLID = 0,
    SE_LED_OFF,
    SE_LED_BLINK_SLOW,
    SE_LED_BLINK_FAST,
} se_led_mode_t;

/** Check led(r, g, b[, mode]); @p mode NULL = "solid". NULL when valid
 *  (@p mode_out set), otherwise the refusal sentence. */
const char *se_led_check(long long r, long long g, long long b,
                         const char *mode, se_led_mode_t *mode_out);
