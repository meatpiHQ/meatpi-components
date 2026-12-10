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
 * @file log_manager_private.h
 * @brief Pure ring-buffer core (log_manager_ring.c), the line matcher and
 *        the flush's question: no IDF deps, compiled directly by the host
 *        unit tests. The header/data live in PSRAM
 *        `.noinit` on target; validity is guarded by magic/version/CRC so
 *        power-on garbage is detected (same pattern as restart_tracker).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LM_RING_MAGIC   0x4C4D5247U /* "LMRG" */
#define LM_RING_VERSION 1U

typedef struct
{
    /* Sacrificial head, excluded from the CRC: ESP32-S3 MSPI timing tuning
     * writes a 64-byte pattern at PSRAM physical addr 0 every boot, which is
     * where .ext_ram_noinit starts. Whichever noinit object links first
     * loses its first 64 bytes: this guard absorbs that. */
    uint8_t  mspi_tuning_guard[64];
    uint32_t magic;
    uint32_t version;
    uint32_t size;  /**< data buffer capacity                      */
    uint32_t head;  /**< next write offset                          */
    uint32_t used;  /**< valid bytes (== size once wrapped)         */
    uint32_t crc32; /**< over magic..used: MUST stay last          */
} lm_ring_hdr_t;

uint32_t lm_ring_crc(const lm_ring_hdr_t *hdr);
bool     lm_ring_valid(const lm_ring_hdr_t *hdr, uint32_t expect_size);
void     lm_ring_reset(lm_ring_hdr_t *hdr, uint32_t size);

/** Append @p len bytes (wrapping; data longer than the ring keeps the tail). */
void lm_ring_append(lm_ring_hdr_t *hdr, uint8_t *buf, const char *data,
                    size_t len);

/** Copy the newest min(used, out_len) bytes in chronological order. */
size_t lm_ring_read(const lm_ring_hdr_t *hdr, const uint8_t *buf, char *out,
                    size_t out_len);

/** Is the formatted line @p line one of tag @p tag (whole) that says
 *  @p text somewhere after it? PURE (log_manager_mute.c). */
bool lm_line_is(const char *line, size_t len, const char *tag,
                const char *text);

/**
 * log_manager_flush(): has every line up to number @p target left the queue
 * and been written? PURE.
 *
 * The lines are numbered as they are queued, modulo 2^32: @p seq_in is the
 * newest one's number and the queue holds the newest @p queued of them. The
 * log task may hold one more while it writes it to the sinks (@p busy, its
 * number @p busy_seq): that one is the oldest line not written yet, and it
 * can be older than the queue's count says, because a full queue drops its
 * oldest lines while that one is being written. A dropped line counts as
 * gone: nobody will write it.
 */
static inline bool lm_flushed(uint32_t target, uint32_t seq_in,
                              uint32_t queued, bool busy, uint32_t busy_seq)
{
    uint32_t oldest = busy ? busy_seq : seq_in - queued + 1u;

    return (int32_t)(oldest - target) > 0;
}

#ifdef __cplusplus
}
#endif
