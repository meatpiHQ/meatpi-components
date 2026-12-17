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
 * @file event_manager_whenx.c
 * @brief A rule's `when` array judged on its own (2026-12-15), for a caller
 *        that is not a rule: the LED's status table asks "does this hold
 *        right now" every second. Pure: the live values come through a
 *        resolver (the pull values in the firmware, a stub in the host
 *        tests). The array is parsed as the `when` of a throw-away rule, so
 *        the syntax and the refusals are the rules' own.
 */
#include <stdio.h>
#include <string.h>

#include "event_manager_private.h"

esp_err_t em_eval_when(const cJSON *when, em_tpl_resolver_t res, bool *out,
                       char *err, size_t err_len)
{
    if (when == NULL || out == NULL || !cJSON_IsArray(when))
    {
        if (err != NULL && err_len > 0)
        {
            snprintf(err, err_len, "when must be an array");
        }
        return ESP_ERR_INVALID_ARG;
    }

    cJSON *rules = cJSON_CreateArray();
    cJSON *rule = cJSON_CreateObject();
    cJSON *copy = cJSON_Duplicate(when, true);

    if (rules == NULL || rule == NULL || copy == NULL)
    {
        cJSON_Delete(rules);
        cJSON_Delete(rule);
        cJSON_Delete(copy);
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddStringToObject(rule, "name", "when");
    cJSON_AddStringToObject(rule, "on", "timer.tick");
    cJSON_AddStringToObject(rule, "do", "log.note");
    cJSON_AddItemToObject(rule, "when", copy);
    cJSON_AddItemToArray(rules, rule);

    em_rule_t r;
    int n = 0;
    esp_err_t rc = em_rules_parse(rules, &r, 1, &n, err, err_len);

    cJSON_Delete(rules);
    if (rc != ESP_OK || n != 1)
    {
        return ESP_ERR_INVALID_ARG;
    }

    em_rule_state_t st;
    em_event_t none;

    memset(&st, 0, sizeof(st));
    memset(&none, 0, sizeof(none));
    *out = em_rule_when_ex(&r, &none, &st, res);
    return ESP_OK;
}
