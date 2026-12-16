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
 * @file data_destinations_conn.c
 * @brief The connections that stay open between two sends of a row
 *        (`keep_open`, 2026-12-16, GitHub issue 1042): DD_KEEP_MAX of them,
 *        for the first rows that want one. Every further row connects for
 *        each send, as all of them did until then: an open https connection
 *        holds 36 KB of PSRAM, 1.2 KB of internal RAM and one of lwIP's 16
 *        TCP connections, which the web server and the apps' sockets share.
 *        Whether a connection is still good is http_client_manager's
 *        business.
 *
 * Everything here but dd_conn_json() is the poster's alone.
 */
#include "data_destinations_private.h"

#include "esp_attr.h"

#include "dev_status_manager.h"
#include "http_client_manager.h"

_Static_assert(DD_KEEP_PERIOD_MAX_S == HTTP_CLIENT_KEEP_PERIOD_MAX_S,
               "the period a connection is kept for is http_client_manager's");

static http_client_keep_t s_keep[DD_KEEP_MAX] EXT_RAM_BSS_ATTR;
static int8_t s_slot[DD_MAX]; /* a row's connection, -1 = none */

void dd_conn_config(const dd_config_t *cfg)
{
    for (size_t i = 0; i < DD_MAX; i++)
    {
        s_slot[i] = (int8_t)dd_keep_slot(cfg, i);
    }
}

http_client_keep_t *dd_conn_of(size_t i)
{
    return (i < DD_MAX && s_slot[i] >= 0) ? &s_keep[s_slot[i]] : NULL;
}

void dd_conn_close(size_t i)
{
    http_client_manager_keep_close(dd_conn_of(i));
}

void dd_conn_lap(bool sending)
{
    /* nothing to come (the Test of a table that is off left one open), or
       the radios go down next: close while they are up */
    bool close = !sending ||
                 (dev_status_manager_get() & DEV_STATUS_BIT_SLEEP) != 0;

    for (size_t i = 0; i < DD_KEEP_MAX; i++)
    {
        if (close)
        {
            http_client_manager_keep_close(&s_keep[i]);
        }
        else
        {
            http_client_manager_keep_tidy(&s_keep[i]);
        }
    }
}

/** Row @p i has a connection open that took the last send already open. A
 *  server that closes it sooner costs a handshake with every send: then the
 *  second between two laps stays. */
static bool conn_lasting(size_t i)
{
    http_client_keep_info_t k = { 0 };
    const http_client_keep_t *slot = dd_conn_of(i);

    if (slot != NULL)
    {
        http_client_manager_keep_info(slot, &k);
    }

    return k.lasting;
}

int64_t dd_conn_from(size_t i, const dd_state_t *st, uint32_t period_s,
                     int64_t now_us)
{
    return conn_lasting(i) ? dd_keep_from(st, period_s, now_us) : now_us;
}

uint32_t dd_conn_wait_ms(int64_t now_us)
{
    uint32_t wait = DD_LAP_MS;

    for (size_t i = 0; i < DD_MAX; i++)
    {
        if (conn_lasting(i))
        {
            uint32_t ms = dd_keep_lap_ms(dd_state_peek(i)->next_due_us,
                                         now_us);

            wait = (ms < wait) ? ms : wait;
        }
    }

    return wait;
}

cJSON *dd_conn_json(size_t i)
{
    const http_client_keep_t *slot = dd_conn_of(i);
    cJSON *o = (slot != NULL) ? cJSON_CreateObject() : NULL;

    if (o != NULL)
    {
        http_client_keep_info_t k;

        http_client_manager_keep_info(slot, &k);
        cJSON_AddBoolToObject(o, "open", k.open);
        cJSON_AddNumberToObject(o, "opened", (double)k.opened);
        cJSON_AddNumberToObject(o, "reused", (double)k.reused);
        cJSON_AddNumberToObject(o, "resent", (double)k.resent);
    }

    return o;
}
