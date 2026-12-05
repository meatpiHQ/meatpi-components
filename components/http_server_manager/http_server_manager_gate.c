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
 * @file http_server_manager_gate.c
 * @brief The gate's judge and the routes of the admin password
 *        (2026-12-04, the EU cybersecurity list's items A3 and A4).
 *
 *        A request passes when the password is off, or when it shows one
 *        of three things: the cookie of a login session, an app token, or
 *        the password itself (`Authorization: Basic` or `Bearer`). Before
 *        any of that is looked at, a request made by another site's page
 *        is refused (hsm_site_allowed).
 *
 *        The page logs in once (`POST /api/auth/login`) and is given 128
 *        random bits in the cookie `wican_session`, so the password
 *        travels once and a script of the page cannot read the cookie
 *        (HttpOnly). The table is RAM only: a restart logs every browser
 *        out. Wrong passwords are counted per client address and answered
 *        with a growing wait (429), never with a lockout. The pure rules
 *        are in http_server_manager_auth.c and _session.c, the password's
 *        record in _cred.c, the routes in _login.c.
 */
#include "http_server_manager_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"

static const char *TAG = "http_server_manager";

static hsm_session_t  s_sessions[HSM_SESSION_MAX] EXT_RAM_BSS_ATTR;
static hsm_throttle_t s_throttle[HSM_THROTTLE_MAX] EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_lock EXT_RAM_BSS_ATTR;
static StaticSemaphore_t s_lock_buf;       /* internal: FreeRTOS object */
static uint32_t s_site_refused EXT_RAM_BSS_ATTR;  /* since boot, for the log's pace */
static uint32_t s_token_refused EXT_RAM_BSS_ATTR; /* ... for tokens that are none */
static uint32_t s_link_refused EXT_RAM_BSS_ATTR;  /* ... and for link credentials */
/* the link credential of this boot (private.h); "" until the boot apply */
static char s_link_secret[HSM_LINK_LEN + 1] EXT_RAM_BSS_ATTR;

void hsm_login_boot(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
        memset(s_sessions, 0, sizeof(s_sessions));
        memset(s_throttle, 0, sizeof(s_throttle));
    }

    if (s_link_secret[0] == '\0')
    {
        uint8_t rnd[HSM_TOKEN_HEX / 2];

        /* the RF subsystem need not run: the ROM seeds the generator from
           the hardware source at boot, as for the session ids */
        esp_fill_random(rnd, sizeof(rnd));
        hsm_link_format(rnd, s_link_secret);
        memset(rnd, 0, sizeof(rnd));
    }
}

esp_err_t http_server_manager_link_credential(char *out, size_t out_len)
{
    if (out == NULL || out_len < sizeof(s_link_secret))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_link_secret[0] == '\0')
    {
        out[0] = '\0';
        return ESP_ERR_INVALID_STATE;
    }

    memcpy(out, s_link_secret, sizeof(s_link_secret));
    return ESP_OK;
}

static uint32_t now_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

static void lock(void)
{
    if (s_lock != NULL)
    {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_lock != NULL)
    {
        xSemaphoreGive(s_lock);
    }
}

/** A line for the 1st to 5th of a kind, then for every power of two: a
 *  client that keeps failing must not fill the log (standard, section 10). */
static bool worth_a_line(uint32_t count)
{
    return count <= 5 || (count & (count - 1)) == 0;
}

static void sock_addr(httpd_req_t *req, bool peer, uint8_t out[HSM_ADDR_LEN])
{
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    int fd = httpd_req_to_sockfd(req);

    memset(out, 0, HSM_ADDR_LEN);
    memset(&ss, 0, sizeof(ss));

    if ((peer ? getpeername(fd, (struct sockaddr *)&ss, &len)
              : getsockname(fd, (struct sockaddr *)&ss, &len)) != 0)
    {
        return;
    }

    if (ss.ss_family == AF_INET)
    {
        out[10] = 0xFF;
        out[11] = 0xFF;
        memcpy(out + 12, &((struct sockaddr_in *)&ss)->sin_addr, 4);
    }
#if LWIP_IPV6
    else if (ss.ss_family == AF_INET6)
    {
        memcpy(out, &((struct sockaddr_in6 *)&ss)->sin6_addr, HSM_ADDR_LEN);
    }
#endif
}

