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
 * @file can_isotp_esp_private.h
 * @brief The pure part of the provider: a per-session mailbox of
 *        reassembled PDUs (no RTOS, host-testable). The provider task
 *        puts, the consumer's recv() takes; the RTOS side keeps one
 *        counting-semaphore token per unread PDU.
 *
 * 2026-11-30: the mailbox is a ring of BYTES, each PDU behind its two
 * length bytes, where it was four slots of the largest PDU. The memory is
 * the same (16.5 KB); what changed is that a session whose consumer asks
 * for it (can_isotp_cfg_t.rx_unread) keeps as many small PDUs as fit, not
 * four of any size. Five single-frame answers on one id within a
 * millisecond pushed the first out of a J2534 channel's session before
 * the J2534 server had read one, and nothing told the tool.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Largest PDU one session moves: SAE J2534's PASSTHRU_MSG data cap. UDS
 *  never needs more (a 4 KB TransferData block is the reflash worst case). */
#define CAN_ISOTP_ESP_MAX_PDU    4128

/** PDUs a session holds unread before the oldest is dropped, when its
 *  consumer names no number (a 0x78 responsePending burst ahead of the
 *  final response fits; a requester wants the newest reply). */
#define CAN_ISOTP_ESP_MBOX_SLOTS 4

/** A PDU in the ring: two length bytes (low, high), then the PDU. */
#define CAN_ISOTP_ESP_MBOX_HDR   2

/** The bytes of a session's mailbox: four of the largest PDUs. */
#define CAN_ISOTP_ESP_MBOX_BYTES \
    (CAN_ISOTP_ESP_MBOX_SLOTS * (CAN_ISOTP_ESP_MAX_PDU + CAN_ISOTP_ESP_MBOX_HDR))

/** The most PDUs that many bytes hold (each one byte long). */
#define CAN_ISOTP_ESP_MBOX_MAX_PDUS \
    (CAN_ISOTP_ESP_MBOX_BYTES / (CAN_ISOTP_ESP_MBOX_HDR + 1))

typedef struct
{
    uint8_t *buf;       /* cap bytes, caller-owned (PSRAM): the unread
                           PDUs, oldest first, wrapping at the end      */
    size_t   cap;
    size_t   head;      /* offset of the oldest PDU's length bytes      */
    size_t   used;      /* bytes the unread PDUs take                   */
    uint32_t count;     /* unread PDUs                                  */
    uint32_t max_count; /* ... and how many at most                     */
    uint32_t dropped;   /* unread PDUs discarded for a newer one        */
    uint32_t refused;   /* put() larger than a PDU, or empty            */
} isotp_mbox_t;

/** @p max_count: the unread PDUs to keep; 0, or more than @p cap bytes
 *  can hold, means as many as fit. */
void isotp_mbox_init(isotp_mbox_t *m, uint8_t *buf, size_t cap,
                     uint32_t max_count);

/** Store a PDU behind the unread ones. Returns how many unread PDUs went
 *  to make room for it, the oldest first: 0 when none did (the unread
 *  count grew by one: the RTOS side gives one semaphore token); n when n
 *  did (the count changed by 1 - n: no token for n = 1, n - 1 tokens
 *  taken back beyond that); -1 when @p len is no PDU's (refused, nothing
 *  stored). */
int isotp_mbox_put(isotp_mbox_t *m, const uint8_t *data, size_t len);

/** Take the oldest PDU. ESP_OK (+*len); ESP_ERR_NOT_FOUND when empty;
 *  ESP_ERR_NO_MEM when the PDU is larger than @p cap: it has been
 *  CONSUMED (the can_isotp.h contract callers drain on) and *len tells
 *  its size. */
esp_err_t isotp_mbox_take(isotp_mbox_t *m, uint8_t *buf, size_t cap,
                          size_t *len);

size_t isotp_mbox_count(const isotp_mbox_t *m);

#ifdef __cplusplus
}
#endif
