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
 * @file tm6605_effects.h
 * @brief The TM6605's built-in effects: number, name and nominal length.
 *
 * PURE (no IDF call): the host suite compiles it as it is.
 *
 * The chip plays one of 44 fixed waveforms; there is no amplitude and no
 * frequency to set. The lengths are the datasheet's (Titan Micro TM6605
 * V1.1, measured on its demo board): the chip follows the motor's
 * resonance, so a real length differs by some milliseconds per motor.
 * The names are the ones of DFRobot's library for the module (DRI0056).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TM6605_EFFECT_SHARP_CLICK     1    /* the default "knock"        */
#define TM6605_EFFECT_LIGHT_TAP       7
#define TM6605_EFFECT_STRONG_ALERT    14
#define TM6605_EFFECT_MEDIUM_CLICK    21
#define TM6605_EFFECT_FLASH_STRIKE    24   /* the shortest one, 20 ms    */
#define TM6605_EFFECT_LONG_FADE       71   /* full to nothing, 620 ms    */
#define TM6605_EFFECT_LONG_BOOST      83   /* nothing to full, 650 ms    */
#define TM6605_EFFECT_LONG_ALERT      118  /* 10 s: what a buzz is cut from */
#define TM6605_EFFECT_SLEEP           123  /* not an effect: the chip sleeps */

typedef struct
{
    uint8_t     id;          /* the number written to register 0x04       */
    uint16_t    nominal_ms;  /* the datasheet's length                    */
    const char *name;
} tm6605_effect_t;

/** How many effects the table holds (44; the sleep word is not one). */
size_t tm6605_effect_count(void);

/** Entry @p index of the table, ascending by number; NULL past the end. */
const tm6605_effect_t *tm6605_effect_at(size_t index);

/** The effect with this number; NULL when the chip has none. */
const tm6605_effect_t *tm6605_effect_find(uint32_t id);

#ifdef __cplusplus
}
#endif
