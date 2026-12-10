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
 * @file sleep_manager_http.c
 * @brief The optional /api/sleep status route (§9.1): the UI's
 *        "sleep armed / countdown" banner reads this (`pending` and
 *        `sleep_in_s` since 2026-10-06: which rule sleeps the device
 *        first, the sleep delay or the critical floor, and when), and
 *        POST /api/sleep/hold, the "keep awake" button (same day).
 *        A client's requests (Ali, 2026-12-01: Home Assistant, apps):
 *        POST and DELETE /api/sleep/keep_awake (a lease over the sleep
 *        delay) and POST /api/sleep/now (sleep, with a wake time or
 *        without).
 */
#include <stdio.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "http_server_manager.h"

#include "sleep_manager.h"

static const char *TAG = "sleep_manager";

static const char *state_str(sleep_manager_state_t st)
{
    switch (st)
    {
        case SLEEP_MANAGER_LOW_VOLTAGE:  return "low_voltage";
        case SLEEP_MANAGER_SLEEPING:     return "sleeping";
        case SLEEP_MANAGER_WAKE_PENDING: return "wake_pending";
        default:                         return "normal";
    }
}

static const char *pending_str(sleep_manager_pending_t p)
{
    switch (p)
    {
        case SLEEP_MANAGER_PENDING_DELAY:    return "delay";
        case SLEEP_MANAGER_PENDING_CRITICAL: return "critical";
        case SLEEP_MANAGER_PENDING_REQUEST:  return "request";
        default:                             return "none";
    }
}

static int status_json(char *body, size_t len)
{
    sleep_manager_status_t st;

    (void)sleep_manager_status(&st);
    return snprintf(body, len,
                    "{\"enabled\":%s,\"state\":\"%s\",\"voltage\":%.2f,"
                    "\"sleep_v\":%.2f,\"wake_v\":%.2f,\"naps\":%lu,"
                    "\"pending\":\"%s\",\"sleep_in_s\":%lu,"
                    "\"critical_v\":%.2f,\"critical_s\":%lu,"
                    "\"hold_s\":%lu,\"holds_left\":%u,\"holds_max\":%u,"
                    "\"activity_s\":%lu,\"activity_why\":\"%s\","
                    "\"keep_awake_s\":%lu,\"keep_awake_by\":\"%s\","
                    "\"keep_awake_poll\":%s,"
                    "\"wake_after_s\":%lu,\"request_by\":\"%s\","
                    "\"short_wake\":%s,\"short_wake_s\":%lu,"
                    "\"alert_wakes\":%u,\"battery_low\":%s,"
                    "\"battery_low_v\":%.2f,\"battery_low_last\":{"
                    "\"volts\":%.2f,\"time\":%lld},"
                    "\"protect\":{\"active\":%s,"
                    "\"volts\":%.2f,\"time\":%lld,\"count\":%lu}}",
                    st.enabled ? "true" : "false", state_str(st.state),
                    st.voltage, st.sleep_v, st.wake_v,
                    (unsigned long)st.naps,
                    pending_str(st.pending), (unsigned long)st.sleep_in_s,
                    st.critical_v, (unsigned long)st.critical_s,
                    (unsigned long)st.hold_s, (unsigned)st.holds_left,
                    (unsigned)st.holds_max, (unsigned long)st.activity_s,
                    st.activity_why != NULL ? st.activity_why : "",
                    (unsigned long)st.keep_awake_s, st.keep_awake_by,
                    st.keep_awake_poll ? "true" : "false",
                    (unsigned long)st.wake_after_s, st.request_by,
                    st.short_wake ? "true" : "false",
                    (unsigned long)st.short_wake_s, (unsigned)st.alert_wakes,
                    st.battery_low ? "true" : "false", st.battery_low_v,
                    st.low_last_v, (long long)st.low_last_time,
                    st.protect ? "true" : "false", st.protect_v,
                    (long long)st.protect_time,
                    (unsigned long)st.protect_count);
}

