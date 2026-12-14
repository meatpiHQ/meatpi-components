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
 * @file i2c_bus.c
 * @brief The shared I2C master bus (see include/i2c_bus.h).
 */
#include "i2c_bus.h"

#include <stdio.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_sig_map.h"

#include "dev_status_manager.h"
#include "log_manager.h"

static const char *TAG = "i2c_bus";

/* A line counts as held low when it reads low at every one of these
   samples. A transfer keeps SCL low for microseconds and SDA low for a
   run of zero bits (about 1.3 ms for the longest read on this bus at
   100 kHz), so samples this far apart cannot all land inside traffic. */
#define I2C_BUS_HELD_SAMPLES 5
#define I2C_BUS_HELD_GAP_MS  10

/* The bus is controller 0, by name: the bus clear below hands the two pads
   back to that controller's output signals. */
#define I2C_BUS_PORT         I2C_NUM_0
#define I2C_BUS_SDA_OUT_SIG  I2CEXT0_SDA_OUT_IDX
#define I2C_BUS_SCL_OUT_SIG  I2CEXT0_SCL_OUT_IDX
#define I2C_BUS_CLEAR_HALF_US 5 /* half a clock period: 100 kHz */

static i2c_master_bus_handle_t s_bus;

esp_err_t i2c_bus_init(void)
{
    static const log_descriptor_t LOG_DESC = { "i2c_bus", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC);

    if (s_bus != NULL)
    {
        return ESP_OK;
    }

    i2c_master_bus_config_t cfg =
    {
        .i2c_port = I2C_BUS_PORT,
        .sda_io_num = CONFIG_WICAN_I2C_SDA_GPIO,
        .scl_io_num = CONFIG_WICAN_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true, /* board has externals too */
    };

    esp_err_t err = i2c_new_master_bus(&cfg, &s_bus);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "bus create failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "bus up (SDA %d, SCL %d)", CONFIG_WICAN_I2C_SDA_GPIO,
             CONFIG_WICAN_I2C_SCL_GPIO);
    return ESP_OK;
}

uint8_t i2c_bus_lines_held(void)
{
    if (s_bus == NULL)
    {
        return 0;
    }

    uint8_t held = I2C_BUS_LINE_SDA | I2C_BUS_LINE_SCL;

    /* a line seen high once is free: two free lines cost one sample */
    for (int i = 0; i < I2C_BUS_HELD_SAMPLES && held != 0; i++)
    {
        if (i > 0)
        {
            vTaskDelay(pdMS_TO_TICKS(I2C_BUS_HELD_GAP_MS));
        }

        if (gpio_get_level(CONFIG_WICAN_I2C_SDA_GPIO) != 0)
        {
            held &= (uint8_t)~I2C_BUS_LINE_SDA;
        }

        if (gpio_get_level(CONFIG_WICAN_I2C_SCL_GPIO) != 0)
        {
            held &= (uint8_t)~I2C_BUS_LINE_SCL;
        }
    }

    return held;
}

/**
 * The standard way out for a chip left in the middle of a byte: up to nine
 * clock pulses until it lets go of SDA, then a STOP. Done on the pads by
 * hand: the driver's own bus clear (i2c_master_bus_reset()) did not free
 * the LED controller when called before the first transfer (seen in the
 * target app of imu_manager, 2026-12-14: SDA stayed low). Only while no
 * transfer runs: the pads' outputs leave the controller for the length of
 * it (about 0.1 ms) and are handed back as the driver wired them.
 */
