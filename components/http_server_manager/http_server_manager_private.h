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
 * @file http_server_manager_private.h
 * @brief Internal declarations shared between http_server_manager .c files.
 *        Not part of the public API. Do not include from other components.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"
#include "http_server_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HSM_MAX_ASSET_TABLES 16
/* 48 overflowed 2026-07-06 when autopid's std_scan routes landed; 64
   overflowed 2026-07-07 when /api/usb/acm* + /api/scripts* landed: the
   rejects surface as 404s on whatever registers LATER (ws channels,
   /api/logs). Watch the "route buffer full" boot error when adding
   routes. Each slot is one httpd_uri_t (~16 B) in PSRAM: cheap. */
/* The route table (PSRAM). History of running out, each time with the LAST
 * registration refused and nothing else to show for it:
 *   2026-07-08  83 static routes + the WebSocket channels overflowed 80
 *               (dtc + dbc routes; symptom: ws channel 404s)
 *   2026-09-07  the script_engine reference / examples / check routes
 *               overflowed 96
 *   2026-10-03  112 of 112 in use, found the day the table got an occupancy
 *               getter (http_server_manager_capacity, WICAN CAPS http_routes,
 *               /api/status health.caps): one more route (/api/j1939) and
 *               /ws/log was refused
 * 144 leaves 31 free; the boot report latches a fault below 2.
 *   2026-10-28  138 of 144 with the chip firmware route (issue #1023); the
 *               wire tools and the CAN self-test add four more: 160. */
#define HSM_MAX_BUFFERED_URIS 160
#define HSM_PATH_MAX 192

/* The server task's stack (2026-10-31): 12 KB in PSRAM by default
   (CONFIG_HTTP_SERVER_MANAGER_STACK_PSRAM; every flash access a handler
   makes runs through the flash_jobs worker), 8 KB internal otherwise (the
   2026-09-22 size). The history of the number is in http_server_manager.c. */
#if CONFIG_HTTP_SERVER_MANAGER_STACK_PSRAM
#define HSM_STACK_PSRAM 1
#define HSM_STACK_BYTES 12288
#else
#define HSM_STACK_PSRAM 0
#define HSM_STACK_BYTES 8192
#endif

/* ---- match (http_server_manager_match.c, pure / host-testable) ------------ */

/**
 * @brief Normalize a request URI into @p out: strip query ('?') and fragment
 *        ('#'), reject traversal ("..") and over-long paths.
 * @return ESP_OK, or ESP_ERR_INVALID_ARG on traversal/overflow.
 */
esp_err_t hsm_match_normalize(const char *uri, char *out, size_t out_len);

/**
 * @brief Find the first asset entry matching @p uri across the registered
 *        tables (earlier tables win; within a table, first entry wins).
 *
 * Exact entries match the whole URI. Prefix entries (uri ending in slash-then-asterisk) match
 * any path beneath them; @p fs_path_out then receives entry->fs_path joined
 * with the remainder. For exact FS entries @p fs_path_out is entry->fs_path.
 *
 * @param tables       Array of table pointers (each sentinel-terminated).
 * @param table_count  Number of tables.
 * @param fs_path_out  Resolved filesystem path (untouched for embedded entries).
 * @return Matching entry, or NULL.
 */
const http_asset_t *hsm_match_resolve(const http_asset_t *const *tables,
                                      size_t table_count, const char *uri,
                                      char *fs_path_out, size_t fs_path_len);

/** @brief MIME type from a path's extension ("application/octet-stream" fallback). */
const char *hsm_match_mime_from_path(const char *path);

/* ---- routes (http_server_manager_route.c, pure / host-tested, 2026-12-03) --
   The manager matches a request against its own table: the server holds the
   WebSocket routes and one wildcard whose handler asks hsm_route_find().
   Every route the server holds costs it a record and a copy of the path in
   internal RAM; the table is in PSRAM. README "Routes are matched by the
   manager". */

typedef enum
{
    HSM_ROUTE_HIT = 0,   /* a registered route answers: its index is given   */
    HSM_ROUTE_ASSET,     /* a GET no route took: the asset catch-all's        */
    HSM_ROUTE_METHOD,    /* no route for this method on this path: 405        */
} hsm_route_verdict_t;

/**
 * @brief The path of a request line, as the server itself reads it: an
 *        origin-form target, or an absolute one (the path behind the host).
 *        Query and fragment are not part of it.
 * @param connect  The request's method is CONNECT (its target is a host).
 * @param len_out  The path's length (it is not terminated there).
 * @return The path inside @p uri, NULL for a target without one.
 */
