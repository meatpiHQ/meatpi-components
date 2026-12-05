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
 * @file http_server_manager.h
 * @brief WiCAN HTTP Server Manager: public API.
 *
 * Owns exactly one HTTP server (httpd_handle_t): port, socket config, lifecycle.
 * It is content-agnostic. Two kinds of things register into it:
 *
 *  - API routes:   components register httpd_uri_t handlers for their endpoints.
 *  - Asset tables: components (e.g. web_ui) register http_asset_t tables; the
 *                  manager serves them via a single wildcard catch-all that is
 *                  installed last, so specific API routes always win.
 *
 * Fetch-on-miss: an asset with a filesystem path and a source_url is downloaded
 * once (via the fetcher injected by main, see set_asset_fetcher) when the file is
 * missing, then served locally on every subsequent request.
 *
 * See components/http_server_manager/README.md and ARCHITECTURE.md §8.
 *
 * Lifecycle (called by main, in dependency order):
 *   http_server_manager_init();      // configure, nothing listening yet
 *   <comp>_init();                   // components register routes / assets
 *   http_server_manager_start();     // install handlers, catch-all last, listen
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief One servable static asset (or a whole directory, via a prefix entry ending in '*').
 *
 * Resolution: data_start != NULL -> serve the embedded blob;
 * else fs_path != NULL -> serve from the filesystem (VFS path, SD or internal).
 * All pointers must remain valid for the lifetime of the program.
 */
typedef struct
{
    const char    *uri;              /**< "/dashboard.html", or a prefix: "/web/" plus '*'.   */
    const char    *content_type;     /**< MIME; inferred from extension if NULL.   */
    const uint8_t *data_start;       /**< Embedded blob (EMBED_FILES), or NULL.   */
    const uint8_t *data_end;         /**< Embedded blob end, or NULL.             */
    const char    *fs_path;          /**< File path; for a prefix entry, the dir.  */
    const char    *content_encoding; /**< "gzip" for pre-compressed, or NULL.     */
    const char    *source_url;       /**< Upstream origin for fetch-on-miss, or NULL. */
} http_asset_t;

/**
 * @brief Fetch-on-miss hook: download @p url to @p dest_path (atomically).
 *
 * Provided by the download component and injected by main via
 * http_server_manager_set_asset_fetcher(). Must block until the file is fully
 * written or return an error; the manager serves the file right after.
 */
typedef esp_err_t (*http_asset_fetch_fn_t)(const char *url, const char *dest_path);

/** @brief Prepare server config. Nothing listens yet. */
esp_err_t http_server_manager_init(void);

/** @brief Start the server and listen. The server itself is given the
 *         WebSocket routes and one wildcard; a request on that wildcard is
 *         matched against the manager's route table (registration order),
 *         the asset catch-all behind it. */
esp_err_t http_server_manager_start(void);

/** @brief Stop the server and release resources. */
esp_err_t http_server_manager_stop(void);

/**
 * @brief Register one API route.
 *
 * The route goes into the manager's table and is matched there, in
 * registration order, by httpd's own rule (httpd_uri_match_wildcard): the
 * first route whose template and method fit answers. Before the start or
 * after it, a route is served from the next request on. Exception: a
 * WebSocket route registers before the start only (the server itself
 * matches those, ESP_ERR_INVALID_STATE after it).
 *
 * A route that could never be reached is refused with
 * ESP_ERR_HTTPD_HANDLER_EXISTS: the same path and method again, or a path
 * that a wildcard registered before it already takes. A full table is
 * ESP_ERR_NO_MEM. Each refusal is logged as an error.
 *
 * Call it from one task at a time (the composition root does). The
 * handler and the user_ctx must outlive the server; the struct itself is
 * copied.
 */
esp_err_t http_server_manager_register_uri(const httpd_uri_t *uri);

/** @brief Register several API routes at once (same rules as register_uri). */
esp_err_t http_server_manager_register_handlers(const httpd_uri_t *uris, size_t count);

/**
 * @brief Register a static asset table (array terminated by a zeroed sentinel:
 *        an entry with uri == NULL). Only allowed between init and start; tables
 *        are read lock-free by the catch-all afterwards. Earlier-registered
 *        tables win on conflicting URIs.
 */
esp_err_t http_server_manager_register_assets(const http_asset_t *table);

/**
 * @brief Inject the fetch-on-miss downloader (typically download component's
 *        "ensure present" function, wired by main). NULL disables fetch-on-miss;
 *        missing files then 404 (with the source_url logged).
 */
esp_err_t http_server_manager_set_asset_fetcher(http_asset_fetch_fn_t fn);

/**
 * Optional per-request admission gate (network-trust lockdown,
 * wifi_manager TASK 2026-07-08). Called for EVERY request (API routes,
 * WebSocket handshakes, and asset/catch-all serving) with the accepted
 * socket's fd. Return false to reject (HTTP 403 / WS handshake refused).
 * The gate must be fast and non-blocking (httpd task context). NULL
 * disables gating. Wired by main (composition root), typically to
 * wifi_manager_http_request_allowed().
 */
