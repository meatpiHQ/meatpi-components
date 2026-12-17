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
 * @file http_client_manager_keep_core.c
 * @brief PURE: the decisions about a connection that stays open between two
 *        requests (2026-12-16, http_client_keep_t): which request it is
 *        for, whether it may be used again, whether it is held after a
 *        reply, and when connections stop being held because the network
 *        drops them. No socket, no clock, no esp_http_client: the caller
 *        hands everything in. Host tested; the rest is
 *        http_client_manager_keep.c.
 */
#include "http_client_manager.h"

#include "http_client_manager_private.h"

/* FNV-1a, 64 bit */
#define HC_FNV_BASIS 0xcbf29ce484222325ULL
#define HC_FNV_PRIME 0x00000100000001b3ULL

static uint64_t mix_byte(uint64_t h, uint8_t b)
{
    return (h ^ b) * HC_FNV_PRIME;
}

/** One field: its bytes and an end mark, so "ab" + "c" is not "a" + "bc". */
static uint64_t mix_str(uint64_t h, const char *s)
{
    for (; s != NULL && *s != '\0'; s++)
    {
        h = mix_byte(h, (uint8_t)*s);
    }

    return mix_byte(h, 0);
}

uint64_t hc_keep_print(const http_client_request_t *req, uintptr_t trust)
{
    uint64_t h = HC_FNV_BASIS;

    h = mix_str(h, req->url);
    h = mix_byte(h, (uint8_t)req->method);
    h = mix_byte(h, req->skip_common_name ? 1 : 0);
    h = mix_str(h, req->cert_set);
    h = mix_str(h, req->ca_pem);
    h = mix_str(h, req->content_type);

    for (size_t i = 0; i < sizeof(trust); i++)
    {
        h = mix_byte(h, (uint8_t)(trust >> (8 * i)));
    }

    if (req->auth != NULL)
    {
        h = mix_str(h, req->auth->bearer_token);
        h = mix_str(h, req->auth->basic_username);
        h = mix_str(h, req->auth->basic_password);
        h = mix_str(h, req->auth->api_key);
        h = mix_str(h, req->auth->api_key_header);
    }

    for (size_t i = 0; i < req->extra_header_count; i++)
    {
        h = mix_str(h, req->extra_headers[i]);
    }

    return h;
}

bool hc_keep_idle_over(const http_client_keep_t *k, int64_t now_us)
{
    return now_us - k->used_us > (int64_t)HC_KEEP_IDLE_MS * 1000;
}

bool hc_keep_usable(const http_client_keep_t *k, uint64_t print,
                    uint32_t net, int64_t now_us)
{
    return k->client != NULL && k->print == print && net != 0 &&
           k->net == net && !hc_keep_idle_over(k, now_us);
}

bool hc_keep_holds(const http_client_keep_t *k, int64_t now_us, int status,
                   bool whole, bool persistent)
{
    return now_us >= k->pause_until_us && status > 0 && whole && persistent;
}

void hc_keep_note_reused(http_client_keep_t *k)
{
    k->reused++;
    k->strikes = 0;
    k->pauses = 0;
    k->again = true;
}

void hc_keep_note_opened(http_client_keep_t *k)
{
    k->opened++;
    k->again = false;
}

void hc_keep_note_where(http_client_keep_t *k, uint64_t print, uint32_t net)
{
    /* print and net stay as they were while connections are not held */
    if (k->print != print || k->net != net)
    {
        k->strikes = 0;
        k->pauses = 0;
        k->pause_until_us = 0;
    }
}

bool hc_keep_lasting(const http_client_keep_t *k)
{
    return k->client != NULL && k->again;
}

int hc_keep_note_silent(http_client_keep_t *k, int64_t now_us)
{
    if (++k->strikes < HC_KEEP_STRIKES)
    {
        return 0;
    }

    int pause = HC_KEEP_PAUSE_MS;

    for (int i = 0; i < k->pauses && pause < HC_KEEP_PAUSE_MAX_MS; i++)
    {
        pause *= 2;
    }

    if (pause >= HC_KEEP_PAUSE_MAX_MS)
    {
        pause = HC_KEEP_PAUSE_MAX_MS; /* the longest: the count stays */
    }
    else
    {
        k->pauses++;
    }

    /* the next one is the trial: dead too, and the next pause starts */
    k->strikes = HC_KEEP_STRIKES - 1;
    k->pause_until_us = now_us + (int64_t)pause * 1000;
    return pause;
}

void hc_keep_note_reply(http_client_keep_t *k, int64_t ms)
{
    int now = (ms < 0) ? 0 : (ms > UINT16_MAX) ? UINT16_MAX : (int)ms;
    int was = k->reply_ms;

    k->reply_ms = (uint16_t)(now >= was ? now : was - (was - now + 3) / 4);
}

int hc_keep_ack_ms(int timeout_ms, int reply_ms)
{
    int third = timeout_ms / 3;
    int least = third < HC_KEEP_ACK_MS ? third : HC_KEEP_ACK_MS;
    int most = timeout_ms / 2;
    int slow = reply_ms * HC_KEEP_ACK_REPLIES;

    if (slow <= least)
    {
        return least;
    }

    return slow < most ? slow : most;
}

int hc_keep_left_ms(int timeout_ms, int64_t spent_us)
{
    int64_t left = (int64_t)timeout_ms - spent_us / 1000;

    if (left > timeout_ms)
    {
        return timeout_ms;
    }

    return left > HC_KEEP_LEFT_MIN_MS ? (int)left : HC_KEEP_LEFT_MIN_MS;
}
