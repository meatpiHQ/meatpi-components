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
 * @file autopid_resp_frames.c
 * @brief PURE: the frames view's own helpers (host-tested). Split out of
 *        autopid_resp.c 2026-12-02 (700-line rule): the copy that keeps
 *        counting behind its buffer's end, the frames a payload would have
 *        been printed as, and how much of a multi-frame reply came.
 */
#include "autopid_private.h"
#include "autopid_resp_private.h"

size_t ap_resp_frames_put(uint8_t *out, size_t out_max, size_t n,
                          const uint8_t *src, size_t count)
{
    for (size_t i = 0; i < count; i++, n++)
    {
        if (n < out_max)
        {
            out[n] = src[i];
        }
    }

    return n;
}

size_t ap_resp_frames_from_payload(const uint8_t *payload, size_t len,
                                   uint8_t *out, size_t out_max)
{
    size_t n = 0;

    if (len == 0)
    {
        return 0;
    }

    if (len <= 7)
    {
        uint8_t pci = (uint8_t)len;

        n = ap_resp_frames_put(out, out_max, n, &pci, 1);
        return ap_resp_frames_put(out, out_max, n, payload, len);
    }

    uint8_t ff[2] =
    {
        (uint8_t)(0x10 | ((len >> 8) & 0x0F)), (uint8_t)(len & 0xFF),
    };

    n = ap_resp_frames_put(out, out_max, n, ff, 2);
    n = ap_resp_frames_put(out, out_max, n, payload, 6);

    static const uint8_t zeros[7] = { 0 };
    size_t at = 6;
    unsigned sn = 1;

    while (at < len)
    {
        uint8_t pci = (uint8_t)(0x20 | (sn & 0x0F));
        size_t take = len - at;

        if (take > 7)
        {
            take = 7;
        }

        n = ap_resp_frames_put(out, out_max, n, &pci, 1);
        n = ap_resp_frames_put(out, out_max, n, payload + at, take);
        n = ap_resp_frames_put(out, out_max, n, zeros, 7 - take);
        at += take;
        sn++;
    }

    return n;
}

void ap_resp_owed(const ap_line_t *lines, int n_lines, uint32_t id,
                  size_t *owed, size_t *got)
{
    size_t want = 0;
    size_t have = 0;

    for (int i = 0; i < n_lines; i++)
    {
        if (!lines[i].has_header || lines[i].header != id ||
            lines[i].n <= lines[i].ea)
        {
            continue;
        }

        /* behind the extended address byte when the line carries one */
        const uint8_t *b = lines[i].bytes + lines[i].ea;
        size_t bn = lines[i].n - lines[i].ea;

        if ((b[0] >> 4) == 0x1 && bn >= 2)
        {
            /* A first frame announces more than fits in a single frame.
               An extended address leaves one fewer byte for data. */
            want = ((size_t)(b[0] & 0x0F) << 8) | b[1];
            have = bn - 2;

            if (want < (size_t)(8 - lines[i].ea))
            {
                want = 0;
            }
        }
        else if ((b[0] >> 4) == 0x2 && want > 0)
        {
            have += bn - 1;
        }
    }

    *owed = want;
    *got = (have < want) ? have : want;
}
