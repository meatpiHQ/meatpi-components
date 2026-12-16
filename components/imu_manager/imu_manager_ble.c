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
 * @file imu_manager_ble.c
 * @brief The live data over Bluetooth: the ble_manager stream channel
 *        "imu" (FFF9 notify, FFFA write). Registered only while the live
 *        data is switched on. Compiled to "not there" without a Bluetooth
 *        stack in the build (test apps).
 */
#include "imu_manager_private.h"

#include "sdkconfig.h"

#if CONFIG_BT_ENABLED

#include "esp_attr.h"
#include "esp_log.h"

#include "ble_manager.h"

static const char *TAG = "imu_manager";

#define UUID_OUT 0xFFF9 /* notify: device -> app */
#define UUID_IN  0xFFFA /* write:  app -> device, nothing defined yet */

static uint8_t s_rx_storage[BLE_MANAGER_CHANNEL_RX_MIN] EXT_RAM_BSS_ATTR;
static int s_ch = -1;
static volatile bool s_secured;

static void on_channel_event(int id, ble_manager_channel_event_t evt, void *arg)
{
    (void)id;
    (void)arg;
    s_secured = (evt == BLE_MANAGER_CH_SECURED); /* host task: flag only */
}

esp_err_t imu_ble_register(void)
{
    if (s_ch >= 0)
    {
        return ESP_OK;
    }

    const ble_manager_channel_desc_t desc =
    {
        .name = "imu",
        .uuid_out = UUID_OUT,
        .uuid_in = UUID_IN,
        .rx_storage = s_rx_storage,
        .rx_size = sizeof(s_rx_storage),
        .on_event = on_channel_event,
        /* notifications only: 50 samples a second do not wait for a
           confirmation each. The frames are numbered and every sample has
           its time, so an app sees what a busy phone dropped */
        .out_modes = BLE_MANAGER_CH_OUT_NOTIFY,
    };
    int id = -1;
    esp_err_t err = ble_manager_channel_register(&desc, &id);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "live data over Bluetooth: channel not registered (%s)",
                 esp_err_to_name(err));
        return err;
    }

    s_ch = id;
    return ESP_OK;
}

bool imu_ble_listening(size_t *room)
{
    ble_manager_channel_stats_t st;
    uint8_t unread[64];

    if (s_ch < 0 || !s_secured ||
        ble_manager_channel_stats(s_ch, &st) != ESP_OK ||
        st.out_mode != BLE_MANAGER_CH_OUT_NOTIFY)
    {
        return false;
    }

    /* what an app writes means nothing in this version: read and dropped,
       so a later app does not fill the buffer of an older firmware */
    while (ble_manager_channel_read(s_ch, unread, sizeof(unread), 0) > 0)
    {
    }

    *room = ble_manager_channel_pdu_max();
    return true;
}

bool imu_ble_send(const uint8_t *frame, size_t len)
{
    return s_ch >= 0 && ble_manager_channel_write(s_ch, frame, len) == (int)len;
}

#else /* no Bluetooth stack in this build */

esp_err_t imu_ble_register(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

bool imu_ble_listening(size_t *room)
{
    (void)room;
    return false;
}

bool imu_ble_send(const uint8_t *frame, size_t len)
{
    (void)frame;
    (void)len;
    return false;
}

#endif
