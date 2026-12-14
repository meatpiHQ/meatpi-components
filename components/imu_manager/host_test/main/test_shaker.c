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
 * @file test_shaker.c
 * @brief The pure layers of the shaker firmware (../../shaker/main): the
 *        chip's effect table, the program's schedule, the named
 *        scenarios and the command line's grammar.
 */
#include <string.h>

#include "unity.h"

#include "shaker_cmd.h"
#include "shaker_prog.h"
#include "tm6605_effects.h"

static shaker_prog_t s_prog;
static shaker_prog_t s_stored;
static shaker_req_t s_req;

static shaker_err_t parse(const char *line)
{
    return shaker_cmd_parse(line, &s_stored, &s_req);
}

/* the line must be a play command; returns its program's total length */
static uint64_t play_total(const char *line)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(SHAKER_OK, parse(line), line);
    TEST_ASSERT_EQUAL_INT_MESSAGE(SHAKER_CMD_PLAY, s_req.cmd, line);
    return shaker_prog_total_ms(&s_req.prog);
}

static void test_shaker_effect_table(void)
{
    const tm6605_effect_t *effect;
    uint8_t last = 0;

    TEST_ASSERT_EQUAL_UINT(44, tm6605_effect_count());

    for (size_t i = 0; i < tm6605_effect_count(); i++)
    {
        effect = tm6605_effect_at(i);
        TEST_ASSERT_NOT_NULL(effect);
        TEST_ASSERT_TRUE(effect->id > last); /* ascending, no number twice */
        TEST_ASSERT_TRUE(effect->nominal_ms > 0);
        TEST_ASSERT_TRUE(strlen(effect->name) > 0);
        last = effect->id;
    }

    TEST_ASSERT_NULL(tm6605_effect_at(44));
    effect = tm6605_effect_find(1);
    TEST_ASSERT_NOT_NULL(effect);
    TEST_ASSERT_EQUAL_STRING("sharp_click", effect->name);
    TEST_ASSERT_EQUAL_UINT(65, effect->nominal_ms);
    TEST_ASSERT_EQUAL_UINT(10000, tm6605_effect_find(TM6605_EFFECT_LONG_ALERT)->nominal_ms);
    TEST_ASSERT_EQUAL_UINT(20, tm6605_effect_find(TM6605_EFFECT_FLASH_STRIKE)->nominal_ms);
    TEST_ASSERT_NULL(tm6605_effect_find(0));
    TEST_ASSERT_NULL(tm6605_effect_find(2));   /* a hole in the chip's table */
    TEST_ASSERT_NULL(tm6605_effect_find(TM6605_EFFECT_SLEEP)); /* a word, not an effect */
    TEST_ASSERT_NULL(tm6605_effect_find(256 + 1)); /* not effect 1 by a narrowing */
}

static void test_shaker_prog_limits(void)
{
    shaker_prog_clear(&s_prog);
    TEST_ASSERT_EQUAL_UINT(1, s_prog.repeat);
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_add_buzz(&s_prog, 9));
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_add_buzz(&s_prog, 10));
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_add_buzz(&s_prog, 600000));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_add_buzz(&s_prog, 600001));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_add_wait(&s_prog, 19));
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_add_wait(&s_prog, 20));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_add_wait(&s_prog, 3600001));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_EFFECT, shaker_prog_add_effect(&s_prog, 2));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_EFFECT, shaker_prog_add_effect(&s_prog, 123));
    TEST_ASSERT_EQUAL_UINT(3, s_prog.count); /* a refused step is not added */
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_set_repeat(&s_prog, 0));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_set_repeat(&s_prog, 10001));
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_set_repeat(&s_prog, 10000));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_set_delay(&s_prog, 86400001));
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_set_delay(&s_prog, 86400000));
}

static void test_shaker_prog_full(void)
{
    shaker_prog_clear(&s_prog);

    for (int i = 0; i < SHAKER_PROG_MAX_STEPS; i++)
    {
        TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_add_effect(&s_prog, 1));
    }

    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_PROG_FULL, shaker_prog_add_effect(&s_prog, 1));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_PROG_FULL, shaker_prog_add_wait(&s_prog, 100));
    TEST_ASSERT_EQUAL_UINT(SHAKER_PROG_MAX_STEPS, s_prog.count);
}

