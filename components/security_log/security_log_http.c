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
 * @file security_log_http.c
 * @brief `GET /api/security/log`: the records, newest first, and the log's
 *        own numbers. Read only: no route erases the log or writes to it.
 *        Behind the admin gate like every /api route.
 *
 *        `?limit=N` gives the N newest (default and most: all 384),
 *        `?class=access`, `?class=change` or `?class=data` one class alone.
 *
 *        `you` is the address of the one who asks, written as a record of
 *        his would name him (`who`): a page can then tell the changes it
 *        made itself from the ones that came from elsewhere.
 */
#include "security_log.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "http_server_manager.h"
#include "rtc_manager.h"

#include "security_log_core.h"
#include "security_log_private.h"

static const char *TAG = "security_log";

#define SL_HTTP_MAX  (SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY)
#define SL_HTTP_LINE 512 /* one record as JSON, both texts escaped in full */

/** A record's text as a JSON string's inside. The texts are printable
 *  ASCII (sl_make); a quote and a backslash are the two to escape. */
static void json_text(const char *in, char *out, size_t cap)
{
    size_t n = 0;

    for (; *in != '\0' && n + 2 < cap; in++)
    {
        if (*in == '"' || *in == '\\')
        {
            out[n++] = '\\';
        }

        out[n++] = *in;
    }

    out[n] = '\0';
}

void sl_iso(uint32_t epoch, char out[24])
{
    struct tm utc;
    time_t    t = (time_t)epoch;

    out[0] = '\0';

    if (epoch != 0 && gmtime_r(&t, &utc) != NULL)
    {
        (void)strftime(out, 24, "%Y-%m-%dT%H:%M:%SZ", &utc);
    }
}

static int entry_json(const security_log_entry_t *e, bool first, char *line,
                      size_t cap)
{
    char who[2 * SECURITY_LOG_WHO_LEN];
    char detail[2 * SECURITY_LOG_DETAIL_LEN];
    char iso[24];

    json_text(e->who, who, sizeof(who));
    json_text(e->detail, detail, sizeof(detail));
    sl_iso(e->time, iso);

    return snprintf(line, cap,
                    "%s{\"seq\":%" PRIu32 ",\"class\":\"%s\",\"event\":\"%s\","
                    "\"via\":\"%s\",\"who\":\"%s\",\"detail\":\"%s\","
                    "\"time\":%" PRIu32 ",\"iso\":\"%s\",\"boot\":%u,"
                    "\"uptime_s\":%" PRIu32 ",\"count\":%u,\"span_s\":%u}",
                    first ? "" : ",", e->seq,
                    security_log_class_name(sl_class_of(e->event)),
                    security_log_event_name(e->event),
                    security_log_via_name(e->via), who, detail, e->time, iso,
                    (unsigned)e->boot, e->uptime_s, (unsigned)e->count,
                    (unsigned)e->span_s);
}

static esp_err_t log_get_handler(httpd_req_t *req)
{
    char   query[64];
    char   val[16];
    size_t limit = SL_HTTP_MAX;
    int    only = -1; /* a class, or -1 for all */

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK)
    {
        if (httpd_query_key_value(query, "limit", val, sizeof(val)) == ESP_OK)
        {
            long n = strtol(val, NULL, 10);

            if (n >= 1 && n < (long)SL_HTTP_MAX)
            {
                limit = (size_t)n;
            }
        }

        if (httpd_query_key_value(query, "class", val, sizeof(val)) == ESP_OK)
        {
            if (strcmp(val, "access") == 0)
            {
                only = SECURITY_LOG_ACCESS;
            }
            else if (strcmp(val, "change") == 0)
            {
                only = SECURITY_LOG_CHANGE;
            }
            else if (strcmp(val, "data") == 0)
            {
                only = SECURITY_LOG_DATA;
            }
            else
            {
                httpd_resp_set_status(req, "400 Bad Request");
                httpd_resp_set_type(req, "application/json");
                return httpd_resp_sendstr(req, "{\"error\":\"class is access, "
                                               "change or data\"}");
            }
        }
    }

    /* external RAM: the records of all rings and one line of JSON */
    size_t                bytes = SL_HTTP_MAX * sizeof(security_log_entry_t);
    security_log_entry_t *recs = heap_caps_malloc(bytes + SL_HTTP_LINE,
                                                  MALLOC_CAP_SPIRAM);

    if (recs == NULL)
    {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"error\":\"out of memory\"}");
    }

    char                *line = (char *)recs + bytes;
    size_t               n = security_log_read(recs, SL_HTTP_MAX);
    security_log_stats_t st;

    security_log_stats(&st);

    bool     clock = rtc_manager_time_valid();
    uint32_t now = clock ? (uint32_t)time(NULL) : 0U;
    char     peer[SECURITY_LOG_WHO_LEN]; /* cut as a record's `who` is */
    char     you[2 * SECURITY_LOG_WHO_LEN];

    http_server_manager_peer_text(req, peer, sizeof(peer));
    json_text(peer, you, sizeof(you));

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    int len = snprintf(line, SL_HTTP_LINE,
                       "{\"capacity\":%u,\"clock_set\":%s,\"now\":%" PRIu32
                       ",\"uptime_s\":%" PRIu32 ",\"boot\":%u,\"next_seq\":%" PRIu32
                       ",\"dropped\":%" PRIu32 ",\"write_fails\":%" PRIu32
                       ",\"bad_records\":%" PRIu32 ",\"loaded\":%s,"
                       "\"you\":\"%s\","
                       "\"counts\":{\"access\":%u,\"change\":%u,\"data\":%u},"
                       "\"events\":[",
                       (unsigned)SECURITY_LOG_CAPACITY, clock ? "true" : "false",
                       now, (uint32_t)(esp_timer_get_time() / 1000000LL),
                       (unsigned)st.boot, st.next_seq, st.dropped,
                       st.write_fails, st.bad_records,
                       st.loaded ? "true" : "false", you,
                       (unsigned)st.count[SECURITY_LOG_ACCESS],
                       (unsigned)st.count[SECURITY_LOG_CHANGE],
                       (unsigned)st.count[SECURITY_LOG_DATA]);
    esp_err_t err = httpd_resp_send_chunk(req, line, len);
    size_t    sent = 0;

    for (size_t i = 0; err == ESP_OK && i < n && sent < limit; i++)
    {
        if (only >= 0 && (int)sl_class_of(recs[i].event) != only)
        {
            continue;
        }

        len = entry_json(&recs[i], sent == 0, line, SL_HTTP_LINE);

        if (len > 0 && len < SL_HTTP_LINE)
        {
            err = httpd_resp_send_chunk(req, line, len);
            sent++;
        }
    }

    if (err == ESP_OK)
    {
        err = httpd_resp_send_chunk(req, "]}", 2);
    }

    if (err == ESP_OK)
    {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }

    heap_caps_free(recs);
    return err;
}

esp_err_t security_log_register_http(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/security/log", .method = HTTP_GET,
          .handler = log_get_handler },
    };

    esp_err_t err = http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "/api/security/log registered");
    }

    return err;
}
