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
 * @file autopid_dtc_db_names.c
 * @brief PURE (2026-12-11): the small decisions around the stored DTC
 *        databases that need no file system: a database's name, a folder
 *        entry taken as a database or left, the key of a report code, how
 *        long a cached answer holds, a query value decoded. Out of autopid_dtc_db_files.c and
 *        autopid_http_dtc.c so the host suite runs them.
 */
#include <ctype.h>
#include <stdint.h>
#include <string.h>

#include "autopid_private.h"

bool ap_dtc_dbf_name_ok(const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    if (n == 0 || n >= AP_DTC_DB_NAME_LEN)
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        char c = name[i];

        if (!isalnum((unsigned char)c) && c != '_' && c != '-')
        {
            return false;
        }
    }

    return true;
}

ap_dbf_entry_t ap_dtc_dbf_entry(const char *file, bool is_dir, size_t size,
                                char base[AP_DTC_DB_NAME_LEN])
{
    size_t n = (file != NULL) ? strlen(file) : 0;

    base[0] = '\0';

    if (is_dir || n <= 3 || strcmp(file + n - 3, ".db") != 0 ||
        n - 3 >= AP_DTC_DB_NAME_LEN)
    {
        return AP_DBF_ENTRY_NO;
    }

    memcpy(base, file, n - 3);
    base[n - 3] = '\0';

    if (!ap_dtc_dbf_name_ok(base))
    {
        base[0] = '\0';
        return AP_DBF_ENTRY_NO;
    }

    /* larger than anything the store writes: a file somebody put there,
       which a text search would read from end to end */
    return (size > AP_DTC_DB_STORED_MAX) ? AP_DBF_ENTRY_TOO_LARGE
                                         : AP_DBF_ENTRY_DB;
}

bool ap_dtc_dbf_base_code(const char *code, char base[6])
{
    size_t n = (code != NULL) ? strlen(code) : 0;

    /* a database keys on the 5 characters: "P2463-1F" is "P2463" */
    if (n < 5 || (n > 5 && code[5] != '-'))
    {
        return false;
    }

    memcpy(base, code, 5);
    base[5] = '\0';
    return true;
}

bool ap_dtc_desc_cache_holds(bool valid, uint32_t gen_then, uint32_t gen_now,
                             int64_t at_ms, int64_t now_ms)
{
    /* a clock that went back is no reason to trust an old answer */
    return valid && gen_then == gen_now && now_ms >= at_ms &&
           now_ms - at_ms < AP_DTC_DESC_CACHE_MS;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }

    c = (char)tolower((unsigned char)c);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

void ap_query_decode(char *s)
{
    char *w = s;

    if (s == NULL)
    {
        return;
    }

    for (const char *r = s; *r != '\0'; r++)
    {
        int hi = (*r == '%') ? hex_val(r[1]) : -1;
        int lo = (hi >= 0) ? hex_val(r[2]) : -1;

        if (*r == '+')
        {
            *w++ = ' ';
        }
        else if (lo >= 0)
        {
            /* a %00 would end the text early: it is left out */
            if (hi != 0 || lo != 0)
            {
                *w++ = (char)((hi << 4) | lo);
            }

            r += 2;
        }
        else
        {
            *w++ = *r;      /* a lone % stays what it is */
        }
    }

    *w = '\0';
}
