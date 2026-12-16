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
 * @file imu_manager.c
 * @brief ICM-42670 lifecycle, the polling detector task and the event
 *        fan-out. The chip's registers are imu_manager_chip.c, the live
 *        data (gyro, samples, streams) imu_manager_live.c.
 *
 * Both detectors run side by side (meatpi 2026-07-04): WoM = per-sample
 * threshold with PREVIOUS-sample reference (differential, an initial-
 * sample reference latches forever after an orientation change), catches
 * door slams/knocks/vibration and is PUBLISHED as an event (throttled).
 * SMD = the DMP/APEX algorithm needing SUSTAINED motion, drives the
 * activity state ("vehicle is moving"). SMD recipe (DS-000451 v1.0):
 * accel on -> DMP SRAM reset -> DMP_INIT_EN (self-clears; other APEX
 * bits ignored while set) -> sensitivity in MREG1 APEX_CONFIG9 ->
 * SMD_ENABLE + DMP_ODR in APEX_CONFIG1. INT_STATUS2 (read-clear)
 * demuxes which detector fired.
 *
 * Settings live in imu_manager_settings.c (standard §4.1).
 */
#include "imu_manager.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dev_status_manager.h"
#include "i2c_bus.h"
#include "log_manager.h"

#include "imu_manager_private.h"

static const char *TAG = "imu_manager";

#define INT_STATUS2_SMD_INT  0x08
#define INT_STATUS2_WOM_MASK 0x07 /* bit2=X bit1=Y bit0=Z                */

#define IMU_TICK_MS        200
#define IMU_WOM_PUB_GAP_MS 500 /* WOM event publish throttle             */

static TaskHandle_t s_task;
static StaticTask_t s_tcb;                            /* internal: FreeRTOS */
static StackType_t s_stack[3072] EXT_RAM_BSS_ATTR;
static imu_policy_t s_policy;
static volatile imu_manager_activity_t s_activity = IMU_MANAGER_UNKNOWN;
static bool s_started;
static volatile bool s_chip_lost; /* the policy's word, for the sampler  */

/* event subscribers (fan-out under s_sub_lock; publish from the task) */
static QueueHandle_t s_subs[IMU_MANAGER_MAX_SUBSCRIBERS];
static SemaphoreHandle_t s_sub_lock;
static StaticSemaphore_t s_sub_lock_buf; /* internal: FreeRTOS object */
static uint32_t s_pub_drops;

static imu_manager_event_t s_bump; /* the last one, for GET /api/imu      */
static bool s_bump_any;
static portMUX_TYPE s_bump_mux = portMUX_INITIALIZER_UNLOCKED;

/* ---- detector task (POLLING: meatpi's call: nothing here is time-
 * critical, and polling avoids ISR complexity entirely. INT_STATUS2
 * LATCHES the WOM/SMD bits until read, so a 200 ms poll misses nothing;
 * worst-case detection latency is one tick.) A chip that stops answering
 * is asked less often (imu_manager_private.h, the chip's link). ---------------- */

/** Fan one event out to every subscriber; zero-timeout, drop-and-count. */
static void publish(imu_manager_event_type_t type, uint8_t wom_axes,
                    uint32_t now)
{
    imu_manager_event_t evt =
        { .type = type, .wom_axes = wom_axes, .uptime_ms = now };

    if (type == IMU_MANAGER_EVENT_WOM)
    {
        evt.strength_g = imu_live_peak(); /* 0 without the live data */

        portENTER_CRITICAL(&s_bump_mux);
        s_bump = evt;
        s_bump_any = true;
        portEXIT_CRITICAL(&s_bump_mux);
    }

    xSemaphoreTake(s_sub_lock, portMAX_DELAY);

    for (int i = 0; i < IMU_MANAGER_MAX_SUBSCRIBERS; i++)
    {
        if (s_subs[i] != NULL &&
            xQueueSend(s_subs[i], &evt, 0) != pdTRUE)
        {
            s_pub_drops++;

            if ((s_pub_drops % 100) == 1)
            {
                ESP_LOGW(TAG, "subscriber full (%lu event drops)",
                         (unsigned long)s_pub_drops);
            }
        }
    }

    xSemaphoreGive(s_sub_lock);
}

