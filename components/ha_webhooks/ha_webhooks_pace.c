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
 * @file ha_webhooks_pace.c
 * @brief PURE: when the next push goes out (2026-12-16, GitHub issue 1042).
 *
 * Until then the poster waited a whole second after every push and compared
 * whole seconds: a push every second arrived every 1 s and the time of the
 * push, every 3 s over https. With a connection that stayed open the period
 * counts in milliseconds from the moment the last push was due, so the time
 * a push takes and the few ms a lap comes late do not add up.
 *
 * Without one (switched off, a server that closes it before the next push, a
 * push that failed or had to open one) it is as it was: the second after each
 * push keeps a device whose every push is a TLS handshake, or an address that
 * does not answer, from doing nothing else.
 */
#include "ha_webhooks_private.h"

uint32_t hw_pace_wait_ms(const hw_pace_t *p, int64_t now_ms)
{
    if (!p->kept)
    {
        return HW_LAP_MS;
    }

    int64_t left = p->base_ms + (int64_t)p->interval_s * 1000 - now_ms;

    if (left < HW_LAP_MIN_MS)
    {
        return HW_LAP_MIN_MS;
    }

    return left < HW_LAP_MS ? (uint32_t)left : HW_LAP_MS;
}

bool hw_pace_due(const hw_pace_t *p, int64_t now_ms)
{
    if (!p->kept)
    {
        return now_ms / 1000 - p->base_ms / 1000 >= (int64_t)p->interval_s;
    }

    return now_ms - p->base_ms >= (int64_t)p->interval_s * 1000;
}

void hw_pace_started(hw_pace_t *p, int64_t now_ms)
{
    int64_t period = (int64_t)p->interval_s * 1000;
    int64_t late = now_ms - (p->base_ms + period);

    /* a little late: the next one counts from when this one was due. Early
       (asked for), or late by half a period or more (the push before it took
       that long): from now, or two would go out on each other's heels */
    p->base_ms = (p->kept && late >= 0 && late * 2 < period)
                     ? p->base_ms + period : now_ms;
}
