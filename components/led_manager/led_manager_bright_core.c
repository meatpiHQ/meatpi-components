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
 * @file led_manager_bright_core.c
 * @brief The global LED brightness (2026-12-16), the pure part.
 */
#include <stdio.h>

#include "led_manager_bright_core.h"

uint8_t lm_bright_scale(uint8_t c, int pct)
{
    if (pct < LM_BRIGHT_MIN)
    {
        pct = LM_BRIGHT_MIN;
    }

    if (pct > LM_BRIGHT_MAX)
    {
        pct = LM_BRIGHT_MAX;
    }

    int out = ((int)c * pct + 50) / 100;

    if (c > 0 && out < 1)
    {
        out = 1;
    }

    return (uint8_t)out;
}

esp_err_t lm_bright_check(const cJSON *settings, char *err, size_t err_len)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(settings,
                                                         "brightness");

    if (item == NULL)
    {
        return ESP_OK;
    }

    if (!cJSON_IsNumber(item) || item->valuedouble != (double)item->valueint ||
        item->valueint < LM_BRIGHT_MIN || item->valueint > LM_BRIGHT_MAX)
    {
        snprintf(err, err_len, "brightness must be %d..%d (percent)",
                 LM_BRIGHT_MIN, LM_BRIGHT_MAX);
        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}
