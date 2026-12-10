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
 * @file car_gps.c
 * @brief The fix cache around car_gps_core.c: values in from AutoPID's
 *        tasks (car_gps_value), the fix out to any task (car_gps_get)
 *        and to one sink.
 */
#include "car_gps.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include "log_manager.h"

#include "car_gps_private.h"

static const char *TAG = "car_gps";

static car_gps_state_t s_st EXT_RAM_BSS_ATTR;
static car_gps_stats_t s_stats EXT_RAM_BSS_ATTR;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; /* internal: spinlock */
static volatile bool s_running EXT_RAM_BSS_ATTR;
static car_gps_sink_t s_sink EXT_RAM_BSS_ATTR;
/* for the one I line when the car's fixes start; under s_mux, so two of
   AutoPID's tasks with a first fix each still make one line */
static bool s_had_fix EXT_RAM_BSS_ATTR;

static int64_t now_ms(void)
{
    int64_t ms = esp_timer_get_time() / 1000;

    return (ms > 0) ? ms : 1; /* 0 means never in the state */
}

esp_err_t car_gps_init(void)
{
    static const log_descriptor_t LOG = { "car_gps", ESP_LOG_INFO };

    (void)log_manager_register(&LOG);
    memset(&s_st, 0, sizeof(s_st));
    memset(&s_stats, 0, sizeof(s_stats));
    return ESP_OK;
}

esp_err_t car_gps_start(void)
{
    s_running = true;
    return ESP_OK;
}

esp_err_t car_gps_stop(void)
{
    s_running = false;
    return ESP_OK;
}

void car_gps_set_sink(car_gps_sink_t sink)
{
    s_sink = sink;
}

void car_gps_value(const char *name, const char *unit, double value,
                   bool changed)
{
    (void)unit;
    (void)changed; /* a value repeated is a new reading all the same */

    car_gps_kind_t kind = car_gps_kind(name); /* the cheap test first */

    if (!s_running || kind == CAR_GPS_NONE)
    {
        return;
    }

    int64_t now = now_ms();
    car_gps_fix_t fix;
    bool first = false;

    portENTER_CRITICAL(&s_mux);
    bool is_fix = car_gps_core_value(&s_st, &s_stats, kind, value, now);

    if (is_fix)
    {
        car_gps_core_fix(&s_st, now, &fix);
        first = !s_had_fix;
        s_had_fix = true;
    }
    portEXIT_CRITICAL(&s_mux);

    if (!is_fix)
    {
        return;
    }

    if (first)
    {
        ESP_LOGI(TAG, "a fix from the car (GPS_LAT and GPS_LON)");
    }

    car_gps_sink_t sink = s_sink;

    if (sink != NULL)
    {
        sink(&fix);
    }
}

esp_err_t car_gps_get(car_gps_fix_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    int64_t now = now_ms();

    portENTER_CRITICAL(&s_mux);
    car_gps_core_fix(&s_st, now, out);
    portEXIT_CRITICAL(&s_mux);

    return out->valid ? ESP_OK : ESP_ERR_NOT_FOUND;
}

void car_gps_get_stats(car_gps_stats_t *out)
{
    if (out == NULL)
    {
        return;
    }

    portENTER_CRITICAL(&s_mux);
    *out = s_stats;
    portEXIT_CRITICAL(&s_mux);
}
