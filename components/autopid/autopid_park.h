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
 * @file autopid_park.h
 * @brief The chip parked on a second bus (2026-11-24, GitHub issue #1093,
 *        opt-in: the `park_listen` setting, off by default). While the
 *        voltage pause keeps the chip's rows off the car's bus, the chip
 *        listens on the second bus (`park_bus`: sw, ms or ch) in ONE
 *        continuous `ATMA`, and every frame feeds the filters of that bus.
 *        Without it those filters get monitor windows in turn, which miss
 *        frames sent once per change (a lock, a fob press, a remote start's
 *        steps on a 2012 Volt's single-wire bus).
 *
 * The first layer of #1093. Later layers (filters of the car's own bus from
 * the native CAN controller, rows over native ISO-TP, the chip parked while
 * the car is on) come as settings of their own under `park_listen`.
 *
 * Off = none of this runs: the poller asks ap_park_on() first. Stripping it
 * = this header, autopid_park.c, autopid_park_core.c, its test, and the
 * hooks that name ap_park_ (poller, settings, the stats route).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "autopid_private.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- pure (autopid_park_core.c, host-tested) ------------------------------- */

/** Everything the poller knows that decides whether the chip may park. */
typedef struct
{
    bool on;            /* the park_listen setting                          */
    bool enabled;       /* Automate on                                      */
    bool paused_voltage;/* the voltage pause: the chip's rows are off       */
    bool pause_all;     /* pause_mode "all": nothing listens in the pause   */
    bool quiet;         /* no row for the chip on the car's bus (its
                           groups switched off: ap_park_quiet)              */
    bool busy;          /* a scan or test, a diagnostic tool, a chip update:
                           the chip is somebody else's                      */
    bool client;        /* an app on a bridge drives the chip: its bytes are
                           on the wire, ours must not follow them           */
    bool sleeping;      /* the device is going to sleep                     */
    bool waiters;       /* a task waits for the chip's claim                */
    bool backoff;       /* gave way to somebody a moment ago                */
    uint16_t key;       /* where (ap_park_bus_key): 0 = no filter to feed   */
} ap_park_in_t;

/** May the chip park now? */
bool ap_park_may(const ap_park_in_t *in);

/** Where the chip parks for @p bus (ap_row_bus_t, not AP_BUS_OBD): the
 *  AP_BUS_KEY of the first enabled filter of that bus, which carries its
 *  rate and its id's width. 0 = no such filter (nothing to feed, no park).
 *  Filters of the same bus at another rate or width are not fed while the
 *  chip is parked; they get their windows when it is not. */
uint16_t ap_park_bus_key(const ap_config_t *cfg, const ap_sched_t *st,
                         uint8_t bus);

/** The next enabled filter at index @p from or later (0-based in
 *  cfg->filters) whose bus key is @p key and whose id @p line carries (one
 *  monitor line, ap_filter_frame's shapes); its data bytes in @p payload.
 *  @return the filter index, -1 = none. */
int ap_park_match(const ap_config_t *cfg, const ap_sched_t *st, uint16_t key,
                  const char *line, size_t len, int from, uint8_t *payload,
                  size_t payload_max, size_t *out_len);

/** Monitor lines out of the chip's bytes in any chunking. */
typedef struct
{
    char   line[160];
    size_t n;
    bool   overflow;
    bool   ready;   /* line holds a whole line until the next feed */
} ap_park_lines_t;

void ap_park_lines_init(ap_park_lines_t *st);

/** Feed bytes; true when a line ended (it is in st->line, st->n long, and
 *  @p consumed bytes were used: feed the rest again). A '>' outside a line
 *  sets @p prompt: the chip's monitor ended. On false the whole input was
 *  used. */
bool ap_park_lines_feed(ap_park_lines_t *st, const uint8_t *bytes,
                        size_t len, size_t *consumed, bool *prompt);

/** A filter's frame is evaluated when its bytes changed, or when
 *  @p period_ms (0 = 1 s) passed since the last time: a bus that repeats a
 *  frame four times a second does not publish it four times a second. */
typedef struct
{
    uint32_t sum;
    int64_t  at_us;
    bool     seen;
} ap_park_seen_t;

bool ap_park_due(ap_park_seen_t *seen, const uint8_t *data, size_t len,
                 uint32_t period_ms, int64_t now_us);

/** End the park for an app now (2026-11-25, after GitHub issue #1078)?
 *  True when the poller holds the chip's turn (@p turn) and an app wrote
 *  inside its hold (@p idle_ms from the transport's client clock, which
 *  @p has_clock says exists; 0 while the app's monitor runs): its bytes wait
 *  for the turn, so the park ends and goes home before they go out. */
