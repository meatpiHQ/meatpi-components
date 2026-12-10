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
 * @file usb_acm_gps.h
 * @brief ESPNetLink GPS fix: the dongle's `gps -p -j` JSON parsed into a
 *        flat struct. Pure, no deps → host-testable. The values are
 *        published as first-class autopid parameters (gps_*), so they ride
 *        the same cache / snapshot / value-sink / event path as polled
 *        PIDs and reach everywhere autopid data goes (HA push, data_logger,
 *        dashboard, event rules).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A GPS fix in the dongle's native units (only a LIVE fix is reported:
 *  a stale/cached AGNSS position is never presented as current). */
typedef struct
{
    bool     valid;        /**< A live fix is present (`"valid":true`).     */
    double   latitude;     /**< Decimal degrees, -90..90.                   */
    double   longitude;    /**< Decimal degrees, -180..180.                 */
    double   altitude_m;   /**< Metres above sea level.                     */
    double   speed_kmph;   /**< Ground speed, km/h.                         */
    double   heading_deg;  /**< Course over ground, 0..360.                 */
    int      satellites;   /**< Satellites used in the fix.                 */
    int      accuracy_m;   /**< Horizontal accuracy estimate, m (HDOP×5).   */
    uint32_t age_ms;       /**< Age of the fix (filled by the cache getter).*/
} usb_acm_gps_t;

/**
 * Parse the dongle's `gps -p -j` response. The JSON object may be wrapped
 * in the console echo/prompt: the first `{`…`}` is used. `heading_deg`
 * comes from `course_deg`; `accuracy_m` = round(`hdop`×5).
 *
 * @return true and fills @p out from a LIVE fix when `"valid":true`;
 *         false (and `out` zeroed) otherwise.
 */
bool usb_acm_gps_parse(const char *json, usb_acm_gps_t *out);

/* ---- the order of the GPS sources (usb_acm_gps_order.c, 2026-12-02) --------- */

/** Where a fix comes from. GET /api/gps serves the first source of the
 *  `gps_sources` setting's list that has a live fix; one left out of the
 *  list is never served. */
typedef enum
{
    USB_ACM_GPS_SRC_USB = 0, /**< the USB connector: a receiver (NMEA) or
                                  the ESPNetLink's console poll             */
    USB_ACM_GPS_SRC_LINK,    /**< the ESPNetLink over the network (its
                                  HTTP-polled fix, espnetlink_link)         */
    USB_ACM_GPS_SRC_CAR,     /**< the car's own (car_gps: the GPS_* values
                                  of the AutoPID tables)                    */
    USB_ACM_GPS_SRC_COUNT
} usb_acm_gps_src_t;

/** The default list: today's order, every source. */
#define USB_ACM_GPS_SOURCES_DEFAULT "usb,link,car"

/** The word of @p src ("usb", "link", "car"); "" when out of range. */
const char *usb_acm_gps_src_word(usb_acm_gps_src_t src);

/**
 * Parse the `gps_sources` list: the words "usb", "link" and "car", comma
 * separated, in the order of preference; spaces around a word are allowed.
 * An empty list is valid (no GPS source at all). A word this firmware does
 * not know, a word twice or an empty item ("usb,,car") is refused.
 * @param order  out: the sources in order (USB_ACM_GPS_SRC_COUNT entries)
 * @param n      out: how many
 * @return true when valid; else false and the reason in @p err.
 */
bool usb_acm_gps_order_parse(const char *text, usb_acm_gps_src_t *order,
                             int *n, char *err, int err_len);

/** How the walk asks one source: true and the source's answer in @p out
 *  (its `valid` says whether the fix is live), false when the source has
 *  nothing to say (no getter, or its getter failed). */
typedef bool (*usb_acm_gps_ask_t)(usb_acm_gps_src_t src, usb_acm_gps_t *out,
                                  void *ctx);

/**
 * The walk behind GET /api/gps (2026-12-11; pure, so the host suite runs
 * it): ask the sources of @p order one after the other and take the first
 * live fix. A source that stands behind it is not asked any more, and one
 * left out of the list is never asked.
 * @param order  the sources in order of preference
 * @param n      how many
 * @param out    the fix served; zeroed when no source had a live one
 * @return the source served, USB_ACM_GPS_SRC_COUNT when none.
 */
usb_acm_gps_src_t usb_acm_gps_order_first(const usb_acm_gps_src_t *order, int n,
                                          usb_acm_gps_ask_t ask, void *ctx,
                                          usb_acm_gps_t *out);

#ifdef __cplusplus
}
#endif