static void peer_addr(httpd_req_t *req, uint8_t out[HSM_ADDR_LEN])
{
    sock_addr(req, true, out);
}

/** The link credential, shown on a connection the unit made to itself. Both
 *  addresses are asked: lwIP takes a packet for any of the unit's addresses
 *  on any interface, so "it came from 127.0.0.1" alone is a claim, and an
 *  answer to that claim never leaves the unit (net_origin/README.md, the
 *  same reasoning for the socket servers). */
static bool link_credential_ok(httpd_req_t *req, const char *secret,
                               const uint8_t peer[HSM_ADDR_LEN])
{
    uint8_t local[HSM_ADDR_LEN];

    sock_addr(req, false, local);

    /* the comparison runs in any case: no early answer about the place */
    bool same = s_link_secret[0] != '\0' &&
                hsm_flat_equal(secret, s_link_secret, HSM_LINK_LEN);

    return same && hsm_addr_is_loopback(peer) && hsm_addr_is_loopback(local);
}

/** A header's value in @p buf: NULL when it was not sent, "" when it does
 *  not fit (so a rule that asks for the header still sees one). */
static const char *header(httpd_req_t *req, const char *name, char *buf,
                          size_t len)
{
    if (httpd_req_get_hdr_value_len(req, name) == 0)
    {
        return NULL;
    }

    if (httpd_req_get_hdr_value_str(req, name, buf, len) != ESP_OK)
    {
        buf[0] = '\0';
    }

    return buf;
}

/* ---- the judge ------------------------------------------------------------------ */

static void note_failure(const uint8_t addr[HSM_ADDR_LEN], const char *what,
                         uint32_t *wait_out)
{
    char text[HSM_ADDR_TEXT];
    uint16_t fails = 0;

    lock();

    uint32_t wait = hsm_throttle_fail(s_throttle, addr, now_s(), &fails);

    unlock();
    hsm_addr_text(addr, text, sizeof(text));
    hsm_security_note(HTTP_SECURITY_LOGIN_FAILED, text, "");

    if (worth_a_line(fails))
    {
        ESP_LOGW(TAG, "%s from %s (%u in a row, the next try in %lu s)", what,
                 text, (unsigned)fails, (unsigned long)wait);
    }

    if (wait_out != NULL)
    {
        *wait_out = wait;
    }
}

static hsm_pw_verdict_t judge_password(const char *secret,
                                       const uint8_t addr[HSM_ADDR_LEN],
                                       uint32_t *wait_out)
{
    /* the wait first: while it runs nothing this address sends is judged,
       or the wait would be no wait for a guess */
    lock();

    uint32_t wait = hsm_throttle_wait(s_throttle, addr, now_s());

    unlock();
    *wait_out = wait;

    if (wait > 0)
    {
        return HSM_PW_WAIT;
    }

    if (hsm_cred_check(secret))
    {
        lock();
        hsm_throttle_ok(s_throttle, addr);
        unlock();
        return HSM_PW_RIGHT;
    }

    note_failure(addr, "a wrong admin password", wait_out);
    return HSM_PW_WRONG;
}

/** The session a request's cookies name, -1 for none. */
static int session_of(httpd_req_t *req)
{
    size_t len = httpd_req_get_hdr_value_len(req, "Cookie");
    int slot = -1;

    if (len == 0)
    {
        return -1;
    }

    /* a browser sends every cookie it holds for this address, other
       devices' that once had it included: the server's own header limit
       is the bound, not a small buffer here */
    char *cookies = malloc(len + 1);

    if (cookies == NULL)
    {
        return -1;
    }

    if (httpd_req_get_hdr_value_str(req, "Cookie", cookies, len + 1) == ESP_OK)
    {
        const char *cursor = cookies;
        char value[HSM_SESSION_HEX + 4];
        uint8_t id[HSM_SESSION_ID_LEN];

        while (slot < 0 && hsm_cookie_next(&cursor, HSM_SESSION_COOKIE, value,
                                           sizeof(value)))
        {
            if (hsm_session_id_parse(value, id))
            {
                lock();
                slot = hsm_session_find(s_sessions, id, now_s());
                unlock();
            }
        }

        /* a login made over HTTPS has a cookie of its own name
           (HSM_SESSION_COOKIE_TLS), which a browser sends over HTTPS only */
        cursor = cookies;

        while (slot < 0 && hsm_cookie_next(&cursor, HSM_SESSION_COOKIE_TLS,
                                           value, sizeof(value)))
        {
            if (hsm_session_id_parse(value, id))
            {
                lock();
                slot = hsm_session_find(s_sessions, id, now_s());
                unlock();
            }
        }
    }

    free(cookies);
    return slot;
}

