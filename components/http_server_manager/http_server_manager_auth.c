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
 * @file http_server_manager_auth.c
 * @brief PURE (host-tested): what a request presents and where it comes
 *        from. The secret of an Authorization header (Bearer, or the
 *        password part of Basic with any user name), the cookies of a
 *        name, the rule for a new password, a client address as text, and
 *        the cross-site rule. No httpd, no settings, no crypto: the caller
 *        feeds strings.
 *
 * History: one device password since 2026-07-19 (off by default; when on,
 * every inbound HTTP request and WebSocket handshake must present it).
 * Until 2026-12-04 the password was compared here, in clear, and a cookie
 * `wican_auth` could carry it. Since then the device keeps a salted hash
 * (http_server_manager_cred.c), the page logs in once and is given a
 * random session value in the cookie `wican_session`
 * (http_server_manager_login.c), and `wican_auth` is not read any more.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "http_server_manager_private.h"

/* tiny base64 decoder: dependency-free so this file host-tests clean */
static int b64_val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/** Decode @p in into @p out (NUL-terminated). @return decoded length,
 *  or -1 on bad input / overflow. */
static int b64_decode(const char *in, char *out, size_t out_len)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t n = 0;

    for (; *in != '\0' && *in != '='; in++)
    {
        int v = b64_val(*in);

        if (v < 0)
        {
            return -1;
        }

        acc = (acc << 6) | (uint32_t)v;
        bits += 6;

        if (bits >= 8)
        {
            bits -= 8;

            if (n + 1 >= out_len)
            {
                return -1;
            }

            out[n++] = (char)((acc >> bits) & 0xFF);
        }
    }

    out[n] = '\0';
    return (int)n;
}

bool hsm_flat_equal(const void *a, const void *b, size_t len)
{
    const uint8_t *pa = a;
    const uint8_t *pb = b;
    unsigned diff = 0;

    for (size_t i = 0; i < len; i++)
    {
        diff |= (unsigned)(pa[i] ^ pb[i]);
    }

    return diff == 0;
}

bool hsm_auth_header_secret(const char *auth_hdr, char *out, size_t out_len)
{
    if (auth_hdr == NULL || out == NULL || out_len == 0)
    {
        return false;
    }

    out[0] = '\0';

    if (strncmp(auth_hdr, "Bearer ", 7) == 0)
    {
        size_t n = strlen(auth_hdr + 7);

        if (n == 0 || n >= out_len)
        {
            return false;
        }

        memcpy(out, auth_hdr + 7, n + 1);
        return true;
    }

    if (strncmp(auth_hdr, "Basic ", 6) == 0)
    {
        char creds[160];

        if (b64_decode(auth_hdr + 6, creds, sizeof(creds)) <= 0)
        {
            return false;
        }

        /* any user name; the password part decides */
        const char *colon = strchr(creds, ':');
        size_t n = (colon != NULL) ? strlen(colon + 1) : 0;

        if (n == 0 || n >= out_len)
        {
            return false;
        }

        memcpy(out, colon + 1, n + 1);
        return true;
    }

    return false;
}

bool hsm_cookie_next(const char **cursor, const char *name, char *out,
                     size_t out_len)
{
    if (cursor == NULL || *cursor == NULL || name == NULL || out == NULL ||
        out_len == 0)
    {
        return false;
    }

    size_t name_len = strlen(name);
    const char *p = *cursor;

    while (*p != '\0')
    {
        /* one cookie-pair: blanks, the name, '=', the value up to ';' */
        while (*p == ' ' || *p == '\t' || *p == ';')
        {
            p++;
        }

        const char *end = strchr(p, ';');

        if (end == NULL)
        {
            end = p + strlen(p);
        }

        if ((size_t)(end - p) > name_len && p[name_len] == '=' &&
            strncmp(p, name, name_len) == 0)
        {
            size_t n = (size_t)(end - p) - name_len - 1;

            if (n < out_len)
            {
                memcpy(out, p + name_len + 1, n);
                out[n] = '\0';
                *cursor = end;
                return true;
            }
        }

        p = end;
    }

    *cursor = p;
    return false;
}

bool hsm_only_passes(const char *prefix, const char *uri)
{
    if (prefix == NULL || prefix[0] == '\0' || uri == NULL)
    {
        return false;
    }

    return strncmp(uri, prefix, strlen(prefix)) == 0;
}

hsm_ask_t hsm_ask(bool mandatory, bool enabled, bool stored)
{
    if (stored)
    {
        return (mandatory || enabled) ? HSM_ASK_CREDENTIAL : HSM_ASK_NOTHING;
    }

    /* nothing to compare a credential with. Where the password is the
       owner's choice the device is open; where the product makes it
       mandatory nothing is shown until the first one is set */
    return mandatory ? HSM_ASK_FIRST : HSM_ASK_NOTHING;
}

const char *hsm_password_rule(const char *password)
{
    if (password == NULL)
    {
        return "a password is needed";
    }

    size_t n = strlen(password);

    if (n < HSM_PW_MIN)
    {
        return "the password is too short: 8 characters at least";
    }

    if (n > HSM_PW_MAX)
    {
        return "the password is too long: 64 bytes at most";
    }

    for (size_t i = 0; i < n; i++)
    {
        unsigned char c = (unsigned char)password[i];

        if (c < 0x20 || c == 0x7F)
        {
            return "the password holds a control character";
        }
    }

    return NULL;
}

