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
 * @file http_server_manager_token_core.c
 * @brief PURE rules of the app tokens (host-tested; no httpd, no storage,
 *        no hash: the caller hands in the hash of a token). GitHub issue
 *        #1106, 2026-11-29: an app (the Home Assistant integration) gets a
 *        secret of its own from the device instead of keeping the admin
 *        password. What a token looks like, what a name may be, and the
 *        table of HSM_TOKEN_MAX names with the hash of each one's token.
 */
#include <string.h>

#include "http_server_manager_private.h"

bool hsm_token_name_ok(const char *name)
{
    if (name == NULL || name[0] == '\0')
    {
        return false;
    }

    size_t n = 0;

    for (; name[n] != '\0'; n++)
    {
        unsigned char c = (unsigned char)name[n];

        /* printable ASCII that goes into a JSON string and a console line
           as it is */
        if (n >= HSM_TOKEN_NAME_MAX - 1 || c < 0x20 || c > 0x7E ||
            c == '"' || c == '\\')
        {
            return false;
        }
    }

    return true;
}

bool hsm_token_format_ok(const char *secret)
{
    const size_t pl = sizeof(HSM_TOKEN_PREFIX) - 1;

    if (secret == NULL || strlen(secret) != HSM_TOKEN_LEN ||
        strncmp(secret, HSM_TOKEN_PREFIX, pl) != 0)
    {
        return false;
    }

    for (size_t i = pl; i < HSM_TOKEN_LEN; i++)
    {
        char c = secret[i];

        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
        {
            return false;
        }
    }

    return true;
}

void hsm_token_format(const uint8_t rnd[HSM_TOKEN_HEX / 2],
                      char out[HSM_TOKEN_LEN + 1])
{
    static const char HEX[] = "0123456789abcdef";
    const size_t pl = sizeof(HSM_TOKEN_PREFIX) - 1;

    memcpy(out, HSM_TOKEN_PREFIX, pl);

    for (size_t i = 0; i < HSM_TOKEN_HEX / 2; i++)
    {
        out[pl + 2 * i] = HEX[rnd[i] >> 4];
        out[pl + 2 * i + 1] = HEX[rnd[i] & 0x0F];
    }

    out[HSM_TOKEN_LEN] = '\0';
}

/* the link credential: the token's form under its own prefix, so the gate
   tells the two apart before it hashes or compares anything */
bool hsm_link_format_ok(const char *secret)
{
    const size_t pl = sizeof(HSM_LINK_PREFIX) - 1;

    if (secret == NULL || strlen(secret) != HSM_LINK_LEN ||
        strncmp(secret, HSM_LINK_PREFIX, pl) != 0)
    {
        return false;
    }

    for (size_t i = pl; i < HSM_LINK_LEN; i++)
    {
        char c = secret[i];

        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
        {
            return false;
        }
    }

    return true;
}

void hsm_link_format(const uint8_t rnd[HSM_TOKEN_HEX / 2],
                     char out[HSM_LINK_LEN + 1])
{
    static const char HEX[] = "0123456789abcdef";
    const size_t pl = sizeof(HSM_LINK_PREFIX) - 1;

    memcpy(out, HSM_LINK_PREFIX, pl);

    for (size_t i = 0; i < HSM_TOKEN_HEX / 2; i++)
    {
        out[pl + 2 * i] = HEX[rnd[i] >> 4];
        out[pl + 2 * i + 1] = HEX[rnd[i] & 0x0F];
    }

    out[HSM_LINK_LEN] = '\0';
}

int hsm_token_find_hash(const hsm_token_t *table,
                        const uint8_t hash[HSM_TOKEN_HASH_LEN])
{
    int found = -1;

    /* flat: every slot and every byte is looked at, a match or not */
    for (int i = 0; i < HSM_TOKEN_MAX; i++)
    {
        unsigned diff = (table[i].name[0] == '\0') ? 1u : 0u;

        for (size_t b = 0; b < HSM_TOKEN_HASH_LEN; b++)
        {
            diff |= (unsigned)(table[i].hash[b] ^ hash[b]);
        }

        if (diff == 0)
        {
            found = i;
        }
    }

    return found;
}

int hsm_token_find_name(const hsm_token_t *table, const char *name)
{
    for (int i = 0; i < HSM_TOKEN_MAX; i++)
    {
        if (table[i].name[0] != '\0' && strcmp(table[i].name, name) == 0)
        {
            return i;
        }
    }

    return -1;
}

int hsm_token_put(hsm_token_t *table, const char *name,
                  const uint8_t hash[HSM_TOKEN_HASH_LEN], int64_t created)
{
    if (!hsm_token_name_ok(name))
    {
        return -1;
    }

    int at = hsm_token_find_name(table, name);

    for (int i = 0; at < 0 && i < HSM_TOKEN_MAX; i++)
    {
        if (table[i].name[0] == '\0')
        {
            at = i;
        }
    }

    if (at < 0)
    {
        return -1; /* every slot holds another name */
    }

    memset(&table[at], 0, sizeof(table[at]));
    memcpy(table[at].name, name, strlen(name));
    memcpy(table[at].hash, hash, HSM_TOKEN_HASH_LEN);
    table[at].created = created;
    return at;
}

bool hsm_token_remove(hsm_token_t *table, const char *name)
{
    int at = hsm_token_find_name(table, name);

    if (at < 0)
    {
        return false;
    }

    memset(&table[at], 0, sizeof(table[at]));
    return true;
}

int hsm_token_count(const hsm_token_t *table)
{
    int n = 0;

    for (int i = 0; i < HSM_TOKEN_MAX; i++)
    {
        if (table[i].name[0] != '\0')
        {
            n++;
        }
    }

    return n;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }

    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }

    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }

    return -1;
}

void hsm_token_unescape(char *s)
{
    char *out = s;

    for (; *s != '\0'; s++)
    {
        if (*s == '%' && hex_val(s[1]) >= 0 && hex_val(s[2]) >= 0)
        {
            *out++ = (char)(hex_val(s[1]) * 16 + hex_val(s[2]));
            s += 2;
        }
        else
        {
            *out++ = (*s == '+') ? ' ' : *s;
        }
    }

    *out = '\0';
}
