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
 * @file http_server_manager_tls.c
 * @brief HTTPS (2026-12-05, the EU cybersecurity list's items C2 to C4): a
 *        second server on port 443 beside the one on port 80, with the same
 *        routes behind the same gates, and the rule for a request that
 *        comes in clear.
 *
 * Two servers, two tasks, ONE request at a time: every handler of every
 * component was written for one server task, and many keep their working
 * memory in a static buffer. The request lock of http_server_manager.c
 * keeps that true. A TLS handshake runs outside it, so a client that is
 * slow to shake hands holds up the HTTPS server only.
 *
 * Which connection is whose: the sockets of the HTTPS server are noted in a
 * bit set when their handshake is done and taken out before they close, so
 * any task can ask (the WebSocket manager does, for every frame).
 *
 * Writing to a TLS session from outside a request (a WebSocket frame) is
 * possible on the HTTPS server's own task only: the TLS library's session
 * is not made for two tasks. http_server_manager_session_write() is that
 * write. It never waits: it writes one record when the socket has room for
 * the whole of it and says "not now" otherwise, so a record is never left
 * half sent (the library would want the same bytes again, and a write in
 * between would lose them).
 *
 * Reading a session is this file's too (2026-12-06, tls_recv): the IDF's
 * own read hands the TLS library's code through, and the library says "want
 * read" where the server in clear says "timed out". See tls_recv().
 */
#include <stdatomic.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "lwip/sockets.h"

#include "log_manager.h"
#include "net_origin.h"

#include "http_server_manager.h"
#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

static const char *TAG = "http_server_manager";

#define TLS_SESSIONS     4      /* open at once; the fifth ends the one used
                                   longest ago (a browser opens up to six) */
#define TLS_STACK_BYTES  16384  /* external RAM: a handshake used 3.9 KB, the
                                   deepest handler 8.2 KB (bench 2026-12-03) */
#define TLS_HANDSHAKE_MS 8000   /* a client that connects and says nothing */
#define TLS_RECORD_BYTES 2048   /* one write from outside a request        */
#define TLS_LOCATION_MAX 768

_Static_assert(CONFIG_LWIP_MAX_SOCKETS <= 32, "the socket set is 32 bits");

static httpd_handle_t s_tls EXT_RAM_BSS_ATTR;
static bool s_on = true;  /* the setting `https`, read at the start        */
static bool s_redirect EXT_RAM_BSS_ATTR; /* `plain_http` = redirect        */

/* internal: atomics (the compare-and-swap instruction does not work on an
   address in external RAM) */
static atomic_uint_fast32_t s_fds;
static atomic_uint_fast32_t s_opened;
static atomic_uint_fast32_t s_ended;
static atomic_uint_fast32_t s_failed;

/* The TLS session of each socket of this server, for tls_recv(). The HTTPS
   server's task alone writes and reads it: a session is opened, read and
   closed there. */
static esp_tls_t *s_session[CONFIG_LWIP_MAX_SOCKETS] EXT_RAM_BSS_ATTR;

void hsm_tls_configure(bool on, bool redirect)
{
    s_on = on;
    s_redirect = redirect;
}

bool hsm_fd_bit(int fd, uint32_t *bit)
{
    int idx = fd - LWIP_SOCKET_OFFSET;

    if (idx < 0 || idx >= CONFIG_LWIP_MAX_SOCKETS)
    {
        return false;
    }

    *bit = 1u << idx;
    return true;
}

bool http_server_manager_fd_is_secure(int fd)
{
    uint32_t bit;

    return hsm_fd_bit(fd, &bit) && (atomic_load(&s_fds) & bit) != 0;
}

bool http_server_manager_req_is_secure(httpd_req_t *req)
{
    return req != NULL && s_tls != NULL && req->handle == s_tls;
}

httpd_handle_t http_server_manager_server_of(int fd)
{
    return http_server_manager_fd_is_secure(fd) ? s_tls : hsm_server();
}

httpd_handle_t http_server_manager_secure_handle(void)
{
    return s_tls;
}

void hsm_tls_session_closed(int fd)
{
    uint32_t bit;

    if (hsm_fd_bit(fd, &bit))
    {
        atomic_fetch_and(&s_fds, ~bit);
        s_session[fd - LWIP_SOCKET_OFFSET] = NULL;
    }
}

/* One read of a session, for the server (2026-12-06).

   The IDF's own read (httpd_ssl_recv) hands the TLS library's code through.
   A read that met the socket's timeout comes back from the library as "want
   read", and the server in clear reports the same moment as
   HTTPD_SOCK_ERR_TIMEOUT. Whatever asks "did nothing come, or did the
   connection break?" therefore took a pause of 5 s over https for a broken
   connection: the server's own reading of a request's head (no 408, the
   connection just closed), and the upload handlers, which give a silent
   client 30 s in clear. Seen on the bench: an upload over https whose client
   paused was ended after 5 s, with "interrupted body". This read says it the
   server's way, so one rule holds on both servers.

   "Want read" without a wait (the library took a record that carries no
   data, a key update) gets the same answer, and the answer fits: nothing
   came, ask again. Every caller that asks again counts its tries. */
static int tls_recv(httpd_handle_t hd, int fd, char *buf, size_t len,
                    int flags)
{
    uint32_t bit;
    esp_tls_t *tls = hsm_fd_bit(fd, &bit) ? s_session[fd - LWIP_SOCKET_OFFSET]
                                          : NULL;

    (void)hd;
    (void)flags;

    if (tls == NULL)
    {
        /* cannot be: the session's own event names it before its first
           read (tls_event). A session that is not known is ended, not
           read through somebody else's */
        ESP_LOGE(TAG, "https: a read of socket %d, which has no session", fd);
        return HTTPD_SOCK_ERR_FAIL;
    }

    int n = (int)esp_tls_conn_read(tls, buf, len);

    return (n == ESP_TLS_ERR_SSL_WANT_READ) ? HTTPD_SOCK_ERR_TIMEOUT : n;
}

/* after the handshake, on the HTTPS server's task */
static esp_err_t tls_opened(httpd_handle_t hd, int fd)
{
    uint32_t bit;

    if (hsm_fd_bit(fd, &bit))
    {
        atomic_fetch_or(&s_fds, bit);

        /* the IDF has set its own read for this session just before this
           call, and names the session to tls_event() right after it */
        s_session[fd - LWIP_SOCKET_OFFSET] = NULL;
        (void)httpd_sess_set_recv_override(hd, fd, tls_recv);
    }

    return ESP_OK;
}

static void tls_event(esp_https_server_user_cb_arg_t *arg)
{
    switch (arg->user_cb_state)
    {
        case HTTPD_SSL_USER_CB_SESS_CREATE:
        {
            int fd = -1;
            uint32_t bit;

            atomic_fetch_add(&s_opened, 1);

            /* for tls_recv(): which session this socket's reads belong to */
            if (esp_tls_get_conn_sockfd(arg->tls, &fd) == ESP_OK &&
                hsm_fd_bit(fd, &bit))
            {
                s_session[fd - LWIP_SOCKET_OFFSET] = arg->tls;
            }

            break;
        }

        case HTTPD_SSL_USER_CB_SESS_CLOSE:
            atomic_fetch_add(&s_ended, 1);
            break;

        default:
            /* a handshake that did not end: a scanner, a client that does
               not take the certificate, a connection that went away.
               Counted; said once in a boot, in this component's words (the
               stacks' own E lines for it are left out, see own_task) */
            if (atomic_fetch_add(&s_failed, 1) == 0)
            {
                ESP_LOGI(TAG, "https: a client broke a handshake off (a "
                         "browser that does not know this unit's "
                         "certificate yet does that); counted from here "
                         "on, `http auth` shows the count");
            }

            break;
    }
}

int http_server_manager_session_write(int fd, const uint8_t *data, size_t len)
{
    httpd_handle_t tls = s_tls;

    if (tls == NULL || data == NULL || len == 0 ||
        !http_server_manager_fd_is_secure(fd))
    {
        return -1;
    }

    /* Room for a whole record, or not now. The stack reports a socket as
       writable while more than half of its send buffer is free (10 KB of
       the 20 KB this product configures): a record of TLS_RECORD_BYTES and
       its 22 bytes of framing then leaves in one piece, and the write
       below does not wait although the socket is a blocking one. */
    fd_set writable;
    struct timeval none = { 0, 0 };

    FD_ZERO(&writable);
    FD_SET(fd, &writable);

    int ready = select(fd + 1, NULL, &writable, NULL, &none);

    if (ready < 0)
    {
        return -1;
    }

    if (ready == 0 || !FD_ISSET(fd, &writable))
    {
        return 0;
    }

    if (len > TLS_RECORD_BYTES)
    {
        len = TLS_RECORD_BYTES;
    }

    int n = httpd_socket_send(tls, fd, (const char *)data, len, 0);

    /* an error, or a record left half sent (which the room checked above
       rules out): the stream
       cannot be trusted after it, and its owner ends the session */
    return (n > 0) ? n : -1;
}

/* ---- a request in clear ------------------------------------------------------ */

bool hsm_tls_must_redirect(httpd_req_t *req)
{
    if (!s_redirect || s_tls == NULL || req->handle == s_tls)
    {
        return false;
    }

    net_origin_t from = net_origin_of_socket(httpd_req_to_sockfd(req));

    return hsm_tls_redirects(true, true, false, net_origin_is_local(from));
}

esp_err_t hsm_tls_redirect(httpd_req_t *req)
{
    char host[128];
    char location[TLS_LOCATION_MAX];

    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        !hsm_tls_location(host, req->uri, HTTP_SERVER_MANAGER_TLS_PORT,
                          location, sizeof(location)))
    {
        /* no address to send the client to (no Host header, or one that is
           no host): say what is the matter instead */
        httpd_resp_set_status(req, "403 Forbidden");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(
            req, "{\"error\":\"this network is served over https only\"}");
    }

    /* 307: the method and the body are kept, and a browser does not
       remember it, so "serve" works again the moment the owner sets it */
    httpd_resp_set_status(req, "307 Temporary Redirect");
    httpd_resp_set_hdr(req, "Location", location);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(
        req, "{\"error\":\"this network is served over https only: the "
             "same address with https://\"}");
}

