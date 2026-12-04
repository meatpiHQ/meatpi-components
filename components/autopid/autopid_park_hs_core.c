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
 * @file autopid_park_hs_core.c
 * @brief PURE: which filters WiCAN's CAN controller feeds, the one
 *        subscription per id width, and the filter a frame feeds
 *        (autopid_park_hs.h). Host-tested.
 */
#include "autopid_park_hs.h"

#include "autopid_bus.h"

bool ap_hs_filter(const ap_config_t *cfg, const ap_sched_t *st, int f)
{
    const ap_filter_t *flt = &cfg->filters[f];

    return flt->bus == AP_BUS_OBD && flt->enabled &&
           ap_sched_entry_enabled(st, cfg, cfg->n_pids + f);
}

bool ap_hs_mask(const ap_config_t *cfg, const ap_sched_t *st, bool ext,
                uint32_t *filter, uint32_t *mask)
{
    uint32_t width = ext ? 0x1FFFFFFFu : 0x7FFu;
    uint32_t first = 0, same = width;
    bool any = false;

    for (int f = 0; f < cfg->n_filters; f++)
    {
        const ap_filter_t *flt = &cfg->filters[f];

        if (flt->is_extended != ext || !ap_hs_filter(cfg, st, f))
        {
            continue;
        }

        if (!any)
        {
            first = flt->frame_id & width;
            any = true;
        }

        same &= ~(first ^ (flt->frame_id & width)); /* bits that agree */
    }

    *mask = same;
    *filter = first & same;
    return any;
}

int ap_hs_match(const ap_config_t *cfg, const ap_sched_t *st, uint32_t id,
                bool ext, int from)
{
    for (int f = (from < 0) ? 0 : from; f < cfg->n_filters; f++)
    {
        const ap_filter_t *flt = &cfg->filters[f];

        if (flt->frame_id == id && flt->is_extended == ext &&
            ap_hs_filter(cfg, st, f))
        {
            return f;
        }
    }

    return -1;
}
