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
 * @file autopid_dtc_db.c
 * @brief DTC-database store (TASK_dtc_db.md §3): uploads are normalized by
 *        the pure importer and stored as /data/autopid/dtc_db/<name>.db
 *        (flash) or /sd/autopid/dtc_db/<name>.db (the card). Since
 *        2026-12-03 NOTHING of a database stays in RAM: a lookup, a search
 *        or a listing reads the stored files where it needs them
 *        (autopid_dtc_db_files.c). An upload is written in chunks through
 *        the file system's atomic stream, so its peak RAM is the raw file,
 *        the parse scratch and the index, with no output copy.
 *
 * The file system takes care of the task stack: filesystem_write_chunk()
 * runs a /data chunk on the flash worker when the caller's stack is in
 * PSRAM (the HTTP server task), and the reads go through flash jobs.
 *
 * Since 2026-12-11: one store at a time (the count of the places and the
 * write are one step), a copy in the other place that could not be removed
 * is an error the caller hears of, and the descriptions looked up for a
 * set of codes are kept until a store, a delete or AP_DTC_DESC_CACHE_MS
 * ends them (the page polls the report every few seconds, and each poll
 * read the files again: 58 flash jobs for ten polls on the bench).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "cJSON.h"
#include "filesystem.h"

#include "autopid.h"
#include "autopid_private.h"

#define WRITE_CHUNK 4096

/** The descriptions of the last set of codes asked for. */
typedef struct
{
    bool        valid;
    uint32_t    gen;            /* s_gen when they were read            */
    int64_t     at_ms;          /* ... and the time                     */
    int         n;
    char        codes[AP_DTC_DBF_QUERY_MAX][AP_DTC_CODE_LEN];
    const char *list[AP_DTC_DBF_QUERY_MAX];
    bool        found[AP_DTC_DBF_QUERY_MAX];
    char        desc[AP_DTC_DBF_QUERY_MAX][AP_DTC_DESC_MAX + 1];
} desc_cache_t;

static SemaphoreHandle_t s_store_lock;      /* one store at a time      */
static StaticSemaphore_t s_store_lock_buf;  /* internal: FreeRTOS object */
static SemaphoreHandle_t s_cache_lock;      /* around s_cache           */
static StaticSemaphore_t s_cache_lock_buf;  /* internal: FreeRTOS object */
static desc_cache_t s_cache EXT_RAM_BSS_ATTR;
/* the codes of the report, copied here before they are asked for (under
   s_cache_lock too): no heap block a poll */
static ap_dtc_code_t s_ask[AP_DTC_DBF_QUERY_MAX] EXT_RAM_BSS_ATTR;
static uint32_t s_gen EXT_RAM_BSS_ATTR;     /* counts stores and deletes */

void ap_dtc_db_init(void)
{
    ap_dtc_dbf_init();

    if (s_store_lock == NULL)
    {
        s_store_lock = xSemaphoreCreateMutexStatic(&s_store_lock_buf);
        s_cache_lock = xSemaphoreCreateMutexStatic(&s_cache_lock_buf);
    }
}

void ap_dtc_db_changed(void)
{
    (void)__atomic_add_fetch(&s_gen, 1, __ATOMIC_RELAXED);
}

/* ---- store / delete (HTTP context) --------------------------------------------------- */

/** A failed stream call as the store's result and sentence. ESP_ERR_NO_MEM
 *  from a chunk or a commit is a full disk (ENOSPC maps to it) or a refused
 *  worker: the two cannot be told apart, so it is a 500, not a "try again". */
static esp_err_t stream_error(esp_err_t cause, char *err, size_t err_len)
{
    if (cause == ESP_ERR_NO_MEM)
    {
        snprintf(err, err_len, "store failed: storage full or busy");
        return ESP_FAIL;
    }

    if (cause == ESP_ERR_INVALID_STATE)
    {
        snprintf(err, err_len, "store failed (file system busy or no card)");
        return ESP_ERR_INVALID_STATE;
    }

    snprintf(err, err_len, "store failed");
    return ESP_FAIL;
}

