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
 * @file http_server_manager.c
 * @brief Lifecycle and registries: the one httpd instance, the route table,
 *        asset tables, and the injected fetch-on-miss hook.
 *
 * Content-agnostic: components register routes and asset tables into it. A
 * request is matched against the manager's own table (hsm_dispatch); the
 * asset catch-all stands behind the table, so specific routes always win.
 */
#include <stdatomic.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include "log_manager.h"

#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

static const char *TAG = "http_server_manager";

#ifndef HTTP_SERVER_MANAGER_PORT
#define HTTP_SERVER_MANAGER_PORT 80
#endif

/* Registries live in PSRAM .bss (prefer static in PSRAM, Coding Standard §2).
   The asset tables are written only between init and start (single-threaded
   composition in main) and read-only afterwards, so the catch-all reads them
   lock-free. The route table may still grow after the start: a row is
   written whole before the count that makes it visible is stored, so the
   server's task, which walks the table for every request, never reads half
   a row. One writer at a time (the composition root, or one task). */
static httpd_uri_t         s_uris[HSM_MAX_BUFFERED_URIS] EXT_RAM_BSS_ATTR;
/* internal: an atomic (the compare-and-swap instruction does not work on
   an address in external RAM, esp_hw_support/cpu.c) */
static atomic_size_t       s_uri_count;
static const http_asset_t *s_tables[HSM_MAX_ASSET_TABLES] EXT_RAM_BSS_ATTR;
static size_t              s_table_count;

static http_asset_fetch_fn_t s_fetcher;
static httpd_handle_t        s_server;
static bool                  s_inited;

/* per-request admission gate (network-trust lockdown) ---------------------
 * Every registered route is served through a TRAMPOLINE whose user_ctx is
 * the original entry in s_uris[]: a WebSocket route is installed on the
 * server that way, every other route gets it from the dispatcher
 * (hsm_dispatch). The trampoline consults the gate, then restores the
 * original user_ctx and chains to the original handler. s_uris entries
 * persist for the server's lifetime, so the ctx pointers stay valid. */
static http_request_gate_fn_t s_gate;

esp_err_t http_server_manager_set_request_gate(http_request_gate_fn_t fn)
{
    s_gate = fn;
    return ESP_OK;
}

static http_lock_gate_fn_t s_lock_gate;

esp_err_t http_server_manager_set_lock_gate(http_lock_gate_fn_t fn)
{
    s_lock_gate = fn;
    return ESP_OK;
}

static esp_err_t lock_reject(httpd_req_t *req)
{
    httpd_resp_set_status(req, "423 Locked");
    httpd_resp_set_type(req, "application/json");
    /* the one lock there is: a script past its point of no return. What is
       true, and what the caller can do (2026-11-30) */
    return httpd_resp_sendstr(
        req, "{\"error\":\"locked: a script is writing an ECU. Wait for it to "
             "end, or ask it to stop (POST /api/scripts/stop)\"}");
}

uint16_t http_server_manager_port(void)
{
    return HTTP_SERVER_MANAGER_PORT;
}

void http_server_manager_capacity(size_t *used, size_t *cap)
{
    if (used != NULL)
    {
        *used = atomic_load(&s_uri_count);
    }

    if (cap != NULL)
    {
        *cap = HSM_MAX_BUFFERED_URIS;
    }
}

static esp_err_t gate_reject(httpd_req_t *req)
{
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(
        req, "{\"error\":\"configuration disabled on this network\"}");
}

/* Admin password (2026-07-19): when on, EVERY request must show it, an
 * app token (2026-11-29, issue #1106) or a login session (2026-12-04), at
 * the same choke point as the network-trust gate, so new routes are covered
 * automatically. hsm_gate_check() (http_server_manager_gate.c) judges; it
 * refuses a request made by another site's page first, password or not. */

static const httpd_uri_t s_catchall; /* the asset server, defined below */

