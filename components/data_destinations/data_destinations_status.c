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
 * @file data_destinations_status.c
 * @brief The read-only documents of the component: the status document
 *        behind `GET /api/destinations` (links, the ABRP pacer, one row
 *        per destination with its counters) and the ABRP coverage behind
 *        `GET /api/destinations/abrp`. Moved out of data_destinations.c on
 *        2026-12-14 (that file had passed 700 lines); the table and the
 *        runtime state are borrowed under the config lock, never copied
 *        onto the caller's stack (the httpd task's).
 */
#include "data_destinations.h"

#include "esp_timer.h"

#include "autopid.h"
#include "dev_status_manager.h"
#include "mqtt_manager.h"
#include "wifi_manager.h"

#include "data_destinations_private.h"

/** One destination's row; NULL when out of memory. The caller holds the
 *  config lock. */
static cJSON *status_row(size_t i, const dd_dest_t *d, const dd_state_t *st,
                         int64_t now)
{
    cJSON *e = cJSON_CreateObject();

    if (e == NULL)
    {
        return NULL;
    }

    cJSON_AddStringToObject(e, "name", d->name);
    cJSON_AddStringToObject(e, "type", dd_type_str(d->type));
    cJSON_AddBoolToObject(e, "enabled", d->enabled);
    cJSON_AddStringToObject(e, "url", d->url);
    cJSON_AddNumberToObject(e, "period_s", (double)d->period_s);
    cJSON_AddStringToObject(e, "auth", dd_auth_str(d->auth));
    cJSON_AddBoolToObject(e, "has_token", d->auth_token[0] != '\0');
    cJSON_AddBoolToObject(e, "has_api_key", d->api_key[0] != '\0');
    cJSON_AddStringToObject(e, "cert_set", d->cert_set);
    cJSON_AddStringToObject(e, "networks", d->networks);
    cJSON_AddBoolToObject(e, "on_network",
                          wifi_manager_sta_on_network(d->networks));
    /* the row's "when to send" rules (2026-12-14) and what they held back */
    cJSON_AddBoolToObject(e, "only_car_online", d->only_car_online);
    cJSON_AddBoolToObject(e, "only_on_change", d->only_on_change);
    /* the connection that stays open (2026-12-16): no `connection` on a row
       that connects for each send, `keep_open` or not */
    cJSON_AddBoolToObject(e, "keep_open", d->keep_open);

    cJSON *conn = dd_conn_json(i);

    if (conn != NULL)
    {
        cJSON_AddItemToObject(e, "connection", conn);
    }

    cJSON_AddNumberToObject(e, "success", (double)st->success);
    cJSON_AddNumberToObject(e, "fail", (double)st->fail);
    cJSON_AddNumberToObject(e, "skipped_offline",
                            (double)st->skipped_offline);
    cJSON_AddNumberToObject(e, "skipped_network",
                            (double)st->skipped_network);
    cJSON_AddNumberToObject(e, "skipped_car_silent",
                            (double)st->skipped_car);
    cJSON_AddNumberToObject(e, "skipped_unchanged",
                            (double)st->skipped_same);
    cJSON_AddNumberToObject(e, "consecutive_failures",
                            (double)st->consec_failures);
    cJSON_AddNumberToObject(e, "backoff_s", (double)(st->backoff_ms / 1000));

    int64_t in_us = st->next_due_us > now ? st->next_due_us - now : 0;

    cJSON_AddNumberToObject(e, "next_in_s", (double)(in_us / 1000000));
    cJSON_AddNumberToObject(e, "last_status", st->last_status);
    cJSON_AddStringToObject(e, "last_error", st->last_error);
    cJSON_AddStringToObject(e, "last_error_time", st->last_error_time);
    cJSON_AddStringToObject(e, "last_ok_time", st->last_ok_time);
    cJSON_AddBoolToObject(e, "full_sent", st->settings_sent);
    return e;
}

esp_err_t data_destinations_status(cJSON **out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out = NULL;

    if (!dd_config_is_configured())
    {
        return ESP_ERR_INVALID_STATE;
    }

    cJSON *o = cJSON_CreateObject();

    if (o == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddBoolToObject(o, "running", dd_poster_running());
    cJSON_AddBoolToObject(o, "network", dev_status_manager_any_set(
                                            DEV_STATUS_NETWORK_CONNECTED_MASK));
    cJSON_AddBoolToObject(o, "mqtt", mqtt_manager_connected());
    /* what the rule "only while the car answers" waits for (2026-12-14) */
    cJSON_AddBoolToObject(o, "car_online", autopid_ecu_online());

    /* the station's network (2026-11-08): what "active on" is compared
       against; "" without a station session */
    {
        char ssid[33] = "";

        (void)wifi_manager_get_sta_ssid(ssid, sizeof(ssid));
        cJSON_AddStringToObject(o, "ssid", ssid);
    }

    cJSON *pace = cJSON_AddObjectToObject(o, "abrp_pacer");
    int64_t now = esp_timer_get_time();

    if (pace != NULL)
    {
        int64_t last_start_us = 0;
        uint32_t waits = 0;
        uint32_t waited_ms = 0;

        dd_abrp_pacer_get(&last_start_us, &waits, &waited_ms);

        int64_t age_s = last_start_us > 0 ? (now - last_start_us) / 1000000
                                          : -1;

        cJSON_AddNumberToObject(pace, "gap_ms", DD_ABRP_MIN_GAP_MS);
        cJSON_AddNumberToObject(pace, "waits", (double)waits);
        cJSON_AddNumberToObject(pace, "waited_ms", (double)waited_ms);
        cJSON_AddNumberToObject(pace, "last_request_age_s", (double)age_s);
    }

    cJSON *arr = cJSON_CreateArray();

    /* borrow the table under the lock: no 10 KB copy on the httpd stack */
    dd_config_lock();

    const dd_config_t *cfg = dd_config_peek();

    cJSON_AddBoolToObject(o, "enabled", cfg->enabled);

    for (size_t i = 0; arr != NULL && i < cfg->n; i++)
    {
        cJSON *e = status_row(i, &cfg->dest[i], dd_state_peek(i), now);

        if (e == NULL)
        {
            break;
        }

        cJSON_AddItemToArray(arr, e);
    }

    dd_config_unlock();

    if (arr != NULL)
    {
        cJSON_AddItemToObject(o, "destinations", arr);
    }

    *out = o;
    return ESP_OK;
}

esp_err_t data_destinations_abrp_coverage(cJSON **out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out = NULL;

    cJSON *snap = NULL;

    if (autopid_snapshot(&snap) != ESP_OK || snap == NULL)
    {
        snap = cJSON_CreateObject();
    }

    cJSON *o = dd_abrp_coverage(snap);

    cJSON_Delete(snap);

    if (o == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddNumberToObject(o, "period_floor_s", DD_ABRP_MIN_PERIOD_S);
    cJSON_AddNumberToObject(o, "request_gap_ms", DD_ABRP_MIN_GAP_MS);
    *out = o;
    return ESP_OK;
}
