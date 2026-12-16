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
 * @file imu_manager_stream.c
 * @brief The live data on its way out: the WebSocket channel `ws_imu`
 *        (/ws/imu) and the Bluetooth channel "imu" (imu_manager_ble.c),
 *        the same frames on both (IMU_STREAM_PROTOCOL.md).
 *
 * One task a link, so a phone that takes its notifications slowly does not
 * hold up the WebSocket. Each has its own place in the sampler's ring,
 * wakes every 40 ms, and sends what came since; nothing is built while
 * nobody listens.
 */
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "websocket_manager.h"

#include "imu_manager.h"
#include "imu_manager_private.h"

static const char *TAG = "imu_manager";

#define WS_CHANNEL "ws_imu"
#define SEND_MS    40  /* up to 8 samples a frame at 200 a second          */
#define IDLE_MS    200 /* is anybody there?                                */
#define BATCH      16

typedef struct
{
    const char *name;
    /** Somebody listens; @p room: the largest frame one unit carries. */
    bool (*listening)(size_t *room);
    bool (*send)(const uint8_t *frame, size_t len);

    TaskHandle_t task;
    StaticTask_t tcb; /* internal: FreeRTOS */
    bool on;
    uint16_t seq;
    uint32_t cursor;
    imu_stream_stats_t stats;
} link_t;

/* ---- the two links ------------------------------------------------------------ */

static bool ws_listening(size_t *room)
{
    websocket_stats_t st;

    *room = IMU_FRAME_MAX;
    return websocket_manager_stats(WS_CHANNEL, &st) == ESP_OK &&
           st.clients > 0;
}

static bool ws_send(const uint8_t *frame, size_t len)
{
    return websocket_manager_send(WS_CHANNEL, frame, len) == ESP_OK;
}

static link_t s_links[IMU_LINKS] =
{
    [IMU_LINK_WS]  = { .name = "WebSocket", .listening = ws_listening,
                       .send = ws_send },
    [IMU_LINK_BLE] = { .name = "Bluetooth", .listening = imu_ble_listening,
                       .send = imu_ble_send },
};

static StackType_t s_stacks[IMU_LINKS][4096] EXT_RAM_BSS_ATTR;

/* a task's own, too large for its stack */
typedef struct
{
    imu_sample_t batch[BATCH];
    uint8_t frame[IMU_FRAME_MAX];
} link_buf_t;

static link_buf_t s_bufs[IMU_LINKS] EXT_RAM_BSS_ATTR;

/* ---- the task -------------------------------------------------------------------- */

/** Send what came since the last time. */
static void pump(link_t *l, link_buf_t *buf, size_t room)
{
    const imu_settings_t *c = imu_settings_config();
    const imu_frame_scale_t scale =
    {
        .accel_range = c->accel_range,
        .gyro_range = c->gyro_range,
        .rate = c->live_rate,
    };
    uint32_t lost = 0;
    size_t n;

    while ((n = imu_live_read(&l->cursor, buf->batch, BATCH, &lost)) > 0)
    {
        size_t at = 0;

        l->stats.dropped += lost;

        while (at < n)
        {
            size_t used = 0;
            size_t len = imu_frame_samples(buf->frame, sizeof(buf->frame),
                                           room, l->seq, &scale,
                                           &buf->batch[at], n - at, &used);

            if (len == 0 || used == 0)
            {
                return; /* cannot happen: the batch is not empty */
            }

            l->seq++;
            at += used;

            if (l->send(buf->frame, len))
            {
                l->stats.frames++;
                l->stats.samples += used;
            }
            else
            {
                l->stats.dropped += used;
            }
        }

        if (n < BATCH)
        {
            return;
        }
    }
}

static void link_task(void *arg)
{
    const int id = (int)(intptr_t)arg;
    link_t *l = &s_links[id];

    while (true)
    {
        size_t room = 0;
        bool on = imu_live_running() && l->listening(&room);

        if (on != l->on)
        {
            l->on = on;
            l->stats.listening = on;
            l->cursor = imu_live_head(); /* from now on, not the past */
            ESP_LOGI(TAG, "live data over %s: %s", l->name,
                     on ? "a client listens" : "nobody listens");
        }

        if (on)
        {
            pump(l, &s_bufs[id], room);
        }

        vTaskDelay(pdMS_TO_TICKS(on ? SEND_MS : IDLE_MS));
    }
}

esp_err_t imu_stream_start(void)
{
    /* before ble_manager_start(): the characteristics are part of the
     * table that is built there */
    bool ble = (imu_ble_register() == ESP_OK);

    for (int i = 0; i < IMU_LINKS; i++)
    {
        link_t *l = &s_links[i];

        if (l->task != NULL || (i == IMU_LINK_BLE && !ble))
        {
            continue;
        }

        l->task = xTaskCreateStatic(link_task,
                                    (i == IMU_LINK_WS) ? "imu_ws" : "imu_ble",
                                    sizeof(s_stacks[i]) / sizeof(s_stacks[i][0]),
                                    (void *)(intptr_t)i, 5, s_stacks[i],
                                    &l->tcb);

        if (l->task == NULL)
        {
            return ESP_FAIL;
        }
    }

    return ESP_OK;
}

void imu_stream_stats(int link, imu_stream_stats_t *out)
{
    *out = s_links[link].stats;
}
