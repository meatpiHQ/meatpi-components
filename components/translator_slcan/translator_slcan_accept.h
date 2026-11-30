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
 * @file translator_slcan_accept.h
 * @brief Private: the Lawicel acceptance filter of an slcan client
 *        (2026-11-30). PURE, host-tested.
 *
 * The Lawicel adapters (CAN232, CANUSB) hand `Mxxxxxxxx` and `mxxxxxxxx` to
 * the acceptance code and mask registers of their SJA1000 controller, and
 * `W0` / `W1` choose its dual or single filter mode. This is that filter in
 * software, on the frames one slcan connection is sent: the bus and every
 * other consumer of it are not touched.
 *
 * - The eight hex digits are AC0 AC1 AC2 AC3 (AM0 .. AM3), AC0 first.
 * - A mask bit of 1 means "not compared". Power-on is M00000000
 *   mFFFFFFFF: every frame passes.
 * - `W0`, DUAL filter mode, is the default, as on the adapters. A frame
 *   passes when one of two filters takes it:
 *     11-bit: filter 1 = AC0, AC1 and the low half of AC3: the ID, RTR and
 *             the first data byte (its high half in AC1 bits 3..0, its low
 *             half in AC3 bits 3..0); filter 2 = AC2 and the high half of
 *             AC3: the ID and RTR.
 *     29-bit: filter 1 = AC0, AC1 and filter 2 = AC2, AC3: each the upper
 *             16 bits of the ID (bits 28..13).
 * - `W1`, SINGLE filter mode, is one long filter:
 *     11-bit: AC0, AC1 bits 7..4 = the ID and RTR (AC1 bits 3..0 are not
 *             used), AC2 and AC3 = the first two data bytes.
 *     29-bit: AC0 .. AC3 bits 7..2 = the ID and RTR (AC3 bits 1..0 are
 *             not used).
 *   This is the mode the WiCAN firmware 4.13 to 4.21 set on the CAN
 *   controller (not the PRO firmware, which accepted every frame).
 * - A data byte the frame does not have (an RTR frame, a short one) is not
 *   compared, as in the controller.
 * - The controller does not compare the kind of a frame: a filter written
 *   for an 11-bit ID also takes the 29-bit IDs whose upper bits read the
 *   same.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "can_core.h" /* can_core_frame_t */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint32_t code;   /* AC0 in the top byte: as the digits of `M` read  */
    uint32_t mask;   /* AM0 in the top byte; a 1 bit is not compared    */
    bool     single; /* W1: one long filter; false = W0: two filters    */
} slcan_acc_t;

/** Power-on: M00000000, mFFFFFFFF, W0. Every frame passes. */
void slcan_acc_reset(slcan_acc_t *acc);

/** Does the filter send this frame to the client? */
bool slcan_acc_pass(const slcan_acc_t *acc, const can_core_frame_t *f);

#ifdef __cplusplus
}
#endif
