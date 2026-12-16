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
 * @file ha_webhooks_gzip.c
 * @brief The push body gzipped on request (an LTE data saver: JSON gets 5
 *        to 10 times smaller). The poster's alone: the compressor's state
 *        is kept between two pushes.
 */
#include <string.h>

#include "esp_heap_caps.h"
#include "miniz.h" /* the ROM deflate compressor (tdefl_* are ROM symbols) */

#include "ha_webhooks_private.h"

/**
 * gzip @p in via the ROM miniz compressor (zero flash cost; the ~166 KB
 * compressor state is a lazy one-time PSRAM alloc, reused: the poster
 * is the only caller). Returns a PSRAM buffer (caller frees) or NULL:
 * the caller then falls back to the uncompressed body.
 */
uint8_t *hw_gzip(const char *in, size_t in_len, size_t *out_len)
{
    static tdefl_compressor *s_comp;

    if (s_comp == NULL)
    {
        s_comp = heap_caps_malloc(sizeof(tdefl_compressor),
                                  MALLOC_CAP_SPIRAM);
    }

    if (s_comp == NULL || in_len == 0)
    {
        return NULL;
    }

    /* 10 B gzip header + raw deflate (worst case ~in_len + 5 B / 32 KB
       block + slack) + 8 B trailer (CRC32 + ISIZE) */
    size_t deflate_cap = in_len + in_len / 16 + 64;
    uint8_t *out = heap_caps_malloc(10 + deflate_cap + 8,
                                    MALLOC_CAP_SPIRAM);

    if (out == NULL)
    {
        return NULL;
    }

    static const uint8_t GZ_HDR[10] =
    { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff }; /* deflate, no name, OS=unknown */

    memcpy(out, GZ_HDR, sizeof(GZ_HDR));

    /* no TDEFL_WRITE_ZLIB_HEADER -> raw deflate (what gzip framing wants) */
    if (tdefl_init(s_comp, NULL, NULL, TDEFL_DEFAULT_MAX_PROBES)
            != TDEFL_STATUS_OKAY)
    {
        free(out);
        return NULL;
    }

    size_t in_sz = in_len;
    size_t out_sz = deflate_cap;
    tdefl_status st = tdefl_compress(s_comp, in, &in_sz, out + 10,
                                     &out_sz, TDEFL_FINISH);

    if (st != TDEFL_STATUS_DONE || in_sz != in_len)
    {
        free(out);
        return NULL;
    }

    uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT,
                                      (const unsigned char *)in, in_len);
    uint32_t isize = (uint32_t)in_len;
    uint8_t *tr = out + 10 + out_sz;

    for (int i = 0; i < 4; i++)
    {
        tr[i] = (uint8_t)(crc >> (8 * i));
        tr[4 + i] = (uint8_t)(isize >> (8 * i));
    }

    *out_len = 10 + out_sz + 8;
    return out;
}
