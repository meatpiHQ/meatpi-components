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
 * @file j2534_channel_bus.c
 * @brief The CAN node under a tester's channels: there while one of them is
 *        open, and the bitrate it runs at (the rule at CONNECT, out of
 *        j2534_channel.c on 2026-12-15).
 *
 * With the CAN interface off in the settings (the factory default) a CONNECT
 * was answered ERR_FAILED until that day, behind a log line about subscriber
 * slots. can_manager now brings a node up for the tester alone
 * (can_manager_tester.c); it goes when the last channel on CAN closes, the
 * tester's connection ends or a CONNECT is refused. J1850 channels use the
 * OBD chip and do not ask for it.
 */
#include "j2534_channel.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "can_manager.h"

#include "j2534_channel_private.h"
#include "j2534_server.h" /* J2534_MAX_CHANNELS */

static const char *TAG = "j2534_server";

static bool on_can(uint32_t proto)
{
    return proto == J2534_PROT_CAN || proto == J2534_PROT_ISO15765 ||
           proto == J2534_PROT_TP2_0;
}

void j2534_ch_bus_release(void)
{
    for (int i = 0; i < J2534_MAX_CHANNELS; i++)
    {
        if (j2534_ch_tbl[i].in_use && on_can(j2534_ch_tbl[i].protocol))
        {
            return;
        }
    }

    can_manager_tester_down();
}

uint32_t j2534_channel_bus_baud(uint32_t proto, uint32_t baud_bps)
{
    if (!on_can(proto))
    {
        return J2534_STATUS_NOERROR; /* not a CAN protocol: nothing to check */
    }

    /* the interface off in the settings: a node for this tester, its verdict
       on the bus in. On: nothing happens here */
    esp_err_t up = can_manager_tester_up(baud_bps / 1000u);

    if (up != ESP_OK)
    {
        ESP_LOGW(TAG, "CONNECT refused: the CAN node did not come up (%s)",
                 esp_err_to_name(up));
        return J2534_ERR_FAILED;
    }

    /* the bus has its bitrate (the device's setting, what the node read
       off the wire, or what a tester stated and it runs at): a tester that
       asks for another one is told so, not served at the wrong rate */
    can_manager_status_t cst;
    uint32_t bus_kbps = 0;

    if (can_manager_status(&cst) == ESP_OK && cst.running)
    {
        bus_kbps = (cst.link.verified || cst.link.adopted)
                       ? cst.link.baud_kbps
                   : cst.baud_auto ? 0
                                   : cst.baud_kbps;
    }

    if (j2534_connect_baud_check(baud_bps, bus_kbps) != J2534_STATUS_NOERROR)
    {
        ESP_LOGW(TAG, "CONNECT at %lu bit/s refused: the CAN bus runs at "
                      "%lu kbit/s", (unsigned long)baud_bps,
                 (unsigned long)bus_kbps);
        xSemaphoreTake(j2534_ch_lock, portMAX_DELAY);
        j2534_ch_bus_release(); /* the next try starts with a fresh node */
        xSemaphoreGive(j2534_ch_lock);
        return J2534_ERR_INVALID_BAUDRATE;
    }

    /* auto with nothing proven: the tester's baud is the best word there
       is on a silent bus (2026-10-17: a tester on a gatewayed OBD port,
       which speaks only when asked, read the refused writes as "connected,
       no comm to the CAN bus"). Not taken (the bus not silent, unreadable
       traffic seen, a rate this node does not know): the channel still
       opens and its writes are refused, with a W line per CONNECT. */
    if (bus_kbps == 0 && baud_bps >= 1000u)
    {
        esp_err_t ad = can_manager_adopt_baud(baud_bps / 1000u);

        if (ad == ESP_OK)
        {
            ESP_LOGI(TAG, "CONNECT at %lu bit/s: the bus was silent, the "
                          "node now runs at the tester's bitrate",
                     (unsigned long)baud_bps);
        }
        else if (ad == ESP_ERR_NOT_SUPPORTED)
        {
            ESP_LOGW(TAG, "CONNECT at %lu bit/s: no bitrate proven on the "
                          "bus and the tester's was not taken (the bus not "
                          "silent, unreadable traffic seen, or not a rate "
                          "this node knows): writes are refused until the "
                          "bus talks; set the bit rate",
                     (unsigned long)baud_bps);
        }
    }

    return J2534_STATUS_NOERROR;
}
