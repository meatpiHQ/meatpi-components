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
 * @file shaker_prog.c
 * @brief The shaker's program: steps, the schedule's arithmetic and the
 *        named scenarios. PURE: no IDF call.
 */
#include "shaker_prog.h"

#include <string.h>

#include "tm6605_effects.h"

static const char *const ERR_WORDS[SHAKER_ERR_COUNT_] =
{
    [SHAKER_OK]                  = "ok",
    [SHAKER_ERR_UNKNOWN_COMMAND] = "unknown_command",
    [SHAKER_ERR_BAD_ARGS]        = "bad_args",
    [SHAKER_ERR_OUT_OF_RANGE]    = "out_of_range",
    [SHAKER_ERR_BAD_EFFECT]      = "bad_effect",
    [SHAKER_ERR_BAD_SCENARIO]    = "bad_scenario",
    [SHAKER_ERR_PROG_FULL]       = "prog_full",
    [SHAKER_ERR_PROG_EMPTY]      = "prog_empty",
    [SHAKER_ERR_TOO_LONG]        = "too_long",
    [SHAKER_ERR_BUSY]            = "busy",
    [SHAKER_ERR_NO_CHIP]         = "no_chip",
    [SHAKER_ERR_I2C]             = "i2c",
};

const char *shaker_err_word(shaker_err_t err)
{
    if ((unsigned)err >= SHAKER_ERR_COUNT_)
    {
        return "error";
    }

    return ERR_WORDS[err];
}

void shaker_prog_clear(shaker_prog_t *prog)
{
    memset(prog, 0, sizeof(*prog));
    prog->repeat = 1;
}

static shaker_err_t add_step(shaker_prog_t *prog, uint8_t kind, uint8_t effect, uint32_t ms)
{
    if (prog->count >= SHAKER_PROG_MAX_STEPS)
    {
        return SHAKER_ERR_PROG_FULL;
    }

    prog->steps[prog->count].kind = kind;
    prog->steps[prog->count].effect = effect;
    prog->steps[prog->count].ms = ms;
    prog->count++;
    return SHAKER_OK;
}

shaker_err_t shaker_prog_add_effect(shaker_prog_t *prog, uint32_t id)
{
    const tm6605_effect_t *effect = tm6605_effect_find(id);

    if (effect == NULL)
    {
        return SHAKER_ERR_BAD_EFFECT;
    }

    return add_step(prog, SHAKER_STEP_EFFECT, effect->id, effect->nominal_ms);
}

shaker_err_t shaker_prog_add_buzz(shaker_prog_t *prog, uint32_t ms)
{
    if (ms < SHAKER_BUZZ_MIN_MS || ms > SHAKER_BUZZ_MAX_MS)
    {
        return SHAKER_ERR_OUT_OF_RANGE;
    }

    return add_step(prog, SHAKER_STEP_BUZZ, TM6605_EFFECT_LONG_ALERT, ms);
}

shaker_err_t shaker_prog_add_wait(shaker_prog_t *prog, uint32_t ms)
{
    if (ms < SHAKER_WAIT_MIN_MS || ms > SHAKER_WAIT_MAX_MS)
    {
        return SHAKER_ERR_OUT_OF_RANGE;
    }

    return add_step(prog, SHAKER_STEP_WAIT, 0, ms);
}

shaker_err_t shaker_prog_set_repeat(shaker_prog_t *prog, uint32_t repeat)
{
    if (repeat < 1 || repeat > SHAKER_REPEAT_MAX)
    {
        return SHAKER_ERR_OUT_OF_RANGE;
    }

    prog->repeat = (uint16_t)repeat;
    return SHAKER_OK;
}

shaker_err_t shaker_prog_set_delay(shaker_prog_t *prog, uint32_t delay_ms)
{
    if (delay_ms > SHAKER_DELAY_MAX_MS)
    {
        return SHAKER_ERR_OUT_OF_RANGE;
    }

    prog->delay_ms = delay_ms;
    return SHAKER_OK;
}