hsm_auth_kind_t hsm_gate_judge(httpd_req_t *req, int *token_slot,
                               int *session_slot, uint32_t *wait_out)
{
    char auth[192];
    char secret[160];
    uint8_t addr[HSM_ADDR_LEN];

    *token_slot = -1;
    *session_slot = -1;
    *wait_out = 0;

    if (!hsm_auth_enabled())
    {
        /* a mandatory password that nobody has set yet: there is nothing a
           credential could be compared with, and nothing is open either */
        return hsm_auth_first() ? HSM_AUTH_NONE : HSM_AUTH_OPEN;
    }

    *session_slot = session_of(req);

    if (*session_slot >= 0)
    {
        return HSM_AUTH_SESSION;
    }

    /* an oversized Authorization header stays unread: no secret, closed */
    if (httpd_req_get_hdr_value_str(req, "Authorization", auth,
                                    sizeof(auth)) != ESP_OK ||
        !hsm_auth_header_secret(auth, secret, sizeof(secret)))
    {
        return HSM_AUTH_NONE;
    }

    peer_addr(req, addr);

    hsm_auth_kind_t kind = HSM_AUTH_NONE;

    if (hsm_link_format_ok(secret))
    {
        if (link_credential_ok(req, secret, addr))
        {
            kind = HSM_AUTH_LINK;
        }
        else
        {
            /* not a password to judge (128 random bits, new at every boot),
               so no count against the address */
            char text[HSM_ADDR_TEXT];

            hsm_addr_text(addr, text, sizeof(text));
            hsm_security_note(HTTP_SECURITY_TOKEN_REFUSED, text, "link");

            if (worth_a_line(++s_link_refused))
            {
                ESP_LOGW(TAG, "a link credential that is not valid, or not "
                         "from the device itself: from %s (%lu since boot)",
                         text, (unsigned long)s_link_refused);
            }
        }
    }
    else if (hsm_token_format_ok(secret))
    {
        *token_slot = hsm_tokens_find_secret(secret);

        if (*token_slot >= 0)
        {
            kind = HSM_AUTH_TOKEN;
        }
        else
        {
            /* 128 random bits are not guessed, so this is no guess to slow
               down, and it must not count against the address: an app
               whose token was revoked keeps asking, and its owner types
               the password from that very address to give it a new one */
            char text[HSM_ADDR_TEXT];

            hsm_addr_text(addr, text, sizeof(text));
            hsm_security_note(HTTP_SECURITY_TOKEN_REFUSED, text, "");

            if (worth_a_line(++s_token_refused))
            {
                ESP_LOGW(TAG, "an app token that is not valid (revoked?) "
                         "from %s (%lu since boot)", text,
                         (unsigned long)s_token_refused);
            }
        }
    }
    else
    {
        uint32_t wait = 0;
        hsm_pw_verdict_t verdict = judge_password(secret, addr, &wait);

        if (verdict == HSM_PW_RIGHT)
        {
            kind = HSM_AUTH_PASSWORD;
        }
        else if (verdict == HSM_PW_WAIT)
        {
            /* not judged: the caller says "wait", not "wrong". A password
               that was judged and found wrong is told as wrong; the wait it
               started is what the NEXT request of this address runs into */
            *wait_out = wait;
        }
    }

    memset(secret, 0, sizeof(secret));
    memset(auth, 0, sizeof(auth));
    return kind;
}

hsm_auth_kind_t hsm_request_auth(httpd_req_t *req, int *token_slot)
{
    int slot = -1;
    int session = -1;
    uint32_t wait = 0;
    hsm_auth_kind_t kind = hsm_gate_judge(req, &slot, &session, &wait);

    if (token_slot != NULL)
    {
        *token_slot = slot;
    }

    return kind;
}

