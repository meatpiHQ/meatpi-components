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
 *               wire tools and the CAN self-test add four more: 160.
 *   2026-12-04  153 in use; the four routes of the login would leave 3
 *               free: 176. */
#define HSM_MAX_BUFFERED_URIS 176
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

/* ---- admin password (2026-07-19; a salted hash of its own, a login session,
        a delay after wrong passwords and a cross-site rule since 2026-12-04:
        the EU cybersecurity list's items E1, A3, A4). README "Admin
        password". ----------------------------------------------------------- */

/* what a request presents (auth.c, pure / host-tested) */

/** The one secret of an Authorization header: the Bearer value, or the
 *  password part of Basic (any user name). false for no header, another
 *  scheme, base64 that is none, or a secret that does not fit @p out. */
bool hsm_auth_header_secret(const char *auth_hdr, char *out, size_t out_len);

/** The next cookie named @p name in a Cookie header, from @p *cursor on
 *  (start it at the header; it is moved behind the cookie found). A name
 *  that is only the tail of another cookie's name is not it. false when
 *  there is no further one; a value that does not fit is skipped. */
bool hsm_cookie_next(const char **cursor, const char *name, char *out,
                     size_t out_len);

/** Flat comparison: every byte takes part whatever the mismatches. */
bool hsm_flat_equal(const void *a, const void *b, size_t len);

/** A new admin password: NULL when it may be stored, else what is wrong
 *  with it (a text for the client). 8 to 64 bytes, no control character. */
const char *hsm_password_rule(const char *password);

#define HSM_PW_MIN 8
#define HSM_PW_MAX 64

/** What the device asks of a request (2026-12-04, items A2 and A5 of the EU
 *  cybersecurity list). */
typedef enum
{
    HSM_ASK_NOTHING = 0,  /* open: every request passes                     */
    HSM_ASK_CREDENTIAL,   /* a password is stored and asked for             */
    HSM_ASK_FIRST,        /* the password is mandatory and none is stored:
                             the page, the state and the route that sets the
                             first password pass, nothing else              */
} hsm_ask_t;

/**
 * @param mandatory  the product's rule
 *                   (http_server_manager_set_password_mandatory())
 * @param enabled    the owner's switch "Require a password"; it has no say
 *                   where the password is mandatory
 * @param stored     a password is stored
 */
hsm_ask_t hsm_ask(bool mandatory, bool enabled, bool stored);

/** The setup window (http_server_manager_serve_only()): does a route whose
 *  registered path is @p uri answer? Only the routes under @p prefix do
 *  (the prefix ends with its slash, so "/api/setup/" does not let
 *  "/api/setups" through). Pure. */
bool hsm_only_passes(const char *prefix, const char *uri);

/* where a request comes from (auth.c, pure / host-tested): a browser tells
   the site a request was made from, and a request made by another site's
   page is refused before any credential is looked at */
typedef struct
{
    bool        changes;    /* the method is not GET, HEAD or OPTIONS         */
    bool        websocket;  /* a WebSocket handshake                          */
    bool        route;      /* a registered route, not the asset server       */
    const char *origin;     /* the headers, NULL = not sent                   */
    const char *host;
    const char *fwd_host;   /* X-Forwarded-Host (a reverse proxy)             */
    const char *fetch_site; /* Sec-Fetch-Site                                 */
} hsm_site_req_t;

/** The Origin names the host this request was sent to (Host, or the first
 *  X-Forwarded-Host), port included (the scheme's own when left out). */
bool hsm_site_same(const char *origin, const char *host,
                   const char *fwd_host);

/** false for a request another site's page made: a registered route
 *  asked for with `Sec-Fetch-Site: cross-site` or `same-site`, or a
 *  request that changes something (or opens a WebSocket) whose Origin is
 *  not this host. `Sec-Fetch-Site: same-origin` or `none` passes without
 *  the Origin being compared (the browser's own word; it is what an https
 *  reverse proxy that rewrites the Host leaves to go by). A client that
 *  sends neither header is no browser. */
bool hsm_site_allowed(const hsm_site_req_t *r);

/* a client's address: 16 bytes, an IPv4 one as ::ffff:a.b.c.d */
#define HSM_ADDR_LEN  16
#define HSM_ADDR_TEXT 40