static void test_shaker_schedule_guard_between_two_vibrations(void)
{
    /* the chip ignores an effect that arrives while another one plays */
    shaker_prog_clear(&s_prog);
    shaker_prog_add_effect(&s_prog, 1);  /* 65 ms */
    shaker_prog_add_effect(&s_prog, 24); /* 20 ms */
    TEST_ASSERT_EQUAL_UINT(65 + SHAKER_GUARD_MS, shaker_prog_span_ms(&s_prog, 0, 0));
    TEST_ASSERT_EQUAL_UINT(20, shaker_prog_span_ms(&s_prog, 0, 1));
    TEST_ASSERT_FALSE(shaker_prog_ends_at(&s_prog, 0, 0));
    TEST_ASSERT_TRUE(shaker_prog_ends_at(&s_prog, 0, 1));
    TEST_ASSERT_EQUAL_UINT64(65 + SHAKER_GUARD_MS + 20, shaker_prog_total_ms(&s_prog));
    TEST_ASSERT_EQUAL_UINT(2, shaker_prog_active_count(&s_prog));
    TEST_ASSERT_EQUAL_UINT(0, shaker_prog_span_ms(&s_prog, 0, 2)); /* past the list */
}

static void test_shaker_schedule_wait_needs_no_guard(void)
{
    /* knock 3 700: a click every 765 ms, the end at the third click's end */
    shaker_prog_clear(&s_prog);
    shaker_prog_add_effect(&s_prog, 1);
    shaker_prog_add_wait(&s_prog, 700);
    shaker_prog_set_repeat(&s_prog, 3);
    TEST_ASSERT_EQUAL_UINT(65, shaker_prog_span_ms(&s_prog, 0, 0));
    TEST_ASSERT_EQUAL_UINT(700, shaker_prog_span_ms(&s_prog, 0, 1));
    TEST_ASSERT_FALSE(shaker_prog_ends_at(&s_prog, 1, 0));
    TEST_ASSERT_TRUE(shaker_prog_ends_at(&s_prog, 2, 0));
    TEST_ASSERT_EQUAL_UINT64(765 * 2 + 65, shaker_prog_total_ms(&s_prog));
    TEST_ASSERT_EQUAL_UINT(3, shaker_prog_active_count(&s_prog));
}

static void test_shaker_schedule_guard_across_passes(void)
{
    /* one buzz played three times: the guard sits between the passes */
    shaker_prog_clear(&s_prog);
    shaker_prog_add_buzz(&s_prog, 1000);
    shaker_prog_set_repeat(&s_prog, 3);
    TEST_ASSERT_EQUAL_UINT(1000 + SHAKER_GUARD_MS, shaker_prog_span_ms(&s_prog, 0, 0));
    TEST_ASSERT_EQUAL_UINT(1000 + SHAKER_GUARD_MS, shaker_prog_span_ms(&s_prog, 1, 0));
    TEST_ASSERT_EQUAL_UINT(1000, shaker_prog_span_ms(&s_prog, 2, 0));
    TEST_ASSERT_EQUAL_UINT64(3000 + 2 * SHAKER_GUARD_MS, shaker_prog_total_ms(&s_prog));
}

static void test_shaker_schedule_trailing_waits_are_not_played(void)
{
    shaker_prog_clear(&s_prog);
    shaker_prog_add_wait(&s_prog, 500);
    shaker_prog_add_effect(&s_prog, 1);
    shaker_prog_add_wait(&s_prog, 500);
    shaker_prog_add_wait(&s_prog, 500);
    TEST_ASSERT_TRUE(shaker_prog_ends_at(&s_prog, 0, 1));
    TEST_ASSERT_EQUAL_UINT64(500 + 65, shaker_prog_total_ms(&s_prog));

    /* played twice, the waits of the first pass count, the last ones do not */
    shaker_prog_set_repeat(&s_prog, 2);
    TEST_ASSERT_FALSE(shaker_prog_ends_at(&s_prog, 0, 1));
    TEST_ASSERT_EQUAL_UINT64((500 + 65 + 1000) + 500 + 65, shaker_prog_total_ms(&s_prog));

    /* nothing that vibrates: nothing to play */
    shaker_prog_clear(&s_prog);
    shaker_prog_add_wait(&s_prog, 500);
    TEST_ASSERT_EQUAL_UINT64(0, shaker_prog_total_ms(&s_prog));
    TEST_ASSERT_EQUAL_UINT(0, shaker_prog_active_count(&s_prog));
    TEST_ASSERT_FALSE(shaker_prog_ends_at(&s_prog, 0, 0));
}