/* ---- the gate ------------------------------------------------------------------- */

hsm_gate_verdict_t hsm_gate_check(httpd_req_t *req, const httpd_uri_t *orig,
                                  bool route, bool websocket,
                                  uint32_t *retry_s)
{
    char origin[192];
    char host[160];
    char fwd[160];
    char site[24];
    hsm_site_req_t sr =
    {
        .changes    = req->method != HTTP_GET && req->method != HTTP_HEAD &&
                      req->method != HTTP_OPTIONS,
        .websocket  = websocket,
        .route      = route,
        .origin     = header(req, "Origin", origin, sizeof(origin)),
        .host       = header(req, "Host", host, sizeof(host)),
        .fwd_host   = header(req, "X-Forwarded-Host", fwd, sizeof(fwd)),
        .fetch_site = header(req, "Sec-Fetch-Site", site, sizeof(site)),
    };

    *retry_s = 0;

    if (!hsm_site_allowed(&sr))
    {
        /* the record names the site that asked: what the owner can act on */
        hsm_security_note_req(HTTP_SECURITY_CROSS_SITE, req,
                              sr.origin != NULL ? sr.origin : "");

        if (worth_a_line(++s_site_refused))
        {
            ESP_LOGW(TAG, "refused, made by another site's page: %s %s "
                     "(Origin '%s', Host '%s'; %lu since boot)",
                     http_method_str(req->method), req->uri,
                     sr.origin != NULL ? sr.origin : "-",
                     sr.host != NULL ? sr.host : "-",
                     (unsigned long)s_site_refused);
        }

        return HSM_GATE_SITE;
    }

    const char *only = hsm_only_prefix();

    if (only != NULL)
    {
        /* the setup window: the page's own files, the state route and the
           routes of the setup, whatever the request shows. Nothing is
           judged, so nothing is counted either */
        bool pass = route ? (hsm_login_route_is_state(orig) ||
                             hsm_only_passes(only, orig->uri))
                          : hsm_serve_is_embedded(req->uri);

        return pass ? HSM_GATE_PASS : HSM_GATE_SETUP;
    }

    if (route ? hsm_login_route_is_public(orig) : hsm_serve_is_embedded(req->uri))
    {
        return HSM_GATE_PASS;
    }

    if (hsm_auth_first())
    {
        /* the one route that ends this state passes: it is asked by the
           device's own page (a request another site's page made was
           refused above), and it takes a first password only */
        return (route && hsm_login_route_is_password(orig)) ? HSM_GATE_PASS
                                                            : HSM_GATE_FIRST;
    }

    int token_slot = -1;
    int session_slot = -1;
    hsm_auth_kind_t kind = hsm_gate_judge(req, &token_slot, &session_slot,
                                          retry_s);

    if (kind == HSM_AUTH_NONE)
    {
        return (*retry_s > 0) ? HSM_GATE_WAIT : HSM_GATE_LOGIN;
    }

    if (kind == HSM_AUTH_TOKEN)
    {
        hsm_tokens_used(token_slot);
    }

    return HSM_GATE_PASS;
}

