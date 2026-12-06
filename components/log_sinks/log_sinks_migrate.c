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
 * @file log_sinks_migrate.c
 * @brief The settings document of an older version made the current one
 *        (on_migrate's document step). Pure: cJSON only, host-tested.
 */
#include "cJSON.h"

#include "log_sinks_private.h"

esp_err_t ls_settings_migrate(uint32_t from_version, cJSON *settings)
{
    if (!cJSON_IsObject(settings))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (from_version >= 2 ||
        cJSON_GetObjectItemCaseSensitive(settings, "tcp_allow_lan") != NULL)
    {
        return ESP_OK;
    }

    /* version 1 had no tcp_allow_lan and the tail server answered every
       network. A unit that has the server switched on keeps that; one
       that has it off gets what a new unit has (the unit's own access
       point and USB link only) */
    bool was_on = cJSON_IsTrue(
        cJSON_GetObjectItemCaseSensitive(settings, "tcp_enabled"));

    return (cJSON_AddBoolToObject(settings, "tcp_allow_lan", was_on) != NULL)
               ? ESP_OK : ESP_ERR_NO_MEM;
}
