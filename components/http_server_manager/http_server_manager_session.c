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
 * @file http_server_manager_session.c
 * @brief PURE (host-tested): the two small tables behind the admin
 *        password since 2026-12-04. Login sessions (the page logs in once
 *        and is given 128 random bits in a cookie, so the password itself
 *        travels once) and the count of wrong passwords per client address
 *        (a wait that grows, never a lockout). The caller owns the tables,
 *        the clock (seconds since boot) and the lock.
 */
#include <string.h>

#include "http_server_manager_private.h"

/* ---- login sessions ------------------------------------------------------------- */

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

    return -1;
}

bool hsm_session_id_parse(const char *hex, uint8_t id[HSM_SESSION_ID_LEN])
{
    if (hex == NULL || strlen(hex) != HSM_SESSION_HEX)
    {
        return false;
    }

    for (int i = 0; i < HSM_SESSION_ID_LEN; i++)
    {
        int hi = hex_val(hex[2 * i]);
        int lo = hex_val(hex[2 * i + 1]);

        if (hi < 0 || lo < 0)
        {
            return false;
        }

        id[i] = (uint8_t)((hi << 4) | lo);
    }

    return true;
}

void hsm_session_id_format(const uint8_t id[HSM_SESSION_ID_LEN],
                           char out[HSM_SESSION_HEX + 1])
{
    static const char HEX[] = "0123456789abcdef";

    for (int i = 0; i < HSM_SESSION_ID_LEN; i++)
    {
        out[2 * i] = HEX[id[i] >> 4];
        out[2 * i + 1] = HEX[id[i] & 0x0F];
    }

    out[HSM_SESSION_HEX] = '\0';
}

/** Sessions past their idle time end; returns how many are left. */
static int session_expire(hsm_session_t *table, uint32_t now_s)
{
    int n = 0;

    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        if (!table[i].used)
        {
            continue;
        }

        if (now_s - table[i].used_s >= HSM_SESSION_IDLE_S)
        {
            memset(&table[i], 0, sizeof(table[i]));
            continue;
        }

        n++;
    }

    return n;
}

int hsm_session_put(hsm_session_t *table, const uint8_t id[HSM_SESSION_ID_LEN],
                    const uint8_t addr[HSM_ADDR_LEN], uint32_t now_s)
{
    int slot = -1;

    (void)session_expire(table, now_s);

    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        if (!table[i].used)
        {
            slot = i;
            break;
        }

        /* a full table: the session unused for the longest time gives way */
        if (slot < 0 ||
            now_s - table[i].used_s > now_s - table[slot].used_s)
        {
            slot = i;
        }
    }

    memset(&table[slot], 0, sizeof(table[slot]));
    table[slot].used = true;
    memcpy(table[slot].id, id, HSM_SESSION_ID_LEN);
    memcpy(table[slot].addr, addr, HSM_ADDR_LEN);
    table[slot].created_s = now_s;
    table[slot].used_s = now_s;
    return slot;
}

int hsm_session_find(hsm_session_t *table,
                     const uint8_t id[HSM_SESSION_ID_LEN], uint32_t now_s)
{
    int slot = -1;

    (void)session_expire(table, now_s);

    /* every row is compared, whatever the outcome */
    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        bool same = hsm_flat_equal(table[i].id, id, HSM_SESSION_ID_LEN);

        if (table[i].used && same)
        {
            slot = i;
        }
    }

    if (slot >= 0)
    {
        table[slot].used_s = now_s;
    }

    return slot;
}

bool hsm_session_drop(hsm_session_t *table,
                      const uint8_t id[HSM_SESSION_ID_LEN])
{
    bool found = false;

    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        bool same = hsm_flat_equal(table[i].id, id, HSM_SESSION_ID_LEN);

        if (table[i].used && same)
        {
            memset(&table[i], 0, sizeof(table[i]));
            found = true;
        }
    }

    return found;
}