/** Free the file system's ONE write stream after a failed chunk or commit:
 *  one abort, once. A commit that ran has freed it already, and the stream
 *  may by then be another task's (a download), so it is never aborted a
 *  second time. The abort returns nothing: whether it ran cannot be told. */
static void stream_release(filesystem_wstream_t *ws)
{
    filesystem_write_abort(ws);
}

/** Stream the canonical form to @p path (atomic: temp file + rename).
 *  The rename waits for the lock, so no reader has the old file open. */
static esp_err_t write_db(const char *path, const char *scratch,
                          const ap_dtc_db_item_t *items, int n, char *err,
                          size_t err_len)
{
    filesystem_wstream_t *ws = NULL;
    ap_dtc_db_ser_t *ser = heap_caps_malloc(sizeof(*ser),
                                            MALLOC_CAP_SPIRAM);
    char *chunk = heap_caps_malloc(WRITE_CHUNK, MALLOC_CAP_SPIRAM);
    esp_err_t e = ESP_FAIL;

    if (ser == NULL || chunk == NULL)
    {
        snprintf(err, err_len, "out of memory");
        e = ESP_ERR_NO_MEM;
        goto done;
    }

    e = filesystem_write_open(path, &ws);

    if (e != ESP_OK)
    {
        e = stream_error(e, err, err_len);   /* no stream after a failed open */
        goto done;
    }

    ap_dtc_db_ser_begin(ser, scratch, items, n);

    size_t got;

    while ((got = ap_dtc_db_ser_next(ser, chunk, WRITE_CHUNK)) > 0)
    {
        e = filesystem_write_chunk(ws, chunk, got);

        if (e != ESP_OK)
        {
            stream_release(ws);
            e = stream_error(e, err, err_len);
            goto done;
        }
    }

    ap_dtc_dbf_lock();
    e = filesystem_write_commit(ws);
    ap_dtc_dbf_unlock();

    if (e != ESP_OK)
    {
        /* a commit that ran (ESP_OK or ESP_FAIL) has freed the stream; only
         * a refused one (NO_MEM) leaves it ours to abort */
        if (e == ESP_ERR_NO_MEM)
        {
            stream_release(ws);
        }

        e = stream_error(e, err, err_len);
    }

done:
    heap_caps_free(ser);
    heap_caps_free(chunk);
    return e;
}

/** What the folders hold of @p name, and whether a new name still fits. */
static esp_err_t place_check(const char *name, bool to_sd, bool *other,
                             char *err, size_t err_len)
{
    esp_err_t e = ESP_OK;

    /* the match sees EVERY .db file of both folders, so a 9th file that
       the list hides can still be replaced */
    ap_dtc_dbf_lock();

    ap_dbf_set_t *set = ap_dtc_dbf_set();
    esp_err_t le = ap_dtc_dbf_enum(set, name);
    bool in_flash = set->has[0];
    bool on_card = set->has[1];
    bool sd_error = set->sd_error;
    bool sd_up = set->sd_up;
    int total = set->total;

    ap_dtc_dbf_unlock();

    bool replacing = in_flash || on_card;

    *other = to_sd ? in_flash : on_card;

    if (le != ESP_OK)
    {
        /* the folders were not read: write nothing */
        snprintf(err, err_len, le == ESP_ERR_TIMEOUT ? "storage busy, try again"
                                                     : "storage read error");
        e = le;
    }
    else if (to_sd && sd_error)
    {
        /* a store in flash goes on beside a card that cannot be read
           (2026-12-11): the flash copy is the one a lookup takes first */
        snprintf(err, err_len, "SD card read error");
        e = ESP_FAIL;
    }
    else if (to_sd && !sd_up)
    {
        snprintf(err, err_len, "no SD card mounted");
        e = ESP_ERR_INVALID_STATE;
    }
    else if (!replacing && total >= AP_DTC_DB_MAX)
    {
        snprintf(err, err_len, "all %d database slots in use",
                 AP_DTC_DB_MAX);
        e = ESP_ERR_INVALID_STATE;
    }

    return e;
}

