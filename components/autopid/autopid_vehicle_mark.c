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
 * @file autopid_vehicle_mark.c
 * @brief Which car the unit identified since it got its supply (2026-12-10,
 *        GitHub issue #1126): a note in RTC memory, written when first
 *        contact or the detection job identified a car on the bus, kept over
 *        a restart and over a wake from the unit's sleep, gone with the
 *        supply.
 *
 * The store asks it whenever its current car changes, and first contact asks
 * the store once per boot (autopid_vehicle_assumed): a current car the note
 * names is still the car on the plug, so no request of the unit's own goes
 * out to find that out. The unit is fed from the plug: it cannot move to
 * another car without losing its supply. A unit on a bench that is fed over
 * USB and carried from car to car is the exception, and a power cycle (or
 * the detection started by hand) is its answer.
 *
 * The rule (which reset reasons mean "the supply stayed") and the note's own
 * check are pure (autopid_vehicle_core.c, host-tested). Here: the RTC
 * memory and this boot's reset reason.
 *
 * Callers: autopid_init on the main task (ap_veh_mark_boot, through
 * ap_vehicle_load), then whoever holds the store's lock while the current
 * car changes: the poller (first contact), the scan task (the detection
 * job), the web server's task (an edit by hand, which only reads the note).
 * Every call is made under the store's lock. Nothing here touches flash.
 */
#include "autopid_private.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "autopid";

/* the rule's numbers are the IDF's (autopid_vehicle.h keeps them plain for
   the host build): an enum that moves fails the build here, and not as a
   watchdog reset read as a power-on, or the other way round */
_Static_assert(AP_RST_SW == ESP_RST_SW && AP_RST_PANIC == ESP_RST_PANIC &&
               AP_RST_INT_WDT == ESP_RST_INT_WDT &&
               AP_RST_TASK_WDT == ESP_RST_TASK_WDT &&
               AP_RST_WDT == ESP_RST_WDT &&
               AP_RST_DEEPSLEEP == ESP_RST_DEEPSLEEP &&
               AP_RST_CPU_LOCKUP == ESP_RST_CPU_LOCKUP,
               "esp_reset_reason_t moved: ap_veh_power_kept() reads it");

/* RTC slow memory: kept over a restart and a sleep, random after a power-on
   (the note checks itself). The reset reason is asked as well: this memory
   can outlive a supply that was gone for a moment, which is what pulling
   the unit out of one car and pushing it into the next can look like. */
static RTC_NOINIT_ATTR ap_veh_mark_t s_mark;

void ap_veh_mark_boot(void)
{
    uint32_t why = (uint32_t)esp_reset_reason();

    if (ap_veh_power_kept(why))
    {
        return;                 /* the note stands, if it is one */
    }

    ap_veh_mark_set(&s_mark, NULL);
    ESP_LOGD(TAG, "vehicle note: none after this start (reset reason %u): "
                  "first contact looks for the car", (unsigned)why);
}

void ap_veh_mark_identified(const char *key)
{
    if (!ap_veh_mark_names(&s_mark, key))
    {
        ap_veh_mark_set(&s_mark, key);
    }
}

bool ap_veh_mark_is(const char *key)
{
    return ap_veh_mark_names(&s_mark, key);
}
