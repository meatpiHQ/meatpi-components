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
 * @file shaker_prog.h
 * @brief What the shaker plays: a short list of steps, played a number of
 *        times. PURE (no IDF call): the host suite compiles it as it is.
 *
 * Every play command (one effect, a buzz, a named scenario, the list
 * built with `prog add`) becomes one program, and the player has that one
 * path. A step is an effect of the chip, a buzz (the chip's 10 s effect
 * cut after a given time) or a wait.
 *
 * The schedule is fixed before the first step runs: step k starts at the
 * sum of the spans of the steps before it, counted from the program's
 * start, so the times do not drift with the length of the list. A step's
 * span is its own length, plus SHAKER_GUARD_MS when the step played next
 * is an effect or a buzz too: the chip ignores an effect that arrives
 * while another one plays. Waits behind the last effect or buzz are not
 * played: the program ends where its last vibration ends.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHAKER_PROG_MAX_STEPS   64
#define SHAKER_GUARD_MS         20u        /* between two vibrations         */
#define SHAKER_BUZZ_MIN_MS      10u
#define SHAKER_BUZZ_MAX_MS      600000u    /* 10 minutes                     */
#define SHAKER_WAIT_MIN_MS      SHAKER_GUARD_MS
#define SHAKER_WAIT_MAX_MS      3600000u   /* 1 hour                         */
#define SHAKER_REPEAT_MAX       10000u
#define SHAKER_DELAY_MAX_MS     86400000u  /* 24 hours                       */

/** The words behind `ERR` on the command line (README, "Errors"). */
typedef enum
{
    SHAKER_OK = 0,
    SHAKER_ERR_UNKNOWN_COMMAND,
    SHAKER_ERR_BAD_ARGS,       /* a word is missing, extra or not a number   */
    SHAKER_ERR_OUT_OF_RANGE,
    SHAKER_ERR_BAD_EFFECT,     /* the chip has no effect of that number      */
    SHAKER_ERR_BAD_SCENARIO,
    SHAKER_ERR_PROG_FULL,
    SHAKER_ERR_PROG_EMPTY,     /* nothing in it that vibrates                */
    SHAKER_ERR_TOO_LONG,       /* the line                                   */
    SHAKER_ERR_BUSY,           /* a program is armed or playing              */
    SHAKER_ERR_NO_CHIP,        /* the TM6605 does not answer                 */
    SHAKER_ERR_I2C,
    SHAKER_ERR_COUNT_          /* keep last                                  */
} shaker_err_t;

/** The word of an error ("busy", "bad_effect", ...); "ok" for SHAKER_OK. */
const char *shaker_err_word(shaker_err_t err);

typedef enum
{
    SHAKER_STEP_EFFECT = 0,    /* one of the chip's effects                  */
    SHAKER_STEP_BUZZ,          /* continuous vibration for `ms`              */
    SHAKER_STEP_WAIT,          /* silence for `ms`                           */
} shaker_step_kind_t;

typedef struct
{
    uint8_t  kind;             /* shaker_step_kind_t                         */
    uint8_t  effect;           /* EFFECT: its number; BUZZ: the 10 s effect  */
    uint32_t ms;               /* EFFECT: its nominal length                 */
} shaker_step_t;

typedef struct
{
    shaker_step_t steps[SHAKER_PROG_MAX_STEPS];
    uint16_t      count;
    uint16_t      repeat;      /* the list is played this many times, 1..    */
    uint32_t      delay_ms;    /* armed for this long before the first step  */
} shaker_prog_t;

/** An empty program, played once, no delay. */
void shaker_prog_clear(shaker_prog_t *prog);

shaker_err_t shaker_prog_add_effect(shaker_prog_t *prog, uint32_t id);
shaker_err_t shaker_prog_add_buzz(shaker_prog_t *prog, uint32_t ms);
shaker_err_t shaker_prog_add_wait(shaker_prog_t *prog, uint32_t ms);

/** How often the list is played (1..SHAKER_REPEAT_MAX). */
shaker_err_t shaker_prog_set_repeat(shaker_prog_t *prog, uint32_t repeat);

/** The time armed before the first step (0..SHAKER_DELAY_MAX_MS). */
shaker_err_t shaker_prog_set_delay(shaker_prog_t *prog, uint32_t delay_ms);

/** True for a step that vibrates (an effect or a buzz). */
bool shaker_step_is_active(const shaker_step_t *step);

/**
 * The time step @p idx of pass @p rep (0 based) takes on the schedule:
 * its length, plus the guard when the step played next vibrates too.
 */
uint32_t shaker_prog_span_ms(const shaker_prog_t *prog, uint32_t rep, uint16_t idx);

/** True when nothing that vibrates is played after this step. */
bool shaker_prog_ends_at(const shaker_prog_t *prog, uint32_t rep, uint16_t idx);

/**
 * From the first step to the end of the last vibration, all passes, the
 * delay not counted. 0 for a program with nothing that vibrates.
 */
uint64_t shaker_prog_total_ms(const shaker_prog_t *prog);

/** How many effects and buzzes the program plays, all passes. */
uint32_t shaker_prog_active_count(const shaker_prog_t *prog);

/** A named scenario (`play <name> [arg]`): what it is for, in one line. */
typedef struct
{
    const char *name;
    const char *arg;           /* what the number means; NULL: takes none    */
    uint32_t    arg_default;
    uint32_t    arg_min;
    uint32_t    arg_max;
    const char *what;
} shaker_scenario_t;

size_t shaker_scenario_count(void);
const shaker_scenario_t *shaker_scenario_at(size_t index);

/**
 * Fill @p prog with the scenario @p name. @p has_arg false takes the
 * scenario's default; an argument given to a scenario that takes none is
 * SHAKER_ERR_BAD_ARGS.
 */
shaker_err_t shaker_prog_scenario(shaker_prog_t *prog, const char *name, bool has_arg,
                                  uint32_t arg);

#ifdef __cplusplus
}
#endif
