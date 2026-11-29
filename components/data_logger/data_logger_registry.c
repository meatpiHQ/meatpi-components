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
 * @file data_logger_registry.c
 * @brief PURE rules of the name table (no IO, no RTOS, host-tested): the
 *        table of `source.name` pairs the records point into by slot
 *        number (issue #1107, 2026-11-29).
 *        - the index: a slot is found by the hash of its name, not by a
 *          walk of the table (every sample of every producer looks its
 *          name up, and the table holds DL_MAX_PARAMS names)
 *        - the check of the envelope: one value per name, folded, so a
 *          new name costs its own bytes and not a pass over the table
 *        - the sweep at boot: the names no queued record points at are
 *          freed, so a name lives as long as something still writes it
 *
 * The caller holds the logger's lock; the tables are the caller's
 * (data_logger_envelope.c keeps them in PSRAM).
 */
#include "data_logger_envelope.h"

#include <string.h>

#define REG_MASK (DL_REG_HASH - 1)

_Static_assert((DL_REG_HASH & REG_MASK) == 0,
               "the index's size must be a power of two");
_Static_assert(DL_MAX_PARAMS * 3 <= DL_REG_HASH * 2,
               "the index must stay under two thirds full");
_Static_assert(DL_MAX_PARAMS < DL_REG_NONE,
               "a slot number must fit the index's cell");

bool dl_reg_name_ok(const char *source, const char *name)
{
    return source != NULL && name != NULL &&
           source[0] != '\0' && name[0] != '\0' &&
           strlen(source) < DL_SOURCE_MAX && strlen(name) < DL_NAME_MAX;
}

/* FNV-1a over "source.name" */
static uint32_t reg_hash(const char *source, const char *name)
{
    uint32_t h = 0x811C9DC5u;

    for (const char *p = source; *p != '\0'; p++)
    {
        h = (h ^ (uint8_t)*p) * 0x01000193u;
    }

    h = (h ^ (uint8_t)'.') * 0x01000193u;

    for (const char *p = name; *p != '\0'; p++)
    {
        h = (h ^ (uint8_t)*p) * 0x01000193u;
    }

    return h ^ (h >> 16);
}

static void index_put(dl_reg_index_t *ix, const dl_param_entry_t *p, int slot)
{
    uint32_t at = reg_hash(p->source, p->name) & REG_MASK;

    /* never full: the table has fewer slots than the index has cells */
    while (ix->slot[at] != DL_REG_NONE)
    {
        at = (at + 1) & REG_MASK;
    }

    ix->slot[at] = (uint16_t)slot;
}

void dl_reg_index_build(dl_reg_index_t *ix, const dl_param_entry_t *params)
{
    memset(ix->slot, 0xFF, sizeof(ix->slot));

    for (int i = 0; i < DL_MAX_PARAMS; i++)
    {
        if (params[i].used)
        {
            index_put(ix, &params[i], i);
        }
    }
}

int dl_reg_find(const dl_reg_index_t *ix, const dl_param_entry_t *params,
                const char *source, const char *name)
{
    uint32_t at = reg_hash(source, name) & REG_MASK;

    for (int probes = 0; probes < DL_REG_HASH; probes++)
    {
        uint16_t slot = ix->slot[at];

        if (slot == DL_REG_NONE)
        {
            return -1;
        }

        if (slot < DL_MAX_PARAMS && params[slot].used &&
            strcmp(params[slot].source, source) == 0 &&
            strcmp(params[slot].name, name) == 0)
        {
            return slot;
        }

        at = (at + 1) & REG_MASK;
    }

    return -1;
}

int dl_reg_add(dl_reg_index_t *ix, dl_param_entry_t *params, int *cursor,
               const char *source, const char *name)
{
    /* the slots under the cursor are in use: nothing frees a slot between
       two sweeps, and a sweep starts the cursor over */
    while (*cursor < DL_MAX_PARAMS && params[*cursor].used)
    {
        (*cursor)++;
    }

    if (*cursor >= DL_MAX_PARAMS)
    {
        return -1;
    }

    int slot = (*cursor)++;
    dl_param_entry_t *p = &params[slot];

    memset(p, 0, sizeof(*p)); /* the check runs over the whole fields */
    memcpy(p->source, source, strnlen(source, DL_SOURCE_MAX - 1));
    memcpy(p->name, name, strnlen(name, DL_NAME_MAX - 1));
    p->used = true;
    index_put(ix, p, slot);
    return slot;
}

uint32_t dl_reg_entry_crc(const dl_param_entry_t *p, int slot)
{
    uint32_t h = dl_recover_crc32_update(0, p->source, sizeof(p->source));

    h = dl_recover_crc32_update(h, p->name, sizeof(p->name));

    /* the slot number goes in through a multiplication, not into the CRC:
       a CRC is linear, and the XOR of two of them over (slot, name) is the
       same with the two names in each other's slots (the host test caught
       that) */
    h = (h ^ ((uint32_t)slot + 1u) * 0x9E3779B1u) * 0x85EBCA6Bu;
    return h ^ (h >> 15);
}

uint32_t dl_reg_crc(const dl_param_entry_t *params, uint32_t *used)
{
    uint32_t fold = 0;
    uint32_t n = 0;

    for (int i = 0; i < DL_MAX_PARAMS; i++)
    {
        if (params[i].used)
        {
            fold ^= dl_reg_entry_crc(&params[i], i);
            n++;
        }
    }

    if (used != NULL)
    {
        *used = n;
    }

    return fold;
}

bool dl_reg_entries_sane(const dl_param_entry_t *params)
{
    for (int i = 0; i < DL_MAX_PARAMS; i++)
    {
        const dl_param_entry_t *p = &params[i];

        if (p->used &&
            (strnlen(p->source, DL_SOURCE_MAX) >= DL_SOURCE_MAX ||
             strnlen(p->name, DL_NAME_MAX) >= DL_NAME_MAX ||
             p->source[0] == '\0' || p->name[0] == '\0'))
        {
            return false;
        }
    }

    return true;
}

uint32_t dl_reg_sweep(dl_param_entry_t *params, const dl_record_t *ring,
                      uint32_t cap, uint32_t tail, uint32_t fill)
{
    uint32_t freed = 0;

    /* db_id is the mark: it means nothing between two files, and the
       caller's next open starts every name at 0 anyway */
    for (int i = 0; i < DL_MAX_PARAMS; i++)
    {
        params[i].db_id = 0;
    }

    for (uint32_t i = 0; ring != NULL && cap > 0 && i < fill && i < cap; i++)
    {
        const dl_record_t *rec = &ring[(tail + i) % cap];

        if (rec->kind == DL_REC_PARAM && rec->u.p.param >= 0 &&
            rec->u.p.param < DL_MAX_PARAMS)
        {
            params[rec->u.p.param].db_id = 1;
        }
    }

    for (int i = 0; i < DL_MAX_PARAMS; i++)
    {
        if (params[i].used && params[i].db_id == 0)
        {
            memset(&params[i], 0, sizeof(params[i]));
            freed++;
        }

        params[i].db_id = 0;
    }

    return freed;
}