esp_err_t ap_dtc_db_store(const char *name, bool to_sd, const char *raw,
                          size_t raw_len, int *entries_out,
                          char fmt_out[12], char *err, size_t err_len)
{
    if (!ap_dtc_dbf_name_ok(name))
    {
        snprintf(err, err_len, "bad name (A-Za-z0-9_-, max %d)",
                 AP_DTC_DB_NAME_LEN - 1);
        return ESP_ERR_INVALID_ARG;
    }

    if (raw_len == 0 || raw_len > AP_DTC_DB_FILE_MAX)
    {
        snprintf(err, err_len, "size 1..%d bytes", AP_DTC_DB_FILE_MAX);
        return ESP_ERR_INVALID_SIZE;
    }

    /* one store at a time (2026-12-11): the count of the places and the
       write are one step, so two uploads of new names with one place left
       cannot both pass */
    xSemaphoreTake(s_store_lock, portMAX_DELAY);

    bool other = false;
    esp_err_t result = place_check(name, to_sd, &other, err, err_len);

    if (result != ESP_OK)
    {
        xSemaphoreGive(s_store_lock);
        return result;
    }

    /* the emitter checks used + AP_DTC_DESC_MAX headroom BEFORE every
     * entry: cap must cover worst-case content (<= raw_len) PLUS that
     * final-entry headroom, or small files reject their tail */
    size_t scratch_cap = raw_len + AP_DTC_DESC_MAX + 16;
    size_t items_cap = ap_dtc_db_entries_bound(raw, raw_len);
    char *scratch = heap_caps_malloc(scratch_cap, MALLOC_CAP_SPIRAM);
    ap_dtc_db_item_t *items = heap_caps_malloc(
        sizeof(ap_dtc_db_item_t) * items_cap, MALLOC_CAP_SPIRAM);

    result = ESP_FAIL;

    if (scratch == NULL || items == NULL)
    {
        snprintf(err, err_len, "out of memory");
        result = ESP_ERR_NO_MEM;
        goto done;
    }

    int n = ap_dtc_db_import(raw, raw_len, scratch, scratch_cap, items,
                             items_cap, fmt_out, err, err_len);

    if (n < 0)
    {
        result = ESP_ERR_INVALID_ARG;
        goto done;
    }

    char path[64];

    ap_dtc_dbf_path(path, sizeof(path), name, to_sd);
    result = write_db(path, scratch, items, n, err, err_len);
    ap_dtc_db_changed();        /* whatever came of it: the files are asked again */

    if (result != ESP_OK)
    {
        goto done;
    }

    /* read the header back; a bad copy never stays, and the copy in the
       other place is kept then */
    ap_dtc_dbf_lock();

    esp_err_t chk = ap_dtc_dbf_check(name, to_sd, n);

    if (chk == ESP_ERR_TIMEOUT)
    {
        /* not read: the file may be fine, so it stays, as does the copy
           in the other place */
        ap_dtc_dbf_unlock();
        snprintf(err, err_len, "storage busy: the database was stored but "
                 "not checked; reload the list");
        result = ESP_ERR_TIMEOUT;
        goto done;
    }

    if (chk != ESP_OK)
    {
        (void)filesystem_delete(path);
        ap_dtc_dbf_unlock();
        snprintf(err, err_len, "stored file failed its check");
        result = ESP_FAIL;
        goto done;
    }

    if (other)
    {
        /* the copy in the other place goes: the new one replaces it. One
           that cannot be removed is said (2026-12-11): both copies are
           there then, and a lookup takes the flash copy first */
        char other_path[64];

        ap_dtc_dbf_path(other_path, sizeof(other_path), name, !to_sd);

        esp_err_t gone = filesystem_delete(other_path);

        if (gone != ESP_OK && gone != ESP_ERR_NOT_FOUND)
        {
            ap_dtc_dbf_unlock();
            snprintf(err, err_len, "stored, but the copy %s could not be "
                     "removed: delete the database and store it again",
                     to_sd ? "in flash" : "on the SD card");
            result = (gone == ESP_ERR_NO_MEM) ? ESP_ERR_TIMEOUT : ESP_FAIL;
            goto done;
        }
    }

    ap_dtc_dbf_unlock();

    if (entries_out != NULL)
    {
        *entries_out = n;
    }

done:
    heap_caps_free(scratch);
    heap_caps_free(items);
    xSemaphoreGive(s_store_lock);
    return result;
}

