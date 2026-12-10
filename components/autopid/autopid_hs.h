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
 * @file autopid_hs.h
 * @brief The CAN filters of the car's own bus read by WiCAN's CAN interface
 *        (2026-12-11; opt-in: the `filters_via_can` setting, off by
 *        default). "hs" = the car's own bus, the high-speed pair on pins 6
 *        and 14 that the CAN interface sits on. The interface hears that bus
 *        all the time; a filter of that bus (`"bus": "obd"` or none) is fed
 *        by every frame with its id, and its window on the OBD chip is not
 *        opened. Nothing is transmitted. A message a car sends once (a
 *        gateway's wake frame, GitHub issue #1109) is not missed between two
 *        windows.
 *
 * After pull request 21 of overkillthemighty (meatpi-components), which
 * brought it as one layer of a larger series; taken on its own here.
 *
 * Needs the CAN interface up (can_manager `enabled`) at the car's bit rate.
 * While it is not, or the setting is off, the filters get their chip
 * windows as before. Stripping it = this header, autopid_hs.c,
 * autopid_hs_core.c, its test, and the hooks that name ap_hs_.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "autopid_private.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- pure (autopid_hs_core.c, host-tested) --------------------------------- */

/** Is filter @p f one the native controller feeds: on the car's own bus,
 *  enabled (entry, group and type gates)? */
bool ap_hs_filter(const ap_config_t *cfg, const ap_sched_t *st, int f);

/** One subscription for the ids of one width (@p ext): the bits all those
 *  filters' ids share (@p mask) and their value (@p filter), so the
 *  controller hands over as few other frames as it can. @return false = no
 *  such filter. */
bool ap_hs_mask(const ap_config_t *cfg, const ap_sched_t *st, bool ext,
                uint32_t *filter, uint32_t *mask);

/** The next such filter at index @p from or later whose id and width are
 *  the frame's. @return the filter index, -1 = none. */
int ap_hs_match(const ap_config_t *cfg, const ap_sched_t *st, uint32_t id,
                bool ext, int from);

/** A filter's frame is evaluated when its bytes changed, or when
 *  @p period_ms (0 = 1 s) passed since the last time: a bus that repeats a
 *  frame four times a second does not publish it four times a second. */
typedef struct
{
    uint32_t sum;
    int64_t  at_us;
    bool     seen;
} ap_hs_seen_t;

bool ap_hs_due(ap_hs_seen_t *seen, const uint8_t *data, size_t len,
               uint32_t period_ms, int64_t now_us);

/* ---- the controller half (autopid_hs.c) ------------------------------------- */
#ifndef AUTOPID_HOST_TEST
#include "cJSON.h"

/** The settings (on_apply): `filters_via_can`. */
void ap_hs_apply_settings(const cJSON *settings);

/** Poller task, every loop: subscribe, follow the tables, unsubscribe when
 *  off; then every frame that came in feeds its filters. @p scratch: the
 *  poller's parameter copy buffer (AP_PARAMS_PER), free at that point.
 *  @p paused_voltage: the voltage pause is on (with `pause_mode` "all"
 *  nothing is read). Nothing either with Automate off or asleep. */
void ap_hs_update(ap_param_t *scratch, bool paused_voltage);

/** Does the controller feed this filter right now (its chip window is not
 *  opened)? */
bool ap_hs_takes(const ap_filter_t *f);

/** The tables were replaced (poller task): what was seen and heard per
 *  filter index is forgotten. */
void ap_hs_tables_new(void);

/** Filter @p f (index in cfg->filters) heard since the last call? */
bool ap_hs_heard(int f);

/** GET /api/autopid: `stats.filters_via_can` into @p stats. Nothing when
 *  the setting is off. */
void ap_hs_status_json(cJSON *stats);
#endif

#ifdef __cplusplus
}
#endif
