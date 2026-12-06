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
 * @file websocket_manager_secure.c
 * @brief The send side for a client that came over HTTPS (2026-12-05, the
 *        EU cybersecurity list's item C4).
 *
 * A client of the server in clear gets its frames pushed to its socket from
 * the sender's task (websocket_manager_tx.c). That cannot be done here: the
 * bytes have to go through the client's TLS session, and a TLS session is
 * the HTTPS server's task's alone (it reads on it). A frame written to the
 * socket directly would leave unencrypted, in the middle of the TLS stream.
 *
 * So a frame for such a client only ever goes into its backlog, and the
 * HTTPS server's own task empties the backlogs (drain, asked for through
 * httpd_queue_work). The write there never waits
 * (http_server_manager_session_write): what a client does not take stays,
 * a frame that no longer fits is dropped whole and counted, a client that
 * took nothing for WSM_STALL_CLOSE_MS is closed: the same rules as for a
 * client in clear.
 *
 * The buffers come from a pool of their own, one for every session the
 * HTTPS server can hold: a client in clear borrows a buffer only while it is
 * behind, a client here has one whenever a frame is on its way.
 *
 * Who asks for a drain: the flush task of websocket_manager_tx.c, on its
 * tick, for as long as a backlog of such a client holds something. One
 * request is on its way at a time.
 */
#include <stdatomic.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "http_server_manager.h"

#include "websocket_manager_internal.h"

static const char *TAG = "websocket_manager";

#define WSM_SECURE_POOL 4 /* the HTTPS server's sessions */

static uint8_t s_mem[WSM_SECURE_POOL * WSM_BACKLOG_BYTES] EXT_RAM_BSS_ATTR;

/* internal: 24 bytes, and an initialised object cannot sit in PSRAM .bss.
   No pace: the drain's tick is the pace */
static tx_backlog_pool_t s_pool =
{
    .mem = s_mem,
    .buf_bytes = WSM_BACKLOG_BYTES,
    .count = WSM_SECURE_POOL,
};

/* internal: an atomic. A drain is on its way to the HTTPS server's task */
static atomic_bool s_asked;

bool wsm_secure_owns(const tx_backlog_t *b)
{
    return b->buf != NULL && b->buf >= s_mem && b->buf < s_mem + sizeof(s_mem);
}

void wsm_secure_return(tx_backlog_t *b)
{
    tx_backlog_return(&s_pool, b);
}

bool wsm_secure_queue(tx_backlog_t *b, const uint8_t *head, size_t head_len,
                      const uint8_t *data, size_t len)
{
    if (b->buf == NULL)
    {
        tx_backlog_lend(&s_pool, b);
    }

    return tx_backlog_put2(b, head, head_len, data, len);
}

void wsm_secure_flush(wsm_channel_t *ch, int c)
{
    tx_backlog_t *b = &ch->backlog[c];
    const uint8_t *front;
    size_t waiting;

    while ((waiting = tx_backlog_peek(b, &front)) > 0)
    {
        int n = http_server_manager_session_write(ch->fds[c], front, waiting);

        if (n <= 0)
        {
            break; /* gone, or behind: what is left goes with the client */
        }

        tx_backlog_took(b, (size_t)n);
    }
}

/** Under wsm_lock, on the HTTPS server's task: what waits for client @p c.
 *  true when its session has to be closed (it is forgotten here). */
static bool drain_one(const wsm_channel_cfg_t *cfg, wsm_channel_t *ch, int c,
                      int64_t now)
{
    tx_backlog_t *b = &ch->backlog[c];
    const uint8_t *front;
    size_t waiting;
    bool moved = false;
    bool refused = false;

    while ((waiting = tx_backlog_peek(b, &front)) > 0)
    {
        int n = http_server_manager_session_write(ch->fds[c], front, waiting);

        if (n < 0)
        {
            ESP_LOGI(TAG, "%s: client gone (fd %d)", cfg->name, ch->fds[c]);
            wsm_client_drop(ch, c);
            return true;
        }

        if (n == 0)
        {
            refused = true;
            break;
        }

        tx_backlog_took(b, (size_t)n);
        moved = true;
    }

    if (moved)
    {
        b->sent_us = now;
    }

    tx_backlog_attempt(b, moved, refused, now);

    if (b->len == 0)
    {
        if (b->dropped > 0)
        {
            ESP_LOGW(TAG, "%s: the client caught up, %lu frame(s) were "
                     "dropped meanwhile", cfg->name,
                     (unsigned long)b->dropped);
            b->dropped = 0;
        }

        tx_backlog_return(&s_pool, b);
        return false;
    }

    if (tx_backlog_expired(b, now, WSM_STALL_CLOSE_MS))
    {
        ESP_LOGW(TAG, "%s: client dropped (took no data for %d s, %lu bytes "
                 "and %lu frame(s) lost)", cfg->name,
                 WSM_STALL_CLOSE_MS / 1000, (unsigned long)b->len,
                 (unsigned long)b->dropped);
        wsm_client_drop(ch, c);
        return true;
    }

    return false;
}

/* on the HTTPS server's task */
static void drain(void *arg)
{
    int closing[WEBSOCKET_MANAGER_MAX_CHANNELS * WEBSOCKET_MANAGER_MAX_CLIENTS];
    int n_closing = 0;
    int64_t now = esp_timer_get_time();

    (void)arg;

    /* from here on a new frame asks again: nothing that is queued after
       this drain looked at its client is left behind */
    atomic_store(&s_asked, false);

    xSemaphoreTake(wsm_lock, portMAX_DELAY);

    for (int i = 0; i < WEBSOCKET_MANAGER_MAX_CHANNELS; i++)
    {
        const wsm_channel_cfg_t *cfg = wsm_core_config(i);
        wsm_channel_t *ch = &wsm_ch[i];

        for (int c = 0; cfg != NULL && c < WEBSOCKET_MANAGER_MAX_CLIENTS; c++)
        {
            int fd = ch->fds[c];

            if (fd < 0 || ch->backlog[c].len == 0 ||
                !http_server_manager_fd_is_secure(fd))
            {
                continue;
            }

            if (drain_one(cfg, ch, c, now))
            {
                closing[n_closing++] = fd;
            }
        }
    }

    xSemaphoreGive(wsm_lock);

    httpd_handle_t server = http_server_manager_secure_handle();

    for (int i = 0; server != NULL && i < n_closing; i++)
    {
        (void)httpd_sess_trigger_close(server, closing[i]);
    }
}

void wsm_secure_kick(void)
{
    httpd_handle_t server = http_server_manager_secure_handle();
    bool expected = false;

    if (server == NULL ||
        !atomic_compare_exchange_strong(&s_asked, &expected, true))
    {
        return;
    }

    if (httpd_queue_work(server, drain, NULL) != ESP_OK)
    {
        atomic_store(&s_asked, false); /* the next tick asks again */
    }
}
