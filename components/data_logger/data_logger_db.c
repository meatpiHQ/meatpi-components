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
 * @file data_logger_db.c
 * @brief The sqlite storage engine. Called from the writer task ONLY:
 *        the vendored port is compiled SQLITE_THREADSAFE=0
 *        (sqlite3/PROVENANCE.md), so the single-toucher rule is a hard
 *        requirement, not style. Takes a dl_sq_ctx_t since 2026-07-09
 *        (two streams can both pick sqlite = two open .db files).
 *
 * Everything is set ONCE at open, plus forever-prepared INSERTs
 * (BENCHMARKS.md, the 5.6× fix). SQLITE_CORRUPT/NOTADB anywhere sets the
 * ctx's `corrupt` flag so the writer sets the file aside instead of
 * retrying it (that loop dropped every record on the bench).
 *
 * THE PRAGMAS BELOW DO NOT RUN (found 2026-12-03, sqlite3/PROVENANCE.md
 * "What the port does not do"): the port answers every PRAGMA itself, so
 * sqlite takes it as handled. journal_mode, synchronous, quick_check and
 * cell_size_check are sqlite's defaults whatever is asked here, and the
 * port keeps the rollback journal in RAM: a commit is NOT atomic across a
 * power cut (ROBUSTNESS.md case 1). The statements stay as they are, the
 * record of what was meant, until the port is changed.
 *
 * Since 2026-12-03 a file from the card is not trusted (ROBUSTNESS.md "A
 * database file that is not the logger's"): every connection gets the
 * settings sqlite.org names for an untrusted file (dl_sq_harden), and a file
 * is resumed only when its schema is the logger's own, word for word
 * (dl_sq_file_verdict). The only SQL text sqlite compiles here is the
 * firmware's. Both are in data_logger_db_schema.c with the schema's
 * words; the salvage of a set-aside file is data_logger_db_salvage.c.
 *
 * Schema: params(id, source, name UNIQUE) + records(ts, param_id,
 * value REAL) + frames(ts, id, ext, rtr, dlc, data BLOB), ts-indexed,
 * + clock_steps(ts, delta_ms, source) (2026-10-13: the in-band marker).
 * NOTE the measured ~700 rows/s ceiling: sqlite for the CAN stream is
 * a filtered/slow-bus choice, not a busy-bus one (README).
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "sqlite3.h"

#include "data_logger_db_schema.h"
#include "data_logger_private.h"

static const char *TAG = "data_logger";

/* ---- PSRAM allocator for sqlite -------------------------------------------
   Internal RAM is the scarce resource on this firmware (~25 KB free at
   steady state); sqlite's page cache and parser must not compete with
   the WiFi/DMA pools, so all its heap goes to PSRAM. */

static void *sq_mem_malloc(int n)
{
    return heap_caps_malloc((size_t)n,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void sq_mem_free(void *p)
{
    heap_caps_free(p);
}

static void *sq_mem_realloc(void *p, int n)
{
    return heap_caps_realloc(p, (size_t)n,
                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static int sq_mem_size(void *p)
{
    return (p != NULL) ? (int)heap_caps_get_allocated_size(p) : 0;
}

static int sq_mem_roundup(int n)
{
    return (n + 7) & ~7;
}

static int sq_mem_init(void *arg)
{
    (void)arg;
    return SQLITE_OK;
}

static void sq_mem_shutdown(void *arg)
{
    (void)arg;
}

static bool rc_is_corrupt(int rc)
{
    rc &= 0xFF;
    return rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB;
}

esp_err_t dl_exec(sqlite3 *db, const char *sql)
{
    char *errmsg = NULL;

    if (sqlite3_exec(db, sql, NULL, NULL, &errmsg) != SQLITE_OK)
    {
        ESP_LOGE(TAG, "sql '%s': %s", sql,
                 (errmsg != NULL) ? errmsg : "?");
        sqlite3_free(errmsg);
        return ESP_FAIL;
    }

    return ESP_OK;
}

/* dl_exec on the ctx's connection, noting a corrupt file */
static esp_err_t sq_exec(dl_sq_ctx_t *c, const char *sql)
{
    esp_err_t err = dl_exec((sqlite3 *)c->db, sql);

    if (err != ESP_OK && rc_is_corrupt(sqlite3_errcode((sqlite3 *)c->db)))
    {
        c->corrupt = true;
    }

    return err;
}

/* one-row count; false = the statement failed (corrupt flagged when so) */
static bool sq_count(dl_sq_ctx_t *c, const char *sql, uint64_t *out)
{
    sqlite3_stmt *st = NULL;
    bool ok = false;

    if (sqlite3_prepare_v2((sqlite3 *)c->db, sql, -1, &st, NULL) == SQLITE_OK)
    {
        int rc = sqlite3_step(st);

        if (rc == SQLITE_ROW)
        {
            *out = (uint64_t)sqlite3_column_int64(st, 0);
            ok = true;
        }
        else
        {
            ESP_LOGE(TAG, "%s: %s", sql, sqlite3_errmsg((sqlite3 *)c->db));

            if (rc_is_corrupt(rc))
            {
                c->corrupt = true;
            }
        }
    }
    else if (rc_is_corrupt(sqlite3_errcode((sqlite3 *)c->db)))
    {
        c->corrupt = true;
    }

    sqlite3_finalize(st);
    return ok;
}

/* PRAGMA quick_check(1): "ok", or a damage report. No answer at all
 * counts as UNKNOWN, never as corrupt: on 2026-09-07 it set every good
 * file aside. No answer is what every build gives so far, because the
 * port answers the PRAGMA itself (the file's head); with a port that
 * passes it on the check ran and said "ok" in 0.8 s for a 0.5 MB file
 * (bench, 2026-12-03). */
static bool sq_quick_check(sqlite3 *db)
{
    sqlite3_stmt *st = NULL;
    bool ok = true;

    if (sqlite3_prepare_v2(db, "PRAGMA quick_check(1);", -1, &st, NULL) ==
        SQLITE_OK)
    {
        int rc = sqlite3_step(st);

        if (rc == SQLITE_ROW)
        {
            const unsigned char *txt = sqlite3_column_text(st, 0);

            ok = txt != NULL && strcmp((const char *)txt, "ok") == 0;

            if (!ok)
            {
                ESP_LOGE(TAG, "quick_check: %s", txt ? (const char *)txt : "?");
            }
        }
        else if (rc_is_corrupt(rc))
        {
            ESP_LOGE(TAG, "quick_check: %s", sqlite3_errmsg(db));
            ok = false;
        }
        else
        {
            ESP_LOGW(TAG, "quick_check gave no answer (rc %d); trusting the file", rc);
        }
    }
    else
    {
        ESP_LOGW(TAG, "quick_check unavailable; trusting the file");
    }

    sqlite3_finalize(st);
    return ok;
}

static void sq_close(void *ctx)
{
    dl_sq_ctx_t *c = ctx;

    if (c->ins_rec != NULL)
    {
        sqlite3_finalize((sqlite3_stmt *)c->ins_rec);
        c->ins_rec = NULL;
    }

    if (c->ins_frame != NULL)
    {
        sqlite3_finalize((sqlite3_stmt *)c->ins_frame);
        c->ins_frame = NULL;
    }

    if (c->db != NULL)
    {
        sqlite3_close((sqlite3 *)c->db);
        c->db = NULL;
    }
}

static esp_err_t sq_open(void *ctx, const char *path, bool frames)
{
    dl_sq_ctx_t *c = ctx;

    (void)frames; /* both tables are always created (cheap) */

    /* the port defines SQLITE_OMIT_AUTOINIT: without this, the first
     * malloc jumps through an uninitialized xMalloc pointer */
    static bool s_lib_ready;

    if (c->db != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_lib_ready)
    {
        static const sqlite3_mem_methods PSRAM_MEM =
        {
            .xMalloc = sq_mem_malloc,
            .xFree = sq_mem_free,
            .xRealloc = sq_mem_realloc,
            .xSize = sq_mem_size,
            .xRoundup = sq_mem_roundup,
            .xInit = sq_mem_init,
            .xShutdown = sq_mem_shutdown,
        };

        (void)sqlite3_config(SQLITE_CONFIG_MALLOC, &PSRAM_MEM);

        if (sqlite3_initialize() != SQLITE_OK)
        {
            ESP_LOGE(TAG, "sqlite3_initialize failed");
            return ESP_FAIL;
        }

        s_lib_ready = true;
    }

    sqlite3 *db = NULL;
    struct stat sb;
    bool existing = stat(path, &sb) == 0 && sb.st_size > 0;

    c->corrupt = false;

    if (sqlite3_open(path, &db) != SQLITE_OK)
    {
        ESP_LOGE(TAG, "open %s: %s", path,
                 (db != NULL) ? sqlite3_errmsg(db) : "?");

        if (db != NULL && rc_is_corrupt(sqlite3_errcode(db)))
        {
            c->corrupt = true;
        }

        c->db = db;
        sq_close(c);
        return ESP_FAIL;
    }

    c->db = db;
    dl_sq_harden(db);

    /* a file that was on the card is the logger's own or it is not resumed
       (a hot journal from a cut commit is rolled back by this first access) */
    if (existing)
    {
        dl_sq_verdict_t v = dl_sq_file_verdict(db, path);

        if (v != DL_SQ_FILE_OURS)
        {
            c->corrupt = (v == DL_SQ_FILE_STRANGER); /* the writer sets it aside */
            sq_close(c);
            return ESP_FAIL;
        }
    }

    /* a resumed file is checked before it is trusted (bounded: a few
       seconds of card reads) */
    if (existing && (uint64_t)sb.st_size <= DL_QUICKCHECK_MAX)
    {
        int64_t t0 = esp_timer_get_time();

        if (!sq_quick_check(db))
        {
            c->corrupt = true;
            sq_close(c);
            return ESP_FAIL;
        }

        ESP_LOGI(TAG, "%s: quick_check ok (%lld ms)", path,
                 (long long)((esp_timer_get_time() - t0) / 1000));
    }

    if (sq_exec(c, "PRAGMA journal_mode=PERSIST;") != ESP_OK ||
        sq_exec(c, "PRAGMA synchronous=FULL;") != ESP_OK ||
        sq_exec(c, "PRAGMA temp_store=MEMORY;") != ESP_OK ||
        dl_sq_schema(db) != ESP_OK)
    {
        if (rc_is_corrupt(sqlite3_errcode(db)))
        {
            c->corrupt = true;
        }

        sq_close(c);
        return ESP_FAIL;
    }

    sqlite3_stmt *st = NULL;

    if (sqlite3_prepare_v2(db,
                           "INSERT INTO records (ts, param_id, value) "
                           "VALUES (?, ?, ?);", -1, &st, NULL) !=
        SQLITE_OK)
    {
        ESP_LOGE(TAG, "prepare records: %s", sqlite3_errmsg(db));
        sq_close(c);
        return ESP_FAIL;
    }

    c->ins_rec = st;
    st = NULL;

    if (sqlite3_prepare_v2(db,
                           "INSERT INTO frames "
                           "(ts, id, ext, rtr, dlc, data) "
                           "VALUES (?, ?, ?, ?, ?, ?);", -1, &st,
                           NULL) != SQLITE_OK)
    {
        ESP_LOGE(TAG, "prepare frames: %s", sqlite3_errmsg(db));
        sq_close(c);
        return ESP_FAIL;
    }

    c->ins_frame = st;

    /* resuming an existing file: seed the size estimates. These full
       scans double as THE resume check: PRAGMA quick_check does not run
       (the file's head), but walking a btree surfaces SQLITE_CORRUPT on
       a torn one, which sets the ctx's corrupt flag and fails the open
       (the writer sets the file aside). sqlite may count a table by
       its smallest index, so damage to the table itself can pass. */
    c->rows = 0;
    c->frame_rows = 0;

    if (!sq_count(c, "SELECT COUNT(*) FROM records;", &c->rows) ||
        !sq_count(c, "SELECT COUNT(*) FROM frames;", &c->frame_rows))
    {
        ESP_LOGE(TAG, "%s: table scan failed (%s)", path,
                 c->corrupt ? "corrupt" : "error");
        sq_close(c);
        return ESP_FAIL;
    }

    return ESP_OK;
}

static bool sq_is_open(void *ctx)
{
    return ((dl_sq_ctx_t *)ctx)->db != NULL;
}

/* intern source.name into params, returns db id (>0) or -1 */
static int sq_intern(sqlite3 *db, const char *source, const char *name)
{
    sqlite3_stmt *st = NULL;
    int id = -1;

    if (sqlite3_prepare_v2(db,
                           "INSERT OR IGNORE INTO params (source, name) "
                           "VALUES (?, ?);", -1, &st, NULL) == SQLITE_OK)
    {
        sqlite3_bind_text(st, 1, source, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 2, name, -1, SQLITE_STATIC);
        sqlite3_step(st);
    }

    sqlite3_finalize(st);
    st = NULL;

    if (sqlite3_prepare_v2(db,
                           "SELECT id FROM params WHERE source = ? "
                           "AND name = ?;", -1, &st, NULL) == SQLITE_OK)
    {
        sqlite3_bind_text(st, 1, source, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 2, name, -1, SQLITE_STATIC);

        if (sqlite3_step(st) == SQLITE_ROW)
        {
            id = sqlite3_column_int(st, 0);
        }
    }

    sqlite3_finalize(st);

    if (id < 0)
    {
        ESP_LOGE(TAG, "intern %s.%s failed: %s", source, name,
                 sqlite3_errmsg(db));
    }

    return id;
}

static esp_err_t sq_begin(void *ctx)
{
    return sq_exec((dl_sq_ctx_t *)ctx, "BEGIN;");
}

static bool sq_corrupt(void *ctx)
{
    return ((dl_sq_ctx_t *)ctx)->corrupt;
}

static esp_err_t sq_write(void *ctx, const dl_record_t *rec,
                          dl_param_entry_t *p)
{
    dl_sq_ctx_t *c = ctx;

    if (rec->kind == DL_REC_FRAME)
    {
        sqlite3_stmt *st = c->ins_frame;

        if (st == NULL)
        {
            return ESP_ERR_INVALID_STATE;
        }

        sqlite3_reset(st);
        sqlite3_bind_int64(st, 1, rec->ts_ms);
        sqlite3_bind_int64(st, 2, (int64_t)rec->u.f.id);
        sqlite3_bind_int(st, 3, (rec->u.f.flags & DL_FRAME_EXT) ? 1 : 0);
        sqlite3_bind_int(st, 4, (rec->u.f.flags & DL_FRAME_RTR) ? 1 : 0);
        sqlite3_bind_int(st, 5, rec->u.f.dlc);
        sqlite3_bind_blob(st, 6, rec->u.f.data, rec->u.f.dlc,
                          SQLITE_STATIC);

        if (sqlite3_step(st) != SQLITE_DONE)
        {
            ESP_LOGE(TAG, "frame insert: %s",
                     sqlite3_errmsg((sqlite3 *)c->db));

            if (rc_is_corrupt(sqlite3_errcode((sqlite3 *)c->db)))
            {
                c->corrupt = true;
            }

            return ESP_FAIL;
        }

        c->frame_rows++;
        return ESP_OK;
    }

    sqlite3_stmt *st = c->ins_rec;

    if (st == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (p->db_id <= 0)
    {
        p->db_id = sq_intern((sqlite3 *)c->db, p->source, p->name);

        if (p->db_id <= 0)
        {
            if (rc_is_corrupt(sqlite3_errcode((sqlite3 *)c->db)))
            {
                c->corrupt = true;
            }

            return ESP_FAIL;
        }
    }

    sqlite3_reset(st);
    sqlite3_bind_int64(st, 1, rec->ts_ms);
    sqlite3_bind_int(st, 2, p->db_id);
    sqlite3_bind_double(st, 3, rec->u.p.value);

    if (sqlite3_step(st) != SQLITE_DONE)
    {
        ESP_LOGE(TAG, "insert: %s", sqlite3_errmsg((sqlite3 *)c->db));

        if (rc_is_corrupt(sqlite3_errcode((sqlite3 *)c->db)))
        {
            c->corrupt = true;
        }

        return ESP_FAIL;
    }

    c->rows++;
    return ESP_OK;
}

static esp_err_t sq_commit(void *ctx)
{
    return sq_exec((dl_sq_ctx_t *)ctx, "COMMIT;");
}

static uint64_t sq_bytes(void *ctx)
{
    dl_sq_ctx_t *c = ctx;

    return c->rows * DL_BYTES_PER_ROW +
           c->frame_rows * DL_BYTES_PER_FRAME;
}

/* a row in clock_steps, its own transaction (called between batches) */
static esp_err_t sq_mark(void *ctx, const dl_clock_step_t *step)
{
    dl_sq_ctx_t *c = ctx;
    char sql[128];

    if (c->db == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    snprintf(sql, sizeof(sql),
             "INSERT INTO clock_steps (ts, delta_ms, source) "
             "VALUES (%lld, %lld, '%s');",
             (long long)step->wall_ms, (long long)step->delta_ms,
             dl_clock_source_name(step->source));

    if (sq_exec(c, "BEGIN;") != ESP_OK)
    {
        return ESP_FAIL;
    }

    if (sq_exec(c, sql) != ESP_OK)
    {
        (void)sq_exec(c, "ROLLBACK;");
        return ESP_FAIL;
    }

    return sq_exec(c, "COMMIT;");
}

const dl_engine_t dl_engine_sqlite =
{
    .ext = ".db",
    .open = sq_open,
    .close = sq_close,
    .is_open = sq_is_open,
    .corrupt = sq_corrupt,
    .begin = sq_begin,
    .write = sq_write,
    .commit = sq_commit,
    .bytes = sq_bytes,
    .mark = sq_mark,
};
