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
 * @file autopid_gate.h
 * @brief A group that polls only while the car says so (2026-11-26, GitHub
 *        issue #1048). A group's optional `when` names values of the
 *        tables (a polled PID's, a filter's, from any bus) and a test on
 *        each: the group's rows run while the test holds, and `hold_s`
 *        after it stops holding. A value older than `fresh_s` holds
 *        nothing. Until a test first holds, the group is shut: a gate
 *        opens on news, never on silence.
 *
 * Why: the voltage pause reads the 12 V, and a car that charges its 12 V
 * while parked (an EV topping up from its pack, a car on a charger) keeps
 * it high, so polling never stops and keeps the car's modules awake. A
 * value the car itself sends (its power mode, a charge state, the engine
 * speed a slow group reads) says when the car is in use.
 *
 * A group without `when` is as before. While no row of the car's bus may
 * run, a closed gate's or otherwise, the chip parks on its second bus
 * (autopid_park.h, under `park_listen`) and sends nothing.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AP_MAX_GATES   8   /* groups with a `when` in one set of tables       */
#define AP_GATE_CONDS  4   /* tests per list (`any`, `all`)                   */
#define AP_GATE_MAX_S  86400 /* hold_s, fresh_s: a day at most                */

typedef enum
{
    AP_GATE_EQ = 0,
    AP_GATE_NE,
    AP_GATE_GT,
    AP_GATE_GE,
    AP_GATE_LT,
    AP_GATE_LE,
} ap_gate_op_t;

/** One test: the value of parameter @p param (its pool index, the cache's
 *  slot) against @p val. */
typedef struct
{
    double   val;
    uint16_t param;
    uint8_t  op;        /* ap_gate_op_t */
} ap_gate_cond_t;

/** A group's `when`: any of `any` (none = no say) and all of `all`. */
typedef struct
{
    ap_gate_cond_t any[AP_GATE_CONDS];
    ap_gate_cond_t all[AP_GATE_CONDS];
    uint8_t  n_any;
    uint8_t  n_all;
    uint32_t hold_ms;   /* open this long after the tests stop holding      */
    uint32_t fresh_ms;  /* a value older than this holds nothing, 0 = any   */
} ap_gate_t;

/** A gate at run time (the scheduler's, reset with the tables: shut). */
typedef struct
{
    bool    open;
    int64_t held_us;    /* the tests held last at                           */
    int64_t since_us;   /* the last change, 0 = none since the tables       */
} ap_gate_run_t;

/** A value as the cache has it: false = none. */
typedef bool (*ap_gate_value_fn)(uint16_t param, double *value,
                                 int64_t *ts_us);

/** A parameter's pool index by name, -1 = none (the config parser's). */
typedef int (*ap_gate_find_fn)(const void *ctx, const char *name);

/* ---- pure (autopid_gate_core.c, host-tested) ------------------------------- */

/** A group's `when` object into @p out. @p find names the parameters.
 *  ESP_ERR_INVALID_ARG with the reason in @p err. */
esp_err_t ap_gate_parse(const cJSON *when, ap_gate_find_fn find,
                        const void *ctx, ap_gate_t *out, char *err,
                        size_t err_len);

/** Do the tests hold at @p now_us? */
bool ap_gate_holds(const ap_gate_t *g, ap_gate_value_fn get, int64_t now_us);

/** One step: open on @p holds, shut @p hold_ms after it last held.
 *  @return true when the gate changed. */
bool ap_gate_step(const ap_gate_t *g, ap_gate_run_t *run, bool holds,
                  int64_t now_us);

/* ---- the poller's half (autopid_gate.c) ------------------------------------ */
#ifndef AUTOPID_HOST_TEST
/** Poller task, every loop: every gate stepped (under the core's lock).
 *  @p quiet: no row of the car's bus may run now (a closed gate, groups
 *  off), so the chip may park. @return true when a gate is shut: nothing
 *  stands in for its rows on the car's bus (no first-contact probe). */
bool ap_gate_poll(bool *quiet);

/** GET /api/autopid, a group's `gate` (caller holds the core's lock). */
void ap_gate_json(cJSON *group, int g);
#endif

#ifdef __cplusplus
}
#endif
