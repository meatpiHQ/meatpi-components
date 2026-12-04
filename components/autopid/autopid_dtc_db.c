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
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "cJSON.h"
#include "filesystem.h"

#include "autopid.h"
#include "autopid_private.h"

#define WRITE_CHUNK 4096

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
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    esp_err_t e = ESP_OK;

    *other = false;

    if (set == NULL)
    {
        snprintf(err, err_len, "out of memory");
        return ESP_ERR_NO_MEM;
    }

    /* the match sees EVERY .db file of both folders, so a 9th file that
       the list hides can still be replaced */
    ap_dtc_dbf_lock();
    esp_err_t le = ap_dtc_dbf_enum(set, name);
    ap_dtc_dbf_unlock();

    bool replacing = set->has[0] || set->has[1];

    *other = set->has[to_sd ? 0 : 1];

    if (le != ESP_OK)
    {
        /* the folders were not read: write nothing */
        snprintf(err, err_len, le == ESP_ERR_TIMEOUT ? "storage busy, try again"
                                                     : "storage read error");
        e = le;
    }
    else if (set->sd_error)
    {
        snprintf(err, err_len, "SD card read error");   /* a card copy is unknown */
        e = ESP_FAIL;
    }
    else if (to_sd && !set->sd_up)
    {
        snprintf(err, err_len, "no SD card mounted");
        e = ESP_ERR_INVALID_STATE;
    }
    else if (!replacing && set->total >= AP_DTC_DB_MAX)
    {
        snprintf(err, err_len, "all %d database slots in use",
                 AP_DTC_DB_MAX);
        e = ESP_ERR_INVALID_STATE;
    }

    heap_caps_free(set);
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

    bool other = false;
    esp_err_t result = place_check(name, to_sd, &other, err, err_len);

    if (result != ESP_OK)
    {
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
        /* the copy in the other place goes: the new one replaces it */
        char other_path[64];

        ap_dtc_dbf_path(other_path, sizeof(other_path), name, !to_sd);
        (void)filesystem_delete(other_path);
    }

    ap_dtc_dbf_unlock();

    if (entries_out != NULL)
    {
        *entries_out = n;
    }

done:
    heap_caps_free(scratch);
    heap_caps_free(items);
    return result;
}

esp_err_t ap_dtc_db_delete(const char *name, char *err, size_t err_len)
{
    if (!ap_dtc_dbf_name_ok(name))
    {
        return ESP_ERR_INVALID_ARG;
    }

    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    esp_err_t result = ESP_ERR_NOT_FOUND;

    if (set == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    /* the match sees every .db file, also one the list hides (a 9th) */
    ap_dtc_dbf_lock();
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
    heap_caps_free(set);
    return result;
}

/* ---- lookup (the files are read on demand) ---------------------------------------------- */

typedef struct
{
    char  *out;
    size_t cap;
    bool   found;
} one_t;

static void one_hit(void *ctx, int idx, const char *desc)
{
    one_t *o = ctx;

    (void)idx;
    snprintf(o->out, o->cap, "%s", desc);
    o->found = true;
}

bool ap_dtc_db_lookup(const char *code, char *out, size_t out_cap)
{
    one_t o = { out, out_cap, false };

    if (code == NULL || strlen(code) != 5 || out == NULL || out_cap == 0)
    {
        return false;
    }

    ap_dtc_dbf_lookup(&code, 1, one_hit, &o);
    return o.found;
}

/** Everything a desc_map call needs, in ONE PSRAM block (no stack). */
typedef struct
{
    const char *list[AP_DTC_DBF_QUERY_MAX];
    bool        found[AP_DTC_DBF_QUERY_MAX];
    char        desc[AP_DTC_DBF_QUERY_MAX][AP_DTC_DESC_MAX + 1];
} map_t;

static void map_hit(void *ctx, int idx, const char *desc)
{
    map_t *m = ctx;

    snprintf(m->desc[idx], sizeof(m->desc[idx]), "%s", desc);
    m->found[idx] = true;
}

/** Add a {"CODE":"desc"} map for every report code with a db hit. The
 *  hits arrive file by file; the map is built in the codes' order, so the
 *  answer reads as it did when the databases were cached. */
void ap_dtc_db_desc_map(cJSON *parent, const char *key,
                        const char (*codes)[AP_DTC_CODE_LEN], int n)
{
    map_t *m = heap_caps_calloc(1, sizeof(*m), MALLOC_CAP_SPIRAM);
    cJSON *map = NULL;

    if (m == NULL)
    {
        return;
    }

    if (n > AP_DTC_DBF_QUERY_MAX)
    {
        n = AP_DTC_DBF_QUERY_MAX;
    }

    for (int i = 0; i < n; i++)
    {
        m->list[i] = codes[i];
    }

    /* a database keys on the 5-character code: "P2463-1F" (a failure
       type from a UDS source) is described by "P2463" (the lookup cuts) */
    ap_dtc_dbf_lookup(m->list, n, map_hit, m);

    for (int i = 0; i < n; i++)
    {
        if (!m->found[i])
        {
            continue;
        }

        if (map == NULL)
        {
            map = cJSON_AddObjectToObject(parent, key);
        }

        if (map != NULL &&
            cJSON_GetObjectItemCaseSensitive(map, codes[i]) == NULL)
        {
            cJSON_AddStringToObject(map, codes[i], m->desc[i]);
        }
    }

    heap_caps_free(m);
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
