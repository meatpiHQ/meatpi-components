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
 * @file usb_acm_cli_events.c
 * @brief Status providers (2026-12-15; event_manager_register_status):
 *        "usb_gps" ("USB GPS receiver connected": a device is bound and it
 *        streams NMEA) and "gps_fix" ("GPS position available": any GPS
 *        source has a live fix, in the order of the `gps_sources` setting,
 *        as GET /api/gps serves it). Both are cache reads: no USB, no
 *        blocking. The edges come from the places that change them: attach,
 *        detach, the first NMEA sentence, and the fix cache's one writer.
 *        A fix of the link or the car (the other sources) that comes or
 *        goes does not pass through here: the value is right whenever it
 *        is read, the event follows with the next USB change. Publishing
 *        never blocks.
 */
#include <string.h>

#include "event_manager.h"

#include "usb_acm_cli.h"
#include "usb_acm_cli_private.h"

static volatile uint8_t s_gps_edge;
static volatile uint8_t s_fix_edge;

static bool read_usb_gps(void)
{
    return usb_acm_cli_connected() && strcmp(usb_acm_cli_mode(), "nmea") == 0;
}

static bool read_gps_fix(void)
{
    usb_acm_gps_t fix;

    return usb_acm_cli_gps_get(&fix) == ESP_OK && fix.valid;
}

void usb_acm_cli_events_register(void)
{
    (void)event_manager_register_status(
        "usb_gps", "USB GPS receiver connected", read_usb_gps);
    (void)event_manager_register_status(
        "gps_fix", "GPS position available", read_gps_fix);
}

void usb_acm_cli_events_changed(void)
{
    if (event_manager_status_edge(&s_gps_edge, read_usb_gps()))
    {
        event_manager_status_changed("usb_gps");
    }
    if (event_manager_status_edge(&s_fix_edge, read_gps_fix()))
    {
        event_manager_status_changed("gps_fix");
    }
}
