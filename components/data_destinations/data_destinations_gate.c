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
 * @file data_destinations_gate.c
 * @brief The two "when to send" rules of a destination (2026-12-14), PURE
 *        and host-tested: `only_car_online` (send only while the car
 *        answers) and `only_on_change` (send only when a value changed
 *        since the last delivery; the `timestamp` is no value).
 *
 * Why they exist: a cyclic delivery sends autopid's snapshot, and the
 * snapshot keeps the last value of every parameter for as long as the
 * device runs. With the engine off and the device awake a row went on
 * sending the same values every period under a new `timestamp` (a field
 * report of 2026-12-14: a van whose battery stays charged, so neither the
 * sleep nor autopid's voltage pause ever begins). Both rules are off by
 * default: a row without them sends as it always did.
 *
 * The rules decide a lap that is DUE and whose link is up; a lap they hold
 * back is a skipped lap with its own counter, never a failure and never a
 * backoff. A Test is never held back (the caller does not ask).
 */
#include <stddef.h>
#include <stdint.h>

#include "data_destinations_private.h"

#define DD_FNV_OFFSET 0xcbf29ce484222325ULL
#define DD_FNV_PRIME  0x100000001b3ULL

uint64_t dd_data_print(const char *snapshot_json)
{
    uint64_t h = DD_FNV_OFFSET;

    for (const char *p = snapshot_json; p != NULL && *p != '\0'; p++)
    {
        h ^= (uint8_t)*p;
        h *= DD_FNV_PRIME;
    }

    return h;
}

dd_gate_t dd_gate(const dd_dest_t *d, const dd_state_t *st, bool car_online,
                  uint64_t print)
{
    if (d == NULL || st == NULL)
    {
        return DD_GATE_SEND;
    }

    if (d->only_car_online && !car_online)
    {
        return DD_GATE_CAR_SILENT;
    }

    if (d->only_on_change && st->have_print && st->sent_print == print)
    {
        return DD_GATE_UNCHANGED;
    }

    return DD_GATE_SEND;
}

void dd_sched_skip_gate(dd_state_t *st, dd_gate_t gate, uint32_t period_s,
                        int64_t now_us)
{
    if (st == NULL || gate == DD_GATE_SEND)
    {
        return;
    }

    if (gate == DD_GATE_CAR_SILENT)
    {
        st->skipped_car++;
    }
    else
    {
        st->skipped_same++;
    }

    st->next_due_us = now_us + (int64_t)period_s * 1000000;
}