typedef bool (*http_request_gate_fn_t)(int sockfd);
esp_err_t http_server_manager_set_request_gate(http_request_gate_fn_t fn);

/**
 * Optional lock gate (2026-11-27, the script engine's ECU flash lock):
 * called for every HTTP request that passed the admission gate and the
 * password, with its method (HTTP_GET, HTTP_POST, ...) and URI (query
 * included). Return false to refuse it with 423 Locked: while an ECU is
 * being written, nothing may reboot, update or reconfigure the device.
 * WebSocket frames are not asked (their handshake, a GET, was). Fast and
 * non-blocking (httpd task). NULL removes it. One gate; the composition
 * root wires it (to script_engine_http_allowed(), 2026-11-30).
 */
typedef bool (*http_lock_gate_fn_t)(int method, const char *uri);
esp_err_t http_server_manager_set_lock_gate(http_lock_gate_fn_t fn);

/** The TCP port the server listens on (80 unless overridden at build
 *  time): for in-device clients that replay requests over loopback
 *  (ble_http). */
uint16_t http_server_manager_port(void);

/**
 * The link credential (2026-12-04): what an in-device client shows when it
 * forwards the requests of a local link that it has authenticated itself
 * and that cannot carry the admin password (ble_http: a paired Bluetooth
 * link whose passkey is the owner's own). Sent as `Authorization: Bearer
 * <credential>` over loopback.
 *
 * 128 random bits made at every boot, kept in RAM only. The server takes
 * it only on a connection the unit made to itself (both addresses
 * loopback), so it is worth nothing to a client on a network. A request
 * that shows it passes where an app token passes: it cannot create or
 * revoke app tokens, and changing the admin password still needs the
 * current one.
 *
 * The caller answers for the link: it must send the credential only for a
 * request that arrived on a link it holds to be the owner's.
 *
 * @param out      Gets the credential, NUL-terminated.
 * @param out_len  At least HTTP_SERVER_MANAGER_LINK_CREDENTIAL_LEN.
 * @return ESP_OK; ESP_ERR_INVALID_ARG; ESP_ERR_INVALID_STATE before the
 *         server's settings were applied (no credential exists yet).
 */
#define HTTP_SERVER_MANAGER_LINK_CREDENTIAL_LEN 37
esp_err_t http_server_manager_link_credential(char *out, size_t out_len);

/**
 * The admin password as a rule of the product (2026-12-04, items A2 and A5
 * of the EU cybersecurity list). Off, the default: the password is the
 * owner's choice, "Require a password" is a switch and the password can be
 * removed. On:
 *
 *  - a stored password is asked for whatever the switch says, and it can be
 *    changed but not removed;
 *  - while none is stored, the device shows nothing: the page (its embedded
 *    files), `GET /api/auth/state` and the route that sets the first
 *    password answer, every other request is refused with 401 and a body
 *    that says why. The page asks for the first password at the next visit.
 *
 * The composition root calls it once, before the settings' boot apply
 * (settings_manager_start()).
 */
void http_server_manager_set_password_mandatory(bool mandatory);

/**
 * @brief The setup window of a device that is not set up yet: only the page
 *        (its embedded files), `GET /api/auth/state` and the routes
 *        registered under @p prefix answer. Every other request, WebSocket
 *        handshakes included, is refused with 403 and a body that carries
 *        `"setup":true`, whatever credential it shows; nothing is judged
 *        and nothing is counted. The state route says `"setup":true`, so
 *        the page shows the setup form and nothing else.
 *
 * @param prefix  e.g. "/api/setup/": starts and ends with a slash, at most
 *                23 characters. NULL or "" lifts the restriction.
 * @return ESP_ERR_INVALID_ARG for a prefix of another shape.
 *
 * The composition root calls it before http_server_manager_start().
 */
esp_err_t http_server_manager_serve_only(const char *prefix);

/** Why @p password cannot be an admin password (8 to 64 bytes, no control
 *  character): a text for the user, or NULL when it can. */
const char *http_server_manager_password_reason(const char *password);

/** True when an admin password is stored. */
bool http_server_manager_admin_password_set(void);

/**
 * @brief Store an admin password without a current one: for the device's
 *        own setup, which sits behind a button on the device. Every app
 *        token is revoked and every login ends, as when the route changes
 *        the password. Blocks for one derivation (about a second). Not for
 *        a route handler: while the server runs, the work is done on the
 *        server's task and this call waits for it.
 * @return ESP_ERR_INVALID_ARG when http_server_manager_password_reason()
 *         has a reason, ESP_FAIL when the record could not be written.
 */
esp_err_t http_server_manager_set_admin_password(const char *password);

/** Occupancy of the route table (boot health report): routes registered so
 *  far, WebSocket channels included, and the table's size. A registration
 *  beyond it is refused and logged as an error. */
void http_server_manager_capacity(size_t *used, size_t *cap);

/**
 * @brief The underlying server handle, for APIs that require it (e.g. async
 *        WebSocket sends via httpd_ws_send_frame_async).
 * @return Handle, or NULL when not started.
 * @warning Escape hatch. Do not register handlers through it directly: the
 *          server holds a wildcard for every path and method (the manager's
 *          dispatcher), so it refuses any handler registered behind it, and
 *          such a handler would bypass the gates.
 */