/* ---- the state, for GET /api/auth/state and the console ------------------------ */

void hsm_tls_state(hsm_tls_state_t *out)
{
    uint8_t sha[HSM_SHA256_LEN];

    memset(out, 0, sizeof(*out));
    out->enabled = s_on;
    out->running = s_tls != NULL;
    out->redirect = s_redirect;
    out->port = HTTP_SERVER_MANAGER_TLS_PORT;
    out->opened = (uint32_t)atomic_load(&s_opened);
    out->ended = (uint32_t)atomic_load(&s_ended);
    out->failed = (uint32_t)atomic_load(&s_failed);
    out->not_after = hsm_cert_not_after();

    if (hsm_cert_fingerprint(sha))
    {
        hsm_tls_fingerprint_text(sha, out->fingerprint);
    }
}

/* ---- start and stop ------------------------------------------------------------ */

/* Both servers' tasks are called "httpd" by the IDF, which has no setting
   for it. A task list, a stack report or a crash note must tell them
   apart, so this one renames itself: the name is a text in the task's own
   record. */
static void own_task(void *arg)
{
    /* What the stacks write when a client breaks a handshake off: three E
       lines and a W line for every browser that shows its certificate
       warning, and for every scanner. And when a client resets its
       connection (a tab closed while a page or a WebSocket stream was on
       its way): an E line of the TLS library for the read or the write
       that met it. -0x0050 is the library's code for exactly that (the
       socket said "reset by peer" or "broken pipe"); the server in clear
       reports the same event at W. None of it is a fault of this unit,
       and the unit's E count is the net for its own faults. Left out for
       THIS task only: the same line of esp-tls on another task is one of
       the unit's own connections (MQTT, a destination) and stays.

       And when the network takes a connection away under a session: the
       unit's own planned restart (it takes its Wi-Fi down while a browser,
       or Home Assistant, still holds sessions), a link that drops, a client
       that left without a word. The read or the write that meets it gets
       -0x004C or -0x004E from the library ("receive failed", "send
       failed": the socket said "connection aborted"), and a client that
       waited to be taken in is gone before the server takes it ("error in
       accept (128)", not connected). The server in clear reports a read
       like that at W. Seen on the unit at every planned restart under open
       sessions (2026-12-05, the Home Assistant stages: one E line for each
       session).

       All nine were seen on the bench before they were named; the count
       of what was left out is in GET /api/status (health.log_muted). */
    static const struct
    {
        const char *tag;
        const char *text;
    } PEERS_DOING[] =
    {
        { "esp-tls-mbedtls", "mbedtls_ssl_handshake returned" },
        { "esp_https_server", "esp_tls_create_server_session failed" },
        { "httpd", "session creation failed" },
        { "httpd", "error accepting new connection" },
        { "esp-tls-mbedtls", "read error :-0x0050" },
        { "esp-tls-mbedtls", "write error :-0x0050" },
        { "esp-tls-mbedtls", "read error :-0x004C" },
        { "esp-tls-mbedtls", "write error :-0x004E" },
        { "httpd", "error in accept (128)" },
    };

    (void)arg;
    strlcpy(pcTaskGetName(NULL), "httpd_tls", configMAX_TASK_NAME_LEN);

    for (size_t i = 0; i < sizeof(PEERS_DOING) / sizeof(PEERS_DOING[0]); i++)
    {
        (void)log_manager_mute(PEERS_DOING[i].tag, PEERS_DOING[i].text,
                               xTaskGetCurrentTaskHandle());
    }
}