/** "192.168.80.2" or the eight groups of an IPv6 address. */
void hsm_addr_text(const uint8_t addr[HSM_ADDR_LEN], char *out,
                   size_t out_len);
/** The unit itself: 127.0.0.0/8 (also as ::ffff:127.x.y.z) or ::1. */
bool hsm_addr_is_loopback(const uint8_t addr[HSM_ADDR_LEN]);

/* login sessions (session.c, pure / host-tested): the page logs in once
   and is given 128 random bits in a cookie; the table is RAM only, so a
   restart logs every browser out */
#define HSM_SESSION_MAX    8
#define HSM_SESSION_ID_LEN 16
#define HSM_SESSION_HEX    (2 * HSM_SESSION_ID_LEN)
#define HSM_SESSION_IDLE_S 3600u    /* unused this long: gone             */
#define HSM_SESSION_COOKIE "wican_session"
/* a login over HTTPS: a cookie of its own name, marked Secure. A browser
   does not let a page in clear replace a Secure cookie, so one name for
   both would lock the page in clear out after a login over HTTPS */
#define HSM_SESSION_COOKIE_TLS "wican_session_tls"

typedef struct
{
    bool     used;
    uint8_t  id[HSM_SESSION_ID_LEN];
    uint8_t  addr[HSM_ADDR_LEN];    /* who logged in (for the list)       */
    uint32_t created_s;             /* seconds since boot                 */
    uint32_t used_s;
} hsm_session_t;

/** 32 lowercase hex digits and nothing else. */
bool hsm_session_id_parse(const char *hex, uint8_t id[HSM_SESSION_ID_LEN]);
void hsm_session_id_format(const uint8_t id[HSM_SESSION_ID_LEN],
                           char out[HSM_SESSION_HEX + 1]);
/** A new session: a free slot, else the one unused for the longest time.
 *  Returns the slot. */
int  hsm_session_put(hsm_session_t *table, const uint8_t id[HSM_SESSION_ID_LEN],
                     const uint8_t addr[HSM_ADDR_LEN], uint32_t now_s);
/** The session of this id (flat over the table), -1 for none. A session
 *  past its idle time is dropped on the way; the one found counts as used
 *  now. */
int  hsm_session_find(hsm_session_t *table,
                      const uint8_t id[HSM_SESSION_ID_LEN], uint32_t now_s);
bool hsm_session_drop(hsm_session_t *table,
                      const uint8_t id[HSM_SESSION_ID_LEN]);
/** Every session ends but the one in @p keep_slot (-1 = all). Returns how
 *  many ended. */
int  hsm_session_drop_all(hsm_session_t *table, int keep_slot);
int  hsm_session_count(hsm_session_t *table, uint32_t now_s);

/* wrong passwords (session.c, pure / host-tested): three in a row cost
   nothing, then every further one must wait, 1 s doubling up to 64 s, per
   client address. Nobody is locked out: a wait ends, a right password
   clears the count, and a count is forgotten 15 minutes after its last
   failure. */
#define HSM_THROTTLE_MAX      8
#define HSM_THROTTLE_FREE     3
#define HSM_THROTTLE_CAP_S    64u
#define HSM_THROTTLE_FORGET_S 900u

typedef struct
{
    bool     used;
    uint8_t  addr[HSM_ADDR_LEN];
    uint16_t fails;
    uint32_t last_fail_s;
    uint32_t blocked_until_s;
} hsm_throttle_t;

/** Seconds this client must still wait before a password of its is
 *  judged (0 = now). A client the table does not know waits only when
 *  every row is in use by another: then for the row that failed longest
 *  ago, the one its own failure would take over. */
uint32_t hsm_throttle_wait(const hsm_throttle_t *table,
                           const uint8_t addr[HSM_ADDR_LEN], uint32_t now_s);
/** A judged secret was wrong. Returns the wait that follows; @p fails_out
 *  (may be NULL) gets the count. A client that takes over another's row
 *  goes on with that row's count: changing the address buys nothing. */
uint32_t hsm_throttle_fail(hsm_throttle_t *table,
                           const uint8_t addr[HSM_ADDR_LEN], uint32_t now_s,
                           uint16_t *fails_out);
