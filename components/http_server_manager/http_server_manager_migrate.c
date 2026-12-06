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
 * @file http_server_manager_migrate.c
 * @brief The settings document between its versions and the rule a
 *        document must meet. PURE (cJSON only), host-tested: what becomes
 *        of the password a version 1 document held is the caller's job
 *        (http_server_manager_settings.c).
 */
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_err.h"

#include "http_server_manager_private.h"

#define KEY_PASSWORD "auth_password"

esp_err_t hsm_settings_migrate(uint32_t from_version, cJSON *settings,
                               char *clear_out, size_t clear_len)
{
    esp_err_t err = ESP_OK;

    if (clear_out != NULL && clear_len > 0)
    {
        clear_out[0] = '\0';
    }

    if (settings == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (from_version >= 2)
    {
        return ESP_OK;
    }

    /* version 1 kept the password in clear: it leaves the document
       whatever the caller does with it */
    cJSON *pw = cJSON_DetachItemFromObjectCaseSensitive(settings,
                                                        KEY_PASSWORD);

    if (cJSON_IsString(pw) && pw->valuestring != NULL &&
        pw->valuestring[0] != '\0')
    {
        size_t len = strlen(pw->valuestring);

        if (clear_out != NULL && len < clear_len)
        {
            memcpy(clear_out, pw->valuestring, len + 1);
        }
        else if (clear_out != NULL)
        {
            err = ESP_ERR_INVALID_SIZE;
        }

        /* the copy in the document does not stay in freed memory */
        memset(pw->valuestring, 0, len);
    }

    cJSON_Delete(pw);
    return err;
}

esp_err_t hsm_settings_check(const cJSON *settings, char *err,
                             size_t err_len)
{
    const cJSON *pw = cJSON_GetObjectItemCaseSensitive(settings,
                                                       KEY_PASSWORD);

    /* a client written for version 1. A page still in a browser's cache
       sends the key empty with every save: that is let through (the
       schema allows a key it does not know, and an empty one holds
       nothing) */
    if (cJSON_IsString(pw) && pw->valuestring != NULL &&
        pw->valuestring[0] != '\0')
    {
        if (err != NULL && err_len > 0)
        {
            snprintf(err, err_len, "auth_password is no setting any more: "
                     "the password is set with POST /api/auth/password");
        }

        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}