esp_err_t hsm_tls_start(const httpd_config_t *base)
{
    const uint8_t *cert = NULL;
    const uint8_t *key = NULL;
    size_t cert_len = 0;
    size_t key_len = 0;
    unsigned held = 0;

    if (s_tls != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_on)
    {
        ESP_LOGW(TAG, "https: off (the setting): the page and the API are "
                 "served in clear only");
        return ESP_OK;
    }

    esp_err_t err = hsm_cert_boot();

    if (err != ESP_OK || !hsm_cert_get(&cert, &cert_len, &key, &key_len))
    {
        return (err != ESP_OK) ? err : ESP_FAIL;
    }

    /* the IDF's server writes an I line for every session it opens: kept
       to its warnings, once (a level is a slot of a bounded table) */
    static const log_descriptor_t SERVER_LOG =
        { "esp_https_server", ESP_LOG_WARN };
    static bool quieted EXT_RAM_BSS_ATTR;

    if (!quieted)
    {
        quieted = true;
        log_manager_register(&SERVER_LOG);
    }

    httpd_ssl_config_t conf = HTTPD_SSL_CONFIG_DEFAULT();

    conf.httpd = *base; /* the same core, matcher, timeouts, close hook */
    conf.httpd.ctrl_port = base->ctrl_port + 1;
    conf.httpd.max_open_sockets = TLS_SESSIONS;
    conf.httpd.stack_size = TLS_STACK_BYTES;
    conf.httpd.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    conf.httpd.open_fn = tls_opened;
    conf.port_secure = HTTP_SERVER_MANAGER_TLS_PORT;
    conf.servercert = cert;
    conf.servercert_len = cert_len;
    conf.prvtkey_pem = key;
    conf.prvtkey_len = key_len;
    conf.tls_handshake_timeout_ms = TLS_HANDSHAKE_MS;
    conf.user_cb = tls_event;

    err = httpd_ssl_start(&s_tls, &conf);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "https: the server did not start: %s",
                 esp_err_to_name(err));
        s_tls = NULL;
        return err;
    }

    err = hsm_install_routes(s_tls, &held);

    if (err != ESP_OK)
    {
        httpd_ssl_stop(s_tls);
        s_tls = NULL;
        return err;
    }

    (void)httpd_queue_work(s_tls, own_task, NULL);
    ESP_LOGI(TAG, "https: listening on :%d (TLS, the unit's own "
             "certificate; %u WebSocket routes held; a request in clear "
             "from the home network is %s)", HTTP_SERVER_MANAGER_TLS_PORT,
             held, s_redirect ? "sent on to https" : "served");
    return ESP_OK;
}

void hsm_tls_stop(void)
{
    if (s_tls != NULL)
    {
        (void)httpd_ssl_stop(s_tls);
        s_tls = NULL;
        atomic_store(&s_fds, 0);
    }
}
