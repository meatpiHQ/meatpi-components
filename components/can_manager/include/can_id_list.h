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
 * @file can_id_list.h
 * @brief A list of CAN IDs written as text: what one consumer of the bus
 *        wants to see (2026-11-30, a connection row's `can_ids`). PURE: no
 *        FreeRTOS, no I/O, host-tested.
 *
 * The text is what a user types on the Connections page:
 *
 *     0C0, 1F9, 280, 7E8-7EF, 18DAF110
 *
 * - Entries are separated by commas, spaces or both.
 * - An entry is one ID or a range `first-last` (both ends included).
 * - Every number is hex, with or without `0x` in front, 1 to 8 digits.
 * - An ID up to 7FF is an 11-bit ID. An ID above 7FF, or one written with
 *   all eight digits (`000007E8`), is a 29-bit ID: the eight digit form is
 *   how an slcan `T` line writes it, and the only way to name a 29-bit ID
 *   below 800.
 * - The two ends of a range are the same kind, the first not above the last.
 * - An empty text (or one of separators only) is no list: everything passes.
 *
 * A frame passes a list when its ID lies in one of the entries of its own
 * kind: the 11-bit ID 280 does not pass the 29-bit entry 00000280.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAN_ID_LIST_MAX      32  /* entries: one ID or one range each       */
#define CAN_ID_LIST_TEXT_MAX 600 /* characters of the text, without the NUL */

/** One entry: the IDs @p lo to @p hi of one kind (a single ID: lo == hi). */
typedef struct
{
    uint32_t lo;
    uint32_t hi;
    bool     ext; /* 29-bit */
} can_id_span_t;

typedef struct
{
    uint8_t       count; /* 0 = no list: every frame passes */
    can_id_span_t span[CAN_ID_LIST_MAX];
} can_id_list_t;

/**
 * Read @p text into @p out.
 *
 * @param text    The list as typed; NULL reads as empty.
 * @param out     The list; may be NULL to check a text only. Left empty
 *                (count 0) when the text is refused.
 * @param err     A sentence for the user when the text is refused; may be
 *                NULL.
 * @param err_len Size of @p err.
 * @return true when the text is a list (an empty one included).
 */
bool can_id_list_parse(const char *text, can_id_list_t *out, char *err,
                       size_t err_len);

/** Does a frame with this ID pass? An empty list passes everything. */
bool can_id_list_match(const can_id_list_t *list, uint32_t id, bool ext);

#ifdef __cplusplus
}
#endif
