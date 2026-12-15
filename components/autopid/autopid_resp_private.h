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
 * @file autopid_resp_private.h
 * @brief What autopid_resp.c (payload assembly) and autopid_resp_lines.c
 *        (the line tokenizer) share. Private to those two files.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AP_LINE_MAX  128
#define AP_MAX_LINES 160    /* the lines of one reply (64 until 2026-12-02,
                               issue #1114: a 483-byte record is 70 frames);
                               with AP_FRAMES_MAX, 160 frames of 8          */

typedef struct
{
    uint8_t bytes[AP_LINE_MAX / 2];
    size_t  n;
    uint32_t header;      /* first token when it isn't a data byte       */
    bool     has_header;
    int      iso_index;   /* "N:" row index, -1 = none                    */
    long     bare_value;  /* whole line was ONE hex token (length line)   */
    bool     is_bare;
    uint8_t  ea;          /* 1 = bytes[0] is an extended address byte (the
                             BMW scheme, headers on): the PCI follows it  */
} ap_line_t;

/** Tokenize raw chip text into parsed data lines (noise and `7F xx 78`
 *  lines dropped, the chip's 29-bit id print taken as a header). The whole
 *  text is read: the data lines behind the table's @p max are counted into
 *  @p dropped (NULL = not asked), never stored.
 *  @return line count; error lines set @p saw_error, a bare length line
 *  sets @p iso_total. PURE. */
int ap_resp_collect_lines(const char *resp, ap_line_t *lines, int max,
                          bool *saw_error, long *iso_total, int *dropped,
                          int rx_ea);

/* ---- the frames view's helpers (autopid_resp_frames.c) ------------------- */

/** Append @p count bytes at @p n of the frames view: what fits @p out_max is
 *  copied, the count goes on behind it (a return above @p out_max is a reply
 *  longer than the buffer). @return the new count. PURE. */
size_t ap_resp_frames_put(uint8_t *out, size_t out_max, size_t n,
                          const uint8_t *src, size_t count);

/** The frames the chip would have printed with headers on for a reply it
 *  gave headers off (normal addressing): `0L` + the bytes for one that
 *  fits a frame, else `1L LL` + six bytes then `2N` + seven per
 *  consecutive frame, the last padded with 0x00 (the ECU's padding is not
 *  in the rows). @return the count, as ap_resp_frames_put. PURE. */
size_t ap_resp_frames_from_payload(const uint8_t *payload, size_t len,
                                   uint8_t *out, size_t out_max);

/** How much of a multi-frame reply of @p id came (headers on): the bytes
 *  its first frame announces (@p owed, 0 = the lines hold no first frame)
 *  and how many of them its frames carry (@p got, never above @p owed: the
 *  last frame's padding is not counted). PURE. */
void ap_resp_owed(const ap_line_t *lines, int n_lines, uint32_t id,
                  size_t *owed, size_t *got);

/** The lines of a reply on a pre-CAN protocol (autopid_resp_precan.c: the
 *  hint of ap_resp_set_proto_hint says it is one) as one payload per ECU,
 *  the lowest address first, laid out as a CAN ECU's answer. @return the
 *  entries written, 0 = not such a reply (no hint, or CAN lines after all):
 *  the caller assembles it the CAN way. Call under the lines lock. PURE.
 *  (ap_resp_ecu_t: autopid_private.h, included ahead of this header.) */
int ap_resp_precan_ecus(const ap_line_t *lines, int n_lines, long iso_total,
                        ap_resp_ecu_t *out, int max_ecus);

#ifdef __cplusplus
}
#endif