int hsm_session_drop_all(hsm_session_t *table, int keep_slot)
{
    int n = 0;

    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        if (table[i].used && i != keep_slot)
        {
            memset(&table[i], 0, sizeof(table[i]));
            n++;
        }
    }

    return n;
}

int hsm_session_count(hsm_session_t *table, uint32_t now_s)
{
    return session_expire(table, now_s);
}

/* ---- wrong passwords ------------------------------------------------------------ */

/** A row that still counts: in use, and its last failure not forgotten. */
static bool row_live(const hsm_throttle_t *row, uint32_t now_s)
{
    return row->used && now_s - row->last_fail_s < HSM_THROTTLE_FORGET_S;
}

static uint32_t row_wait(const hsm_throttle_t *row, uint32_t now_s)
{
    /* a wait is 64 s at most, so "not yet over" is a small difference
       whatever the counter's wrap */
    uint32_t left = row->blocked_until_s - now_s;

    return (left >= 1 && left <= HSM_THROTTLE_CAP_S) ? left : 0;
}

static int row_of(const hsm_throttle_t *table,
                  const uint8_t addr[HSM_ADDR_LEN], uint32_t now_s)
{
    for (int i = 0; i < HSM_THROTTLE_MAX; i++)
    {
        if (row_live(&table[i], now_s) &&
            memcmp(table[i].addr, addr, HSM_ADDR_LEN) == 0)
        {
            return i;
        }
    }

    return -1;
}

/** The row a client the table does not know would get: a free one (then
 *  @p taken_over is false), else the one that failed longest ago. */
static int row_for_new(const hsm_throttle_t *table, uint32_t now_s,
                       bool *taken_over)
{
    int oldest = 0;

    for (int i = 0; i < HSM_THROTTLE_MAX; i++)
    {
        if (!row_live(&table[i], now_s))
        {
            *taken_over = false;
            return i;
        }

        if (now_s - table[i].last_fail_s > now_s - table[oldest].last_fail_s)
        {
            oldest = i;
        }
    }

    *taken_over = true;
    return oldest;
}

uint32_t hsm_throttle_wait(const hsm_throttle_t *table,
                           const uint8_t addr[HSM_ADDR_LEN], uint32_t now_s)
{
    int row = row_of(table, addr, now_s);

    if (row < 0)
    {
        bool taken_over = false;

        row = row_for_new(table, now_s, &taken_over);

        if (!taken_over)
        {
            return 0;
        }
    }

    return row_wait(&table[row], now_s);
}

uint32_t hsm_throttle_fail(hsm_throttle_t *table,
                           const uint8_t addr[HSM_ADDR_LEN], uint32_t now_s,
                           uint16_t *fails_out)
{
    int row = row_of(table, addr, now_s);

    if (row < 0)
    {
        bool taken_over = false;

        row = row_for_new(table, now_s, &taken_over);

        if (!taken_over)
        {
            memset(&table[row], 0, sizeof(table[row]));
        }

        table[row].used = true;
        memcpy(table[row].addr, addr, HSM_ADDR_LEN);
    }

    hsm_throttle_t *r = &table[row];
    uint32_t wait = 0;

    if (r->fails < UINT16_MAX)
    {
        r->fails++;
    }

    if (r->fails >= HSM_THROTTLE_FREE)
    {
        unsigned shift = (unsigned)(r->fails - HSM_THROTTLE_FREE);

        wait = (shift >= 6) ? HSM_THROTTLE_CAP_S : (1u << shift);
    }

    r->last_fail_s = now_s;
    r->blocked_until_s = now_s + wait;

    if (fails_out != NULL)
    {
        *fails_out = r->fails;
    }

    return wait;
}

void hsm_throttle_ok(hsm_throttle_t *table, const uint8_t addr[HSM_ADDR_LEN])
{
    for (int i = 0; i < HSM_THROTTLE_MAX; i++)
    {
        if (table[i].used && memcmp(table[i].addr, addr, HSM_ADDR_LEN) == 0)
        {
            memset(&table[i], 0, sizeof(table[i]));
        }
    }
}