static esp_err_t sleep_handler(httpd_req_t *req)
{
    char body[960];

    status_json(body, sizeof(body));
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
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

/* POST /api/sleep/hold {"minutes":1..30} (no body = 10): the "keep awake"
 * button (Ali, 2026-10-06). Answers the status with the new countdown;
 * 400 out of range, 409 when nothing is counting or the three holds of
 * this boot are used (the body says which). */
static esp_err_t hold_handler(httpd_req_t *req)
{
    char buf[96];
    int minutes = 10;
    int len = httpd_req_recv(req, buf, (req->content_len < sizeof(buf) - 1)
                                           ? req->content_len
                                           : sizeof(buf) - 1);

    if (len > 0)
    {
        buf[len] = '\0';

        cJSON *in = cJSON_Parse(buf);
        const cJSON *m = cJSON_GetObjectItemCaseSensitive(in, "minutes");

        if (in == NULL || !cJSON_IsNumber(m))
        {
            cJSON_Delete(in);
            return send_error(req, "400 Bad Request", "need minutes 1..30");
        }

        minutes = m->valueint;
        cJSON_Delete(in);
    }

    if (minutes < 1 || minutes > 30)
    {
        return send_error(req, "400 Bad Request", "minutes must be 1..30");
    }

    esp_err_t err = sleep_manager_hold((uint32_t)minutes);

    if (err == ESP_ERR_NOT_ALLOWED)
    {
        return send_error(req, "409 Conflict", "hold limit reached");
    }

    if (err == ESP_ERR_INVALID_STATE)
    {
        return send_error(req, "409 Conflict", "nothing is counting");
    }

    if (err != ESP_OK)
    {
        return send_error(req, "500 Internal Server Error", esp_err_to_name(err));
    }

    return sleep_handler(req);
}

/* A request's JSON body, when it has one. 0: no body, 1: parsed into @p out
 * (the caller deletes it), -1: a body that is not a JSON object. */
static int read_body(httpd_req_t *req, cJSON **out)
{
    char buf[160];
    int len = httpd_req_recv(req, buf, (req->content_len < sizeof(buf) - 1)
                                           ? req->content_len
                                           : sizeof(buf) - 1);

    *out = NULL;

    if (len <= 0)
    {
        return 0;
    }

    buf[len] = '\0';
    *out = cJSON_Parse(buf);

    if (!cJSON_IsObject(*out))
    {
        cJSON_Delete(*out);
        *out = NULL;
        return -1;
    }

    return 1;
}

/* who asks: the body's "by" (sleep_manager keeps what is printable of it) */
static void body_by(const cJSON *in, char *by, size_t len)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(in, "by");

    snprintf(by, len, "%s", cJSON_IsString(item) ? item->valuestring : "");
}

/* POST /api/sleep/keep_awake {"seconds":1..86400,"by"?,"poll"?}: a client
 * keeps the device awake (Ali, 2026-12-01). A lease: the sleep delay waits
 * while it runs, the critical floor does not; a new call replaces it, so its
 * owner renews it. `poll` (true when left out): the car stays polled under
 * the sleep voltage while the lease runs. Answers the status; 400 out of
 * range or a `poll` that is not true or false, 409 while a sleep that was
 * asked for is about to begin, or asleep. */
