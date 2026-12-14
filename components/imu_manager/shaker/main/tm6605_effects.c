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
 * @file tm6605_effects.c
 * @brief The TM6605's effect table (datasheet V1.1, "effect select
 *        register"). PURE: no IDF call.
 */
#include "tm6605_effects.h"

static const tm6605_effect_t EFFECTS[] =
{
    {   1,    65, "sharp_click" },
    {   4,    45, "instant_click" },
    {   7,   130, "light_tap" },
    {  10,   200, "double_click" },
    {  13,   215, "light_pulse" },
    {  14,   190, "strong_alert" },
    {  15,   730, "medium_duration_alert" },
    {  17,    90, "sharp_click_2" },
    {  21,    65, "medium_click" },
    {  24,    20, "flash_strike" },
    {  27,   120, "double_high_click_short" },
    {  31,   120, "double_medium_click_short" },
    {  34,   100, "double_flash_strike_short" },
    {  37,   150, "double_instant_click_long" },
    {  41,   150, "double_medium_instant_click_long" },
    {  44,   150, "double_flash_strike_long" },
    {  47,   240, "alert" },
    {  58,   620, "toggle_click" },
    {  70,   390, "long_slow_fade_transition_1" },
    {  71,   620, "long_slow_fade_transition_2" },
    {  72,   400, "medium_slow_fade_transition_1" },
    {  73,   650, "medium_slow_fade_transition_2" },
    {  74,   410, "short_slow_fade_transition_1" },
    {  75,   490, "short_slow_fade_transition_2" },
    {  76,   340, "long_fast_fade_transition_1" },
    {  77,   390, "long_fast_fade_transition_2" },
    {  78,   310, "medium_fast_fade_transition_1" },
    {  79,   360, "medium_fast_fade_transition_2" },
    {  80,   340, "short_fast_fade_transition_1" },
    {  81,   350, "short_fast_fade_transition_2" },
    {  82,   320, "long_slow_boost_transition_1" },
    {  83,   650, "long_slow_boost_transition_2" },
    {  84,   310, "medium_slow_boost_transition_1" },
    {  85,   640, "medium_slow_boost_transition_2" },
    {  86,   320, "short_slow_boost_transition_1" },
    {  87,   460, "short_slow_boost_transition_2" },
    {  88,   290, "long_fast_boost_transition_1" },
    {  89,   615, "long_fast_boost_transition_2" },
    {  90,   320, "medium_fast_boost_transition_1" },
    {  91,   590, "medium_fast_boost_transition_2" },
    {  92,   330, "short_fast_boost_transition_1" },
    {  93,   470, "short_fast_boost_transition_2" },
    { 118, 10000, "long_alert" },
    { 119,   480, "soft_noise" },
};

#define EFFECT_COUNT (sizeof(EFFECTS) / sizeof(EFFECTS[0]))

size_t tm6605_effect_count(void)
{
    return EFFECT_COUNT;
}

const tm6605_effect_t *tm6605_effect_at(size_t index)
{
    if (index >= EFFECT_COUNT)
    {
        return NULL;
    }

    return &EFFECTS[index];
}

const tm6605_effect_t *tm6605_effect_find(uint32_t id)
{
    for (size_t i = 0; i < EFFECT_COUNT; i++)
    {
        if (EFFECTS[i].id == id)
        {
            return &EFFECTS[i];
        }
    }

    return NULL;
}