/** The chip stopped answering, or answers again: said once each. A held
 *  bus line is the bus's to name and to latch (i2c_bus_check). */
static void link_report(imu_link_change_t change, esp_err_t err)
{
    if (change == IMU_LINK_LOST)
    {
        bool bus_stuck = (i2c_bus_check() != ESP_OK);

        ESP_LOGW(TAG, "the IMU stopped answering (%s%s): no motion events, "
                 "asking again every %d s", esp_err_to_name(err),
                 bus_stuck ? ", an I2C line is held low" : "",
                 IMU_LINK_RETRY_MS / 1000);
    }
    else if (change == IMU_LINK_BACK)
    {
        ESP_LOGI(TAG, "the IMU answers again");
    }
}

static void detector_task(void *arg)
{
    (void)arg;

    imu_policy_init(&s_policy, imu_settings_config()->stationary_ms,
                    IMU_WOM_PUB_GAP_MS, (uint32_t)(esp_log_timestamp()));
    s_activity = IMU_MANAGER_STATIONARY;

    while (true)
    {
        vTaskDelay(pdMS_TO_TICKS(IMU_TICK_MS));

        /* poll + demux: INT_STATUS2 latches SMD + per-axis WOM bits
         * since the last read and clears on read */
        bool smd = false;
        uint8_t wom_axes = 0;
        uint8_t status = 0;
        uint32_t now = esp_log_timestamp();

        if (imu_policy_poll_due(&s_policy, now))
        {
            esp_err_t err = imu_chip_poll(&status);

            /* back after it was lost: it may have lost its setup with
             * its supply, so it is set up as at a start; what it latched
             * before that is stale, and a setup that fails keeps it lost */
            if (err == ESP_OK && s_policy.link_lost)
            {
                err = imu_chip_configure(imu_live_running());
                status = 0;
            }

            if (err == ESP_OK)
            {
                smd = (status & INT_STATUS2_SMD_INT) != 0;
                wom_axes = status & INT_STATUS2_WOM_MASK;
            }

            link_report(imu_policy_on_poll(&s_policy, err == ESP_OK, now),
                        err);
            s_chip_lost = s_policy.link_lost;
        }

        imu_live_service();

        if (wom_axes != 0 && imu_policy_wom_gate(&s_policy, now))
        {
            ESP_LOGD(TAG, "WOM event (axes 0x%02x)", wom_axes);
            publish(IMU_MANAGER_EVENT_WOM, wom_axes, now);
        }

        if (smd)
        {
            ESP_LOGD(TAG, "SMD event");
            publish(IMU_MANAGER_EVENT_SMD, 0, now);
        }

        /* the activity state is SMD-driven only: loading the trunk
         * (bumps) is not "the vehicle is moving" */
        int state = smd ? imu_policy_on_motion(&s_policy, now)
                        : imu_policy_on_tick(&s_policy, now);
        imu_manager_activity_t next =
            state ? IMU_MANAGER_ACTIVE : IMU_MANAGER_STATIONARY;

        if (next != s_activity)
        {
            s_activity = next;

            if (next == IMU_MANAGER_ACTIVE)
            {
                dev_status_manager_set(DEV_STATUS_BIT_MOTION);
            }
            else
            {
                dev_status_manager_clear(DEV_STATUS_BIT_MOTION);
            }

            publish((next == IMU_MANAGER_ACTIVE) ? IMU_MANAGER_EVENT_ACTIVE
                                                 : IMU_MANAGER_EVENT_STATIONARY,
                    0, now);
            ESP_LOGI(TAG, "activity: %s",
                     (next == IMU_MANAGER_ACTIVE) ? "ACTIVE" : "STATIONARY");
        }
    }
}

/* ---- lifecycle -------------------------------------------------------------- */

esp_err_t imu_manager_init(void)
{
    static const log_descriptor_t LOG_DESC =
        { "imu_manager", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC);

    if (s_sub_lock == NULL)
    {
        s_sub_lock = xSemaphoreCreateMutexStatic(&s_sub_lock_buf);
    }

    imu_events_register();
    return imu_settings_register();
}