/** A judged secret was right: the client's count is gone. */
void     hsm_throttle_ok(hsm_throttle_t *table,
                         const uint8_t addr[HSM_ADDR_LEN]);

/* SHA-256 and PBKDF2 through the PSA interface (crypto.c; host-tested
   against the published vectors) */
#define HSM_SHA256_LEN 32

bool hsm_sha256(const void *data, size_t len, uint8_t out[HSM_SHA256_LEN]);
bool hsm_pbkdf2_sha256(const char *password, const uint8_t *salt,
                       size_t salt_len, uint32_t iterations,
                       uint8_t out[HSM_SHA256_LEN]);

/* the password's record (cred.c): NVS namespace `hsm_auth`, key `admin`.
   The password itself is stored nowhere. */
#define HSM_CRED_VERSION   1u
#define HSM_CRED_SALT_LEN  16
#define HSM_CRED_ITER      10000u   /* a new record's cost (README: measured) */
#define HSM_CRED_ITER_MIN  1000u
#define HSM_CRED_ITER_MAX  1000000u
#define HSM_CRED_TAG_LEN   16

typedef struct
{
    uint32_t version;
    uint32_t iterations;
    uint8_t  salt[HSM_CRED_SALT_LEN];
    uint8_t  hash[HSM_SHA256_LEN];
} hsm_cred_t;

/** At the boot apply: the record is read. */
void      hsm_cred_boot(void);
bool      hsm_cred_present(void);
/** Whether @p secret is the admin password. The first right one costs the
 *  key derivation, every later one a SHA-256 (a keyed digest of the right
 *  password is kept in RAM); a wrong one always costs the derivation. */
bool      hsm_cred_check(const char *secret);
/** A new password: a fresh salt, the derivation, the record in NVS. The
 *  RAM copy changes only when the write held. */
esp_err_t hsm_cred_set(const char *password);
/** No password any more: the record leaves NVS. The RAM copy goes only
 *  when the erase held. Nothing stored is ESP_OK. */
esp_err_t hsm_cred_clear(void);
/** A settings file of version 1 held the password in clear: the record is
 *  made from it, unless the record on hand already is this password (the
 *  step is repeated after a power cut). */
esp_err_t hsm_cred_import_v1(const char *clear);
/** What ties the app tokens to the password of their day (zeros without a
 *  record). */
void      hsm_cred_tag(uint8_t out[HSM_CRED_TAG_LEN]);
/** For the console: a new record's cost, this record's, and how long the
 *  last derivation took. */
void      hsm_cred_info(uint32_t *iterations, uint32_t *last_ms);

esp_err_t hsm_settings_register(void);
bool      hsm_auth_enabled(void);   /* a credential is asked for (HSM_ASK_CREDENTIAL):
                                       a password is stored, and the switch is on or
                                       the password is mandatory */
bool      hsm_auth_first(void);     /* HSM_ASK_FIRST: mandatory, none stored      */
bool      hsm_auth_mandatory(void); /* the product's rule                         */
const char *hsm_only_prefix(void);  /* the setup window's prefix, NULL = no window */

/* ---- the settings document between its versions (migrate.c, pure) -------- */
struct cJSON;

/**
 * @brief Bring a settings document of an older version to this one. From
 *        version 1: the password it held in clear (`auth_password`) leaves
 *        the document.
 * @param clear_out  receives that password ("" when the document held
 *                   none); NULL when the caller has no use for it
 * @return ESP_OK; ESP_ERR_INVALID_ARG without a document;
 *         ESP_ERR_INVALID_SIZE when the password does not fit `clear_out`
 *         (it left the document all the same)
 */
esp_err_t hsm_settings_migrate(uint32_t from_version, struct cJSON *settings,
                               char *clear_out, size_t clear_len);

/** The rule beyond the schema: a document that brings a password
 *  (`auth_password`, not empty) is refused, `err` says where a password is
 *  set today. */
esp_err_t hsm_settings_check(const struct cJSON *settings, char *err,
                             size_t err_len);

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
    HSM_AUTH_SESSION,    /* the cookie of a login with the password        */
    HSM_AUTH_LINK,       /* the link credential, from the unit itself      */
} hsm_auth_kind_t;