bool shaker_step_is_active(const shaker_step_t *step)
{
    return step->kind != SHAKER_STEP_WAIT;
}

/* the last step of the list that vibrates; -1 when none does */
static int last_active(const shaker_prog_t *prog)
{
    for (int i = (int)prog->count - 1; i >= 0; i--)
    {
        if (shaker_step_is_active(&prog->steps[i]))
        {
            return i;
        }
    }

    return -1;
}

/* a step's span; `pass_follows`: the list is played again after this pass */
static uint32_t span_ms(const shaker_prog_t *prog, uint16_t idx, bool pass_follows)
{
    const shaker_step_t *step = &prog->steps[idx];
    const shaker_step_t *next = NULL;

    if (!shaker_step_is_active(step))
    {
        return step->ms;
    }

    if (idx + 1u < prog->count)
    {
        next = &prog->steps[idx + 1u];
    }
    else if (pass_follows)
    {
        next = &prog->steps[0];
    }

    if (next != NULL && shaker_step_is_active(next))
    {
        return step->ms + SHAKER_GUARD_MS;
    }

    return step->ms;
}

uint32_t shaker_prog_span_ms(const shaker_prog_t *prog, uint32_t rep, uint16_t idx)
{
    if (idx >= prog->count)
    {
        return 0;
    }

    return span_ms(prog, idx, rep + 1u < prog->repeat);
}

bool shaker_prog_ends_at(const shaker_prog_t *prog, uint32_t rep, uint16_t idx)
{
    return rep + 1u >= prog->repeat && (int)idx == last_active(prog);
}

uint64_t shaker_prog_total_ms(const shaker_prog_t *prog)
{
    int last = last_active(prog);
    uint64_t pass = 0;   /* a pass that another one follows                */
    uint64_t final = 0;  /* the last pass: up to the end of its vibration  */

    if (last < 0 || prog->repeat == 0)
    {
        return 0;
    }

    for (uint16_t i = 0; i < prog->count; i++)
    {
        pass += span_ms(prog, i, true);
    }

    for (uint16_t i = 0; i < (uint16_t)last; i++)
    {
        final += span_ms(prog, i, false);
    }

    final += prog->steps[last].ms;
    return pass * (uint64_t)(prog->repeat - 1u) + final;
}

uint32_t shaker_prog_active_count(const shaker_prog_t *prog)
{
    uint32_t active = 0;

    for (uint16_t i = 0; i < prog->count; i++)
    {
        if (shaker_step_is_active(&prog->steps[i]))
        {
            active++;
        }
    }

    return active * prog->repeat;
}

/* ---- the named scenarios ------------------------------------------------ */

static const shaker_scenario_t SCENARIOS[] =
{
    { "knock", NULL, 0, 0, 0,
      "one sharp click: a single bump (a door, a knock on the case)" },
    { "tick", NULL, 0, 0, 0,
      "one flash strike, the chip's shortest effect: the faintest bump" },
    { "levels", NULL, 0, 0, 0,
      "five effects 1.5 s apart: flash strike, light tap, medium click, "
      "sharp click, strong alert" },
    { "burst", "count", 10, 2, 50,
      "sharp clicks 100 ms apart: bumps faster than a publish gate" },
    { "drive", "seconds", 10, 1, 600,
      "continuous vibration: sustained motion (the car drives)" },
    { "rumble", "seconds", 10, 1, 600,
      "0.3 s on, 0.2 s off: sustained motion with pauses in it" },
    { "rampup", NULL, 0, 0, 0,
      "from nothing to full in 650 ms (long slow boost 2)" },
    { "rampdown", NULL, 0, 0, 0,
      "from full to nothing in 620 ms (long slow fade 2)" },
};

#define SCENARIO_COUNT (sizeof(SCENARIOS) / sizeof(SCENARIOS[0]))

