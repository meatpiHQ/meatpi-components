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
 * @file autopid_park_hs.h
 * @brief The filters of the car's own bus read by WiCAN's CAN controller
 *        (2026-11-24, GitHub issue #1093; opt-in: the `park_hs_filters`
 *        setting, its own switch since 2026-12-04, issue #1109). The native
 *        controller hears the car's bus all the time; a filter of that bus
 *        (`"bus": "obd"` or none) is fed by every frame with its id, and its
 *        chip window is not opened. Nothing is transmitted.
 *
 * Needs the native node up (can_manager `enabled`) on the car's bus. While
 * it is not, or the layer is off, the filters get their chip windows as
 * before. Stripping it = this header, autopid_park_hs.c,
 * autopid_park_hs_core.c, its test, and the hooks that name ap_hs_.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "autopid_private.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- pure (autopid_park_hs_core.c, host-tested) ---------------------------- */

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

/* ---- the controller half (autopid_park_hs.c) -------------------------------- */
#ifndef AUTOPID_HOST_TEST
#include "cJSON.h"

/** The settings (on_apply): `park_hs_filters`. */
void ap_hs_apply_settings(const cJSON *settings);

/** Poller task, every loop: subscribe, follow the tables, unsubscribe when
 *  off; then every frame that came in feeds its filters. @p scratch: the
 *  poller's parameter copy buffer (AP_PARAMS_PER), free at that point. */
void ap_hs_update(ap_param_t *scratch);

/** Does the controller feed this filter right now (its chip window is not
 *  opened)? */
bool ap_hs_takes(const ap_filter_t *f);

/** The tables were replaced (poller task): what was seen and heard per
 *  filter index is forgotten. */
void ap_hs_tables_new(void);

/** Filter @p f (index in cfg->filters) heard since the last call? */
bool ap_hs_heard(int f);

/** GET /api/autopid: `stats.park.hs` into @p stats (making `park` when
 *  the park is off). Nothing when off. */
void ap_hs_status_json(cJSON *stats);
#endif

#ifdef __cplusplus
}
#endif