static void bus_clear(void)
{
    const int sda = CONFIG_WICAN_I2C_SDA_GPIO;
    const int scl = CONFIG_WICAN_I2C_SCL_GPIO;

    /* both pads are open drain with their inputs on (the driver's setup):
       level 1 lets a line go, level 0 pulls it low */
    gpio_set_level(sda, 1);
    gpio_set_level(scl, 0);
    esp_rom_gpio_connect_out_signal(sda, SIG_GPIO_OUT_IDX, false, false);
    esp_rom_gpio_connect_out_signal(scl, SIG_GPIO_OUT_IDX, false, false);
    esp_rom_delay_us(I2C_BUS_CLEAR_HALF_US);

    for (int i = 0; i < 9 && gpio_get_level(sda) == 0; i++)
    {
        gpio_set_level(scl, 1);
        esp_rom_delay_us(I2C_BUS_CLEAR_HALF_US);
        gpio_set_level(scl, 0);
        esp_rom_delay_us(I2C_BUS_CLEAR_HALF_US);
    }

    gpio_set_level(sda, 0); /* a STOP: SDA rises while SCL is high */
    esp_rom_delay_us(I2C_BUS_CLEAR_HALF_US);
    gpio_set_level(scl, 1);
    esp_rom_delay_us(I2C_BUS_CLEAR_HALF_US);
    gpio_set_level(sda, 1);
    esp_rom_delay_us(I2C_BUS_CLEAR_HALF_US);

    esp_rom_gpio_connect_out_signal(sda, I2C_BUS_SDA_OUT_SIG, false, false);
    esp_rom_gpio_connect_out_signal(scl, I2C_BUS_SCL_OUT_SIG, false, false);
}

/** Name the held line(s) in one E line and latch the fault code. */
static esp_err_t held_report(uint8_t held)
{
    char detail[48];

    if (held == (I2C_BUS_LINE_SDA | I2C_BUS_LINE_SCL))
    {
        snprintf(detail, sizeof(detail), "SDA and SCL low (GPIO %d, %d)",
                 CONFIG_WICAN_I2C_SDA_GPIO, CONFIG_WICAN_I2C_SCL_GPIO);
    }
    else if (held == I2C_BUS_LINE_SDA)
    {
        snprintf(detail, sizeof(detail), "SDA low (GPIO %d)",
                 CONFIG_WICAN_I2C_SDA_GPIO);
    }
    else
    {
        snprintf(detail, sizeof(detail), "SCL low (GPIO %d)",
                 CONFIG_WICAN_I2C_SCL_GPIO);
    }

    ESP_LOGE(TAG, "a bus line is held low: %s; the LED controller, the "
             "clock and the motion sensor cannot answer", detail);
    (void)dev_status_manager_fault_raise(I2C_BUS_FAULT_STUCK, detail);
    return ESP_FAIL;
}

esp_err_t i2c_bus_check(void)
{
    if (s_bus == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t held = i2c_bus_lines_held();

    return (held == 0) ? ESP_OK : held_report(held);
}

esp_err_t i2c_bus_start(void)
{
    if (s_bus == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (i2c_bus_lines_held() == 0)
    {
        return ESP_OK;
    }

    /* A chip that a reset cut off in the middle of a byte keeps SDA low
       until it has been clocked to the end of that byte. No transfer runs
       yet: the managers start their chips after this. */
    bus_clear();

    uint8_t held = i2c_bus_lines_held();

    if (held == 0)
    {
        ESP_LOGI(TAG, "a line was low at the start (a chip cut off in a "
                 "transfer); freed by a bus clear");
        return ESP_OK;
    }

    return held_report(held);
}

esp_err_t i2c_bus_stop(void)
{
    return ESP_OK; /* the bus lives for the life of the firmware */
}

i2c_master_bus_handle_t i2c_bus_handle(void)
{
    return s_bus;
}

esp_err_t i2c_bus_add_device(uint8_t addr, uint32_t speed_hz,
                             i2c_master_dev_handle_t *out)
{
    if (s_bus == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t cfg =
    {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = speed_hz,
    };

    return i2c_master_bus_add_device(s_bus, &cfg, out);
}

esp_err_t i2c_bus_probe(uint8_t addr)
{
    if (s_bus == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    return i2c_master_probe(s_bus, addr, 50);
}
