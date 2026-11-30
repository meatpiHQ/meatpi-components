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
 * @file can_id_list.c
 * @brief A list of CAN IDs written as text (can_id_list.h). PURE.
 */
#include "can_id_list.h"

#include <stdio.h>
#include <string.h>

#define ID_MAX_11 0x7FFu
#define ID_MAX_29 0x1FFFFFFFu
#define ID_DIGITS 8

static bool is_sep(char c)
{
    return c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int hex_nibble(char c)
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

/** One ID at @p p, up to @p end. False when it is no hex number of 1 to 8
 *  digits or lies above the 29-bit range. */
static bool parse_id(const char *p, const char *end, uint32_t *id, bool *ext)
{
    uint32_t v = 0;
    int digits = 0;

    if (end - p > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
    {
        p += 2;
    }

    for (; p < end; p++)
    {
        int n = hex_nibble(*p);

        if (n < 0 || ++digits > ID_DIGITS)
        {
            return false;
        }

        v = (v << 4) | (uint32_t)n;
    }

    if (digits == 0 || v > ID_MAX_29)
    {
        return false;
    }

    *id = v;
    *ext = (v > ID_MAX_11) || (digits == ID_DIGITS);
    return true;
}

static bool refuse(can_id_list_t *out, char *err, size_t err_len,
                   const char *what, const char *entry, size_t entry_len)
{
    if (out != NULL)
    {
        out->count = 0;
    }

    if (err != NULL && err_len > 0)
    {
        if (entry != NULL)
        {
            snprintf(err, err_len, "CAN IDs: '%.*s' %s",
                     (int)(entry_len > 24 ? 24 : entry_len), entry, what);
        }
        else
        {
            snprintf(err, err_len, "CAN IDs: %s", what);
        }
    }

    return false;
}

bool can_id_list_parse(const char *text, can_id_list_t *out, char *err,
                       size_t err_len)
{
    const char *p = (text != NULL) ? text : "";
    int count = 0;

    if (out != NULL)
    {
        memset(out, 0, sizeof(*out));
    }

    if (strlen(p) > CAN_ID_LIST_TEXT_MAX)
    {
        return refuse(out, err, err_len, "the list is too long", NULL, 0);
    }

    while (*p != '\0')
    {
        if (is_sep(*p))
        {
            p++;
            continue;
        }

        const char *start = p;
        const char *dash = NULL;

        while (*p != '\0' && !is_sep(*p))
        {
            if (*p == '-' && dash == NULL)
            {
                dash = p;
            }

            p++;
        }

        size_t len = (size_t)(p - start);
        can_id_span_t s;
        bool hi_ext = false;

        if (!parse_id(start, (dash != NULL) ? dash : p, &s.lo, &s.ext))
        {
            return refuse(out, err, err_len, "is not a CAN ID (hex, up to "
                          "1FFFFFFF)", start, len);
        }

        s.hi = s.lo;

        if (dash != NULL)
        {
            if (!parse_id(dash + 1, p, &s.hi, &hi_ext))
            {
                return refuse(out, err, err_len, "is not a range of CAN IDs "
                              "(first-last, hex)", start, len);
            }

            if (hi_ext != s.ext)
            {
                return refuse(out, err, err_len, "mixes an 11-bit and a "
                              "29-bit ID", start, len);
            }

            if (s.hi < s.lo)
            {
                return refuse(out, err, err_len, "has its larger ID first",
                              start, len);
            }
        }

        if (count >= CAN_ID_LIST_MAX)
        {
            return refuse(out, err, err_len, "more than 32 entries", NULL, 0);
        }

        if (out != NULL)
        {
            out->span[count] = s;
        }

        count++;
    }

    if (out != NULL)
    {
        out->count = (uint8_t)count;
    }

    return true;
}

bool can_id_list_match(const can_id_list_t *list, uint32_t id, bool ext)
{
    if (list == NULL || list->count == 0)
    {
        return true;
    }

    for (int i = 0; i < list->count; i++)
    {
        const can_id_span_t *s = &list->span[i];

        if (s->ext == ext && id >= s->lo && id <= s->hi)
        {
            return true;
        }
    }

    return false;
}