httpd_handle_t http_server_manager_handle(void);

/* ---- HTTPS (2026-12-05) ---------------------------------------------------------
 * A second server on port 443 with the same routes behind the same gates,
 * on by default (the setting `https`), with a certificate the unit makes
 * for itself at its first start (README "HTTPS"). A handler does not have
 * to know which server called it. */
#define HTTP_SERVER_MANAGER_TLS_PORT 443

/**
 * The names the unit's certificate holds: @p common_name as its subject
 * (the unit's own name, "wican_0123456789ab") and up to four more as its
 * alternative names, each a DNS name ("wican_0123456789ab.local") or an
 * IPv4 address ("192.168.80.1"). Before the start; used when a certificate
 * is made, so a later change shows only in the next certificate (after a
 * factory reset).
 * @return ESP_ERR_INVALID_ARG for a name that is not letters, digits, '-',
 *         '.', '_' (63 characters at most), or for more than four.
 */
esp_err_t http_server_manager_set_tls_names(const char *common_name,
                                            const char *const *alt_names,
                                            size_t count);

/** This request came over HTTPS. */
bool http_server_manager_req_is_secure(httpd_req_t *req);

/** This socket is a session of the HTTPS server (its handshake is done and
 *  it has not closed). Any task. */
bool http_server_manager_fd_is_secure(int fd);

/** The server a session's socket belongs to: the HTTPS server's handle for
 *  one of its sessions, the handle of the server in clear otherwise. For
 *  the httpd calls that take a handle and a socket. Any task. */
httpd_handle_t http_server_manager_server_of(int fd);

/** The HTTPS server's handle, NULL while it does not run. The same warning
 *  as for http_server_manager_handle(). */
httpd_handle_t http_server_manager_secure_handle(void);

/**
 * Write to a session of the HTTPS server from outside a request (a
 * WebSocket frame). ONLY on the HTTPS server's own task (httpd_queue_work
 * with http_server_manager_secure_handle()): the TLS session is not made
 * for two tasks. Never waits.
 * @return the bytes taken (at most 2048 a call, the caller comes again for
 *         the rest), 0 when the client has no room now (the same bytes
 *         again later), -1 when the session is over or not one of this
 *         server's: the caller ends it.
 */
int http_server_manager_session_write(int fd, const uint8_t *data, size_t len);

/**
 * A listener for the end of a session (2026-11-18): called on the server's
 * task with the session's socket BEFORE that socket is closed. For a
 * component that sends on a session's socket from a task of its own (the
 * WebSocket channels): it forgets the socket here, under its own lock, so
 * it can never send on a socket that is closed or whose number a later
 * connection took. The server itself frees a session's context only AFTER
 * it closed the socket, which leaves that window open.
 *
 * The hook must be short and must not call back into the server. At most
 * HTTP_SERVER_MANAGER_CLOSE_HOOKS; one more is refused with
 * ESP_ERR_NO_MEM and logged as an error.
 */
#define HTTP_SERVER_MANAGER_CLOSE_HOOKS 4
typedef void (*http_session_close_fn_t)(int sockfd);
esp_err_t http_server_manager_register_close_hook(http_session_close_fn_t fn);

/**
 * The server's security events (2026-12-04), for one listener: who logged
 * in, who was refused, and what was done to the admin password and the app
 * tokens. The composition root sets the listener and files the events in
 * the security log. Called on the task that served the request (or on the
 * setup's, for a password the device's own setup set): the listener must
 * not block and must not call back into the server. @p peer is the
 * client's address as text ("" when there is none), @p detail a word for
 * the record (a token's name, an origin), never a secret.
 */
typedef enum
{
    HTTP_SECURITY_LOGIN = 0,        /**< the admin password was right        */
    HTTP_SECURITY_LOGIN_FAILED,     /**< a wrong admin password              */
    HTTP_SECURITY_LOGOUT,
    HTTP_SECURITY_TOKEN_REFUSED,    /**< a token or credential not valid     */
    HTTP_SECURITY_CROSS_SITE,       /**< refused: made by another site's page */
    HTTP_SECURITY_PASSWORD_SET,     /**< the first admin password            */
    HTTP_SECURITY_PASSWORD_CHANGED,
    HTTP_SECURITY_PASSWORD_REMOVED,
    HTTP_SECURITY_TOKEN_CREATED,    /**< detail: the token's name            */
    HTTP_SECURITY_TOKEN_REVOKED,    /**< detail: the token's name            */
} http_security_event_t;
typedef void (*http_security_sink_fn_t)(http_security_event_t event,
                                        const char *peer,
                                        const char *detail);
void http_server_manager_set_security_sink(http_security_sink_fn_t fn);

/** The address of a request's client as text (an IPv4 address in dotted
 *  form, an IPv6 address written out), "" when it cannot be told.
 *  @p out_len of 40 holds every address. For a route that files a
 *  security event of its own. */
void http_server_manager_peer_text(httpd_req_t *req, char *out,
                                   size_t out_len);

#ifdef __cplusplus
}
#endif