/* ---- the link credential (2026-12-04, the EU cybersecurity list's item A7) ---
   A component of the firmware that forwards the requests of a local link it
   has authenticated itself (ble_http: the paired Bluetooth link) shows this
   in place of a password, which such a link cannot carry. 128 random bits
   made at every boot, kept in RAM, never stored, never sent off the unit;
   the gate takes it only on a connection the unit made to itself. A request
   that shows it passes like one with an app token: it cannot create or
   revoke tokens, and a new admin password still needs the current one.
   README "The link credential". The format is pure (token_core.c). */
#define HSM_LINK_PREFIX    "wcl_"
#define HSM_LINK_LEN       (sizeof(HSM_LINK_PREFIX) - 1 + HSM_TOKEN_HEX)

/** `wcl_` and 32 lowercase hex digits, nothing else. */
bool hsm_link_format_ok(const char *secret);
void hsm_link_format(const uint8_t rnd[HSM_TOKEN_HEX / 2],
                     char out[HSM_LINK_LEN + 1]);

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
/** At the boot apply, once the password's record is read: the stored
 *  tokens are read; tokens made under another admin password are dropped. */
void hsm_tokens_boot(void);
/** The slot of the token @p secret is, -1 for none (a secret that does not
 *  look like a token is not hashed). */
int       hsm_tokens_find_secret(const char *secret);
/** The gate let a request pass on the token of @p slot (the list's `uses`). */
void      hsm_tokens_used(int slot);
esp_err_t hsm_tokens_register_routes(void);
/** A new admin password: every token is gone, at once. Returns how many. */
int       hsm_tokens_revoke_all(void);
/** The tokens of a firmware that kept the password in clear carry a tag of
 *  that password. Called once the record made from it exists: such a store
 *  is tied to the record, so the update signs no app out. */
void      hsm_tokens_retag_v1(const char *clear);

/* the gate's judge, the login and the password routes (login.c) */
typedef enum
{
    HSM_GATE_PASS = 0,
    HSM_GATE_LOGIN,      /* 401: nothing the device accepts                */
    HSM_GATE_WAIT,       /* 429: wrong passwords from this address         */
    HSM_GATE_SITE,       /* 403: another site's page made the request      */
    HSM_GATE_FIRST,      /* 401: no admin password yet, and one is mandatory */
    HSM_GATE_SETUP,      /* 403: the setup window, and no route of the setup */
} hsm_gate_verdict_t;

/** A presented password, judged or not. */
typedef enum
{
    HSM_PW_RIGHT = 0,
    HSM_PW_WRONG,    /* judged and wrong: the address's count went up      */
    HSM_PW_WAIT,     /* not judged: this address must wait                 */
} hsm_pw_verdict_t;

void hsm_login_boot(void);
/** The request against the cross-site rule and the admin password.
 *  @p route: a registered route (false: the asset server). @p websocket: a
 *  WebSocket handshake. @p retry_s gets the wait of HSM_GATE_WAIT. */
hsm_gate_verdict_t hsm_gate_check(httpd_req_t *req, const httpd_uri_t *orig,
                                  bool route, bool websocket,
                                  uint32_t *retry_s);
/** The HTTP answer of a verdict that is not HSM_GATE_PASS. */
esp_err_t hsm_gate_answer(httpd_req_t *req, hsm_gate_verdict_t verdict,
                          uint32_t retry_s);
/** How the request showed that it may pass (HSM_AUTH_NONE: it did not).
 *  @p token_slot gets the slot of an accepted token, -1 otherwise. */
hsm_auth_kind_t hsm_request_auth(httpd_req_t *req, int *token_slot);
/** The same with the session's slot. @p wait_out is above 0 only when the
 *  request brought a password that was NOT judged, because its address has
 *  to wait that long (the answer is 429). A password that was judged and
 *  found wrong leaves it 0 (the answer is 401). */
hsm_auth_kind_t hsm_gate_judge(httpd_req_t *req, int *token_slot,
                               int *session_slot, uint32_t *wait_out);
/** The wait the request's address has to sit out before a password of its
 *  is judged again, 0 for none. */