esp_err_t ap_dtc_db_delete(const char *name, char *err, size_t err_len)
{
    if (!ap_dtc_dbf_name_ok(name))
    {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t result = ESP_ERR_NOT_FOUND;

    /* the match sees every .db file, also one the list hides (a 9th) */
    ap_dtc_dbf_lock();

    ap_dbf_set_t *set = ap_dtc_dbf_set();
    esp_err_t bad = ap_dtc_dbf_enum(set, name);

    if (bad == ESP_OK && set->sd_error)
    {
        bad = ESP_FAIL;             /* a card copy is unknown: delete nothing */
        snprintf(err, err_len, "SD card read error");
    }
    else if (bad == ESP_ERR_TIMEOUT)
    {
        snprintf(err, err_len, "storage busy, try again");
    }
    else if (bad != ESP_OK)
    {
        snprintf(err, err_len, "storage read error");
    }

    for (int w = 0; w < 2 && bad == ESP_OK; w++)
    {
        char path[64];

        if (!set->has[w])
        {
            continue;
        }

        ap_dtc_dbf_path(path, sizeof(path), name, w == 1);

        esp_err_t d = filesystem_delete(path);

        if (d == ESP_OK)
        {
            result = ESP_OK;
        }
        else if (d != ESP_ERR_NOT_FOUND)
        {
            /* a refused worker is "busy", anything else a failure */
            bad = (d == ESP_ERR_NO_MEM) ? ESP_ERR_TIMEOUT : ESP_FAIL;
        }
    }

    if (bad != ESP_OK)
    {
        result = bad;
    }

    ap_dtc_dbf_unlock();
    ap_dtc_db_changed();
    return result;
}

/* ---- lookup (the files are read on demand) ---------------------------------------------- */

static void cache_hit(void *ctx, int idx, const char *desc)
{
    (void)ctx;                  /* inside the flash job: a copy, no more */
    snprintf(s_cache.desc[idx], sizeof(s_cache.desc[idx]), "%s", desc);
    s_cache.found[idx] = true;
}

/** Are the kept descriptions those of these codes, and do they still hold? */
static bool cache_is(const char (*codes)[AP_DTC_CODE_LEN], int n,
                     uint32_t gen, int64_t now_ms)
{
    if (!ap_dtc_desc_cache_holds(s_cache.valid, s_cache.gen, gen,
                                 s_cache.at_ms, now_ms) || s_cache.n != n)
    {
        return false;
    }

    for (int i = 0; i < n; i++)
    {
        if (strncmp(s_cache.codes[i], codes[i], AP_DTC_CODE_LEN) != 0)
        {
            return false;
        }
    }

    return true;
}

/** ap_dtc_db_describe() with s_cache_lock held. */
static void describe_locked(const char (*codes)[AP_DTC_CODE_LEN], int n,
                            ap_dtc_db_desc_fn fn, void *ctx)
{
    if (n > AP_DTC_DBF_QUERY_MAX)
    {
        n = AP_DTC_DBF_QUERY_MAX;
    }

    uint32_t gen = __atomic_load_n(&s_gen, __ATOMIC_RELAXED);
    int64_t now_ms = esp_timer_get_time() / 1000;

    if (!cache_is(codes, n, gen, now_ms))
    {
        memset(&s_cache, 0, sizeof(s_cache));

        for (int i = 0; i < n; i++)
        {
            snprintf(s_cache.codes[i], sizeof(s_cache.codes[i]), "%s",
                     codes[i]);
            s_cache.list[i] = s_cache.codes[i];
        }

        /* a database keys on the 5-character code: "P2463-1F" (a failure
           type from a UDS source) is described by "P2463" (the lookup
           cuts). Each file is opened once for all the codes */
        ap_dtc_dbf_lookup(s_cache.list, n, cache_hit, NULL);
        s_cache.n = n;
        s_cache.gen = gen;      /* a store meanwhile makes it stale at once */
        s_cache.at_ms = now_ms;
        s_cache.valid = true;
    }

    for (int i = 0; i < n; i++)
    {
        fn(ctx, i, s_cache.found[i] ? s_cache.desc[i] : NULL);
    }
}

void ap_dtc_db_describe(const char (*codes)[AP_DTC_CODE_LEN], int n,
                        ap_dtc_db_desc_fn fn, void *ctx)
{
    if (codes == NULL || n <= 0 || fn == NULL || s_cache_lock == NULL)
    {
        return;
    }

    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    describe_locked(codes, n, fn, ctx);
    xSemaphoreGive(s_cache_lock);
}

typedef struct
{
    char  *out;
    size_t cap;
    bool   found;
} one_t;

static void one_desc(void *ctx, int idx, const char *desc)
{
    one_t *o = ctx;

    (void)idx;

    if (desc != NULL)
    {
        snprintf(o->out, o->cap, "%s", desc);
        o->found = true;
    }
}

bool ap_dtc_db_lookup(const char *code, char *out, size_t out_cap)
{
    one_t o = { out, out_cap, false };
    char one[1][AP_DTC_CODE_LEN];

    if (code == NULL || strlen(code) != 5 || out == NULL || out_cap == 0)
    {
        return false;
    }

    snprintf(one[0], sizeof(one[0]), "%s", code);
    ap_dtc_db_describe((const char (*)[AP_DTC_CODE_LEN])one, 1, one_desc, &o);
    return o.found;
}

typedef struct
{
    cJSON *parent;
    const char *key;
    cJSON *map;
    const char (*codes)[AP_DTC_CODE_LEN];
} map_t;

static void map_desc(void *ctx, int idx, const char *desc)
{
    map_t *m = ctx;

    if (desc == NULL)
    {
        return;
    }

    if (m->map == NULL)
    {
        m->map = cJSON_AddObjectToObject(m->parent, m->key);
    }

    if (m->map != NULL &&
        cJSON_GetObjectItemCaseSensitive(m->map, m->codes[idx]) == NULL)
    {
        cJSON_AddStringToObject(m->map, m->codes[idx], desc);
    }
}

ap_dtc_code_t *ap_dtc_db_ask_begin(void)
{
    if (s_cache_lock == NULL)
    {
        return NULL;
    }

    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    return s_ask;
}

/** Add a {"CODE":"desc"} map for every asked code with a db hit, in the
 *  codes' order, so the answer reads as it did when the databases were
 *  cached whole. */
void ap_dtc_db_ask_map(cJSON *parent, const char *key, int n)
{
    if (parent != NULL && n > 0)
    {
        map_t m = { parent, key, NULL,
                    (const char (*)[AP_DTC_CODE_LEN])s_ask };

        describe_locked((const char (*)[AP_DTC_CODE_LEN])s_ask, n, map_desc,
                        &m);
    }

    xSemaphoreGive(s_cache_lock);
}

/* ---- public wrapper (Berry binding surface) -------------------------------------------- */

esp_err_t autopid_dtc_desc(const char *code, char *out, size_t out_cap)
{
    if (code == NULL || out == NULL || out_cap == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    char norm[AP_DTC_CODE_LEN];
    uint8_t hi, lo;

    if (!ap_dtc_unformat(code, &hi, &lo))
    {
        return ESP_ERR_INVALID_ARG;
    }

    ap_dtc_format(hi, lo, norm);
    return ap_dtc_db_lookup(norm, out, out_cap) ? ESP_OK
                                                : ESP_ERR_NOT_FOUND;
}
