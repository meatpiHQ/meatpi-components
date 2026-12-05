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
 * @file first_setup_settings.c
 * @brief The `first_setup` settings component: {cli}, v1. The mode itself
 *        has no setting: its numbers are constants (first_setup_private.h),
 *        part of what was assessed. `cli` decides whether the `setup`
 *        console command is registered (standard 6b).
 */
#include "first_setup.h"

#include <stdbool.h>

#include "esp_attr.h"
#include "esp_log.h"

#include "cJSON.h"

#include "settings_manager.h"

#include "first_setup_private.h"

static const char *TAG = "first_setup";

static const settings_field_t FIELDS[] =
{
    SETTINGS_BOOL("cli", true),
};

static esp_err_t on_apply(const cJSON *settings)
{
    if (!cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(settings, "cli")))
    {
        static bool s_cli_registered EXT_RAM_BSS_ATTR;

        if (s_cli_registered)
        {
            return ESP_OK;
        }

        if (first_setup_register_cli() == ESP_OK)
        {
            s_cli_registered = true;
        }
        else
        {
            /* the button does everything the command does */
            ESP_LOGW(TAG, "the console command `setup` is not registered (the "
                     "command table is full)");
        }
    }

    return ESP_OK;
}

esp_err_t fs_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name = "first_setup",
        .version = 1,
        .fields = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply = on_apply,
    };

    return settings_manager_register(&DESC);
}