static esp_err_t serve_gated(httpd_req_t *req)
{
    const httpd_uri_t *orig = req->user_ctx;
    int fd = httpd_req_to_sockfd(req);

    /* A frame of an open WebSocket session. The session passed both gates
       at its handshake (hsm_gate_ws_pre_handshake), a frame carries no HTTP
       headers to look at, and an HTTP answer has no place in its stream.
       Until 2026-11-18 the password check ran here for every frame, found
       no Authorization header and wrote "HTTP/1.1 401 Unauthorized" into
       the WebSocket stream of a client that had given the password; until
       2026-12-05 it still did so for a session's last frame (the record
       asked here is this component's own: http_server_manager_lock.c). */
    bool ws_frame = orig->is_websocket && hsm_ws_session_is(fd);

    if (s_gate != NULL && !s_gate(fd))
    {
        return ws_frame ? ESP_FAIL : gate_reject(req); /* end it, no HTTP */
    }

    /* a request in clear from the home network or the VPN where the owner
       wants https only (the setting `plain_http`): sent on to https before
       anything of it is judged (2026-12-05) */
    if (!ws_frame && hsm_tls_must_redirect(req))
    {
        return hsm_tls_redirect(req);
    }

    if (!ws_frame)
    {
        uint32_t retry_s = 0;
        hsm_gate_verdict_t verdict =
            hsm_gate_check(req, orig, orig != &s_catchall, false, &retry_s);

        if (verdict != HSM_GATE_PASS)
        {
            return hsm_gate_answer(req, verdict, retry_s);
        }
    }

    if (!ws_frame && s_lock_gate != NULL &&
        !s_lock_gate(req->method, req->uri))
    {
        return lock_reject(req);
    }

    /* the flash audit (2026-10-31): the SPI flash counters before and
       after the handler, accounted to the route (the catch-all's row for
       the asset server). A route that moves them touched the flash from
       this task, or ran while another task did: the superset the `http`
       console command prints is the list to read when this task's stack
       placement is in question. */
    size_t idx = (orig >= s_uris && orig < s_uris + HSM_MAX_BUFFERED_URIS)
                     ? (size_t)(orig - s_uris)
                     : HSM_AUDIT_CATCHALL;
    hsm_flash_ops_t before;

    hsm_audit_snapshot(&before);
    req->user_ctx = orig->user_ctx;

    esp_err_t err = orig->handler(req);

    hsm_audit_note(idx, &before);
    return err;
}

/* every request of both servers comes through here, one at a time
   (http_server_manager_lock.c) */
static esp_err_t hsm_gate_trampoline(httpd_req_t *req)
{
    hsm_request_lock();

    esp_err_t err = serve_gated(req);

    hsm_request_unlock();
    return err;
}

static esp_err_t ws_pre_gated(httpd_req_t *req)
{
    const httpd_uri_t *orig = req->user_ctx;

    if (s_gate != NULL && !s_gate(httpd_req_to_sockfd(req)))
    {
        return ESP_FAIL; /* refuse before the 101 upgrade */
    }

    if (hsm_tls_must_redirect(req))
    {
        /* the upgrade has not happened yet: the answer every other route
           gives in clear on this network, then the connection ends */
        (void)hsm_tls_redirect(req);
        return ESP_FAIL;
    }

    uint32_t retry_s = 0;
    hsm_gate_verdict_t verdict = hsm_gate_check(req, orig, true, true,
                                                &retry_s);

    if (verdict != HSM_GATE_PASS)
    {
        /* a browser sends the login's cookie with the upgrade GET, and its
           Origin. The upgrade has not happened yet, so the refusal goes out
           as the HTTP answer every other route gives (401, 403 or 429) and
           the server closes the connection behind it. Until 2026-12-04 the
           connection was closed without a word, and a client that is no
           browser could not tell a missing password from a dead device */
        (void)hsm_gate_answer(req, verdict, retry_s);
        return ESP_FAIL;
    }

    esp_err_t err = ESP_OK;

    if (orig->ws_pre_handshake_cb != NULL)
    {
        req->user_ctx = orig->user_ctx;
        err = orig->ws_pre_handshake_cb(req);
        req->user_ctx = (void *)orig; /* the data trampoline needs it back */
    }

    if (err == ESP_OK)
    {
        /* from here on what comes on this session are frames */
        hsm_ws_session_note(httpd_req_to_sockfd(req));
    }

    return err;
}

static esp_err_t hsm_gate_ws_pre_handshake(httpd_req_t *req)
{
    hsm_request_lock();

    esp_err_t err = ws_pre_gated(req);

    hsm_request_unlock();
    return err;
}

/** Install @p orig on @p server wrapped in the gate trampoline. Only a
 *  WebSocket route is installed there (the dispatcher has the others). */
static esp_err_t install_wrapped(httpd_handle_t server,
                                 const httpd_uri_t *orig)
{
    httpd_uri_t wrapped = *orig;

    wrapped.handler = hsm_gate_trampoline;
    wrapped.user_ctx = (void *)orig;

    if (orig->is_websocket)
    {
        wrapped.ws_pre_handshake_cb = hsm_gate_ws_pre_handshake;
    }

    return httpd_register_uri_handler(server, &wrapped);
}

