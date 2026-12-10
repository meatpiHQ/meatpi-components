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
 * @file autopid_contact_j1939.c
 * @brief First contact with a J1939 network: the listener's word. Moved out
 *        of autopid_contact.c on 2026-12-10 (the 700-line rule): the same
 *        looks and rules, and what the store decided is handed back to
 *        the caller. Poller-task context.
 *
 * A J1939 network (phase 5) is heard, not asked: once the chip's probe found
 * nobody, the listener's sources and VIN are the sighting. A stored J1939
 * vehicle gives the listener a ten second head start, so a truck's boot sends
 * no OBD request at all; the VIN broadcast gets the same time before an
 * identity without it, and one heard later is still adopted. What the store
 * decides goes back to autopid_contact.c, which keeps the boot's state.
 *
 * A boot that takes the stored car as given (GitHub issue #1126: the unit
 * identified it and has kept its supply since) does not come here for an
 * identity. Its one case for the listener is a J1939 vehicle stored without
 * its VIN, which a detection with the listener off leaves behind: the same
 * watch runs for it (ap_contact_j1939_assumed), so a VIN the network sends
 * arrives once the listener is switched on and not at the next power-on
 * only. That watch listens and asks nobody, also when the J1939 mode is
 * `active` (ap_j1939_identify_heard; the look the detection uses asks for a
 * VIN nobody broadcast, and this boot sends nothing of its own). A VIN that
 * comes on request only is learned at the next power-on or by the detection
 * started by hand.
 *
 * Never touches flash: the store hands every write to its worker.
 */
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "autopid_private.h"

static const char *TAG = "autopid";

#define AP_J1939_LOOK_US   (1LL * 1000 * 1000)  /* the store is asked this often */
#define AP_J1939_VIN_WATCH_US (120LL * 1000 * 1000) /* after an identity
                                                   without VIN: a VIN heard
                                                   this much later is still
                                                   adopted                     */

static int64_t s_last_us;              /* the last look                    */
static int64_t s_vin_watch_until_us;   /* 0 = no watch                     */
static bool    s_vin_watch_asks;       /* the watch may ask for the VIN (a
                                          boot that looked for the car);
                                          false = it listens only          */

ap_veh_result_t ap_contact_j1939(int64_t first_idle_us, bool *done)
{
    static ap_veh_seen_t seen EXT_RAM_BSS_ATTR; /* poller-task only      */
    int64_t now = esp_timer_get_time();

    *done = false;

    if (now - s_last_us < AP_J1939_LOOK_US)
    {
        return AP_VEH_RES_NONE;
    }

    s_last_us = now;
    memset(&seen, 0, sizeof(seen));

    if (!ap_j1939_identify(&seen, NULL, NULL))
    {
        return AP_VEH_RES_NONE;
    }

    if (seen.vin[0] == '\0' && now - first_idle_us < AP_J1939_SETTLE_US)
    {
        /* the groups come at once, the VIN a few seconds later (a BAM,
           sent on request or at start-up): a VIN keys the car for good,
           the fingerprint only by its controllers. Worth the wait. */
        return AP_VEH_RES_NONE;
    }

    seen.dialect = AP_DIALECT_J1939; /* the store keeps a chip dialect it
                                        already knows for this car */

    ESP_LOGI(TAG, "vehicle identity (J1939 network): vin %s, %u sources",
             seen.vin[0] ? seen.vin : "(none)", (unsigned)seen.n_ecus);

    /* an identity without VIN: a VIN heard later is adopted by the store
       (an entry learned without its VIN is matched by its fingerprint) */
    s_vin_watch_until_us = (seen.vin[0] == '\0') ? now + AP_J1939_VIN_WATCH_US
                                                 : 0;
    s_vin_watch_asks = true; /* this boot looks for the car: as the look above */

    ap_veh_result_t res = autopid_vehicle_seen(&seen);

    switch (res)
    {
        case AP_VEH_RES_NONE:
            s_vin_watch_until_us = 0;
            break;

        case AP_VEH_RES_SAME:
        case AP_VEH_RES_SWITCHED:
            *done = true;
            break;

        case AP_VEH_RES_NEW:
            /* the detection job stores it (its chip walk finds nothing on
               a J1939-only truck, its network step the rows) */
            ap_std_scan_hint('\0', AP_DIALECT_J1939);
            *done = (autopid_std_scan_start() == ESP_OK);
            break;
    }

    return res;
}

void ap_contact_j1939_assumed(void)
{
    if (!autopid_vehicle_j1939_vin_owed())
    {
        return;
    }

    s_vin_watch_until_us = esp_timer_get_time() + AP_J1939_VIN_WATCH_US;
    s_vin_watch_asks = false; /* nothing of the unit's own at this boot */
    ESP_LOGI(TAG, "first contact: this J1939 vehicle is stored without its "
                  "VIN, one the listener hears in the next %d s is adopted",
             (int)(AP_J1939_VIN_WATCH_US / 1000000));
}

void ap_contact_j1939_vin_watch(void)
{
    static ap_veh_seen_t seen EXT_RAM_BSS_ATTR; /* poller-task only      */
    int64_t now = esp_timer_get_time();

    if (s_vin_watch_until_us == 0 || now - s_last_us < AP_J1939_LOOK_US)
    {
        return;
    }

    s_last_us = now;

    if (now > s_vin_watch_until_us)
    {
        s_vin_watch_until_us = 0;
        return;
    }

    memset(&seen, 0, sizeof(seen));

    bool heard = s_vin_watch_asks ? ap_j1939_identify(&seen, NULL, NULL)
                                  : ap_j1939_identify_heard(&seen);

    if (heard && seen.vin[0] != '\0')
    {
        seen.dialect = AP_DIALECT_J1939;
        ESP_LOGI(TAG, "vehicle identity (J1939 network): VIN %s heard",
                 seen.vin);
        (void)autopid_vehicle_seen(&seen); /* SAME, the VIN learned */
        s_vin_watch_until_us = 0;
    }
}
