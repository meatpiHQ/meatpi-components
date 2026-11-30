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
 * @file bridge_manager_codec.c
 * @brief What a bridge does for its codec besides feeding it: the two
 *        contexts made ready when the bridge is built, and the word that
 *        the client went away. No FreeRTOS call, host-tested. (The context
 *        set-up stood in the pump's build until 2026-11-30.)
 */
#include "bridge_manager_select.h"

#include "bridge_manager_peers.h"

/* reply channel: a sink that writes back to the near endpoint (the side the
 * command came from), stored in the codec ctx of a wants_reply codec */
static esp_err_t reply_sink(void *arg, const uint8_t *out, size_t out_len)
{
    const bridge_endpoint_t *ep = arg;

    return ep->send(out, out_len);
}

esp_err_t bm_codec_ctx_setup(const bridge_translator_t *tr, void *ctx_a2b,
                             void *ctx_b2a, const bridge_endpoint_t *a,
                             const bridge_endpoint_t *b)
{
    if (tr->ctx_init != NULL &&
        (tr->ctx_init(ctx_a2b) != ESP_OK || tr->ctx_init(ctx_b2a) != ESP_OK))
    {
        return ESP_FAIL;
    }

    /* requires ctx_size >= sizeof(bridge_reply_hdr_t) */
    if (tr->wants_reply)
    {
        ((bridge_reply_hdr_t *)ctx_b2a)->reply = reply_sink;
        ((bridge_reply_hdr_t *)ctx_b2a)->reply_arg = (void *)b;
        ((bridge_reply_hdr_t *)ctx_a2b)->reply = reply_sink;
        ((bridge_reply_hdr_t *)ctx_a2b)->reply_arg = (void *)a;
    }

    if (tr->ctx_pair != NULL)
    {
        tr->ctx_pair(ctx_a2b, ctx_b2a);
    }

    return ESP_OK;
}

void bm_codec_peers_gone(const bridge_translator_t *tr, unsigned gone,
                         void *ctx_a2b, void *ctx_b2a)
{
    if (tr != NULL && tr->peers_gone != NULL && (gone & BM_PEERS_B_GONE) != 0)
    {
        tr->peers_gone(ctx_a2b, ctx_b2a);
    }
}
