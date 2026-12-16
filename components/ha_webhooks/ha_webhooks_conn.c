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
 * @file ha_webhooks_conn.c
 * @brief The connection that stays open between two pushes (2026-12-16,
 *        GitHub issue 1042): over https the handshake that came with every
 *        push took longer than a one second interval. Whether a connection
 *        is still good, and what becomes of a push it loses, is
 *        http_client_manager's business; when it closes is the poster's
 *        (ha_webhooks_post.c): whenever the pushes stop.
 *
 * One slot per address: the failover tries the first address before every
 * push, and that must not cost the second one its connection. After a push
 * the one that delivered stays open and the other is closed: an open https
 * connection holds 1.2 KB of internal RAM, 36 KB of PSRAM and a socket.
 */
#include <string.h>

#include "esp_attr.h"

#include "http_client_manager.h"

#include "ha_webhooks_private.h"

/* the poster's alone; hw_conn_get() reads the counters */
static http_client_keep_t s_keep[HW_URLS] EXT_RAM_BSS_ATTR;

http_client_keep_t *hw_conn_slot(const hw_config_t *c, int i)
{
    return (c->keep_open && c->interval_s <= HTTP_CLIENT_KEEP_PERIOD_MAX_S)
               ? &s_keep[i] : NULL;
}

void hw_conn_close_but(int i)
{
    for (int k = 0; k < HW_URLS; k++)
    {
        if (k != i)
        {
            http_client_manager_keep_close(&s_keep[k]);
        }
    }
}

void hw_conn_tidy(void)
{
    for (int k = 0; k < HW_URLS; k++)
    {
        http_client_manager_keep_tidy(&s_keep[k]);
    }
}

void hw_conn_get(hw_conn_t *out)
{
    memset(out, 0, sizeof(*out));

    for (int k = 0; k < HW_URLS; k++)
    {
        http_client_keep_info_t info;

        http_client_manager_keep_info(&s_keep[k], &info);
        out->open = out->open || info.open;
        out->opened += info.opened;
        out->reused += info.reused;
        out->resent += info.resent;
    }
}

bool hw_conn_lasting(void)
{
    bool lasting = false;

    for (int k = 0; k < HW_URLS; k++)
    {
        http_client_keep_info_t info;

        http_client_manager_keep_info(&s_keep[k], &info);
        lasting = lasting || info.lasting;
    }

    return lasting;
}