/* ---- the dispatcher (2026-12-03) ------------------------------------------
 * The server holds the WebSocket routes (their handshake is its own work)
 * and, behind them, ONE route that takes every path and every method. Its
 * handler is this function: the request is matched against the manager's
 * table (PSRAM) by the server's own rule, in registration order, and served
 * through the same trampoline as before.
 *
 * Why: every route registered with the server costs it a 32 B record and a
 * copy of the path, both in internal RAM (allocations of 32 B or less stay
 * internal, CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL). 153 routes took 8,564 B;
 * the WebSocket routes and the one wildcard take 192 B (bench 2026-12-03,
 * README "Routes are matched by the manager"). */

/* the asset server, behind every registered route. Outside s_uris[] on
   purpose: the trampoline accounts it to the audit's catch-all row */
static const httpd_uri_t s_catchall =
{
    .uri     = "/*",
    .method  = HTTP_GET,
    .handler = hsm_serve_catchall,
};

static esp_err_t hsm_dispatch(httpd_req_t *req)
{
    size_t path_len = 0;
    size_t idx = 0;
    const char *path = hsm_route_path(req->uri, req->method == HTTP_CONNECT,
                                      &path_len);

    if (path == NULL)
    {
        return ESP_FAIL; /* no path: the server ends such a request itself,
                            before it would come here */
    }

    switch (hsm_route_find(s_uris, atomic_load(&s_uri_count), path, path_len,
                           req->method, &idx))
    {
        case HSM_ROUTE_HIT:
            req->user_ctx = (void *)&s_uris[idx];
            return hsm_gate_trampoline(req);

        case HSM_ROUTE_ASSET:
            req->user_ctx = (void *)&s_catchall;
            return hsm_gate_trampoline(req);

        default:
            break;
    }

    /* A method no route has on this path. The server's own answer, as when
       it held every route: 405 without asking the gates, and the session
       ended (a body the client sent with it is never read). */
    ESP_LOGD(TAG, "no route for method %d on '%s'", req->method, req->uri);
    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, NULL);
    return ESP_FAIL;
}

httpd_handle_t hsm_server(void)
{
    return s_server;
}