esp_err_t hsm_send_json(httpd_req_t *req, const char *status,
                        const char *body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

esp_err_t hsm_send_wait(httpd_req_t *req, uint32_t wait_s)
{
    char after[12];
    char body[128];

    snprintf(after, sizeof(after), "%lu", (unsigned long)wait_s);
    snprintf(body, sizeof(body), "{\"error\":\"too many wrong passwords from "
             "this address: wait %lu s\",\"retry_after\":%lu}",
             (unsigned long)wait_s, (unsigned long)wait_s);
    httpd_resp_set_hdr(req, "Retry-After", after);
    return hsm_send_json(req, "429 Too Many Requests", body);
}

esp_err_t hsm_gate_answer(httpd_req_t *req, hsm_gate_verdict_t verdict,
                          uint32_t retry_s)
{
    switch (verdict)
    {
        case HSM_GATE_WAIT:
            return hsm_send_wait(req, retry_s);

        case HSM_GATE_SITE:
            return hsm_send_json(req, "403 Forbidden",
                                 "{\"error\":\"a request made by another "
                                 "site's page is refused\"}");

        case HSM_GATE_FIRST:
            /* 401 as for a missing password, so a client that knows how to
               ask its user for one does (the Home Assistant integration
               opens its dialog). Never a Basic challenge: no password a
               browser's prompt could collect would be right */
            httpd_resp_set_hdr(req, "WWW-Authenticate",
                               "Bearer realm=\"WiCAN\"");
            return hsm_send_json(req, "401 Unauthorized",
                                 "{\"error\":\"this WiCAN has no admin "
                                 "password yet: open its page and set "
                                 "one\",\"password_set\":false}");

        case HSM_GATE_SETUP:
            /* 403, not 401: no password opens anything in the window */
            return hsm_send_json(req, "403 Forbidden",
                                 "{\"error\":\"this WiCAN is being set up: "
                                 "open its page and set its passwords\","
                                 "\"setup\":true}");

        default:
            break;
    }

    /* A stock browser that asks a route by hand gets its own prompt (Basic).
       The page asks with X-WiCAN-Page and shows its login form: a Basic
       challenge there would put the browser's prompt in front of it. A
       WebSocket handshake (the page cannot add a header to it) is never
       asked with Basic either: no prompt could answer it. */
    bool page = httpd_req_get_hdr_value_len(req, "X-WiCAN-Page") > 0 ||
                httpd_req_get_hdr_value_len(req, "Sec-WebSocket-Key") > 0;

    httpd_resp_set_hdr(req, "WWW-Authenticate",
                       page ? "Bearer realm=\"WiCAN\""
                            : "Basic realm=\"WiCAN\"");
    return hsm_send_json(req, "401 Unauthorized",
                         "{\"error\":\"password required\"}");
}

/* ---- for the routes (http_server_manager_login.c) -------------------------------- */

hsm_pw_verdict_t hsm_gate_judge_password(httpd_req_t *req, const char *secret,
                                         uint32_t *wait_out)
{
    uint8_t addr[HSM_ADDR_LEN];

    peer_addr(req, addr);
    return judge_password(secret, addr, wait_out);
}

uint32_t hsm_gate_peer_wait(httpd_req_t *req)
{
    uint8_t addr[HSM_ADDR_LEN];

    peer_addr(req, addr);
    lock();

    uint32_t wait = hsm_throttle_wait(s_throttle, addr, now_s());

    unlock();
    return wait;
}

void hsm_gate_peer_text(httpd_req_t *req, char *out, size_t out_len)
{
    uint8_t addr[HSM_ADDR_LEN];

    peer_addr(req, addr);
    hsm_addr_text(addr, out, out_len);
}

void hsm_gate_session_new(httpd_req_t *req, char hex[HSM_SESSION_HEX + 1])
{
    uint8_t addr[HSM_ADDR_LEN];
    uint8_t id[HSM_SESSION_ID_LEN];

    peer_addr(req, addr);
    esp_fill_random(id, sizeof(id));
    lock();
    (void)hsm_session_put(s_sessions, id, addr, now_s());
    unlock();
    hsm_session_id_format(id, hex);
    memset(id, 0, sizeof(id));
}

bool hsm_gate_session_end(httpd_req_t *req)
{
    int slot = session_of(req);

    if (slot < 0)
    {
        return false;
    }

    lock();
    memset(&s_sessions[slot], 0, sizeof(s_sessions[slot]));
    unlock();
    return true;
}

int hsm_gate_sessions_end(int keep_slot)
{
    lock();

    int ended = hsm_session_drop_all(s_sessions, keep_slot);

    unlock();
    return ended;
}

uint32_t hsm_login_snapshot(hsm_session_t *sessions, hsm_throttle_t *throttle)
{
    uint32_t now = now_s();

    lock();
    (void)hsm_session_count(s_sessions, now);
    memcpy(sessions, s_sessions, sizeof(s_sessions));
    memcpy(throttle, s_throttle, sizeof(s_throttle));
    unlock();

    /* the list shows who and when, never a session's value */
    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        memset(sessions[i].id, 0, sizeof(sessions[i].id));
    }

    return now;
}
