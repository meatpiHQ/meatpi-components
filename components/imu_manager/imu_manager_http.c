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
 * @file imu_manager_http.c
 * @brief The optional /api/imu routes (§9.1: feature components register
 *        their own domain routes), main calls imu_manager_register_http()
 *        only in HTTP compositions, so the chip code carries no HTTP
 *        dependency. Documented in components/HTTP_API.md §6e.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "http_server_manager.h"

#include "imu_manager.h"
#include "imu_manager_private.h"

static const char *TAG = "imu_manager";

#define BODY_MAX 1024

/* ---- the answer, piece by piece ------------------------------------------------ */

typedef struct
{
    char   buf[BODY_MAX];
    size_t len;
} body_t;

static void put(body_t *b, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void put(body_t *b, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);

    int n = vsnprintf(b->buf + b->len, sizeof(b->buf) - b->len, fmt, ap);

    va_end(ap);

    if (n > 0)
    {
        b->len += (size_t)n;

        if (b->len >= sizeof(b->buf))
        {
            b->len = sizeof(b->buf) - 1; /* the longest answer is 800 B */
        }
    }
}

static void put_xyz(body_t *b, const char *key, const float v[3], int digits)
{
    put(b, ",\"%s\":{\"x\":%.*f,\"y\":%.*f,\"z\":%.*f}", key, digits,
        (double)v[0], digits, (double)v[1], digits, (double)v[2]);
}

/** {"g":0.42,"axes":4,"age_s":12}; g is null when it was not known. */
static void put_bump(body_t *b)
{
    imu_manager_event_t e;

    if (!imu_manager_last_bump(&e))
    {
        put(b, ",\"bump\":null");
        return;
    }

    char g[12] = "null";

    if (e.strength_g > 0.0f)
    {
        snprintf(g, sizeof(g), "%.2f", (double)e.strength_g);
    }

    put(b, ",\"bump\":{\"g\":%s,\"axes\":%u,\"age_s\":%" PRIu32 "}", g,
        (unsigned)e.wom_axes, (esp_log_timestamp() - e.uptime_ms) / 1000u);
}

static void put_level(body_t *b)
{
    static const char *const NAME[] =
        { "none", "measuring", "level", "ready" };
    imu_manager_level_t v;

    imu_manager_level_status(&v);
    put(b, ",\"level\":{\"state\":\"%s\",\"progress\":%u,\"moving\":%s,"
        "\"failed\":%s,\"starts\":%u,\"bend\":%s,\"time\":%" PRId64 "}", NAME[v.state],
        (unsigned)v.progress, v.moving ? "true" : "false",
        v.failed ? "true" : "false", (unsigned)v.starts,
        v.bend ? "true" : "false", v.time);
}

static void put_car(body_t *b, const imu_manager_reading_t *r)
{
    if (!r->yaw_valid)
    {
        put(b, ",\"car\":null");
        return;
    }

    put(b, ",\"car\":{\"yaw_rate\":%.2f", (double)r->yaw_rate);

    if (r->car_valid)
    {
        put(b, ",\"accel\":%.3f,\"corner\":%.3f,\"pitch\":%.2f,\"roll\":%.2f}",
            (double)r->push, (double)r->corner, (double)r->pitch,
            (double)r->roll);
    }
    else
    {
        put(b, ",\"accel\":null,\"corner\":null,\"pitch\":null,\"roll\":null}");
    }
}

static void put_streams(body_t *b)
{
    static const char *const NAME[IMU_LINKS] = { "websocket", "bluetooth" };
    imu_live_stats_t live;

    imu_live_stats(&live);
    put(b, ",\"samples\":%" PRIu32 ",\"errors\":%" PRIu32 ",\"late\":%" PRIu32
        ",\"streams\":{", live.samples, live.errors, live.late);

    for (int i = 0; i < IMU_LINKS; i++)
    {
        imu_stream_stats_t st;

        imu_stream_stats(i, &st);
        put(b, "%s\"%s\":{\"listening\":%s,\"frames\":%" PRIu32
            ",\"samples\":%" PRIu32 ",\"dropped\":%" PRIu32 "}",
            (i == 0) ? "" : ",", NAME[i], st.listening ? "true" : "false",
            st.frames, st.samples, st.dropped);
    }

    put(b, "}");
}