esp_err_t http_server_manager_init(void)
{
    if (s_server != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    static const log_descriptor_t LOG_DESC = { "http_server_manager", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC); /* per-TAG level control (§9.2) */
    hsm_request_lock_init();
    hsm_settings_register();         /* admin password (2026-07-19)    */

    atomic_store(&s_uri_count, 0);
    s_table_count = 0;
    memset(s_uris, 0, sizeof(s_uris));
    memset((void *)s_tables, 0, sizeof(s_tables));
    s_inited = true;

    /* the component's own routes: the app tokens (2026-11-29, issue #1106)
       and the login (2026-12-04) */
    if (hsm_tokens_register_routes() != ESP_OK ||
        hsm_login_register_routes() != ESP_OK)
    {
        ESP_LOGE(TAG, "the app token and login routes did not register");
    }

    return ESP_OK;
}

esp_err_t http_server_manager_register_uri(const httpd_uri_t *uri)
{
    if (uri == NULL || uri->uri == NULL || uri->handler == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_inited)
    {
        return ESP_ERR_INVALID_STATE;
    }

    size_t count = atomic_load(&s_uri_count);

    if (count >= HSM_MAX_BUFFERED_URIS)
    {
        ESP_LOGE(TAG, "route buffer full (%d), '%s' rejected",
                 HSM_MAX_BUFFERED_URIS, uri->uri);
        return ESP_ERR_NO_MEM;
    }

    /* A route that could never be reached: the same path and method again,
       or a path a wildcard registered before it already takes. The server
       refused such a route itself while it held them all, but only at the
       start, and then the whole server stayed down. Here it costs the one
       registration. */
    int taken = hsm_route_taken_by(s_uris, count, uri->uri, uri->method);

    if (taken >= 0)
    {
        ESP_LOGE(TAG, "route %s '%s' rejected: '%s', registered before it, "
                 "already answers it", http_method_str(uri->method), uri->uri,
                 s_uris[taken].uri);
        return ESP_ERR_HTTPD_HANDLER_EXISTS;
    }

    /* A WebSocket route is the server's own to match (the handshake), and it
       must stand before the wildcard there. Once the server runs, its route
       list is not ours to reorder from another task. (No loss: a route
       registered after the start was refused before this change too, the
       asset catch-all "already answered" every GET.) */
    if (s_server != NULL && uri->is_websocket)
    {
        ESP_LOGE(TAG, "WebSocket route '%s' rejected: the server is running, "
                 "a WebSocket route registers before the start", uri->uri);
        return ESP_ERR_INVALID_STATE;
    }

    /* the row first, then the count that makes it visible: after the start
       the server's task matches against this table while we write */
    s_uris[count] = *uri;
    atomic_store(&s_uri_count, count + 1);
    return ESP_OK;
}

esp_err_t http_server_manager_register_handlers(const httpd_uri_t *uris, size_t count)
{
    if (uris == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t i = 0; i < count; i++)
    {
        esp_err_t err = http_server_manager_register_uri(&uris[i]);

        if (err != ESP_OK)
        {
            return err;   /* fail fast; caller sees which batch failed */
        }
    }

    return ESP_OK;
}

esp_err_t http_server_manager_register_assets(const http_asset_t *table)
{
    if (table == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_inited || s_server != NULL)
    {
        return ESP_ERR_INVALID_STATE;   /* tables are lock-free: pre-start only */
    }

    /* Every entry must be resolvable to exactly one source. */
    for (const http_asset_t *e = table; e->uri != NULL; e++)
    {
        bool embedded = (e->data_start != NULL);

        if (embedded && e->data_end == NULL)
        {
            ESP_LOGE(TAG, "asset '%s': data_start without data_end", e->uri);
            return ESP_ERR_INVALID_ARG;
        }

        if (!embedded && e->fs_path == NULL)
        {
            ESP_LOGE(TAG, "asset '%s': neither embedded data nor fs_path", e->uri);
            return ESP_ERR_INVALID_ARG;
        }
    }

    if (s_table_count >= HSM_MAX_ASSET_TABLES)
    {
        ESP_LOGE(TAG, "asset table registry full (%d)", HSM_MAX_ASSET_TABLES);
        return ESP_ERR_NO_MEM;
    }

    s_tables[s_table_count++] = table;
    return ESP_OK;
}

esp_err_t http_server_manager_set_asset_fetcher(http_asset_fetch_fn_t fn)
{
    s_fetcher = fn;   /* NULL disables fetch-on-miss */
    return ESP_OK;
}

/* ---- what a server holds itself ------------------------------------------------
 * The same for the server in clear and for the HTTPS server
 * (http_server_manager_tls.c): both serve the one table. */
esp_err_t hsm_install_routes(httpd_handle_t server, unsigned *held_out)
{
    /* The WebSocket routes first, in registration order (each behind the
       gate trampoline): the handshake is the server's own work, so these
       it must hold itself... */
    size_t count = atomic_load(&s_uri_count);
    unsigned held = 0;

    for (size_t i = 0; i < count; i++)
    {
        if (!s_uris[i].is_websocket)
        {
            continue;
        }

        esp_err_t err = install_wrapped(server, &s_uris[i]);

        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "register '%s' failed: %s",
                     s_uris[i].uri, esp_err_to_name(err));
            return err;
        }

        held++;
    }

    /* ...then the one route for everything else, strictly last: its handler
       matches the request against the table, the asset catch-all behind it. */
    static const httpd_uri_t dispatch =
    {
        .uri     = "/*",
        .method  = HTTP_ANY,
        .handler = hsm_dispatch,
    };

    esp_err_t err = httpd_register_uri_handler(server, &dispatch);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "dispatcher install failed: %s", esp_err_to_name(err));
        return err;
    }

    if (held_out != NULL)
    {
        *held_out = held;
    }

    return ESP_OK;
}