static esp_err_t keep_handler(httpd_req_t *req)
{
    char by[SLEEP_MANAGER_BY_LEN * 2];
    cJSON *in = NULL;

    if (read_body(req, &in) != 1)
    {
        return send_error(req, "400 Bad Request", "need seconds 1..86400");
    }

    const cJSON *s = cJSON_GetObjectItemCaseSensitive(in, "seconds");
    bool ok = cJSON_IsNumber(s) && s->valuedouble >= 1 &&
              s->valuedouble <= 86400;
    uint32_t seconds = ok ? (uint32_t)s->valuedouble : 0;
    const cJSON *pl = cJSON_GetObjectItemCaseSensitive(in, "poll");
    bool poll_ok = pl == NULL || cJSON_IsBool(pl);
    bool poll = pl == NULL || cJSON_IsTrue(pl); /* on unless it says no */

    body_by(in, by, sizeof(by));
    cJSON_Delete(in);

    if (!ok)
    {
        return send_error(req, "400 Bad Request", "seconds must be 1..86400");
    }

    if (!poll_ok)
    {
        return send_error(req, "400 Bad Request", "poll must be true or false");
    }

    esp_err_t err = sleep_manager_keep_awake(seconds, by, poll);

    if (err == ESP_ERR_NOT_ALLOWED)
    {
        return send_error(req, "409 Conflict", "going to sleep");
    }

    if (err == ESP_ERR_INVALID_STATE)
    {
        return send_error(req, "409 Conflict", "asleep or not started");
    }

    if (err != ESP_OK)
    {
        return send_error(req, "400 Bad Request", "seconds must be 1..86400");
    }

    return sleep_handler(req);
}

/* DELETE /api/sleep/keep_awake: the lease ends now (200 with none too). */
static esp_err_t keep_end_handler(httpd_req_t *req)
{
    if (sleep_manager_keep_awake_end() != ESP_OK)
    {
        return send_error(req, "409 Conflict", "asleep or not started");
    }

    return sleep_handler(req);
}

/* POST /api/sleep/now {"wake_after_s"?:10..604800,"by"?} (no body = no wake
 * time): a client puts the device to sleep (Ali, 2026-12-01), whatever the
 * `enabled` setting says. Answers the status (`pending` is `request`, the
 * entry a few seconds away); 400 out of range, 409 with the reason
 * otherwise: no wake time while the battery is not under the wake voltage
 * (nothing would wake the device), firmware being written, asleep. */
static esp_err_t now_handler(httpd_req_t *req)
{
    char by[SLEEP_MANAGER_BY_LEN * 2] = "";
    cJSON *in = NULL;
    uint32_t wake_after_s = 0;
    int got = read_body(req, &in);

    if (got < 0)
    {
        return send_error(req, "400 Bad Request", "the body is not JSON");
    }

    if (got == 1)
    {
        const cJSON *w = cJSON_GetObjectItemCaseSensitive(in, "wake_after_s");
        bool bad = w != NULL && (!cJSON_IsNumber(w) || w->valuedouble < 0 ||
                                 w->valuedouble > 604800);

        wake_after_s = (w != NULL && !bad) ? (uint32_t)w->valuedouble : 0;
        body_by(in, by, sizeof(by));
        cJSON_Delete(in);

        if (bad)
        {
            return send_error(req, "400 Bad Request",
                              "wake_after_s must be 0 or 10..604800");
        }
    }

    esp_err_t err = sleep_manager_request_sleep(wake_after_s, by);

    if (err == ESP_ERR_INVALID_ARG)
    {
        return send_error(req, "400 Bad Request",
                          "wake_after_s must be 0 or 10..604800");
    }

    if (err == ESP_ERR_NOT_ALLOWED)
    {
        return send_error(req, "409 Conflict", "the battery is not under the "
                          "wake voltage: give wake_after_s");
    }

    if (err == ESP_ERR_NOT_FINISHED)
    {
        return send_error(req, "409 Conflict", "firmware is being written");
    }

    if (err != ESP_OK)
    {
        return send_error(req, "409 Conflict", "asleep or not started");
    }

    return sleep_handler(req);
}

esp_err_t sleep_manager_register_http(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/sleep", .method = HTTP_GET,
          .handler = sleep_handler },
        { .uri = "/api/sleep/hold", .method = HTTP_POST,
          .handler = hold_handler },
        { .uri = "/api/sleep/keep_awake", .method = HTTP_POST,
          .handler = keep_handler },
        { .uri = "/api/sleep/keep_awake", .method = HTTP_DELETE,
          .handler = keep_end_handler },
        { .uri = "/api/sleep/now", .method = HTTP_POST,
          .handler = now_handler },
    };

    esp_err_t err = http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "/api/sleep registered");
    }

    return err;
}