static esp_err_t send_error(httpd_req_t *req, const char *status,
                            const char *msg)
{
    char body[96];

    snprintf(body, sizeof(body), "{\"error\":\"%s\"}", msg);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

/* ---- GET /api/imu ------------------------------------------------------------------ */

static esp_err_t imu_handler(httpd_req_t *req)
{
    const imu_settings_t *c = imu_settings_config();
    imu_manager_activity_t act = imu_manager_activity();
    imu_manager_reading_t r = { 0 };
    const bool live = imu_live_running();
    const bool fresh = live && imu_manager_read_live(&r) == ESP_OK;
    bool accel = fresh;
    bool temp = fresh;
    body_t b = { .len = 0 };

    if (!live)
    {
        r.uptime_us = esp_timer_get_time();
        accel = imu_manager_read_accel(&r.accel[0], &r.accel[1],
                                       &r.accel[2]) == ESP_OK;
        temp = imu_manager_read_temp(&r.temp) == ESP_OK;
    }

    put(&b, "{\"activity\":\"%s\"",
        (act == IMU_MANAGER_ACTIVE) ? "active" :
        (act == IMU_MANAGER_STATIONARY) ? "stationary" : "unknown");

    if (accel)
    {
        put_xyz(&b, "accel", r.accel, 3);
    }
    else
    {
        put(&b, ",\"accel\":null");
    }

    if (temp)
    {
        put(&b, ",\"temp\":%.1f", (double)r.temp);
    }
    else
    {
        put(&b, ",\"temp\":null");
    }

    put(&b, ",\"live\":%s", live ? "true" : "false");

    if (live)
    {
        if (fresh)
        {
            put(&b, ",\"ts_ms\":%" PRId64, r.uptime_us / 1000);
            put_xyz(&b, "gyro", r.gyro, 2);
        }
        else
        {
            put(&b, ",\"ts_ms\":null,\"gyro\":null");
        }

        put(&b, ",\"rate\":%u,\"accel_range\":%u,\"gyro_range\":%u",
            (unsigned)c->live_rate, (unsigned)c->accel_range,
            (unsigned)c->gyro_range);
        put_level(&b);
        put_car(&b, &r);
    }

    put_bump(&b);

    if (live)
    {
        put_streams(&b);
    }

    put(&b, "}");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, b.buf, (ssize_t)b.len);
}

/* ---- POST /api/imu/level {"action":"measure"|"cancel"|"clear"} ------------------------ */

static esp_err_t level_handler(httpd_req_t *req)
{
    static const struct
    {
        const char *name;
        esp_err_t (*run)(void);
    } ACTIONS[] =
    {
        { "measure", imu_manager_level_measure },
        { "cancel",  imu_manager_level_cancel },
        { "clear",   imu_manager_level_clear },
    };
    char buf[96];
    size_t want = (req->content_len < sizeof(buf) - 1) ? req->content_len
                                                       : sizeof(buf) - 1;
    int len = (want > 0) ? httpd_req_recv(req, buf, want) : 0;
    esp_err_t (*run)(void) = NULL;

    if (len > 0)
    {
        buf[len] = '\0';

        cJSON *in = cJSON_Parse(buf);
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(in, "action");

        for (size_t i = 0; i < sizeof(ACTIONS) / sizeof(ACTIONS[0]); i++)
        {
            if (cJSON_IsString(a) && strcmp(a->valuestring,
                                            ACTIONS[i].name) == 0)
            {
                run = ACTIONS[i].run;
            }
        }

        cJSON_Delete(in);
    }

    if (run == NULL)
    {
        return send_error(req, "400 Bad Request",
                          "action must be measure, cancel or clear");
    }

    esp_err_t err = run();

    if (err == ESP_ERR_INVALID_STATE)
    {
        return send_error(req, "409 Conflict",
                          imu_live_running()
                              ? "the motion sensor does not answer"
                              : "the live data is off (setting live)");
    }

    if (err != ESP_OK)
    {
        return send_error(req, "500 Internal Server Error",
                          esp_err_to_name(err));
    }

    return imu_handler(req);
}

esp_err_t imu_manager_register_http(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/imu", .method = HTTP_GET, .handler = imu_handler },
        { .uri = "/api/imu/level", .method = HTTP_POST,
          .handler = level_handler },
    };

    esp_err_t err = http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "/api/imu registered");
    }

    return err;
}
