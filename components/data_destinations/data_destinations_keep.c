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
 * @file data_destinations_keep.c
 * @brief PURE: the rules of a row whose connection stays open between two
 *        sends (`keep_open`, 2026-12-16): which rows get one, and when such
 *        a row is due. Host tested; the connections themselves are
 *        data_destinations_conn.c.
 */
#include "data_destinations_private.h"

static bool wants_keep(const dd_dest_t *d)
{
    return d->enabled && d->keep_open &&
           (d->type == DD_TYPE_HTTP || d->type == DD_TYPE_HTTPS) &&
           d->period_s <= DD_KEEP_PERIOD_MAX_S;
}

int dd_keep_slot(const dd_config_t *cfg, size_t i)
{
    int slot = 0;

    if (cfg == NULL || i >= cfg->n || !wants_keep(&cfg->dest[i]))
    {
        return -1;
    }

    for (size_t k = 0; k < i; k++)
    {
        slot += wants_keep(&cfg->dest[k]) ? 1 : 0;
    }

    return slot < DD_KEEP_MAX ? slot : -1;
}

int64_t dd_keep_from(const dd_state_t *st, uint32_t period_s, int64_t now_us)
{
    int64_t late = now_us - st->next_due_us;

    /* late by half a period or more (the sends before it took that long):
       from now, or two would go out on each other's heels */
    return (st->next_due_us != 0 && late >= 0 &&
            late * 2 < (int64_t)period_s * 1000000)
               ? st->next_due_us : now_us;
}

uint32_t dd_keep_lap_ms(int64_t due_us, int64_t now_us)
{
    int64_t left = (due_us - now_us) / 1000;

    if (left < DD_LAP_MIN_MS)
    {
        return DD_LAP_MIN_MS;
    }

    return left < DD_LAP_MS ? (uint32_t)left : DD_LAP_MS;
}
