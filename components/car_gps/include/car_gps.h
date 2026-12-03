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
 * @file car_gps.h
 * @brief The car's own GPS as a fix source (2026-11-26; from parameters
 *        2026-12-02): any car whose AutoPID table has parameters named
 *        GPS_LAT and GPS_LON (a vehicle profile's, or the user's own) is
 *        a position source. The table decodes, in its own expressions,
 *        whatever carries the car's position: a frame a telematics module
 *        broadcasts (a filter, on any bus) or a PID a module answers. This
 *        component only assembles those values into a fix: no per-make
 *        decoder, no setting.
 *
 * Names (case as written), each optional but the first two:
 *   GPS_LAT, GPS_LON   degrees: the position (both needed, within
 *                      CAR_GPS_PAIR_MS of each other: one fix)
 *   GPS_ALT            metres above sea level
 *   GPS_SPEED          km/h, the ground speed the GPS computed
 *   GPS_HEADING        degrees, 0 up to 360
 *   GPS_HDOP           dilution of precision
 * A value outside its range is refused (car_gps_private.h): a table marks
 * a reading the car flagged invalid by pushing it out of range.
 *
 * main hands AutoPID's values in (car_gps_value(), from AutoPID's value
 * sink), publishes each fix as the gps_* AutoPID values and serves it
 * behind GET /api/gps (and so HA's device_tracker) when no USB receiver
 * or ESPNetLink dongle has one.
 *
 * Positions are never logged, at any level.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** A position older than this is no live fix (a filter's frames come in
 *  AutoPID's time slices while the car drives, seconds apart; a USB
 *  receiver's limit is 20 s) */
#define CAR_GPS_LIVE_MS 60000

/** GPS_LAT and GPS_LON make one position only when they came within this
 *  of each other: one frame's two values come together, two polled PIDs
 *  one after the other; a frame of a module that sends once a second
 *  never pairs with the next one's (AutoPID drops a flagged value before
 *  it comes here, so its partner waits alone) */
#define CAR_GPS_PAIR_MS 500

/** A fix from the car. The optional fields come with a `has_` flag each,
 *  set when that value came within CAR_GPS_LIVE_MS. */
typedef struct
{
    bool     valid;          /**< A live fix (position within the limit)  */
    double   latitude;       /**< Degrees, -90..90                        */
    double   longitude;      /**< Degrees, -180..180                      */
    bool     has_altitude;
    double   altitude_m;     /**< Metres above sea level                  */
    bool     has_speed;
    double   speed_kmph;     /**< Ground speed the GPS computed, km/h     */
    bool     has_heading;
    double   heading_deg;    /**< 0 up to 360                             */
    bool     has_dop;
    double   dop;            /**< Dilution of precision                   */
    uint32_t age_ms;         /**< Age of the position                     */
} car_gps_fix_t;

/** Counters since boot. */
typedef struct
{
    uint32_t values;         /**< GPS_* values handed in                  */
    uint32_t positions;      /**< positions made (each one a new fix)     */
    uint32_t refused;        /**< values out of range, 0/0 positions      */
} car_gps_stats_t;

/** The log descriptor. No settings, no task, no allocation. */
esp_err_t car_gps_init(void);
/** Values are taken from here on. */
esp_err_t car_gps_start(void);
/** Values are ignored from here on; the last fix ages out. */
esp_err_t car_gps_stop(void);

/**
 * One AutoPID value. Anything not named GPS_* is ignored at once, so it
 * may be handed every value (the signature is AutoPID's value sink).
 * Called from AutoPID's tasks: never blocks, never logs a position.
 */
void car_gps_value(const char *name, const char *unit, double value,
                   bool changed);

/** The fix now (cache read). @p out->valid false = none live.
 *  ESP_ERR_NOT_FOUND without a live fix, ESP_ERR_INVALID_ARG on NULL. */
esp_err_t car_gps_get(car_gps_fix_t *out);

/** Called after each new position, in car_gps_value()'s context, with the
 *  whole fix: must not block or touch storage. ONE sink; NULL unregisters. */
typedef void (*car_gps_sink_t)(const car_gps_fix_t *fix);
void car_gps_set_sink(car_gps_sink_t sink);

void car_gps_get_stats(car_gps_stats_t *out);

#ifdef __cplusplus
}
#endif