void hsm_addr_text(const uint8_t addr[HSM_ADDR_LEN], char *out,
                   size_t out_len)
{
    static const uint8_t V4[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };

    if (memcmp(addr, V4, sizeof(V4)) == 0)
    {
        snprintf(out, out_len, "%u.%u.%u.%u", addr[12], addr[13], addr[14],
                 addr[15]);
        return;
    }

    snprintf(out, out_len, "%x:%x:%x:%x:%x:%x:%x:%x",
             (addr[0] << 8) | addr[1], (addr[2] << 8) | addr[3],
             (addr[4] << 8) | addr[5], (addr[6] << 8) | addr[7],
             (addr[8] << 8) | addr[9], (addr[10] << 8) | addr[11],
             (addr[12] << 8) | addr[13], (addr[14] << 8) | addr[15]);
}

bool hsm_addr_is_loopback(const uint8_t addr[HSM_ADDR_LEN])
{
    static const uint8_t V4[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
    static const uint8_t V6[HSM_ADDR_LEN] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };

    if (addr == NULL)
    {
        return false;
    }

    if (memcmp(addr, V4, sizeof(V4)) == 0)
    {
        return addr[12] == 127;
    }

    return memcmp(addr, V6, sizeof(V6)) == 0;
}

/* ---- where a request comes from ------------------------------------------------ */

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/** A host[:port] of @p len bytes split into the name and the port (0 = none
 *  given). An IPv6 literal keeps its brackets in the name. */
static bool split_host(const char *s, size_t len, size_t *name_len,
                       unsigned *port)
{
    size_t n = len;

    *port = 0;

    if (len == 0)
    {
        return false;
    }

    /* the port is behind the last ':' unless that one is inside brackets */
    for (size_t i = len; i > 0; i--)
    {
        char c = s[i - 1];

        if (c == ']')
        {
            break;
        }

        if (c == ':')
        {
            unsigned v = 0;

            if (i == len)
            {
                return false; /* "host:" */
            }

            for (size_t k = i; k < len; k++)
            {
                if (s[k] < '0' || s[k] > '9' || v > 65535)
                {
                    return false;
                }

                v = v * 10 + (unsigned)(s[k] - '0');
            }

            if (v == 0 || v > 65535)
            {
                return false;
            }

            *port = v;
            n = i - 1;
            break;
        }
    }

    *name_len = n;
    return n > 0;
}

static bool host_is(const char *origin_host, size_t origin_len,
                    unsigned origin_port, const char *host, size_t host_len,
                    unsigned scheme_port)
{
    size_t name_len = 0;
    unsigned port = 0;

    if (host == NULL || !split_host(host, host_len, &name_len, &port))
    {
        return false;
    }

    if (port == 0)
    {
        port = scheme_port;
    }

    if (name_len != origin_len || port != origin_port)
    {
        return false;
    }

    for (size_t i = 0; i < name_len; i++)
    {
        if (lower(host[i]) != lower(origin_host[i]))
        {
            return false;
        }
    }

    return true;
}

bool hsm_site_same(const char *origin, const char *host,
                   const char *fwd_host)
{
    unsigned scheme_port;
    size_t name_len = 0;
    unsigned port = 0;

    if (origin == NULL)
    {
        return false;
    }

    if (strncmp(origin, "http://", 7) == 0)
    {
        origin += 7;
        scheme_port = 80;
    }
    else if (strncmp(origin, "https://", 8) == 0)
    {
        origin += 8;
        scheme_port = 443;
    }
    else
    {
        return false; /* "null" (a sandboxed frame, a file), another scheme */
    }

    if (!split_host(origin, strlen(origin), &name_len, &port))
    {
        return false;
    }

    if (port == 0)
    {
        port = scheme_port;
    }

    if (host != NULL &&
        host_is(origin, name_len, port, host, strlen(host), scheme_port))
    {
        return true;
    }

    /* behind a reverse proxy the Host is the proxy's upstream name; the
       name the browser used is the first X-Forwarded-Host. Another site's
       page cannot set that header on a request it makes. */
    if (fwd_host != NULL)
    {
        while (*fwd_host == ' ')
        {
            fwd_host++;
        }

        size_t n = strcspn(fwd_host, ", ");

        return host_is(origin, name_len, port, fwd_host, n, scheme_port);
    }

    return false;
}

bool hsm_site_allowed(const hsm_site_req_t *r)
{
    if (r == NULL)
    {
        return false;
    }

    /* what the browser itself says about the request. The page (the asset
       server) may be opened from a link on another site; a route may not
       be asked from one */
    if (r->route && r->fetch_site != NULL &&
        (strcmp(r->fetch_site, "cross-site") == 0 ||
         strcmp(r->fetch_site, "same-site") == 0))
    {
        return false;
    }

    /* the browser vouches for the request: made by a page of the very
       origin it is sent to, or by the user (the address bar). A script
       cannot set this header, so the names need no comparing: behind a
       reverse proxy that speaks https and hands on neither the Host nor
       an X-Forwarded-Host they would not match. A browser sends the
       header over https only, so a device reached directly never sees it
       and is judged by its Origin below */
    if (r->fetch_site != NULL && (strcmp(r->fetch_site, "same-origin") == 0 ||
                                  strcmp(r->fetch_site, "none") == 0))
    {
        return true;
    }

    if ((r->changes || r->websocket) && r->origin != NULL)
    {
        return hsm_site_same(r->origin, r->host, r->fwd_host);
    }

    return true;
}