esp_err_t imu_manager_start(void)
{
    const imu_settings_t *settings = imu_settings_config();

    if (!imu_settings_is_configured())
    {
        ESP_LOGE(TAG, "unconfigured; not starting");
        return ESP_ERR_INVALID_STATE; /* standard §4.3 step 5 */
    }

    if (s_started)
    {
        return ESP_OK;
    }

    if (!settings->enabled)
    {
        ESP_LOGI(TAG, "disabled in settings");
        return ESP_OK;
    }

    esp_err_t err = imu_chip_create();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "ICM-42670 not found: %s", esp_err_to_name(err));
        return err;
    }

    err = imu_chip_configure(settings->live);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "detector config failed: %s", esp_err_to_name(err));
        return err;
    }

    /* drop whatever INT_STATUS2 latched before this boot (a soft reboot
     * does not reset the chip): without this read the first poll
     * published a stale bump 0.4 s after every such start (2026-11-06) */
    uint8_t stale = 0;

    (void)imu_chip_poll(&stale);

    s_task = xTaskCreateStatic(detector_task, "imu_detector",
                               sizeof(s_stack) / sizeof(s_stack[0]),
                               NULL, 5, s_stack, &s_tcb);

    if (s_task == NULL)
    {
        return ESP_FAIL;
    }

    s_started = true;

    const uint8_t *thr = imu_chip_wom_thresholds();

    ESP_LOGI(TAG, "started (SMD %s sens %u; WoM %s thr %u ~%umg, chip "
             "%u/%u/%u; stationary after %lus; polling %d ms)",
             settings->smd ? "on" : "off", settings->smd_sensitivity,
             settings->wom ? "on" : "off", settings->wom_threshold,
             (unsigned)(settings->wom_threshold * 39 / 10),
             thr[0], thr[1], thr[2],
             (unsigned long)(settings->stationary_ms / 1000), IMU_TICK_MS);
    imu_events_start();

    if (settings->live)
    {
        err = imu_live_start();

        if (err == ESP_OK)
        {
            err = imu_stream_start();
        }

        if (err != ESP_OK)
        {
            /* the detectors run; what is missing is named and left out */
            ESP_LOGE(TAG, "live data not started: %s", esp_err_to_name(err));
            return ESP_OK;
        }

        ESP_LOGI(TAG, "live data on: %u samples a second, gyro %u deg/s, "
                 "accelerometer %u g", settings->live_rate,
                 settings->gyro_range, settings->accel_range);
    }

    return ESP_OK;
}

esp_err_t imu_manager_stop(void)
{
    s_started = false;
    return ESP_OK;
}

/* ---- reads --------------------------------------------------------------------- */

imu_manager_activity_t imu_manager_activity(void)
{
    return s_started ? s_activity : IMU_MANAGER_UNKNOWN;
}

bool imu_manager_chip_lost(void)
{
    return s_chip_lost;
}

bool imu_manager_last_bump(imu_manager_event_t *out)
{
    bool any;

    portENTER_CRITICAL(&s_bump_mux);
    any = s_bump_any;
    *out = s_bump;
    portEXIT_CRITICAL(&s_bump_mux);
    return any;
}

esp_err_t imu_manager_subscribe(QueueHandle_t q)
{
    if (q == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = ESP_ERR_NO_MEM;

    xSemaphoreTake(s_sub_lock, portMAX_DELAY);

    for (int i = 0; i < IMU_MANAGER_MAX_SUBSCRIBERS; i++)
    {
        if (s_subs[i] == q)
        {
            err = ESP_OK; /* already attached */
            break;
        }

        if (s_subs[i] == NULL && err == ESP_ERR_NO_MEM)
        {
            s_subs[i] = q;
            err = ESP_OK;
            break;
        }
    }

    xSemaphoreGive(s_sub_lock);
    return err;
}

esp_err_t imu_manager_unsubscribe(QueueHandle_t q)
{
    esp_err_t err = ESP_ERR_NOT_FOUND;

    xSemaphoreTake(s_sub_lock, portMAX_DELAY);

    for (int i = 0; i < IMU_MANAGER_MAX_SUBSCRIBERS; i++)
    {
        if (s_subs[i] == q)
        {
            s_subs[i] = NULL;
            err = ESP_OK;
        }
    }

    xSemaphoreGive(s_sub_lock);
    return err;
}
