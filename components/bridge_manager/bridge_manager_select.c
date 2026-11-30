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
 * @file bridge_manager_select.c
 * @brief A bridge row's `can_ids` (2026-11-30). No FreeRTOS call of its
 *        own, host-tested.
 *
 *        A bridge gets the whole stream of each of its ends. A client that
 *        wants twenty CAN IDs of a bus that carries a thousand frames a
 *        second got them all, over WiFi, and threw the rest away. The row
 *        now carries a text that names the part it wants. This component
 *        does not read the text: the endpoint that takes one does (the
 *        `can` jack: a list of CAN IDs), through two optional members of
 *        bridge_endpoint_t, `select_check` for the settings validator and
 *        `subscribe_sel` in place of `subscribe`.
 */
#include "bridge_manager_select.h"

#include <stdio.h>
#include <string.h>

static const char *str_of(const cJSON *item, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(item, key);

    return cJSON_IsString(v) ? v->valuestring : "";
}

/** The end of a row that takes a selection, NULL when neither does. */
static const bridge_endpoint_t *taker(const bridge_endpoint_t *a,
                                      const bridge_endpoint_t *b)
{
    if (a != NULL && a->select_check != NULL && a->subscribe_sel != NULL)
    {
        return a;
    }

    if (b != NULL && b->select_check != NULL && b->subscribe_sel != NULL)
    {
        return b;
    }

    return NULL;
}

esp_err_t bm_select_validate(const cJSON *bridges, bm_select_lookup_fn lookup,
                             char *err, size_t err_len)
{
    const cJSON *item = NULL;

    if (lookup == NULL)
    {
        return ESP_OK;
    }

    cJSON_ArrayForEach(item, bridges)
    {
        const char *spec = str_of(item, "can_ids");
        const char *name = str_of(item, "name");
        char why[96] = "";

        if (spec[0] == '\0')
        {
            continue;
        }

        const bridge_endpoint_t *ep = taker(lookup(str_of(item, "a")),
                                            lookup(str_of(item, "b")));

        if (ep == NULL)
        {
            snprintf(err, err_len, "%s: a list of CAN IDs needs the CAN bus "
                     "at one end", name);
            return ESP_ERR_INVALID_ARG;
        }

        if (ep->select_check(spec, why, sizeof(why)) != ESP_OK)
        {
            snprintf(err, err_len, "%s: %s", name, why);
            return ESP_ERR_INVALID_ARG;
        }
    }

    return ESP_OK;
}

static esp_err_t subscribe_one(const bridge_endpoint_t *ep, QueueHandle_t q,
                               const char *spec, bool takes)
{
    return takes ? ep->subscribe_sel(q, spec) : ep->subscribe(q);
}

esp_err_t bm_select_subscribe(const bridge_endpoint_t *a, QueueHandle_t qa,
                              const bridge_endpoint_t *b, QueueHandle_t qb,
                              const char *spec, bool *unused)
{
    bool wanted = (spec != NULL && spec[0] != '\0');
    const bridge_endpoint_t *ep = wanted ? taker(a, b) : NULL;
    esp_err_t err = subscribe_one(a, qa, spec, ep == a);

    *unused = wanted && ep == NULL;

    if (err != ESP_OK)
    {
        return err;
    }

    err = subscribe_one(b, qb, spec, ep == b);

    if (err != ESP_OK)
    {
        a->unsubscribe(qa);
    }

    return err;
}