uint32_t  hsm_gate_peer_wait(httpd_req_t *req);
/** @p secret as the admin password, from the request's address: the wait
 *  first, then the check, then the address's count. @p wait_out: the wait
 *  that is on (HSM_PW_WAIT) or follows (HSM_PW_WRONG). */
hsm_pw_verdict_t hsm_gate_judge_password(httpd_req_t *req, const char *secret,
                                         uint32_t *wait_out);
void      hsm_gate_peer_text(httpd_req_t *req, char *out, size_t out_len);
/** A security event to the listener (http_server_manager_sink.c); nothing
 *  without one. _req takes the peer from the request. */
void      hsm_security_note(http_security_event_t event, const char *peer,
                            const char *detail);
void      hsm_security_note_req(http_security_event_t event,
                                httpd_req_t *req, const char *detail);
/** A new session for the request's client; @p hex gets the cookie's value. */
void      hsm_gate_session_new(httpd_req_t *req,
                               char hex[HSM_SESSION_HEX + 1]);
/** The session the request's cookie names ends; false when it names none. */
bool      hsm_gate_session_end(httpd_req_t *req);
/** Every session ends but the one in @p keep_slot (-1 = all). */
int       hsm_gate_sessions_end(int keep_slot);
esp_err_t hsm_send_json(httpd_req_t *req, const char *status,
                        const char *body);
/** 429 with Retry-After. */
esp_err_t hsm_send_wait(httpd_req_t *req, uint32_t wait_s);
esp_err_t hsm_login_register_routes(void);
/** A route a client must reach before it has logged in (login, logout,
 *  state). */
bool      hsm_login_route_is_public(const httpd_uri_t *orig);
/** The route that sets the password: the one route beyond the public ones
 *  that answers while a mandatory password has not been set yet. */
bool      hsm_login_route_is_password(const httpd_uri_t *orig);
bool      hsm_login_route_is_state(const httpd_uri_t *orig);
httpd_handle_t hsm_server(void);  /* NULL until the start */
/** For the console: the tables as they are (HSM_SESSION_MAX and
 *  HSM_THROTTLE_MAX entries) and the seconds since boot they count in. */
uint32_t  hsm_login_snapshot(hsm_session_t *sessions, hsm_throttle_t *throttle);
/** A request body of at most @p len - 1 bytes, terminated. false when it
 *  is longer or did not arrive. */
bool      hsm_read_body(httpd_req_t *req, char *buf, size_t len);
/** The table as it is and how often each token was accepted since boot
 *  (both HSM_TOKEN_MAX entries); returns the names in use. */
int       hsm_tokens_snapshot(hsm_token_t *out, uint32_t *uses);
/** ESP_ERR_NOT_FOUND for a name the table does not hold. */
esp_err_t hsm_tokens_revoke(const char *name);

/* ---- serve (http_server_manager_serve.c, target only) --------------------- */

/** @brief The GET catch-all handler installed last; walks the asset tables. */
esp_err_t hsm_serve_catchall(httpd_req_t *req);

/** The request asks for a file that is part of the firmware (the page and
 *  its chunks): the same bytes on every unit, so it is served without a
 *  login, which is what lets the page show its own login form. A file from
 *  the filesystem is never one. */
bool hsm_serve_is_embedded(const char *request_uri);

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

/* ---- one request at a time, the end of a session (http_server_manager_lock.c) -- */

void hsm_request_lock_init(void);
/** A request is served under this lock on both servers; so is everything
 *  else that touches what a handler touches. Recursive. */
void hsm_request_lock(void);
void hsm_request_unlock(void);

/** Both servers' close_fn: the close listeners, then the socket. */
void hsm_session_close(httpd_handle_t hd, int sockfd);

/** The WebSocket routes and the dispatcher onto @p server (the server in
 *  clear and the HTTPS server hold the same); *@p held_out the WebSocket
 *  routes installed (may be NULL). */
esp_err_t hsm_install_routes(httpd_handle_t server, unsigned *held_out);

/* ---- the `http` console command (http_server_manager_cli.c) --------------- */

esp_err_t hsm_register_cli(void);

#ifdef __cplusplus
}
#endif
