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
 * @file led_manager_status_core.h
 * @brief The LED's status table (2026-12-15), the pure part: an ordered list
 *        of rows {name, when, colour, mode}; the first row whose `when` holds
 *        is shown at the STATUS priority. No RTOS, no I2C: the `when` judge
 *        comes in as a function (event_manager_eval_when on the device, a
 *        stub in the host tests).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

#include "led_manager.h"

#define LM_STATUS_ROWS_MAX 8
#define LM_STATUS_NAME_MAX 24   /* characters, without the NUL */
#define LM_STATUS_ERR_LEN  96

/** Judge a rule-style `when` array: ESP_OK with *out = all hold, or
 *  ESP_ERR_INVALID_ARG with @p err (event_manager_eval_when's contract). */
typedef esp_err_t (*lm_when_fn)(const cJSON *when, bool *out, char *err,
                                size_t err_len);

typedef struct
{
    char                name[LM_STATUS_NAME_MAX + 1];
    led_manager_state_t st;
    cJSON              *when;                     /* owned copy */
    char                error[LM_STATUS_ERR_LEN]; /* "" = parses fine */
} lm_status_row_t;

typedef struct
{
    lm_status_row_t row[LM_STATUS_ROWS_MAX];
    int             n;
} lm_status_table_t;

/** What the LED shows from this table now: the row (-1 = none) and the
 *  state it was set to, so a second look at the same row does nothing. */
typedef struct
{
    int                 row;
    led_manager_state_t st;
    bool                set;   /* the STATUS priority is occupied by us */
} lm_status_shown_t;

typedef enum
{
    LM_STATUS_KEEP = 0,
    LM_STATUS_SET,
    LM_STATUS_CLEAR,
} lm_status_act_t;

/** "off|solid|blink_slow|blink_fast|breathe" <-> mode. */
bool lm_status_mode_parse(const char *name, led_manager_mode_t *out);
const char *lm_status_mode_name(led_manager_mode_t mode);

/** Check the `status` setting (an array of rows). On refusal: ESP_ERR_
 *  INVALID_ARG and @p err names the row and the problem, e.g.
 *  "status row 2 (Wi-Fi, no VPN): r must be 0..255". */
esp_err_t lm_status_validate(const cJSON *rows, lm_when_fn judge, char *err,
                             size_t err_len);

/** Replace the table with a (validated) setting; the `when` arrays are
 *  copied. Rows past the 8th are ignored. */
esp_err_t lm_status_load(lm_status_table_t *t, const cJSON *rows);
void lm_status_free(lm_status_table_t *t);

/** Row index of the first row that holds, or -1. A row whose `when` does not
 *  parse is skipped and its error is kept in the row (cleared when it
 *  parses). */
int lm_status_pick(lm_status_table_t *t, lm_when_fn judge);

/** What to do at the arbiter now that row @p pick is chosen: KEEP when the
 *  row and its colour/mode are as shown, SET (with @p out) for a new one,
 *  CLEAR when nothing matches and a row was shown. @p shown is updated. */
lm_status_act_t lm_status_decide(lm_status_shown_t *shown,
                                 const lm_status_table_t *t, int pick,
                                 led_manager_state_t *out);

#define LM_TRY_SECONDS_MAX 10
#define LM_TRY_SECONDS_DEFAULT 5

/** POST /api/led/try body {r,g,b[,mode][,seconds]}: the colour to show and for
 *  how long (default 5 s, 1..10). ESP_ERR_INVALID_ARG with @p err (a sentence
 *  that names the field and the range) when it is not usable. */
esp_err_t lm_try_parse(const cJSON *in, led_manager_state_t *st, int *seconds,
                       char *err, size_t err_len);
