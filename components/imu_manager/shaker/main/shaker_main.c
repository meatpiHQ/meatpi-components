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
 * @file shaker_main.c
 * @brief imu_shaker: the bench instrument that shakes a unit's motion
 *        sensor (README.md). Brings up the console, the chip and the
 *        player, then serves the command line for good.
 *
 * Nothing here stops the start: with the chip absent the command line
 * still comes up, so `scan` and `status` can say what is wrong.
 */
#include "esp_log.h"
#include "sdkconfig.h"

#include "shaker_cmd.h"
#include "shaker_console.h"
#include "shaker_exec.h"
#include "shaker_player.h"
#include "tm6605.h"

static const char *TAG = "shaker";

void app_main(void)
{
    static char line[SHAKER_LINE_MAX + 2];
    const tm6605_config_t chip =
    {
        .sda_gpio = CONFIG_SHAKER_I2C_SDA_GPIO,
        .scl_gpio = CONFIG_SHAKER_I2C_SCL_GPIO,
        .scl_hz = CONFIG_SHAKER_I2C_HZ,
        .address = CONFIG_SHAKER_TM6605_ADDR,
    };

    shaker_console_init();
    tm6605_init(&chip);

    if (shaker_player_init(CONFIG_SHAKER_LED_GPIO) != ESP_OK)
    {
        ESP_LOGE(TAG, "no player task: play commands will answer prog_empty");
    }

    if (tm6605_present())
    {
        ESP_LOGI(TAG, "imu_shaker %s ready, TM6605 at 0x%02X", SHAKER_FW_VERSION,
                 CONFIG_SHAKER_TM6605_ADDR);
    }
    else
    {
        ESP_LOGW(TAG, "imu_shaker %s ready, NO TM6605 at 0x%02X (SDA %d, SCL %d): see `scan`",
                 SHAKER_FW_VERSION, CONFIG_SHAKER_TM6605_ADDR, CONFIG_SHAKER_I2C_SDA_GPIO,
                 CONFIG_SHAKER_I2C_SCL_GPIO);
    }

    for (;;)
    {
        shaker_err_t err = shaker_console_read_line(line, sizeof(line));

        shaker_exec_line(line, err);
    }
}
