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
 * @file data_logger_envelope.h
 * @brief What the logger keeps across a warm reset, the name table and the
 *        two record rings (data_logger_envelope.c), and the name table's
 *        pure rules (data_logger_registry.c). Private to the component;
 *        split from data_logger_private.h with issue #1107 (2026-11-29).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "data_logger_private.h"

/* ---- the envelope (data_logger_envelope.c): the name table and the two
 *      rings, what the logger keeps across a warm reset -------------------- */

/* the lock, then the envelope of the last run: adopted when it holds, started
 * clean otherwise. Returns the records carried over; `lost` the carried
 * records that did not pass their check, `names_freed` the names of the last
 * run that no carried record points at (their slots are free again) */
uint32_t          dl_core_init(uint32_t *lost, uint32_t *names_freed);
/* a restart is about to drop the cache: the envelope goes to the PSRAM chip */
void              dl_core_commit(void);
/* the frame ring's live length (the `ring_len` setting, at boot) */
void              dl_core_frame_ring_len(uint32_t want);
/* `source`.`name` looked up, or given a free slot. ESP_ERR_INVALID_ARG for a
 * name the log cannot hold, ESP_ERR_NO_MEM when the table is full: both are
 * counted, and the first of each is said once (the full table latches the
 * fault `logger_names_full` too) */
esp_err_t         dl_core_register(const char *source, const char *name,
                                   dl_param_t *out);
/* one record into the ring of stream `st` (drop-oldest, counted) */
esp_err_t         dl_core_push(int st, const dl_record_t *rec);
uint32_t          dl_core_dropped(int st);
/* what the last run's full ring dropped, when its envelope came back whole
 * (a warm reset: the wake from a sleep, a restart); 0 after a power cut */
uint32_t          dl_core_dropped_last(int st);
/* of the dropped, those the file has no marker for yet: they lie in front of
 * the next record a pop gives. The writer puts one row there
 * (dl_recover_gap_marker) and says so once the row is on the card */
uint32_t          dl_core_gap(int st);
void              dl_core_gap_marked(int st, uint32_t rows);
void              dl_core_names(uint32_t *used, uint32_t *refused);
/* as the writer sees them */
bool              dl_core_pop(int st, dl_record_t *rec);
uint32_t          dl_core_fill(int st);
dl_param_entry_t *dl_core_param(int idx);
/* a slot of the name table holds a name (false for a number outside the table) */
bool              dl_core_param_used(int idx);
void              dl_core_forget_db_ids(void);  /* after every open of the params file */
void              dl_core_commit_indices(void); /* after a batch reached the card */

/* ---- the name table's rules (data_logger_registry.c: PURE, host-tested) --- */

/* where a name's slot is found without a walk of the table: slot numbers by
 * the hash of "source.name", open addressing; rebuilt from the table at boot */
typedef struct
{
    uint16_t slot[DL_REG_HASH];
} dl_reg_index_t;

/* both parts there, neither empty, each short enough for its field */
bool     dl_reg_name_ok(const char *source, const char *name);
void     dl_reg_index_build(dl_reg_index_t *ix, const dl_param_entry_t *params);
/* the slot of `source`.`name`, -1 when the table does not hold it */
int      dl_reg_find(const dl_reg_index_t *ix, const dl_param_entry_t *params,
                     const char *source, const char *name);
/* a free slot for a name the table does not hold yet (the caller looked):
 * the first one from `*cursor` on, which moves behind it. -1 = full */
int      dl_reg_add(dl_reg_index_t *ix, dl_param_entry_t *params, int *cursor,
                    const char *source, const char *name);
/* the envelope's check of the table: one value per name in use (its slot
 * number, its source, its name), folded with XOR, so a new name is one
 * value more and not a pass over DL_MAX_PARAMS entries */
uint32_t dl_reg_entry_crc(const dl_param_entry_t *p, int slot);
uint32_t dl_reg_crc(const dl_param_entry_t *params, uint32_t *used);
/* every name in use is a terminated, non-empty pair (a table read back from
 * PSRAM after a reset is judged with this before anything walks its strings) */
bool     dl_reg_entries_sane(const dl_param_entry_t *params);
/* the sweep at boot: a name stays when a queued record points at its slot
 * (`fill` records from `tail` on in a ring of `cap`), every other slot is
 * freed. Returns the slots freed; the caller builds the index and the check
 * anew and starts its cursor over */
uint32_t dl_reg_sweep(dl_param_entry_t *params, const dl_record_t *ring,
                      uint32_t cap, uint32_t tail, uint32_t fill);
