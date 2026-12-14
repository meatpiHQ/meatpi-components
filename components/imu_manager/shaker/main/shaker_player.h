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
 * @file shaker_player.h
 * @brief Plays one program at a time on its own task and keeps the record
 *        of what was played, with the shaker's own clock.
 *
 * The record is what a bench lines up against a unit's motion events:
 * every effect and every buzz is one segment with the time its play
 * command was acknowledged by the chip (milliseconds since the shaker's
 * start) and its length. A buzz's length is measured (start to stop); an
 * effect's is the datasheet's, the chip cannot be asked.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "shaker_prog.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHAKER_LOG_SEGMENTS 128   /* the record keeps the last this many */

typedef enum
{
    SHAKER_STATE_IDLE = 0,
    SHAKER_STATE_ARMED,        /* in the delay before the first step     */
    SHAKER_STATE_PLAYING,
} shaker_state_t;

typedef struct
{
    shaker_state_t state;
    uint32_t run;              /* the last program started, 1..          */
    uint16_t step;             /* 1 based, 0 before the first step       */
    uint16_t steps;
    uint32_t pass;             /* 1 based                                */
    uint32_t passes;
    uint64_t left_ms;          /* to the end of the last vibration       */
    uint32_t segments;         /* played since the start                 */
    uint32_t stack_free;       /* the player task's, bytes               */
} shaker_player_status_t;

typedef struct
{
    uint32_t seg;              /* 1.. since the start, never reused      */
    uint32_t run;
    uint8_t  kind;             /* SHAKER_STEP_EFFECT or SHAKER_STEP_BUZZ */
    uint8_t  effect;
    uint8_t  ok;               /* 0: the chip refused the play command   */
    uint8_t  measured;         /* 1: `ms` is start to stop, 0: nominal   */
    int64_t  t_ms;             /* when the chip took the play command    */
    uint32_t ms;
} shaker_segment_t;

/** What a started program will do, for the command's reply. */
typedef struct
{
    uint32_t run;
    int64_t  start_ms;         /* the first step's time, shaker clock    */
    uint64_t total_ms;
    uint32_t active;
} shaker_run_info_t;

/** Create the player task. `led_gpio` < 0: no LED. */
esp_err_t shaker_player_init(int led_gpio);

/**
 * Start a program. SHAKER_ERR_BUSY while one is armed or playing,
 * SHAKER_ERR_PROG_EMPTY for one with nothing that vibrates.
 */
shaker_err_t shaker_player_start(const shaker_prog_t *prog, shaker_run_info_t *info);

/** Abort what is armed or playing and stop the chip. True: something ran. */
bool shaker_player_stop(void);

void shaker_player_status(shaker_player_status_t *out);

/** Milliseconds since the shaker's start: the clock of the record. */
int64_t shaker_player_now_ms(void);

/**
 * Copy segments with `seg` >= @p from into @p out, oldest first. Returns
 * how many; @p next is the number to ask from next time.
 */
size_t shaker_player_log_read(uint32_t from, shaker_segment_t *out, size_t max,
                              uint32_t *next);

void shaker_player_log_clear(void);

#ifdef __cplusplus
}
#endif