bool ap_park_app_waits(bool turn, bool has_clock, uint32_t idle_ms);

/* ---- the chip half (autopid_park.c) ----------------------------------------- */
#ifndef AUTOPID_HOST_TEST
#include "cJSON.h"

/** The settings (on_apply): `park_listen`, `park_bus`. */
void ap_park_apply_settings(const cJSON *settings);

/** The park_listen setting. */
bool ap_park_on(void);

/** Poller task, every loop: start the park when @p may (the rest of
 *  ap_park_in_t is read here) and it is not running, end it when not.
 *  @return true when the chip is parked after the call. */
bool ap_park_update(ap_park_in_t *in);

/** Poller task, in place of its idle wait while parked: listen for up to
 *  @p ticks, back early when the task is notified (a job wants the chip).
 *  @p scratch: the poller's parameter copy buffer (AP_PARAMS_PER entries),
 *  free while it waits. @p turn: the task holds the chip's turn
 *  (ap_transport_t.turn_begin), so an app's bytes wait in the driver. Then
 *  an app that writes ends the park here (2026-11-25, after GitHub issue
 *  #1078): the monitor stopped, `ATCAF1`, the chip home on the car's bus,
 *  and its first command reaches the prompt once the turn is given back.
 *  Without the turn an app's byte stops the monitor itself and is lost.
 *  @return false = the park ended (that app) or the monitor ended (an app
 *  without the turn, the chip): the next ap_park_update() ends the park. */
bool ap_park_listen(uint32_t ticks, ap_param_t *scratch, bool turn);

/** Poller task, every loop (autopid_park_poller.c, 2026-12-02): @p in
 *  carries the poller's own pauses (client, paused_voltage, quiet, busy);
 *  the rest of it is read here. A baseline the chip owes (@p base_owed) is
 *  put back with @p base_back before it may park. @p bus_out is set when a
 *  park ends with the chip on that bus. Nothing while the setting is off
 *  and the chip is not parked. @return true when parked after the call. */
bool ap_park_step(ap_park_in_t *in, bool was_parked, bool base_owed,
                  void (*base_back)(bool now), bool *bus_out);

/** Poller task, every loop (autopid_park_poller.c): no row the chip asks on
 *  the car's bus (or through it on another) may run now: the chip is
 *  quiet, and may park. A filter of another bus only listens (the park
 *  feeds it); one of the car's bus that the CAN controller feeds needs no
 *  chip. @p groups_off: some such row waits because its group is switched
 *  off (an automation, or at start). Takes the core lock. */
bool ap_park_quiet(bool *groups_off);

/** Poller task, its idle wait of @p ticks. Not @p parked: the chip's turn
 *  given back (@p turn), then the wait. @p parked: the turn kept, taken when
 *  it is free (2026-11-25, #1078), and ap_park_listen() for @p ticks. */
void ap_park_idle(bool parked, uint32_t ticks, ap_param_t *scratch,
                  bool *turn);

/** What a job's listen heard (2026-11-28, can.send's `listen_ms`). */
typedef struct
{
    uint32_t    lines;      /* monitor lines read                           */
    uint32_t    fed;        /* lines that carried a filter's id             */
    uint32_t    published;  /* parameters published from them               */
    const char *why;        /* NULL = it listened; else why it did not      */
} ap_park_heard_t;

/** A chip job's listen (can.send's `listen_ms`): with the job held, the
 *  chip monitors @p bus (ms, sw or ch) for @p ms in one ATMA, as the park
 *  does, and every line feeds the filters of that bus; then the monitor
 *  stops and the job goes on. A command whose answer is a broadcast sent
 *  once (a lock's state) is heard: the park only comes back after the job.
 *  Not the poller's task: the job's caller. @return false = it did not
 *  listen (@p out->why: no enabled filter on that bus, the chip). */
bool ap_park_job_listen(uint8_t bus, uint32_t ms, ap_park_heard_t *out);

/** Parked right now? */
bool ap_park_active(void);

/** A park that did not start may have left the chip on its bus (2026-12-02):
 *  true once after such a start (then the poller owes the way home). */
bool ap_park_left_bus(void);

/** The tables were replaced (poller task): what was seen per filter index
 *  is forgotten. The park itself goes on unless where it parks moved; a
 *  frame is matched against the tables of the moment. */
void ap_park_tables_new(void);

/** GET /api/autopid: `stats.park`. Nothing when the setting is off. */
void ap_park_status_json(cJSON *stats);
#endif

#ifdef __cplusplus
}
#endif
