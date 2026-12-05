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
 * @file security_log_settings.c
 * @brief The `security_log` settings component: {cli}, v1. The log has no
 *        switch: what it records is not the owner's to turn off from a
 *        page that an attacker may have reached. `cli` decides whether the
 *        `seclog` console command is registered (standard 6b).
 */
#include "security_log.h"

#include <stdbool.h>

#include "esp_attr.h"

#include "cJSON.h"

#include "settings_manager.h"

#include "security_log_private.h"

static const settings_field_t FIELDS[] =
{
    SETTINGS_BOOL("cli", true),
};

static esp_err_t on_apply(const cJSON *settings)
{
    if (!cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(settings, "cli")))
    {
        static bool s_cli_registered EXT_RAM_BSS_ATTR;

        if (!s_cli_registered && security_log_register_cli() == ESP_OK)
        {
            s_cli_registered = true;
        }
    }

    return ESP_OK;
}

esp_err_t sl_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name = "security_log",
        .version = 1,
        .fields = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply = on_apply,
    };

    return settings_manager_register(&DESC);
}
