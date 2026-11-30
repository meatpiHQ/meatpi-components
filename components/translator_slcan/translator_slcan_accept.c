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
 * @file translator_slcan_accept.c
 * @brief The Lawicel acceptance filter of an slcan client: the SJA1000's
 *        acceptance code and mask registers in software
 *        (translator_slcan_accept.h has the layout). PURE.
 */
#include "translator_slcan_accept.h"

#define ACC_ALL 0xFFFFFFFFu

void slcan_acc_reset(slcan_acc_t *acc)
{
    acc->code = 0;
    acc->mask = ACC_ALL;
    acc->single = false;
}

/** One register against the bits of a frame that lie over it: the bits of
 *  @p used that the mask register @p am does not set have to be equal. */
static bool reg_ok(uint8_t frame_bits, uint8_t ac, uint8_t am, uint8_t used)
{
    return ((frame_bits ^ ac) & (uint8_t)~am & used) == 0;
}

/** Is data byte @p i there to be compared? */
static bool has_data(const can_core_frame_t *f, int i)
{
    return !f->rtr && f->dlc > i;
}

bool slcan_acc_pass(const slcan_acc_t *acc, const can_core_frame_t *f)
{
    if (acc->mask == ACC_ALL)
    {
        return true; /* nothing is compared: the power-on state */
    }

    const uint8_t ac[4] =
    {
        (uint8_t)(acc->code >> 24), (uint8_t)(acc->code >> 16),
        (uint8_t)(acc->code >> 8), (uint8_t)acc->code,
    };
    const uint8_t am[4] =
    {
        (uint8_t)(acc->mask >> 24), (uint8_t)(acc->mask >> 16),
        (uint8_t)(acc->mask >> 8), (uint8_t)acc->mask,
    };
    uint8_t rtr = f->rtr ? 1 : 0;

    if (f->ext)
    {
        /* the 29-bit ID from its top bit down, RTR behind it */
        uint8_t b0 = (uint8_t)(f->id >> 21);
        uint8_t b1 = (uint8_t)(f->id >> 13);
        uint8_t b2 = (uint8_t)(f->id >> 5);
        uint8_t b3 = (uint8_t)(((f->id & 0x1Fu) << 3) | (uint32_t)(rtr << 2));

        if (acc->single)
        {
            return reg_ok(b0, ac[0], am[0], 0xFF) &&
                   reg_ok(b1, ac[1], am[1], 0xFF) &&
                   reg_ok(b2, ac[2], am[2], 0xFF) &&
                   reg_ok(b3, ac[3], am[3], 0xFC);
        }

        return (reg_ok(b0, ac[0], am[0], 0xFF) &&
                reg_ok(b1, ac[1], am[1], 0xFF)) ||
               (reg_ok(b0, ac[2], am[2], 0xFF) &&
                reg_ok(b1, ac[3], am[3], 0xFF));
    }

    /* the 11-bit ID from its top bit down, RTR behind it */
    uint8_t b0 = (uint8_t)(f->id >> 3);
    uint8_t b1 = (uint8_t)(((f->id & 0x7u) << 5) | (uint32_t)(rtr << 4));

    if (acc->single)
    {
        return reg_ok(b0, ac[0], am[0], 0xFF) &&
               reg_ok(b1, ac[1], am[1], 0xF0) &&
               (!has_data(f, 0) || reg_ok(f->data[0], ac[2], am[2], 0xFF)) &&
               (!has_data(f, 1) || reg_ok(f->data[1], ac[3], am[3], 0xFF));
    }

    /* filter 1: the first data byte lies split over AC1 and AC3 */
    bool one = reg_ok(b0, ac[0], am[0], 0xFF) &&
               reg_ok(b1, ac[1], am[1], 0xF0);

    if (one && has_data(f, 0))
    {
        one = reg_ok((uint8_t)(f->data[0] >> 4), ac[1], am[1], 0x0F) &&
              reg_ok((uint8_t)(f->data[0] & 0x0F), ac[3], am[3], 0x0F);
    }

    return one || (reg_ok(b0, ac[2], am[2], 0xFF) &&
                   reg_ok(b1, ac[3], am[3], 0xF0));
}
