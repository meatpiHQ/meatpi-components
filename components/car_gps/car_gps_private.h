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
 * @file car_gps_private.h
 * @brief The pure half of car_gps (car_gps_core.c, host-tested): which
 *        GPS_* name a value has, its range, and the fix the values make.
 *        No RTOS, no IDF beyond types.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "car_gps.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    CAR_GPS_NONE = -1,
    CAR_GPS_LAT = 0,   /* -90..90                                         */
    CAR_GPS_LON,       /* -180..180                                       */
    CAR_GPS_ALT,       /* -1000..20000 m                                  */
    CAR_GPS_SPEED,     /* 0..999 km/h                                     */
    CAR_GPS_HEADING,   /* 0 up to 360 (360 itself is refused)             */
    CAR_GPS_HDOP,      /* 0..100                                          */
    CAR_GPS_KINDS
} car_gps_kind_t;

/** Which GPS_* name @p name is (exact, case as written), CAR_GPS_NONE if
 *  none. */
car_gps_kind_t car_gps_kind(const char *name);

/** Is @p v inside the range of @p kind? (NaN never is.) */
bool car_gps_in_range(car_gps_kind_t kind, double v);

/** What the values said so far: one per component. */
typedef struct
{
    double  val[CAR_GPS_KINDS];
    int64_t at_ms[CAR_GPS_KINDS]; /* 0 = never (LAT/LON: not yet paired) */
    double  lat;                  /* the last position made              */
    double  lon;
    int64_t pos_ms;               /* 0 = never                           */
} car_gps_state_t;

/** One value into @p st at @p now_ms (> 0), counted in @p stats. A
 *  GPS_LAT or GPS_LON makes a position when the other one came within
 *  CAR_GPS_PAIR_MS and neither went into a position yet; an out-of-range
 *  one (or a 0/0 pair) is refused and forgets its partner's wait.
 *  @return true when it made a new position (a new fix). */
bool car_gps_core_value(car_gps_state_t *st, car_gps_stats_t *stats,
                        car_gps_kind_t kind, double v, int64_t now_ms);

/** The fix @p st makes at @p now_ms: valid while the position is within
 *  CAR_GPS_LIVE_MS; each optional field when it is within that too. */
void car_gps_core_fix(const car_gps_state_t *st, int64_t now_ms,
                      car_gps_fix_t *out);

#ifdef __cplusplus
}
#endif
