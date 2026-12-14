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
 * @file tm6605.c
 * @brief TM6605 driver: two write-only registers behind a lock.
 */
#include "tm6605.h"

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "tm6605_effects.h"

#define XFER_TIMEOUT_MS   50
#define PROBE_TIMEOUT_MS  20
#define WAKE_SETTLE_MS    2

static const char *TAG = "tm6605";

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;
static uint8_t s_address;
static bool s_present;
static bool s_asleep;
static uint32_t s_errors;

/* one register write, tried twice; the caller holds the lock */
static esp_err_t write_locked(uint8_t reg, uint8_t value)
{
    const uint8_t frame[2] = { reg, value };
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (s_dev == NULL)
    {
        return err;
    }

    for (int attempt = 0; attempt < 2; attempt++)
    {
        err = i2c_master_transmit(s_dev, frame, sizeof(frame), XFER_TIMEOUT_MS);

        if (err == ESP_OK)
        {
            s_present = true;
            return ESP_OK;
        }

        s_errors++;
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    s_present = false;
    return err;
}

static esp_err_t wake_locked(void)
{
    /* the command that wakes the chip may be dropped by it: a stop costs
     * nothing when that happens */
    esp_err_t err = write_locked(TM6605_REG_CONTROL, 0);

    vTaskDelay(pdMS_TO_TICKS(WAKE_SETTLE_MS));
    s_asleep = false;
    return err;
}

esp_err_t tm6605_init(const tm6605_config_t *config)
{
    const i2c_master_bus_config_t bus_config =
    {
        .i2c_port = -1,
        .sda_io_num = config->sda_gpio,
        .scl_io_num = config->scl_gpio,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = 1, /* the module has 10 k to its supply too */
    };
    const i2c_device_config_t dev_config =
    {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = config->address,
        .scl_speed_hz = config->scl_hz,
    };
    esp_err_t err;

    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    if (s_bus != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    s_address = config->address;
    err = i2c_new_master_bus(&bus_config, &s_bus);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "no I2C bus on SDA %d / SCL %d: %s", config->sda_gpio, config->scl_gpio,
                 esp_err_to_name(err));
        s_bus = NULL;
        return err;
    }

    err = i2c_master_bus_add_device(s_bus, &dev_config, &s_dev);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "no I2C device at 0x%02X: %s", config->address, esp_err_to_name(err));
        s_dev = NULL;
        return err;
    }

    if (tm6605_probe() == ESP_OK)
    {
        /* whatever state a reset of the board left the chip in */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        wake_locked();
        xSemaphoreGive(s_lock);
    }

    return ESP_OK;
}

bool tm6605_present(void)
{
    return s_present;
}

esp_err_t tm6605_probe(void)
{
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (s_bus == NULL)
    {
        return err;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    /* a sleeping chip wakes at the first clock edge and may not answer it */
    for (int attempt = 0; attempt < 3 && err != ESP_OK; attempt++)
    {
        err = i2c_master_probe(s_bus, s_address, PROBE_TIMEOUT_MS);

        if (err != ESP_OK)
        {
            vTaskDelay(pdMS_TO_TICKS(WAKE_SETTLE_MS));
        }
    }

    s_present = (err == ESP_OK);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t tm6605_play(uint8_t effect)
{
    esp_err_t err = ESP_OK;

    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (s_asleep)
    {
        err = wake_locked();
    }

    if (err == ESP_OK)
    {
        err = write_locked(TM6605_REG_EFFECT, effect);
    }

    if (err == ESP_OK)
    {
        err = write_locked(TM6605_REG_CONTROL, 1);
    }

    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t tm6605_stop(void)
{
    esp_err_t err;

    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = write_locked(TM6605_REG_CONTROL, 0);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t tm6605_sleep(void)
{
    esp_err_t err;

    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = write_locked(TM6605_REG_CONTROL, 0);

    if (err == ESP_OK)
    {
        err = write_locked(TM6605_REG_EFFECT, TM6605_EFFECT_SLEEP);
    }

    s_asleep = (err == ESP_OK);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t tm6605_wake(void)
{
    esp_err_t err;

    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = wake_locked();
    xSemaphoreGive(s_lock);
    return err;
}

bool tm6605_asleep(void)
{
    return s_asleep;
}

esp_err_t tm6605_write(uint8_t reg, uint8_t value)
{
    esp_err_t err;

    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = write_locked(reg, value);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t tm6605_scan(uint8_t *found, size_t max, size_t *count)
{
    *count = 0;

    if (s_bus == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (uint8_t address = 0x08; address <= 0x77; address++)
    {
        if (i2c_master_probe(s_bus, address, PROBE_TIMEOUT_MS) == ESP_OK)
        {
            if (*count < max)
            {
                found[*count] = address;
            }

            (*count)++;

            if (address == s_address)
            {
                s_present = true;
            }
        }
    }

    xSemaphoreGive(s_lock);
    return ESP_OK;
}

uint32_t tm6605_i2c_errors(void)
{
    return s_errors;
}