static void test_shaker_scenarios(void)
{
    static const uint8_t LEVELS[] = { 24, 7, 21, 1, 14 };

    /* every scenario of the table builds with its default and vibrates */
    for (size_t i = 0; i < shaker_scenario_count(); i++)
    {
        const shaker_scenario_t *sc = shaker_scenario_at(i);

        TEST_ASSERT_EQUAL_INT_MESSAGE(SHAKER_OK,
                                      shaker_prog_scenario(&s_prog, sc->name, false, 0),
                                      sc->name);
        TEST_ASSERT_TRUE_MESSAGE(shaker_prog_active_count(&s_prog) > 0, sc->name);
        TEST_ASSERT_TRUE_MESSAGE(strlen(sc->what) > 0, sc->name);
    }

    TEST_ASSERT_NULL(shaker_scenario_at(shaker_scenario_count()));

    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "knock", false, 0));
    TEST_ASSERT_EQUAL_UINT(1, s_prog.count);
    TEST_ASSERT_EQUAL_UINT(1, s_prog.steps[0].effect);

    /* burst: one click per 100 ms */
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "burst", false, 0));
    TEST_ASSERT_EQUAL_UINT(10, s_prog.repeat);
    TEST_ASSERT_EQUAL_UINT64(9 * 100 + 65, shaker_prog_total_ms(&s_prog));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, shaker_prog_scenario(&s_prog, "burst", true, 1));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE,
                          shaker_prog_scenario(&s_prog, "burst", true, 51));

    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "drive", true, 5));
    TEST_ASSERT_EQUAL_UINT(SHAKER_STEP_BUZZ, s_prog.steps[0].kind);
    TEST_ASSERT_EQUAL_UINT64(5000, shaker_prog_total_ms(&s_prog));
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "drive", true, 600));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE,
                          shaker_prog_scenario(&s_prog, "drive", true, 601));

    /* rumble 2: 0.3 s on, 0.2 s off, four times */
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "rumble", true, 2));
    TEST_ASSERT_EQUAL_UINT(4, s_prog.repeat);
    TEST_ASSERT_EQUAL_UINT64(3 * 500 + 300, shaker_prog_total_ms(&s_prog));

    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "levels", false, 0));
    TEST_ASSERT_EQUAL_UINT(9, s_prog.count);

    for (size_t i = 0; i < sizeof(LEVELS); i++)
    {
        TEST_ASSERT_EQUAL_UINT(LEVELS[i], s_prog.steps[2 * i].effect);
    }

    TEST_ASSERT_EQUAL_UINT64(20 + 130 + 65 + 65 + 190 + 4 * 1500, shaker_prog_total_ms(&s_prog));

    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "rampup", false, 0));
    TEST_ASSERT_EQUAL_UINT(83, s_prog.steps[0].effect);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, shaker_prog_scenario(&s_prog, "rampdown", false, 0));
    TEST_ASSERT_EQUAL_UINT(71, s_prog.steps[0].effect);

    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_SCENARIO,
                          shaker_prog_scenario(&s_prog, "earthquake", false, 0));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, shaker_prog_scenario(&s_prog, "knock", true, 3));
}

