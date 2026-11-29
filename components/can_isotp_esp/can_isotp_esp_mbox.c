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
 * @file can_isotp_esp_mbox.c
 * @brief PDU mailbox ring (pure; see can_isotp_esp_private.h).
 */
#include "can_isotp_esp_private.h"

#include <string.h>

void isotp_mbox_init(isotp_mbox_t *m, uint8_t *buf, size_t cap,
                     uint32_t max_count)
{
    uint32_t fit = (uint32_t)(cap / (CAN_ISOTP_ESP_MBOX_HDR + 1));

    memset(m, 0, sizeof(*m));
    m->buf = buf;
    m->cap = cap;
    m->max_count = (max_count == 0 || max_count > fit) ? fit : max_count;
}

/* bytes into the ring at @p at (an offset below cap), wrapping */
static void ring_write(isotp_mbox_t *m, size_t at, const uint8_t *src,
                       size_t n)
{
    size_t first = m->cap - at;

    if (first > n)
    {
        first = n;
    }

    memcpy(m->buf + at, src, first);
    memcpy(m->buf, src + first, n - first);
}

static void ring_read(const isotp_mbox_t *m, size_t at, uint8_t *dst, size_t n)
{
    size_t first = m->cap - at;

    if (first > n)
    {
        first = n;
    }

    memcpy(dst, m->buf + at, first);
    memcpy(dst + first, m->buf, n - first);
}

/* the length of the oldest PDU; count must not be 0 */
static size_t oldest_len(const isotp_mbox_t *m)
{
    uint8_t hdr[CAN_ISOTP_ESP_MBOX_HDR];

    ring_read(m, m->head, hdr, sizeof(hdr));
    return (size_t)hdr[0] | ((size_t)hdr[1] << 8);
}

/* the oldest PDU leaves the ring; count must not be 0 */
static void drop_oldest(isotp_mbox_t *m)
{
    size_t rec = CAN_ISOTP_ESP_MBOX_HDR + oldest_len(m);

    m->head = (m->head + rec) % m->cap;
    m->used -= rec;
    m->count--;
}

int isotp_mbox_put(isotp_mbox_t *m, const uint8_t *data, size_t len)
{
    if (m == NULL)
    {
        return -1;
    }

    size_t rec = CAN_ISOTP_ESP_MBOX_HDR + len;

    if (m->buf == NULL || m->max_count == 0 || data == NULL || len == 0 ||
        len > CAN_ISOTP_ESP_MAX_PDU || rec > m->cap)
    {
        m->refused++;
        return -1;
    }

    int gone = 0;

    /* no room, in PDUs or in bytes: the newest PDU matters more than the
       oldest unread ones (a late reply nobody waited for), and a consumer
       that wants them all asked for the room and reads `dropped` */
    while (m->count >= m->max_count || m->cap - m->used < rec)
    {
        drop_oldest(m);
        m->dropped++;
        gone++;
    }

    const uint8_t hdr[CAN_ISOTP_ESP_MBOX_HDR] =
    {
        (uint8_t)(len & 0xFF), (uint8_t)(len >> 8),
    };
    size_t tail = (m->head + m->used) % m->cap;

    ring_write(m, tail, hdr, sizeof(hdr));
    ring_write(m, (tail + sizeof(hdr)) % m->cap, data, len);
    m->used += rec;
    m->count++;
    return gone;
}

esp_err_t isotp_mbox_take(isotp_mbox_t *m, uint8_t *buf, size_t cap,
                          size_t *len)
{
    if (m == NULL || buf == NULL || len == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *len = 0;

    if (m->count == 0)
    {
        return ESP_ERR_NOT_FOUND;
    }

    size_t n = oldest_len(m);
    size_t at = (m->head + CAN_ISOTP_ESP_MBOX_HDR) % m->cap;

    drop_oldest(m);
    *len = n;

    if (n > cap)
    {
        return ESP_ERR_NO_MEM; /* consumed, per the provider contract */
    }

    ring_read(m, at, buf, n);
    return ESP_OK;
}

size_t isotp_mbox_count(const isotp_mbox_t *m)
{
    return (m != NULL) ? m->count : 0;
}
