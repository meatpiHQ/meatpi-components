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
 * @file http_client_manager_request.c
 * @brief The request with its whole reply in memory: one esp_http_client
 *        per request, or the connection the caller keeps open between its
 *        requests (2026-12-16, http_client_manager_keep.c), the body capped
 *        into a PSRAM buffer, why it failed, and the GET and POST
 *        conveniences.
 */
#include "http_client_manager.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"

#include "http_client_manager_engine.h"
#include "http_client_manager_private.h"

static const char *TAG = HC_TAG;

#define HC_READ_CHUNK 2048

/** What a request leaves behind. */
typedef struct
{
    size_t             len;       /* body bytes read                      */
    int                status;
    bool               truncated;
    hc_conn_t          conn;
    http_client_fail_t fail;      /* why it failed                        */
} hc_result_t;

/** Read the body, @p cap bytes at most. @p whole = read to its end. */
static esp_err_t read_body(esp_http_client_handle_t client, uint8_t *buf,
                           size_t cap, hc_result_t *out, bool *whole)
{
    *whole = false;

    while (out->len < cap)
    {
        size_t want = cap - out->len;

        if (want > HC_READ_CHUNK)
        {
            want = HC_READ_CHUNK;
        }

        int r = esp_http_client_read(client, (char *)buf + out->len,
                                     (int)want);

        if (r < 0)
        {
            return ESP_FAIL;
        }

        if (r == 0)
        {
            *whole = esp_http_client_is_complete_data_received(client);
            return ESP_OK;
        }

        out->len += (size_t)r;
    }

    out->truncated = !esp_http_client_is_complete_data_received(client);
    return ESP_OK;
}

/** Send the request and read up to @p cap bytes of the reply into @p buf.
 *  Runs entirely on the caller's task under the limiter. */
static esp_err_t do_request(const http_client_request_t *asked, uint8_t *buf,
                            size_t cap, hc_result_t *out)
{
    http_client_request_t req = *asked;
    esp_http_client_handle_t client = NULL;
    esp_err_t err = ESP_OK;

    if (req.timeout_ms <= 0)
    {
        req.timeout_ms = HC_DEFAULT_TIMEOUT_MS;
    }

    if (req.method == HTTP_CLIENT_GET)
    {
        req.keep = NULL; /* a redirect may take it to another server */
    }

    hc_keep_for_t now = { 0 };

    if (req.keep != NULL)
    {
        hc_keep_for(&req, &now);
    }

    /* the connection the last request left open, or a new one with what is
       left of the time */
    if (req.keep == NULL ||
        !hc_keep_request(&req, &now, &req.timeout_ms, &client,
                         &out->status))
    {
        int64_t total = -1;
        int hops = 0;

        client = hc_client_for(&req, NULL);

        if (client == NULL)
        {
            return ESP_FAIL;
        }

        err = hc_open_and_fetch(client, &req, &out->status, &total, &hops);

        if (req.keep != NULL && err == ESP_OK)
        {
            hc_keep_opened(&req);
        }
    }

    bool whole = false;

    if (err == ESP_OK)
    {
        hc_conn_read(client, &out->conn); /* the socket is certainly open */
    }

    /* no status line (-1): nothing of a body either */
    if (err == ESP_OK && out->status >= 0)
    {
        err = read_body(client, buf, cap, out, &whole);
    }

    if (err != ESP_OK)
    {
        hc_fail_read(client, err, &out->fail); /* the cleanup takes it away */
    }

    if (req.keep == NULL || err != ESP_OK ||
        !hc_keep_hold(&req, &now, client, out->status, whole,
                      out->conn.local_ip4))
    {
        esp_http_client_cleanup(client);
    }

    hc_stats_note(err == ESP_OK, out->len);
    return err;
}

/* ---- public API --------------------------------------------------------------- */

esp_err_t http_client_manager_request(const http_client_request_t *req,
                                      http_client_response_t *out)
{
    if (req == NULL || out == NULL || !hc_url_valid(req->url))
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));
    out->status_code = -1;

    size_t cap = (req->max_response > 0) ? req->max_response
                                         : HTTP_CLIENT_MANAGER_DEFAULT_RESP;

    if (cap > HTTP_CLIENT_MANAGER_MAX_RESP || !hc_inited())
    {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t *buf = heap_caps_malloc(cap + 1,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (buf == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    hc_result_t res = { .status = -1 };

    hc_limiter_take();

    esp_err_t err = do_request(req, buf, cap, &res);

    hc_limiter_give();

    if (err != ESP_OK)
    {
        heap_caps_free(buf);
        out->fail = res.fail;
        ESP_LOGD(TAG, "%s failed: %s (%s)", req->url, esp_err_to_name(err),
                 http_client_manager_fail_reason_str(
                     http_client_manager_fail_reason(err, &res.fail)));
        return err;
    }

    buf[res.len] = '\0';
    out->data = (char *)buf;
    out->len = res.len;
    out->status_code = res.status;
    out->truncated = res.truncated;
    out->conn_known = res.conn.known;
    out->peer_private = res.conn.peer_private;
    out->local_ip4 = res.conn.local_ip4;
    return ESP_OK;
}

esp_err_t http_client_manager_get(const char *url,
                                  http_client_response_t *out)
{
    http_client_request_t req = { .url = url };

    return http_client_manager_request(&req, out);
}

esp_err_t http_client_manager_post(const char *url, const void *body,
                                   size_t body_len,
                                   const char *content_type,
                                   http_client_response_t *out)
{
    http_client_request_t req =
    {
        .url = url,
        .method = HTTP_CLIENT_POST,
        .body = body,
        .body_len = body_len,
        .content_type = content_type,
    };

    return http_client_manager_request(&req, out);
}

void http_client_manager_free(http_client_response_t *resp)
{
    if (resp != NULL)
    {
        heap_caps_free(resp->data);
        resp->data = NULL;
        resp->len = 0;
    }
}
