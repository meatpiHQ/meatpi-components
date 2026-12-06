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
 * @file security_log_core.h
 * @brief The security log's pure half: the stored record, the ring of one
 *        class, the rule that folds a repeat into its first record, the
 *        merge of the classes for a reader. No IDF: the host suite runs
 *        it.
 *
 * The file of a class is its records one after the other, oldest first,
 * 96 bytes each, at most SECURITY_LOG_CAPACITY of them. Every record ends
 * in a CRC of its own, so a file that was cut or scribbled on gives up the
 * records that still check out and nothing else.
 *
 *   0  seq      u32 LE
 *   4  time     u32 LE   epoch seconds, 0 = the clock was not set
 *   8  uptime   u32 LE   seconds since the start
 *  12  boot     u16 LE
 *  14  event    u8
 *  15  via      u8
 *  16  count    u16 LE   1 or more
 *  18  span     u16 LE   seconds from the first to the last occurrence
 *  20  who      40 bytes, NUL padded
 *  60  detail   32 bytes, NUL padded
 *  92  reserved 2 bytes, written 0
 *  94  crc      u16 LE   CRC-16/CCITT-FALSE of bytes 0 to 93
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "security_log.h"

#define SL_REC_LEN 96U

/** A repeat within this many seconds of the last occurrence is the same
 *  record (its count goes up). */
#define SL_FOLD_WINDOW_S 600U

/** A file is behind its ring for this long at most (sl_write_within_ms()). */
#define SL_NEW_ACCESS_MS 5000U   /* a new access record, a new data record  */
#define SL_FOLD_MS       60000U  /* an access count that only went up       */
#define SL_DATA_FOLD_MS  600000U /* a data count that only went up          */

/** The ring of one class: the records in RAM, oldest first. */
typedef struct
{
    security_log_entry_t e[SECURITY_LOG_CAPACITY];
    size_t n;
} sl_ring_t;

/** What sl_ring_add() did with an event. */
typedef enum
{
    SL_ADDED = 0, /**< a record of its own (the oldest left when full)      */
    SL_FOLDED,    /**< the last record's count went up                      */
} sl_add_t;

/** The class an event number belongs to. */
security_log_class_t sl_class_of(uint8_t event);

/** One record to its 96 stored bytes. Texts are cut to their fields. */
void sl_encode(const security_log_entry_t *e, uint8_t out[SL_REC_LEN]);

/** 96 stored bytes to a record. False when the CRC does not hold, the
 *  event is 0 or the count is 0. An event number this build does not
 *  know is kept (a newer firmware wrote it). */
bool sl_decode(const uint8_t in[SL_REC_LEN], security_log_entry_t *e);

/** Fill a ring from a file image. Records that do not check out are
 *  skipped and counted in @p bad (nullable); a tail shorter than a record
 *  counts as one. More records than the ring holds: the newest stay.
 *  Returns the records kept. */
size_t sl_ring_load(sl_ring_t *r, const uint8_t *image, size_t len,
                    size_t *bad);

/** The ring as a file image. Returns the bytes written (n * 96), 0 when
 *  @p cap is too small. */
size_t sl_ring_image(const sl_ring_t *r, uint8_t *out, size_t cap);

/**
 * Put an event into a ring. A repeat of the ring's LAST record (the same
 * event, way, peer, detail and start, at most SL_FOLD_WINDOW_S after its
 * last occurrence) is folded into it: the count goes up, the span reaches
 * to now, the sequence number and the first time stay. Anything else is a
 * record of its own with @p seq.
 *
 * A start fact (sl_start_fact()) is folded into the last record whatever
 * the start and the time between: its count is the number of starts that
 * said it, its span stays 0.
 */
sl_add_t sl_ring_add(sl_ring_t *r, const security_log_entry_t *ev,
                     uint32_t seq);

/**
 * Give the records of the start @p boot that were filed before the clock
 * was known (time 0) their time, now that it is: the clock reads @p now at
 * @p uptime_s seconds into the start, and a record's own seconds into the
 * start say how long before that it was filed. A record of another start
 * stays without a time: nothing says when that start was. Returns the
 * records changed.
 */
size_t sl_ring_set_times(sl_ring_t *r, uint16_t boot, uint32_t now,
                         uint32_t uptime_s);

/** An event that states what a start found and is reported at every start
 *  while it holds (developer mode is on), not something that happened. */
bool sl_start_fact(uint8_t event);

/** The next sequence number: one more than the highest in the @p n rings
 *  of @p rings (a NULL array, or n 0, is an empty log). */
uint32_t sl_next_seq(const sl_ring_t *rings, size_t n);

/** The number of this start: one more than the start of the newest record
 *  (the highest sequence number in all rings), 1 for an empty log. The log
 *  counts its own starts, because nothing else on the device counts them
 *  across a power cut. A start in which nothing was filed leaves no record,
 *  and its number is used again; after 65535 it starts over at 1. */
uint16_t sl_next_boot(const sl_ring_t *rings, size_t n);

/** The @p n rings as one list, newest first (by sequence number). Returns
 *  the records written, at most @p max. */
size_t sl_merge(const sl_ring_t *rings, size_t n, security_log_entry_t *out,
                size_t max);

/** How soon the file of an event's class is due once the event is in its
 *  ring, in milliseconds: a change at once; a new record of the access
 *  class and of the data class within 5 s; a count that only went up
 *  within 60 s (access) and within ten minutes (data: a reader that comes
 *  every few seconds for hours is the ordinary case there, and ten writes
 *  in ten minutes are what the firmware's flash watch reports). */
uint32_t sl_write_within_ms(uint8_t event, sl_add_t how);

/** An event's fields from the caller's words: texts cut to their fields
 *  and made printable (a byte below 0x20 or above 0x7E becomes '?'). */
void sl_make(security_log_entry_t *e, uint8_t event, uint8_t via,
             const char *who, const char *detail, uint32_t time,
             uint32_t uptime_s, uint16_t boot);
