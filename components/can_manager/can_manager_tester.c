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
 * @file can_manager_tester.c
 * @brief The node a tester gets while the CAN interface is off in the
 *        settings (2026-12-15).
 *
 * The interface is off from the factory. A J2534 tool that connected then
 * was answered ERR_FAILED (0x07) and nothing said why; Toyota's GTS+ crashed
 * on it (a user's report). The tool names the bus and its bitrate itself, so
 * the node comes up for it and goes down when its last CAN channel closes.
 *
 * For everybody else the interface stays what the settings say, off:
 * can_manager_subscribe_queue() refuses, the bridges' bus-up hook is not
 * called, and whoever picks the CAN interface as a path of its own asks
 * can_manager_tester_only(). A subscriber that joined here would keep its
 * slot number when the node goes, and hold somebody else's on the next one.
 *
 * The node listens before it talks like any other: it starts on "auto", the
 * tester's bitrate first. can_manager_tester_up() waits for its verdict, so
 * the caller then reads a bitrate off the status (a live bus) or may state
 * the tester's (a silent one, can_manager_adopt_baud()).
 */
#include "can_manager.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "can_manager_private.h"

static const char *TAG = "can_manager";

#define CM_TESTER_DRAIN_MS 100 /* the last frames get this long to go out  */

static volatile bool s_tester_only;

bool can_manager_tester_only(void)
{
    return s_tester_only;
}

void cm_tester_dropped(void)
{
    s_tester_only = false;
}

esp_err_t can_manager_tester_up(uint32_t baud_kbps)
{
    if (!cm_started())
    {
        return ESP_ERR_INVALID_STATE;
    }

    cm_life_take();

    esp_err_t err = ESP_OK;
    bool fresh = false;

    if (!cm_started())
    {
        err = ESP_ERR_INVALID_STATE; /* stopped while we waited (sleep) */
    }
    else if (!cm_running() && canm_settings_enabled())
    {
        err = ESP_ERR_INVALID_STATE; /* on, and its node did not come up */
    }
    else if (!cm_running())
    {
        cm_watch_yield();
        s_tester_only = true; /* ahead of the node: nobody joins between */
        err = cm_bus_up(0, baud_kbps);
        fresh = (err == ESP_OK);

        if (!fresh)
        {
            s_tester_only = false;
            cm_watch_back();
        }
    }

    cm_life_give();

    if (fresh)
    {
        can_manager_probe_t p;

        /* a live bus answers in milliseconds, a silent one after 400 ms */
        (void)can_manager_probe(&p);
        ESP_LOGI(TAG, "the CAN interface is off in the settings: up for a "
                      "tester only, the bus is %s (%lu ms)",
                 can_manager_probe_name(p.result), (unsigned long)p.took_ms);
    }

    return err;
}

/** The frames handed to the controller go out before the node goes: a tool
 *  that sends its last message and disconnects at once would lose it. */
static void drain_tx(void)
{
    for (int ms = 0; ms < CM_TESTER_DRAIN_MS; ms++)
    {
        can_core_stats_t st;

        can_core_get_stats(cm_bus(), &st);

        if (st.tx_done + st.tx_lost >= st.tx_count)
        {
            return;
        }

        vTaskDelay(pdMS_TO_TICKS(1) > 0 ? pdMS_TO_TICKS(1) : 1);
    }
}

void can_manager_tester_down(void)
{
    if (!s_tester_only)
    {
        return;
    }

    cm_life_take();

    if (s_tester_only) /* not stopped while we waited */
    {
        drain_tx();
        cm_bus_down();
        s_tester_only = false;
        cm_watch_back();
        ESP_LOGI(TAG, "the tester is gone: the CAN interface is off again");
    }

    cm_life_give();
}
