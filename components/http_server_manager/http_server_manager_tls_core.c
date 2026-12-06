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
 * @file http_server_manager_tls_core.c
 * @brief The parts of HTTPS that need no device (2026-12-05, the EU
 *        cybersecurity list's items C2 and C3): when a request in clear is
 *        sent on to https, the address it is sent to, the certificate's
 *        fingerprint as text, and the names a certificate may hold. PURE,
 *        host-tested.
 */
#include <stdio.h>
#include <string.h>

#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

bool hsm_tls_redirects(bool redirect, bool tls_running, bool over_tls,
                       bool local)
{
    /* never without a place to send the client to, never a request that is
       encrypted already, never the unit itself, its own access point or
       the USB link (the recovery path, and a phone in a setup must not
       meet a certificate warning) */
    return redirect && tls_running && !over_tls && !local;
}

static bool host_char(char c, bool bracketed)
{
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z'))
    {
        return true;
    }

    /* an IPv6 address in brackets: hex digits, colons, and dots for a
       mapped IPv4 tail. A name or an IPv4 address: '-', '.', and '_' (the
       unit's own name has one) */
    return bracketed ? (c == ':' || c == '.')
                     : (c == '-' || c == '.' || c == '_');
}

/** The host of a Host header without its port: its length, 0 when the
 *  header is not a host this server would send a client back to. */
static size_t host_len(const char *host)
{
    size_t n = 0;

    if (host[0] == '[')
    {
        n = 1;

        while (host[n] != '\0' && host[n] != ']')
        {
            if (!host_char(host[n], true))
            {
                return 0;
            }

            n++;
        }

        if (host[n] != ']' || n == 1)
        {
            return 0;
        }

        n++; /* the closing bracket is part of the host */
    }
    else
    {
        while (host[n] != '\0' && host[n] != ':')
        {
            if (!host_char(host[n], false))
            {
                return 0;
            }

            n++;
        }
    }

    /* what follows is nothing, or a port of digits */
    if (host[n] == ':')
    {
        size_t p = n + 1;

        if (host[p] == '\0')
        {
            return 0;
        }

        for (; host[p] != '\0'; p++)
        {
            if (host[p] < '0' || host[p] > '9')
            {
                return 0;
            }
        }
    }
    else if (host[n] != '\0')
    {
        return 0;
    }

    return n;
}

bool hsm_tls_location(const char *host, const char *uri, uint16_t port,
                      char *out, size_t cap)
{
    if (host == NULL || uri == NULL || out == NULL || cap == 0)
    {
        return false;
    }

    size_t hl = host_len(host);

    /* the request's target as the client wrote it: a path, with its query.
       A target in another form (a whole address, "*") goes to the page */
    if (uri[0] != '/')
    {
        uri = "/";
    }

    for (const char *p = uri; *p != '\0'; p++)
    {
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p >= 0x7F)
        {
            return false; /* no header is built from such a target */
        }
    }

    if (hl == 0)
    {
        return false;
    }

    int n = (port == 443)
                ? snprintf(out, cap, "https://%.*s%s", (int)hl, host, uri)
                : snprintf(out, cap, "https://%.*s:%u%s", (int)hl, host,
                           (unsigned)port, uri);

    return n > 0 && (size_t)n < cap;
}

void hsm_tls_fingerprint_text(const uint8_t sha[HSM_SHA256_LEN],
                              char out[HSM_TLS_FP_TEXT])
{
    static const char HEX[] = "0123456789ABCDEF";
    size_t o = 0;

    for (size_t i = 0; i < HSM_SHA256_LEN; i++)
    {
        if (i > 0)
        {
            out[o++] = ':';
        }

        out[o++] = HEX[sha[i] >> 4];
        out[o++] = HEX[sha[i] & 0x0F];
    }

    out[o] = '\0';
}

bool hsm_tls_ip4(const char *text, uint8_t out[4])
{
    if (text == NULL)
    {
        return false;
    }

    for (int part = 0; part < 4; part++)
    {
        unsigned v = 0;
        int digits = 0;

        while (*text >= '0' && *text <= '9')
        {
            v = v * 10u + (unsigned)(*text - '0');
            digits++;
            text++;

            if (digits > 3 || v > 255u)
            {
                return false;
            }
        }

        if (digits == 0 || *text != (part < 3 ? '.' : '\0'))
        {
            return false;
        }

        out[part] = (uint8_t)v;
        text++;
    }

    return true;
}

bool hsm_tls_name_ok(const char *name)
{
    if (name == NULL || name[0] == '\0')
    {
        return false;
    }

    size_t n = strlen(name);

    if (n > HSM_TLS_NAME_MAX || name[0] == '.' || name[0] == '-' ||
        name[n - 1] == '.' || name[n - 1] == '-')
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        if (!host_char(name[i], false))
        {
            return false;
        }
    }

    return true;
}