static void test_shaker_cmd_simple_words(void)
{
    shaker_prog_clear(&s_stored);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse(""));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_NONE, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("   \t "));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_NONE, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("id"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_ID, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("  STATUS \r"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_STATUS, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("?"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_HELP, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("stop"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_STOP, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("id now"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_UNKNOWN_COMMAND, parse("frobnicate"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_UNKNOWN_COMMAND, parse("effects3"));
}

static void test_shaker_cmd_effect(void)
{
    shaker_prog_clear(&s_stored);
    TEST_ASSERT_EQUAL_UINT64(65, play_total("effect 1"));
    TEST_ASSERT_EQUAL_UINT(1, s_req.prog.count);
    TEST_ASSERT_EQUAL_UINT(1, s_req.prog.repeat);
    TEST_ASSERT_EQUAL_UINT(0, s_req.prog.delay_ms);

    TEST_ASSERT_EQUAL_UINT64(765 * 2 + 65, play_total("effect 1 3 700"));
    TEST_ASSERT_EQUAL_UINT(2, s_req.prog.count);
    TEST_ASSERT_EQUAL_UINT(3, s_req.prog.repeat);

    /* the gap's default between repeats */
    TEST_ASSERT_EQUAL_UINT64((65 + SHAKER_REPEAT_GAP_MS) + 65, play_total("effect 1 2"));

    TEST_ASSERT_EQUAL_UINT64(20, play_total("EFFECT 0x18")); /* hex, any case */
    TEST_ASSERT_EQUAL_UINT(24, s_req.prog.steps[0].effect);

    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect one"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect 1 -3"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect 1 3x"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect 1 4294967296")); /* 2^32 */
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect 1 3 700 9"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect 0x"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_EFFECT, parse("effect 2"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_EFFECT, parse("effect 123"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("effect 1 0"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("effect 1 10001"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("effect 1 3 19"));
}

static void test_shaker_cmd_buzz_and_knock(void)
{
    shaker_prog_clear(&s_stored);
    TEST_ASSERT_EQUAL_UINT64(1500, play_total("buzz 1500"));
    TEST_ASSERT_EQUAL_UINT(SHAKER_STEP_BUZZ, s_req.prog.steps[0].kind);
    TEST_ASSERT_EQUAL_UINT(TM6605_EFFECT_LONG_ALERT, s_req.prog.steps[0].effect);
    TEST_ASSERT_EQUAL_UINT64(3 * (300 + 100) + 300, play_total("buzz 300 4"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("buzz 5"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("buzz 600001"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("buzz"));

    TEST_ASSERT_EQUAL_UINT64(65, play_total("knock"));
    TEST_ASSERT_EQUAL_UINT(1, s_req.prog.count);

    /* knock <n>: 700 ms apart by default, above a 500 ms publish gate */
    TEST_ASSERT_EQUAL_UINT64(4 * (65 + SHAKER_KNOCK_GAP_MS) + 65, play_total("knock 5"));
    TEST_ASSERT_EQUAL_UINT(5, shaker_prog_active_count(&s_req.prog));
    TEST_ASSERT_EQUAL_UINT64(2 * (65 + 2000) + 65, play_total("knock 3 2000"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("knock 3 2000 1"));
}

static void test_shaker_cmd_play(void)
{
    shaker_prog_clear(&s_stored);
    TEST_ASSERT_EQUAL_UINT64(3000, play_total("play drive 3"));
    TEST_ASSERT_EQUAL_UINT64(10000, play_total("play drive"));
    TEST_ASSERT_EQUAL_UINT64(65, play_total("play KNOCK"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("play"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("play knock 2"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("play drive five"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("play drive 5 5"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_SCENARIO, parse("play earthquake"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("play burst 51"));
}

static void test_shaker_cmd_prog(void)
{
    shaker_prog_clear(&s_stored);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("prog add effect 1"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_PROG_ADD, s_req.cmd);
    TEST_ASSERT_EQUAL_UINT(SHAKER_STEP_EFFECT, s_req.step.kind);
    TEST_ASSERT_EQUAL_UINT(1, s_req.step.effect);
    TEST_ASSERT_EQUAL_UINT(65, s_req.step.ms);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("prog add b 500"));
    TEST_ASSERT_EQUAL_UINT(SHAKER_STEP_BUZZ, s_req.step.kind);
    TEST_ASSERT_EQUAL_UINT(500, s_req.step.ms);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("prog add wait 250"));
    TEST_ASSERT_EQUAL_UINT(SHAKER_STEP_WAIT, s_req.step.kind);
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("prog add wait 10"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_EFFECT, parse("prog add effect 3"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("prog add effect"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("prog add zap 5"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("prog"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("prog clear now"));
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("prog clear"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_PROG_CLEAR, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("prog show"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_PROG_SHOW, s_req.cmd);

    /* prog run plays the stored list; an empty one, or waits alone, is refused */
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_PROG_EMPTY, parse("prog run"));
    shaker_prog_add_wait(&s_stored, 100);
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_PROG_EMPTY, parse("prog run"));
    shaker_prog_add_effect(&s_stored, 1);
    TEST_ASSERT_EQUAL_UINT64(100 + 65, play_total("prog run"));
    TEST_ASSERT_EQUAL_UINT64(3 * (100 + 65) + 100 + 65, play_total("prog run 4"));
    TEST_ASSERT_EQUAL_UINT(4, s_req.prog.repeat);
    TEST_ASSERT_EQUAL_UINT(1, s_stored.repeat); /* the stored list is not changed */
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("prog run 0"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("prog run 2 2"));
}

static void test_shaker_cmd_after(void)
{
    shaker_prog_clear(&s_stored);
    TEST_ASSERT_EQUAL_UINT64(65, play_total("after 5000 knock"));
    TEST_ASSERT_EQUAL_UINT(5000, s_req.prog.delay_ms);
    TEST_ASSERT_EQUAL_UINT64(2000, play_total("after 86400000 buzz 2000"));
    TEST_ASSERT_EQUAL_UINT(86400000, s_req.prog.delay_ms);
    TEST_ASSERT_EQUAL_UINT64(765 * 2 + 65, play_total("after 250 effect 1 3 700"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("after 86400001 knock"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("after 5000"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("after knock"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("after 5000 status")); /* play only */
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("after 5000 after 5 knock"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_PROG_EMPTY, parse("after 100 prog run"));
    shaker_prog_add_effect(&s_stored, 24);
    TEST_ASSERT_EQUAL_UINT64(20, play_total("after 100 prog run"));
    TEST_ASSERT_EQUAL_UINT(100, s_req.prog.delay_ms);
}

static void test_shaker_cmd_log_echo_raw(void)
{
    char line[SHAKER_LINE_MAX + 8];

    shaker_prog_clear(&s_stored);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("log"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_LOG, s_req.cmd);
    TEST_ASSERT_EQUAL_UINT(0, s_req.arg[0]);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("log 17"));
    TEST_ASSERT_EQUAL_UINT(17, s_req.arg[0]);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("log clear"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_LOG_CLEAR, s_req.cmd);
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("log 1 2"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("log all"));

    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("echo on"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_ECHO, s_req.cmd);
    TEST_ASSERT_EQUAL_UINT(1, s_req.arg[0]);
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("echo off"));
    TEST_ASSERT_EQUAL_UINT(0, s_req.arg[0]);
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("echo"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("echo maybe"));

    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse("raw 0x0C 1"));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_RAW, s_req.cmd);
    TEST_ASSERT_EQUAL_UINT(0x0C, s_req.arg[0]);
    TEST_ASSERT_EQUAL_UINT(1, s_req.arg[1]);
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("raw 256 1"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_OUT_OF_RANGE, parse("raw 4 256"));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("raw 4"));

    /* a line holds SHAKER_LINE_MAX characters and eight words */
    memset(line, ' ', sizeof(line));
    memcpy(line, "id", 2);
    line[SHAKER_LINE_MAX] = '\0';
    TEST_ASSERT_EQUAL_INT(SHAKER_OK, parse(line));
    TEST_ASSERT_EQUAL_INT(SHAKER_CMD_ID, s_req.cmd);
    line[SHAKER_LINE_MAX] = ' ';
    line[SHAKER_LINE_MAX + 1] = '\0';
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_TOO_LONG, parse(line));
    TEST_ASSERT_EQUAL_INT(SHAKER_ERR_BAD_ARGS, parse("effect 1 2 3 4 5 6 7 8"));
}

static void test_shaker_error_words(void)
{
    /* the words are the command line's contract: each its own, none empty */
    for (int a = 0; a < SHAKER_ERR_COUNT_; a++)
    {
        const char *word = shaker_err_word((shaker_err_t)a);

        TEST_ASSERT_NOT_NULL(word);
        TEST_ASSERT_TRUE(strlen(word) > 0);
        TEST_ASSERT_NULL(strchr(word, ' '));

        for (int b = a + 1; b < SHAKER_ERR_COUNT_; b++)
        {
            TEST_ASSERT_TRUE(strcmp(word, shaker_err_word((shaker_err_t)b)) != 0);
        }
    }

    TEST_ASSERT_EQUAL_STRING("busy", shaker_err_word(SHAKER_ERR_BUSY));
    TEST_ASSERT_EQUAL_STRING("bad_effect", shaker_err_word(SHAKER_ERR_BAD_EFFECT));
    TEST_ASSERT_EQUAL_STRING("error", shaker_err_word(SHAKER_ERR_COUNT_));
}

void run_shaker_tests(void)
{
    UnitySetTestFile(__FILE__); /* a failure names this file, not test_main.c */
    RUN_TEST(test_shaker_effect_table);
    RUN_TEST(test_shaker_prog_limits);
    RUN_TEST(test_shaker_prog_full);
    RUN_TEST(test_shaker_schedule_guard_between_two_vibrations);
    RUN_TEST(test_shaker_schedule_wait_needs_no_guard);
    RUN_TEST(test_shaker_schedule_guard_across_passes);
    RUN_TEST(test_shaker_schedule_trailing_waits_are_not_played);
    RUN_TEST(test_shaker_scenarios);
    RUN_TEST(test_shaker_cmd_simple_words);
    RUN_TEST(test_shaker_cmd_effect);
    RUN_TEST(test_shaker_cmd_buzz_and_knock);
    RUN_TEST(test_shaker_cmd_play);
    RUN_TEST(test_shaker_cmd_prog);
    RUN_TEST(test_shaker_cmd_after);
    RUN_TEST(test_shaker_cmd_log_echo_raw);
    RUN_TEST(test_shaker_error_words);
}
