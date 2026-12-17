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
 * @file led_manager_http_status.c
 * @brief GET /api/led (the layer on show and the status table's state) and
 *        POST /api/led/try (a timed preview), 2026-12-15. The routes are
 *        registered by led_manager_http.c.
 *
 * GET answer: {priority: idle|status|alert|critical, mode, r, g, b, brightness,
 *   status: {enabled, row, name, error_rows: [{row, error}]}}. `priority` is
 * the layer the LED shows; r, g, b are that layer's own colour, NOT scaled by
 * `brightness` (percent, 2026-12-16: the output stage scales). `status.row`
 * is the table row that holds right now
 * (0-based, -1 = none), even when an alert or the firmware update is on top;
 * `error_rows` are rows whose `when` does not parse (skipped), 0-based.
 */
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#include "led_manager.h"
#include "led_manager_http.h"
#include "led_manager_private.h"
#include "led_manager_status_core.h"

static const char *prio_name(led_manager_prio_t prio)
{
    switch (prio)
    {
        case LED_MANAGER_PRIO_STATUS:   return "status";
        case LED_MANAGER_PRIO_NOTICE:   return "notice";
        case LED_MANAGER_PRIO_ALERT:    return "alert";
        case LED_MANAGER_PRIO_CRITICAL: return "critical";
        default:                        return "idle";
    }
}

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *o)
{
    char *text = (o != NULL) ? cJSON_PrintUnformatted(o) : NULL;
    esp_err_t err;

    cJSON_Delete(o);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    if (text == NULL)
    {
        return httpd_resp_send(req, "{\"error\":\"out of memory\"}",
                               HTTPD_RESP_USE_STRLEN);
    }
    err = httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN);
    cJSON_free(text);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status,
                            const char *sentence)
{
    cJSON *o = cJSON_CreateObject();

    if (o != NULL)
    {
        cJSON_AddStringToObject(o, "error", sentence);
    }
    return send_json(req, status, o);
}

esp_err_t lm_http_get(httpd_req_t *req)
{
    led_manager_prio_t  prio;
    led_manager_state_t state;
    cJSON *o = cJSON_CreateObject();

    if (o == NULL)
    {
        return send_json(req, "200 OK", NULL);
    }
    if (led_manager_active(&prio, &state) == ESP_OK)
    {
        cJSON_AddStringToObject(o, "priority", prio_name(prio));
        cJSON_AddStringToObject(o, "mode", lm_status_mode_name(state.mode));
        cJSON_AddNumberToObject(o, "r", state.r);
        cJSON_AddNumberToObject(o, "g", state.g);
        cJSON_AddNumberToObject(o, "b", state.b);
    }
    else
    {
        cJSON_AddNullToObject(o, "priority");
    }

    cJSON_AddNumberToObject(o, "brightness", lm_settings_brightness());

    cJSON *status = lm_status_json();

    if (status != NULL)
    {
        cJSON_AddItemToObject(o, "status", status);
    }
    return send_json(req, "200 OK", o);
}

/* POST /api/led/try {"r","g","b"[,"mode"][,"seconds":1..10]} */
esp_err_t lm_http_try(httpd_req_t *req)
{
    char buf[160];
    char err[64];
    led_manager_state_t st;
    int seconds = 0;
    int len = httpd_req_recv(req, buf,
                             (req->content_len < sizeof(buf) - 1)
                                 ? req->content_len : sizeof(buf) - 1);

    if (len <= 0)
    {
        return send_error(req, "400 Bad Request", "missing body");
    }
    buf[len] = '\0';

    cJSON *in = cJSON_Parse(buf);
    esp_err_t rc = (in != NULL)
                       ? lm_try_parse(in, &st, &seconds, err, sizeof(err))
                       : ESP_ERR_INVALID_ARG;

    if (in == NULL)
    {
        snprintf(err, sizeof(err), "the body must be a JSON object");
    }
    cJSON_Delete(in);
    if (rc != ESP_OK)
    {
        return send_error(req, "400 Bad Request", err);
    }
    if (lm_status_try(&st, seconds) != ESP_OK)
    {
        return send_error(req, "503 Service Unavailable",
                          "the LED is not running (disabled in settings or "
                          "the unit is going to sleep)");
    }

    cJSON *o = cJSON_CreateObject();

    if (o != NULL)
    {
        cJSON_AddBoolToObject(o, "ok", true);
        cJSON_AddNumberToObject(o, "seconds", seconds);
    }
    return send_json(req, "200 OK", o);
}