const char *hsm_route_path(const char *uri, bool connect, size_t *len_out);

/**
 * @brief The route that answers @p method on @p path: the first one, in
 *        registration order, whose template matches by the server's rule
 *        (httpd_uri_match_wildcard) and whose method is this one or HTTP_ANY.
 * @param idx_out  The route's index for HSM_ROUTE_HIT (may be NULL).
 */
hsm_route_verdict_t hsm_route_find(const httpd_uri_t *routes, size_t count,
                                   const char *path, size_t path_len,
                                   int method, size_t *idx_out);

/**
 * @brief Whether a route about to be registered could ever be reached: the
 *        index of the route that already answers its template with this
 *        method (the same route again, or a wildcard before it), -1 for
 *        none. The server's own test at a registration.
 */
int hsm_route_taken_by(const httpd_uri_t *routes, size_t count,
                       const char *uri, int method);

/* ---- admin password (auth.c pure + settings.c, 2026-07-19) ----------------- */

/** PURE credential check (host-tested): Authorization header (Basic
 *  (any username, password part decides) or Bearer) OR the
 *  `wican_auth` cookie vs @p password. Empty/NULL password = open. */
bool hsm_auth_check(const char *auth_hdr, const char *cookie_hdr,
                    const char *password);

/** One secret a request presents, judged: 0 = not accepted, anything else
 *  is the caller's verdict. */
typedef int (*hsm_secret_fn_t)(const char *secret, void *ctx);

/** PURE (host-tested): every secret the request presents goes to @p fn
 *  until one is accepted: the Bearer value or the password part of Basic
 *  (any username), then each `wican_auth` cookie. Returns that verdict, 0
 *  when none was accepted. */
int hsm_auth_scan(const char *auth_hdr, const char *cookie_hdr,
                  hsm_secret_fn_t fn, void *ctx);

/** PURE: flat comparison, every byte takes part whatever the mismatches. */
bool hsm_auth_equal_flat(const char *a, const char *b);

esp_err_t   hsm_settings_register(void);
bool        hsm_auth_enabled(void);   /* enabled AND a password stored  */
const char *hsm_auth_password(void);

/* ---- app tokens (token_core.c pure + token.c, 2026-11-29, issue #1106) ------
   With the admin password on, a client that knows the password can ask the
   device for a secret of its own (`POST /api/auth/token`) and present that
   from then on, so it never has to keep the password. The device keeps the
   SHA-256 of each token, by name, in NVS; a token is accepted wherever the
   password is. README "App tokens". */

#define HSM_TOKEN_MAX      8    /* names; `GET /api/auth/tokens` says how many
                                   are in use, a ninth is refused with 507 */
#define HSM_TOKEN_NAME_MAX 32   /* 31 characters */
#define HSM_TOKEN_PREFIX   "wct_"
#define HSM_TOKEN_HEX      32   /* 128 random bits as lowercase hex */
#define HSM_TOKEN_LEN      (sizeof(HSM_TOKEN_PREFIX) - 1 + HSM_TOKEN_HEX)
#define HSM_TOKEN_HASH_LEN 32   /* SHA-256 */

typedef struct
{
    char    name[HSM_TOKEN_NAME_MAX];  /* "" = a free slot                 */
    uint8_t hash[HSM_TOKEN_HASH_LEN];  /* of the token, never the token    */
    int64_t created;                   /* epoch s by the device's clock    */
} hsm_token_t;

/** How a request showed that it may pass. */
typedef enum
{
    HSM_AUTH_NONE = 0,   /* nothing the device accepts                     */
    HSM_AUTH_OPEN,       /* the admin password is off                      */
    HSM_AUTH_PASSWORD,   /* the admin password itself                      */
    HSM_AUTH_TOKEN,      /* an app token                                   */
} hsm_auth_kind_t;

/* PURE (token_core.c, host-tested); a table is HSM_TOKEN_MAX entries */
/** 1..31 characters of printable ASCII, no double quote, no backslash. */
bool hsm_token_name_ok(const char *name);
/** `wct_` and 32 lowercase hex digits, nothing else. */
bool hsm_token_format_ok(const char *secret);
void hsm_token_format(const uint8_t rnd[HSM_TOKEN_HEX / 2],
                      char out[HSM_TOKEN_LEN + 1]);
