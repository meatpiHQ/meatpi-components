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
 * @file car_gps_core.c
 * @brief PURE: the GPS_* values assembled into a fix (car_gps_private.h).
 *        Host-tested.
 */
#include "car_gps_private.h"

#include <string.h>

static const struct
{
    const char *name;
    double      lo;
    double      hi;
    bool        hi_open; /* hi itself is out (a heading of 360) */
} KINDS[CAR_GPS_KINDS] = {
    [CAR_GPS_LAT]     = { "GPS_LAT", -90.0, 90.0, false },
    [CAR_GPS_LON]     = { "GPS_LON", -180.0, 180.0, false },
    [CAR_GPS_ALT]     = { "GPS_ALT", -1000.0, 20000.0, false },
    [CAR_GPS_SPEED]   = { "GPS_SPEED", 0.0, 999.0, false },
    [CAR_GPS_HEADING] = { "GPS_HEADING", 0.0, 360.0, true },
    [CAR_GPS_HDOP]    = { "GPS_HDOP", 0.0, 100.0, false },
};

car_gps_kind_t car_gps_kind(const char *name)
{
    if (name == NULL || strncmp(name, "GPS_", 4) != 0)
    {
        return CAR_GPS_NONE; /* every other value: the cheap test first */
    }

    for (int k = 0; k < CAR_GPS_KINDS; k++)
    {
        if (strcmp(name, KINDS[k].name) == 0)
        {
            return (car_gps_kind_t)k;
        }
    }

    return CAR_GPS_NONE;
}

bool car_gps_in_range(car_gps_kind_t kind, double v)
{
    if (kind < 0 || kind >= CAR_GPS_KINDS || !(v == v)) /* NaN */
    {
        return false;
    }

    return v >= KINDS[kind].lo &&
           (KINDS[kind].hi_open ? v < KINDS[kind].hi : v <= KINDS[kind].hi);
}

bool car_gps_core_value(car_gps_state_t *st, car_gps_stats_t *stats,
                        car_gps_kind_t kind, double v, int64_t now_ms)
{
    if (kind < 0 || kind >= CAR_GPS_KINDS)
    {
        return false;
    }

    stats->values++;

    bool pos = (kind == CAR_GPS_LAT || kind == CAR_GPS_LON);
    car_gps_kind_t other = (kind == CAR_GPS_LAT) ? CAR_GPS_LON : CAR_GPS_LAT;

    if (!car_gps_in_range(kind, v))
    {
        stats->refused++;

        if (pos)
        {
            /* the car flagged this frame: its partner makes no position
               with a value of another frame */
            st->at_ms[CAR_GPS_LAT] = 0;
            st->at_ms[CAR_GPS_LON] = 0;
        }
        else
        {
            st->at_ms[kind] = 0; /* the car says it has none now */
        }

        return false;
    }

    st->val[kind] = v;
    st->at_ms[kind] = now_ms;

    if (!pos)
    {
        return false;
    }

    int64_t then = st->at_ms[other];

    if (then == 0 || now_ms - then > CAR_GPS_PAIR_MS)
    {
        return false; /* the partner is still to come */
    }

    double lat = st->val[CAR_GPS_LAT];
    double lon = st->val[CAR_GPS_LON];

    st->at_ms[CAR_GPS_LAT] = 0; /* each value makes one position */
    st->at_ms[CAR_GPS_LON] = 0;

    if (lat == 0.0 && lon == 0.0)
    {
        /* 0/0 is what a module sends with nothing to say, not a place */
        stats->refused++;
        return false;
    }

    st->lat = lat;
    st->lon = lon;
    st->pos_ms = now_ms;
    stats->positions++;
    return true;
}

static bool fresh(int64_t at_ms, int64_t now_ms)
{
    return at_ms > 0 && now_ms >= at_ms && now_ms - at_ms < CAR_GPS_LIVE_MS;
}

void car_gps_core_fix(const car_gps_state_t *st, int64_t now_ms,
                      car_gps_fix_t *out)
{
    memset(out, 0, sizeof(*out));

    if (!fresh(st->pos_ms, now_ms))
    {
        return;
    }

    out->valid = true;
    out->latitude = st->lat;
    out->longitude = st->lon;
    out->age_ms = (uint32_t)(now_ms - st->pos_ms);

    out->has_altitude = fresh(st->at_ms[CAR_GPS_ALT], now_ms);
    out->altitude_m = out->has_altitude ? st->val[CAR_GPS_ALT] : 0.0;
    out->has_speed = fresh(st->at_ms[CAR_GPS_SPEED], now_ms);
    out->speed_kmph = out->has_speed ? st->val[CAR_GPS_SPEED] : 0.0;
    out->has_heading = fresh(st->at_ms[CAR_GPS_HEADING], now_ms);
    out->heading_deg = out->has_heading ? st->val[CAR_GPS_HEADING] : 0.0;
    out->has_dop = fresh(st->at_ms[CAR_GPS_HDOP], now_ms);
    out->dop = out->has_dop ? st->val[CAR_GPS_HDOP] : 0.0;
}