esp_err_t http_server_manager_start(void)
{
    if (!s_inited || s_server != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port      = HTTP_SERVER_MANAGER_PORT;
    config.uri_match_fn     = httpd_uri_match_wildcard;
    /* what the server itself holds: the WebSocket routes and the one
       wildcard (hsm_dispatch). Sized for a table of nothing but WebSocket
       routes: a slot is one pointer */
    config.max_uri_handlers = HSM_MAX_BUFFERED_URIS + 1;
    config.lru_purge_enable = true;
    config.close_fn         = hsm_session_close;
#if !CONFIG_FREERTOS_UNICORE
    /* The server's task on core 1, always. Left without a core it ended up
       pinned all the same: a task that uses the FPU is pinned by the IDF to
       the core it runs on at that moment, and a handler formats numbers.
       So it sat on core 0 in one boot and on core 1 in the next. Core 0 has
       WiFi, Bluetooth, the timer task and the CAN receiver: with a full CAN
       bus streamed to a client it is 80 to 98 % busy with tasks above the
       server's priority, while core 1 has 40 to 55 % to spare (bench
       2026-11-18, `/api/status/tasks` sampled during the canmax stage: a
       plain request took up to 3 s in a boot where the server sat on core
       0). */
    config.core_id          = 1;
#endif
    /* The IDF default 4 KB was MARGINAL for our handlers: API handlers
     * with a few hundred bytes of locals + littlefs/lfs + esp_flash
     * bounce-buffer + (with lwip core locking) an inline und_transmit
     * send all stack on this task. Overflow corrupts the HEAP (httpd's
     * stack is heap-allocated): found 2026-07-08 as LoadProhibited
     * heap-walks under /api/autopid/dbc/add and (earlier, misattributed
     * to RAM pressure) the DTC clear's usb_net_device semaphore
     * corruption. 8 KB held until 2026-07-11, when the deepest path
     * (hsm gate -> DTC clear -> full chip transaction chain -> event
     * publish) measured 8180 B peak on a 16 KB diagnostic stack and
     * overflowed 8 KB deterministically. 12 KB internal is the
     * §12b-justified exception (peak + ~4 KB growth margin). */
    /* 8 KB since 2026-09-22 (was 12288): `system -t` showed 9060 B of the
       12 KB never used through the BLE tunnel + storage + UDS benches, i.e.
       ~3.2 KB in use; 8 KB keeps ~4.9 KB of headroom and returns 4 KB of
       internal RAM (handlers write flash, so the stack stays internal). */
    /* PSRAM since 2026-10-31 (CONFIG_HTTP_SERVER_MANAGER_STACK_PSRAM, the
       default): every flash access a handler makes (the settings files,
       the NVS records, an OTA session, a /data stream) goes through the
       flash_jobs worker, so nothing on this task runs with the cache off
       and the stack may live in PSRAM. 12 KB there: PSRAM is plentiful and
       a PSRAM stack overflow is silent (standard, section 2), so the
       8180 B peak of 2026-07-11 keeps a wide margin; the watermark is on
       `system -t`. The TCB stays internal (IDF allocates it so). The
       internal 8 KB is one option away for a build that needs it. */
#if CONFIG_HTTP_SERVER_MANAGER_STACK_PSRAM
    config.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#endif
    config.stack_size = HSM_STACK_BYTES;

    esp_err_t err = httpd_start(&s_server, &config);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        s_server = NULL;
        return err;
    }

    unsigned held = 0;

    err = hsm_install_routes(s_server, &held);

    if (err != ESP_OK)
    {
        httpd_stop(s_server);
        s_server = NULL;
        return err;
    }

    ESP_LOGI(TAG, "listening on :%d (%u routes, %u of them WebSocket routes "
             "held by the server, %u asset tables)", HTTP_SERVER_MANAGER_PORT,
             (unsigned)atomic_load(&s_uri_count), held,
             (unsigned)s_table_count);

    /* HTTPS beside it (2026-12-05): the same routes behind the same gates
       on port 443. The server in clear runs whether or not that one starts */
    if (hsm_tls_start(&config) != ESP_OK)
    {
        ESP_LOGE(TAG, "https did not start: the page and the API are served "
                 "in clear only");
    }

    return ESP_OK;
}

esp_err_t http_server_manager_stop(void)
{
    if (s_server == NULL)
    {
        return ESP_OK;
    }

    hsm_tls_stop();

    esp_err_t err = httpd_stop(s_server);
    s_server = NULL;
    s_inited = false;
    return err;
}

httpd_handle_t http_server_manager_handle(void)
{
    return s_server;
}

/* ---- accessors for serve.c and the audit ------------------------------------- */

const httpd_uri_t *hsm_route_at(size_t idx)
{
    return (idx < atomic_load(&s_uri_count)) ? &s_uris[idx] : NULL;
}

const http_asset_t *const *hsm_asset_tables(size_t *count_out)
{
    *count_out = s_table_count;
    return s_tables;
}

http_asset_fetch_fn_t hsm_asset_fetcher(void)
{
    return s_fetcher;
}