/** The slot whose token has this hash, -1 for none (flat over the table). */
int  hsm_token_find_hash(const hsm_token_t *table,
                         const uint8_t hash[HSM_TOKEN_HASH_LEN]);
int  hsm_token_find_name(const hsm_token_t *table, const char *name);
/** @p name gets this token: its own slot again (the old token is gone),
 *  else a free one. Returns the slot, -1 when the table holds
 *  HSM_TOKEN_MAX other names or the name is not one. */
int  hsm_token_put(hsm_token_t *table, const char *name,
                   const uint8_t hash[HSM_TOKEN_HASH_LEN], int64_t created);
bool hsm_token_remove(hsm_token_t *table, const char *name);
int  hsm_token_count(const hsm_token_t *table);
/** A query value's %XX and `+` decoded in place. */
void hsm_token_unescape(char *s);

/* the store and the routes (token.c) */
/** At the boot apply, once the password is known: the stored tokens are
 *  read; tokens made under another admin password are dropped. */
void hsm_tokens_boot(void);
/** What the request's headers present (NULL = the header is not there).
 *  @p token_slot gets the slot of an accepted token, -1 otherwise. */
hsm_auth_kind_t hsm_tokens_classify(const char *auth_hdr,
                                    const char *cookie_hdr, int *token_slot);
/** The same for a request (its Authorization and Cookie headers). */
hsm_auth_kind_t hsm_request_auth(httpd_req_t *req, int *token_slot);
/** The gate let a request pass on the token of @p slot (the list's `uses`). */
void      hsm_tokens_used(int slot);
esp_err_t hsm_tokens_register_routes(void);
/** The table as it is and how often each token was accepted since boot
 *  (both HSM_TOKEN_MAX entries); returns the names in use. */
int       hsm_tokens_snapshot(hsm_token_t *out, uint32_t *uses);
/** ESP_ERR_NOT_FOUND for a name the table does not hold. */
esp_err_t hsm_tokens_revoke(const char *name);

/* ---- serve (http_server_manager_serve.c, target only) --------------------- */

/** @brief The GET catch-all handler installed last; walks the asset tables. */
esp_err_t hsm_serve_catchall(httpd_req_t *req);

/* Accessors serve.c uses to reach the registries owned by the core file. */
const http_asset_t *const *hsm_asset_tables(size_t *count_out);
http_asset_fetch_fn_t      hsm_asset_fetcher(void);

/** The route a row of the audit belongs to; NULL past the registered
 *  routes (the catch-all's row). */
const httpd_uri_t *hsm_route_at(size_t idx);

/* ---- the flash audit (audit_core.c pure, audit.c target, 2026-10-31) -------
   The SPI flash counters (reads, writes, erases: CONFIG_SPI_FLASH_ENABLE_
   COUNTERS) are read before and after every handler by the gate
   trampoline and the deltas accounted to the route's row; the catch-all
   (the asset server) has the last row. A route whose row moved touched the
   flash from the server task, or served while another task did: the
   superset to read when the task's stack placement is in question. */

typedef struct
{
    uint32_t reads;
    uint32_t writes;
    uint32_t erases;
} hsm_flash_ops_t;

typedef struct
{
    uint32_t        requests;
    hsm_flash_ops_t ops;
} hsm_audit_row_t;

#define HSM_AUDIT_ROWS     (HSM_MAX_BUFFERED_URIS + 1)
#define HSM_AUDIT_CATCHALL HSM_MAX_BUFFERED_URIS

/** PURE: account one request's deltas (@p after minus @p before) to row
 *  @p idx; an index past the table lands on the last row. */
void hsm_audit_account(hsm_audit_row_t *rows, size_t row_count, size_t idx,
                       const hsm_flash_ops_t *before,
                       const hsm_flash_ops_t *after);

/** PURE: the row's requests moved at least one counter. */
bool hsm_audit_row_touched_flash(const hsm_audit_row_t *row);

/** The counters now (zeros without CONFIG_SPI_FLASH_ENABLE_COUNTERS). */
void hsm_audit_snapshot(hsm_flash_ops_t *out);

/** A request on row @p idx finished: snapshot and account. */
void hsm_audit_note(size_t idx, const hsm_flash_ops_t *before);

/** The table (HSM_AUDIT_ROWS rows; read without a lock: counters). */
const hsm_audit_row_t *hsm_audit_rows(size_t *count_out);

/* ---- the `http` console command (http_server_manager_cli.c) --------------- */

esp_err_t hsm_register_cli(void);

#ifdef __cplusplus
}
#endif