size_t shaker_scenario_count(void)
{
    return SCENARIO_COUNT;
}

const shaker_scenario_t *shaker_scenario_at(size_t index)
{
    if (index >= SCENARIO_COUNT)
    {
        return NULL;
    }

    return &SCENARIOS[index];
}

/* `levels`: from the faintest to the strongest, as the names promise;
 * what the motion sensor makes of each is the bench's to measure */
static shaker_err_t build_levels(shaker_prog_t *prog)
{
    static const uint8_t ORDER[] =
    {
        TM6605_EFFECT_FLASH_STRIKE, TM6605_EFFECT_LIGHT_TAP, TM6605_EFFECT_MEDIUM_CLICK,
        TM6605_EFFECT_SHARP_CLICK, TM6605_EFFECT_STRONG_ALERT,
    };
    shaker_err_t err = SHAKER_OK;

    for (size_t i = 0; i < sizeof(ORDER) && err == SHAKER_OK; i++)
    {
        if (i > 0)
        {
            err = shaker_prog_add_wait(prog, 1500);
        }

        if (err == SHAKER_OK)
        {
            err = shaker_prog_add_effect(prog, ORDER[i]);
        }
    }

    return err;
}

static shaker_err_t build_scenario(shaker_prog_t *prog, const char *name, uint32_t arg)
{
    shaker_err_t err;

    if (strcmp(name, "knock") == 0)
    {
        return shaker_prog_add_effect(prog, TM6605_EFFECT_SHARP_CLICK);
    }

    if (strcmp(name, "tick") == 0)
    {
        return shaker_prog_add_effect(prog, TM6605_EFFECT_FLASH_STRIKE);
    }

    if (strcmp(name, "levels") == 0)
    {
        return build_levels(prog);
    }

    if (strcmp(name, "burst") == 0)
    {
        /* 65 ms of click + 35 ms of silence: one click per 100 ms */
        err = shaker_prog_add_effect(prog, TM6605_EFFECT_SHARP_CLICK);
        err = (err == SHAKER_OK) ? shaker_prog_add_wait(prog, 35) : err;
        return (err == SHAKER_OK) ? shaker_prog_set_repeat(prog, arg) : err;
    }

    if (strcmp(name, "drive") == 0)
    {
        return shaker_prog_add_buzz(prog, arg * 1000u);
    }

    if (strcmp(name, "rumble") == 0)
    {
        err = shaker_prog_add_buzz(prog, 300);
        err = (err == SHAKER_OK) ? shaker_prog_add_wait(prog, 200) : err;
        return (err == SHAKER_OK) ? shaker_prog_set_repeat(prog, arg * 2u) : err;
    }

    if (strcmp(name, "rampup") == 0)
    {
        return shaker_prog_add_effect(prog, TM6605_EFFECT_LONG_BOOST);
    }

    return shaker_prog_add_effect(prog, TM6605_EFFECT_LONG_FADE); /* rampdown */
}

shaker_err_t shaker_prog_scenario(shaker_prog_t *prog, const char *name, bool has_arg,
                                  uint32_t arg)
{
    const shaker_scenario_t *scenario = NULL;

    for (size_t i = 0; i < SCENARIO_COUNT; i++)
    {
        if (strcmp(SCENARIOS[i].name, name) == 0)
        {
            scenario = &SCENARIOS[i];
            break;
        }
    }

    if (scenario == NULL)
    {
        return SHAKER_ERR_BAD_SCENARIO;
    }

    if (scenario->arg == NULL)
    {
        if (has_arg)
        {
            return SHAKER_ERR_BAD_ARGS;
        }
    }
    else if (!has_arg)
    {
        arg = scenario->arg_default;
    }
    else if (arg < scenario->arg_min || arg > scenario->arg_max)
    {
        return SHAKER_ERR_OUT_OF_RANGE;
    }

    shaker_prog_clear(prog);
    return build_scenario(prog, scenario->name, arg);
}
