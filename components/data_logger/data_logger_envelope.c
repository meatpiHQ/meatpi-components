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
 * @file data_logger_envelope.c
 * @brief What the logger keeps across a warm reset: the name table and the
 *        two record rings, one PSRAM .noinit object behind a magic, a
 *        version and a check (ROBUSTNESS.md case 6). Producers push under
 *        the lock, the writer pops. Moved out of data_logger.c on
 *        2026-11-29 (issue #1107: that file was over the standard's size
 *        and the name table grew its index, its sweep and its counters);
 *        the table's pure rules are in data_logger_registry.c.
 */
#include "data_logger_envelope.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "data_logger";

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;   /* internal: FreeRTOS object */

/* record rings (PSRAM), producers push under s_lock, writer pops.
 * Params and frames are SEPARATE rings so a busy CAN bus can never
 * evict param records; the frame ring's live length comes from the
 * ring_len setting (static at the cap: caps not rationing). */
#define DL_PS_CACHE_LINE 32 /* a data cache line of the S3 as configured
                               (32 bytes): a record and a ring's indices
                               are aligned to it, so neither spans two
                               lines (see the envelope's notes below) */

typedef struct
{
    dl_record_t *buf;
    uint32_t     cap;
    uint32_t     head;
    uint32_t     tail;
    uint32_t     fill;
    uint32_t     dropped;
    uint32_t     seq;     /* pushes so far: the next record's number, the
                             one its check is made with */
    uint32_t     gap;     /* of the dropped: those the file has no marker
                             for yet, all in front of the next record to be
                             written (issue #1128) */
} __attribute__((aligned(DL_PS_CACHE_LINE))) dl_ring_t;

/* ---- PSRAM .noinit envelope (2026-09-07, ROBUSTNESS.md case 6) ------------
   The name table and both rings survive warm resets: after a panic, a
   watchdog or a restart that skipped the clean stop, the next boot
   validates this envelope (magic/version/caps, the check of the name
   table, index + per-record sanity: data_logger_recover.c) and writes
   the records that were still queued BEFORE anything new. Power cuts and
   EN-pin resets leave random or bit-rotten PSRAM; the envelope catches
   that and starts clean. Same pattern as restart_tracker / log_manager's
   ring, including the 64-byte MSPI tuning guard that must lead the object.
   Version 2 since 2026-10-13 (the record grew its monotonic stamp).

   Version 3 since 2026-11-22. PSRAM sits behind the CPU's data cache and
   a reset drops the lines that were not written to the chip yet (the S3's
   esp_restart() writes nothing back). The records lay across two cache
   lines each, split between "stamp and value" and "which parameter": the
   newest record of a restart came back with its stamp and value and the
   parameter number of the record that slot held a ring length before
   (hadrive run 3: `autopid.EngineRPM` = 95, the oil temperature; 2 of 24
   restarts on the bench). Since then: a record and a ring's indices are
   each one cache line (the alignment below), every record carries a check
   over its fields and its push number (dl_recover_record_check), the
   shutdown hook writes the envelope to the chip (dl_core_commit), and the
   adoption keeps a record only when its check holds.

   Version 4 since 2026-11-29 (issue #1107). The name table had 256 slots,
   a full table refused a name without a word, and a slot stayed taken
   until a power cut: a name is only ever added, and the table is part of
   what a restart keeps. Now it has DL_MAX_PARAMS slots and its size is in
   the header, a name is found through an index (s_index, built at boot),
   the table's check is a fold of one value per name, a new name and the
   header go to the chip at once, and the adoption frees every name no
   carried record points at (dl_reg_sweep): after any restart the table
   holds what is still written, nothing else.

   The lock and the write-backs, since 2026-12-03. A cache line must not be
   used by the other CPU while it is written to the chip (ESP32-S3 erratum
   CACHE-126, "Cache Hit Error During Cache Write-Backs": the access counts
   as a miss, the line is loaded a second time, and from then on a read can
   take the wrong copy and a write can be lost). The IDF keeps the other CPU
   off the line only for the partial lines at the two ends of a range that
   is not aligned (Cache_WriteBack_Addr in esp_rom); a whole line it writes
   back while the other CPU runs on. dl_core_commit_indices() wrote the two
   rings' index lines back that way, after every batch, without the lock,
   while a producer on the other core pushed: a ring's indices then read as
   something else (a length of 0, a buffer at NULL, a slot far outside the
   ring) and the unit crashed, in about half of the boots that logged a
   burst of CAN frames (6.0.0-beta.15 to beta.17; ROBUSTNESS.md "A cache
   line written back while the other core uses it"). The rule since then:
   whoever reads or writes a line that is written back while the logger
   runs holds s_lock, and so does the write-back. That is the two index
   lines (push, pop, fill, dropped, the live length), the header's line
   (the names' count) and a name's own lines (whether it is in use, the
   writer's sweep of the file ids). A name's neighbours share only the
   partial lines at its ends, which the IDF covers. The writer reads and
   writes a name's lines without the lock when it writes one of the name's
   records (the engine's write): a name's own lines go to the chip once,
   when the name is added, and no record of it exists before that call
   returned. The write-back at a restart (dl_core_commit) waits 200 ms for
   the lock and then runs without it, as before: the reset that follows
   drops the cache, and what reached the chip has its checks.

   What a full ring dropped, since 2026-12-10 (issue #1128). A ring that is
   full drops its oldest record, which happens while the writer cannot write
   (no card, the logger paused; until that day also the unit asleep, when
   producers went on behind the stopped writer: the intake is closed for a
   sleep now, data_logger.c). The count was the boot's own and the adoption
   set it to 0: after a restart nothing told of the loss. Now the
   adoption hands the last run's count on (dl_core_dropped_last), and the
   ring counts the dropped a second time in `gap`: those the file has no
   marker for yet. They all lie between the last record the writer took and
   the next one, so the writer puts one row there that says how many
   (dl_core_gap, dl_core_gap_marked). `gap` sits in what was the index
   line's padding, which every earlier envelope of version 4 holds as 0
   (ps_reset clears the whole object): the version stays. */
#define DL_PS_MAGIC   0x53504C44u /* "DLPS" */

typedef struct
{
    uint8_t          guard[64];
    uint32_t         magic;
    uint32_t         version;
    uint32_t         param_cap;
    uint32_t         frame_cap;
    uint32_t         reg_cap;          /* the name table's slots           */
    uint32_t         reg_used;         /* names in use                     */
    uint32_t         reg_crc;          /* the fold of the names in use     */
    dl_ring_t        param_ring;       /* the two rings' indices sit    */
    dl_ring_t        frame_ring;       /* side by side: one write-back  */
    dl_param_entry_t params[DL_MAX_PARAMS];
    dl_record_t      param_slots[DL_RING_LEN]
                         __attribute__((aligned(DL_PS_CACHE_LINE)));
    dl_record_t      frame_slots[DL_CAN_RING_MAX]
                         __attribute__((aligned(DL_PS_CACHE_LINE)));
} dl_psram_t;

_Static_assert(sizeof(dl_ring_t) == DL_PS_CACHE_LINE,
               "a ring's indices must stay one cache line");
_Static_assert(sizeof(dl_record_t) == DL_PS_CACHE_LINE,
               "a record must stay one cache line");

static dl_psram_t s_ps EXT_RAM_NOINIT_ATTR;
#define s_params     (s_ps.params)
#define s_param_ring (s_ps.param_ring)
#define s_frame_ring (s_ps.frame_ring)

/* the name table's index and its counters: rebuilt at every boot, so they
 * are outside the envelope */
static dl_reg_index_t s_index EXT_RAM_BSS_ATTR;
static int      s_reg_cursor;    /* where the search for a free slot starts */
static uint32_t s_reg_refused;   /* names the table did not take, this boot */
static bool     s_full_said;     /* the full table: said and latched once   */
static bool     s_bad_said;      /* a name the log cannot hold: said once   */
static uint32_t s_dropped_last[DL_ST_COUNT]; /* what the last run's full rings
                                    dropped, as its envelope came back      */

#define PS_C2M (ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED)

/* the lock for a reader or a writer of a line that is written back while the
 * logger runs (the notes above). Before dl_core_init() there is no lock and
 * nobody to keep out */
static void ps_lock(void)
{
    if (s_lock != NULL)
    {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void ps_unlock(void)
{
    if (s_lock != NULL)
    {
        xSemaphoreGive(s_lock);
    }
}

/* the header and the name table to the PSRAM chip (the rings' slots have
 * their own write-backs) */
static void ps_commit_head(void)
{
    (void)esp_cache_msync(&s_ps, offsetof(dl_psram_t, param_slots), PS_C2M);
}

static void ps_reset(void)
{
    memset(&s_ps.magic, 0, sizeof(s_ps) - offsetof(dl_psram_t, magic));
    s_ps.magic = DL_PS_MAGIC;
    s_ps.version = DL_PS_VERSION;
    s_ps.param_cap = DL_RING_LEN;
    s_ps.frame_cap = DL_CAN_RING_MAX;
    s_ps.reg_cap = DL_MAX_PARAMS;
    s_ps.param_ring.buf = s_ps.param_slots;
    s_ps.param_ring.cap = DL_RING_LEN;
    s_ps.frame_ring.buf = s_ps.frame_slots;
    s_ps.frame_ring.cap = 2048; /* live length set by dl_core_apply */
}

/* The records a ring carried over a reset: each is kept only when its
 * check holds for its place (dl_recover_ring_keep), the rest is dropped
 * and counted. The kept ones were stamped against the previous boot's
 * monotonic clock: they are marked absolute, their wall stamps stay as
 * they are whatever this boot's clock does (the writer never re-bases
 * them). Returns how many were dropped. */
static uint32_t ring_adopt(dl_ring_t *r, int kind)
{
    uint32_t kept = dl_recover_ring_keep(
        r->buf, r->cap, r->tail, r->fill, r->seq, kind,
        (kind == DL_REC_PARAM) ? s_ps.params : NULL);
    uint32_t lost = r->fill - kept;

    r->fill = kept;
    r->head = (r->tail + kept) % r->cap;
    r->dropped = 0;
    return lost;
}

/* Write what the cache still holds of a ring's queued part to the PSRAM
 * chip. A reset drops the cache; this is what the next boot adopts. */
static void ring_commit(const dl_ring_t *r)
{
    uint32_t first = (r->fill <= r->cap - r->tail) ? r->fill
                                                   : r->cap - r->tail;

    if (first > 0)
    {
        (void)esp_cache_msync(&r->buf[r->tail], first * sizeof(dl_record_t),
                              PS_C2M);
    }

    if (r->fill > first)
    {
        (void)esp_cache_msync(r->buf, (r->fill - first) * sizeof(dl_record_t),
                              PS_C2M);
    }
}

void dl_core_commit(void)
{
    /* a restart never waits for a producer: without the lock the indices
       may move meanwhile, and the record that moved them has its check */
    bool locked = xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) == pdTRUE;

    ring_commit(&s_ps.param_ring);
    ring_commit(&s_ps.frame_ring);
    ps_commit_head();

    if (locked)
    {
        xSemaphoreGive(s_lock);
    }
}

/* the envelope of the last run, judged; false = start clean */
static bool ps_holds(void)
{
    uint32_t used = 0;

    return s_ps.magic == DL_PS_MAGIC && s_ps.version == DL_PS_VERSION &&
           s_ps.param_cap == DL_RING_LEN &&
           s_ps.frame_cap == DL_CAN_RING_MAX &&
           s_ps.reg_cap == DL_MAX_PARAMS &&
           dl_reg_entries_sane(s_ps.params) &&
           s_ps.reg_crc == dl_reg_crc(s_ps.params, &used) &&
           s_ps.reg_used == used &&
           dl_recover_ring_sane(s_ps.param_ring.cap, DL_RING_LEN,
                                s_ps.param_ring.head, s_ps.param_ring.tail,
                                &s_ps.param_ring.fill) &&
           dl_recover_ring_sane(s_ps.frame_ring.cap, DL_CAN_RING_MAX,
                                s_ps.frame_ring.head, s_ps.frame_ring.tail,
                                &s_ps.frame_ring.fill);
}

uint32_t dl_core_init(uint32_t *lost, uint32_t *names_freed)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    *lost = 0;
    *names_freed = 0;
    s_reg_cursor = 0;
    memset(s_dropped_last, 0, sizeof(s_dropped_last));

    if (!ps_holds())
    {
        ps_reset();
        dl_reg_index_build(&s_index, s_ps.params);
        ps_commit_head();
        return 0;
    }

    s_ps.param_ring.buf = s_ps.param_slots;
    s_ps.frame_ring.buf = s_ps.frame_slots;
    s_dropped_last[DL_ST_PARAM] = s_ps.param_ring.dropped;
    s_dropped_last[DL_ST_CAN] = s_ps.frame_ring.dropped;
    *lost = ring_adopt(&s_ps.param_ring, DL_REC_PARAM) +
            ring_adopt(&s_ps.frame_ring, DL_REC_FRAME);

    /* the names of the last run stay only as far as a carried record still
       points at them: every producer gives its name again with its next
       value, and a name nobody writes any more must not hold a slot until
       a power cut (issue #1107). The sweep also clears db_id (a name is
       interned per open file). */
    *names_freed = dl_reg_sweep(s_ps.params, s_ps.param_slots,
                                s_ps.param_ring.cap, s_ps.param_ring.tail,
                                s_ps.param_ring.fill);
    s_ps.reg_crc = dl_reg_crc(s_ps.params, &s_ps.reg_used);
    dl_reg_index_build(&s_index, s_ps.params);

    if (*names_freed > 0)
    {
        /* the table and its check reach the chip together: a reset in
           between would find a table its check does not fit */
        ps_commit_head();
    }

    return s_ps.param_ring.fill + s_ps.frame_ring.fill;
}

/* ---- rings ------------------------------------------------------------------ */

static dl_ring_t *ring_of(int st)
{
    return (st == DL_ST_CAN) ? &s_frame_ring : &s_param_ring;
}

esp_err_t dl_core_push(int st, const dl_record_t *rec)
{
    dl_ring_t *r = ring_of(st);

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (r->fill == r->cap)
    {
        r->tail = (r->tail + 1) % r->cap; /* drop-oldest */
        r->fill--;
        r->dropped++;
        r->gap++;

        if ((r->dropped % 256) == 1)
        {
            ESP_LOGW(TAG, "%s ring full (%lu drops)",
                     (r == &s_frame_ring) ? "frame" : "param",
                     (unsigned long)r->dropped);
        }
    }

    dl_record_t *slot = &r->buf[r->head];

    *slot = *rec;
    slot->check = dl_recover_record_check(slot, r->seq);
    r->seq++;
    r->head = (r->head + 1) % r->cap;
    r->fill++;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

bool dl_core_pop(int st, dl_record_t *rec)
{
    dl_ring_t *r = ring_of(st);
    bool got = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (r->fill > 0)
    {
        *rec = r->buf[r->tail];
        r->tail = (r->tail + 1) % r->cap;
        r->fill--;
        got = true;
    }

    xSemaphoreGive(s_lock);
    return got;
}

/* a ring's counters are read under the lock like everything else in its
 * index line (the envelope's notes: the lock and the write-backs) */
uint32_t dl_core_fill(int st)
{
    const dl_ring_t *r = ring_of(st);

    ps_lock();

    uint32_t fill = r->fill;

    ps_unlock();
    return fill;
}

uint32_t dl_core_dropped(int st)
{
    const dl_ring_t *r = ring_of(st);

    ps_lock();

    uint32_t dropped = r->dropped;

    ps_unlock();
    return dropped;
}

uint32_t dl_core_dropped_last(int st)
{
    return (st == DL_ST_CAN) ? s_dropped_last[DL_ST_CAN]
                             : s_dropped_last[DL_ST_PARAM];
}

/* the dropped records the file has no marker for: they lie in front of the
 * next record a pop gives (the ring drops its oldest) */
uint32_t dl_core_gap(int st)
{
    const dl_ring_t *r = ring_of(st);

    ps_lock();

    uint32_t gap = r->gap;

    ps_unlock();
    return gap;
}

/* the marker for `rows` of them is on the card. What was dropped since the
 * writer asked stays counted, for the next marker */
void dl_core_gap_marked(int st, uint32_t rows)
{
    dl_ring_t *r = ring_of(st);

    ps_lock();
    r->gap -= (rows < r->gap) ? rows : r->gap;
    ps_unlock();
}

/* After a batch reached the card: the rings' indices go to the PSRAM chip,
 * so that a reset finds the read position behind that batch. Until then the
 * chip may hold the position from before it, and the next boot would adopt
 * the batch's records again (they pass their checks: they ARE the records
 * of those places) and write them a second time. Two cache lines, once a
 * batch. A reset between the card's commit and this leaves that one batch
 * twice in the file; a reset before the commit leaves it queued, as it
 * should be.
 *
 * Under the lock since 2026-12-03: a producer on the other core must not
 * touch an index line while it goes to the chip (the envelope's notes: the
 * lock and the write-backs). The write-back itself runs with this core's
 * interrupts off (esp_cache_msync), a few microseconds. */
void dl_core_commit_indices(void)
{
    ps_lock();
    (void)esp_cache_msync(&s_ps.param_ring, 2 * sizeof(dl_ring_t), PS_C2M);
    ps_unlock();
}

void dl_core_frame_ring_len(uint32_t want)
{
    if (want > DL_CAN_RING_MAX)
    {
        want = DL_CAN_RING_MAX;
    }

    ps_lock();

    if (s_frame_ring.cap != want)
    {
        /* a different live length re-bases the modular indices: anything
           carried over a warm reset in this ring is void (a settings
           change always came with a clean restart anyway) */
        s_frame_ring.cap = want;
        s_frame_ring.head = 0;
        s_frame_ring.tail = 0;
        s_frame_ring.fill = 0;
        s_frame_ring.gap = 0;
    }

    ps_unlock();
}

/* ---- the name table ------------------------------------------------------------ */

dl_param_entry_t *dl_core_param(int idx)
{
    return (idx >= 0 && idx < DL_MAX_PARAMS) ? &s_params[idx] : NULL;
}

/* a producer's question before it queues a value. Under the lock: the
 * name's line may be on its way to the chip (a name added next to it, or
 * this one, by a task on the other core) */
bool dl_core_param_used(int idx)
{
    bool used = false;

    if (idx >= 0 && idx < DL_MAX_PARAMS)
    {
        ps_lock();
        used = s_params[idx].used;
        ps_unlock();
    }

    return used;
}

/* under the lock: the sweep writes into every name's lines, also into those
 * of a name that is being added on the other core and written to the chip
 * at that moment. In steps: the table is four times the data cache, and a
 * producer waits for one step, not for all of it */
#define DL_FORGET_STEP 64

void dl_core_forget_db_ids(void)
{
    for (int first = 0; first < DL_MAX_PARAMS; first += DL_FORGET_STEP)
    {
        ps_lock();

        for (int i = first; i < first + DL_FORGET_STEP && i < DL_MAX_PARAMS;
             i++)
        {
            s_params[i].db_id = 0;
        }

        ps_unlock();
    }
}

void dl_core_names(uint32_t *used, uint32_t *refused)
{
    ps_lock();
    *used = s_ps.reg_used;   /* the header's line: a new name writes it back */
    *refused = s_reg_refused;
    ps_unlock();
}

/* A name the table did not take. The producers' sinks cannot answer their
 * caller, so until 2026-11-29 nothing at all told of it (issue #1107: 118
 * of 351 parameters were missing from the log, `dropped` 0, no line). Now
 * every refusal is counted, the first of each kind is said, and a full
 * table latches a fault: values are lost until a restart. Called without
 * the lock: the fault is raised from a task of its own. */
static void refusal_say(const char *source, const char *name, bool full)
{
    char who[DL_SOURCE_MAX + DL_NAME_MAX];

    snprintf(who, sizeof(who), "%.*s.%.*s", DL_SOURCE_MAX - 1, source,
             DL_NAME_MAX - 1, name);

    if (!full)
    {
        ESP_LOGW(TAG, "%s...: not logged, a name takes %d characters at most "
                 "(counted in names.refused)", who, DL_NAME_MAX - 1);
        return;
    }

    ESP_LOGW(TAG, "the name table is full (%d names): %s is not logged, nor "
             "is any other new name, until a restart frees the names that "
             "are no longer written (counted in names.refused)",
             DL_MAX_PARAMS, who);

    if (!dl_store_fault("logger_names_full", who))
    {
        ESP_LOGW(TAG, "no internal RAM to latch logger_names_full");
    }
}

esp_err_t dl_core_register(const char *source, const char *name,
                           dl_param_t *out)
{
    if (source == NULL || name == NULL || out == NULL)
    {
        return ESP_ERR_INVALID_ARG; /* a caller's mistake, not a name */
    }

    bool ok = dl_reg_name_ok(source, name);
    bool say = false;
    int slot = -1;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (ok)
    {
        slot = dl_reg_find(&s_index, s_params, source, name);

        if (slot < 0)
        {
            slot = dl_reg_add(&s_index, s_params, &s_reg_cursor, source,
                              name);

            if (slot >= 0)
            {
                /* the name, then the header with its check: the envelope
                   on the chip fits a reset at any moment after this */
                s_ps.reg_used++;
                s_ps.reg_crc ^= dl_reg_entry_crc(&s_params[slot], slot);
                (void)esp_cache_msync(&s_params[slot], sizeof(s_params[slot]),
                                      PS_C2M);
                (void)esp_cache_msync(&s_ps.magic,
                                      offsetof(dl_psram_t, param_ring) -
                                          offsetof(dl_psram_t, magic),
                                      PS_C2M);
            }
        }
    }

    if (slot < 0)
    {
        bool *said = ok ? &s_full_said : &s_bad_said;

        s_reg_refused++;
        say = !*said;
        *said = true;
    }

    xSemaphoreGive(s_lock);

    if (slot < 0)
    {
        if (say)
        {
            refusal_say(source, name, ok);
        }

        return ok ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG;
    }

    *out = (dl_param_t)slot;
    return ESP_OK;
}
