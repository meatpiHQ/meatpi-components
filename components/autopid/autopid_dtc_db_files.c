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
 * @file autopid_dtc_db_files.c
 * @brief The stored DTC databases, read on demand (2026-12-03): nothing of
 *        a database stays in RAM. Every call lists the two folders
 *        (/data/autopid/dtc_db in flash, /sd/autopid/dtc_db on the card
 *        when one is mounted) and reads the files it needs, in name
 *        order. A /data file is read in a flash job (flash_jobs_run), one
 *        job a file: the caller may be a task on a PSRAM stack (HTTP
 *        server, script engine), which must not touch the flash. A card
 *        file is read in line on the caller's task (no internal stack
 *        needed), which keeps FATFS off the worker. One mutex keeps a
 *        store or a delete from replacing a file while a call reads it
 *        (FAT refuses to replace an open file).
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "cJSON.h"
#include "filesystem.h"
#include "flash_jobs.h"

#include "autopid.h"
#include "autopid_private.h"

static const char *TAG = "autopid";

#define DIR_FLASH "/data/autopid/dtc_db"
#define DIR_SD    "/sd/autopid/dtc_db"
#define SEARCH_BUF 16384            /* PSRAM; a read of the card per call */

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;   /* internal: FreeRTOS object */

void ap_dtc_db_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
}

void ap_dtc_dbf_lock(void)
{
    ap_dtc_db_init();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

void ap_dtc_dbf_unlock(void)
{
    xSemaphoreGive(s_lock);
}

bool ap_dtc_dbf_name_ok(const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    if (n == 0 || n >= AP_DTC_DB_NAME_LEN)
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        char c = name[i];

        if (!isalnum((unsigned char)c) && c != '_' && c != '-')
        {
            return false;
        }
    }

    return true;
}

void ap_dtc_dbf_path(char *buf, size_t cap, const char *name, bool sd)
{
    snprintf(buf, cap, "%s/%s.db", sd ? DIR_SD : DIR_FLASH, name);
}


/* ---- the folders ------------------------------------------------------------------ */

typedef struct
{
    ap_dbf_set_t *set;
    bool          sd;
} enum_ctx_t;

static esp_err_t enum_cb(const char *name, bool is_dir, size_t size,
                         void *arg)
{
    enum_ctx_t *c = arg;
    size_t n = strlen(name);

    if (!is_dir && n > 3 && strcmp(name + n - 3, ".db") == 0 &&
        n - 3 < AP_DTC_DB_NAME_LEN)
    {
        char base[AP_DTC_DB_NAME_LEN];

        memcpy(base, name, n - 3);
        base[n - 3] = '\0';

        if (ap_dtc_dbf_name_ok(base))
        {
            ap_dtc_dbf_set_add(c->set, base, c->sd, size);
        }
    }

    return ESP_OK;
}

/** The card could not be read: take what a half-done listing added of it
 *  out of the set again, so the call sees the flash alone. */
static void drop_card_files(ap_dbf_set_t *set)
{
    int w = 0;

    for (int i = 0; i < set->n; i++)
    {
        if (!set->f[i].sd)
        {
            set->f[w++] = set->f[i];
        }
    }

    set->total -= set->sd_total;    /* also the ones past the cap */
    set->sd_total = 0;
    set->n = w;
    set->has[1] = false;
}

esp_err_t ap_dtc_dbf_enum(ap_dbf_set_t *set, const char *match)
{
    enum_ctx_t c = { set, false };

    ap_dtc_dbf_set_init(set, match);

    /* a missing folder is normal; a refused worker (ESP_ERR_NO_MEM) is
       "busy", any other failure a read error: the list is not the truth */
    esp_err_t e = filesystem_list(DIR_FLASH, enum_cb, &c);

    if (e == ESP_ERR_NO_MEM)
    {
        return ESP_ERR_TIMEOUT;
    }

    if (e != ESP_OK && e != ESP_ERR_NOT_FOUND)
    {
        return ESP_FAIL;
    }

    /* the card: no card or no folder is normal; any other failure does
       not hide the flash databases, the card is unreadable for this call */
    c.sd = true;
    e = filesystem_list(DIR_SD, enum_cb, &c);
    set->sd_up = (e != ESP_ERR_INVALID_STATE);

    if (e != ESP_OK && e != ESP_ERR_NOT_FOUND && e != ESP_ERR_INVALID_STATE)
    {
        ESP_LOGW(TAG, "dtc db: the card could not be listed (%d)", (int)e);
        set->sd_up = false;
        set->sd_error = true;
        drop_card_files(set);
    }

    return ESP_OK;
}


/* ---- one file: a flash job for /data, in line for the card ------------------------------ */

/** The card needs no internal stack (the file system runs its streams in
 *  line), so a card file is read on the caller's own task; a /data file in
 *  a flash job. @return the job's result, ESP_ERR_NO_MEM when refused. */
static esp_err_t run_file(const ap_dbf_t *e, flash_job_fn_t fn, void *arg)
{
    return e->sd ? fn(arg) : flash_jobs_run(fn, arg);
}

static int read_at(void *ctx, uint32_t off, char *buf, size_t len)
{
    FILE *f = ctx;

    if (fseek(f, (long)off, SEEK_SET) != 0)
    {
        return -1;
    }

    return (int)fread(buf, 1, len, f);
}

static FILE *open_db(const ap_dbf_t *e)
{
    char path[64];

    ap_dtc_dbf_path(path, sizeof(path), e->name, e->sd);

    FILE *f = filesystem_open(path, "rb");

    if (f != NULL)
    {
        setvbuf(f, NULL, _IONBF, 0);   /* bisecting: read what is asked */
    }

    return f;
}

/** The entry count of the header "#dtcdb1 <n>\n", -1 when it is not one. */
static int header_entries(FILE *f)
{
    char b[32];
    int got = read_at(f, 0, b, sizeof(b) - 1);

    if (got < 9 || memcmp(b, "#dtcdb1 ", 8) != 0)
    {
        return -1;
    }

    b[got] = '\0';
    return atoi(b + 8);
}

static esp_err_t header_job(void *arg)
{
    ap_dbf_t *e = arg;
    FILE *f = open_db(e);

    if (f != NULL)
    {
        e->entries = header_entries(f);
        (void)filesystem_fclose(f);
    }

    return ESP_OK;
}

esp_err_t ap_dtc_dbf_headers(ap_dbf_set_t *set)
{
    esp_err_t res = ESP_OK;

    for (int i = 0; i < set->n; i++)
    {
        if (run_file(&set->f[i], header_job, &set->f[i]) != ESP_OK)
        {
            res = ESP_ERR_TIMEOUT;
        }
    }

    return res;
}

esp_err_t ap_dtc_dbf_check(const char *name, bool sd, int entries)
{
    ap_dbf_t e = { .sd = sd, .entries = -1 };

    snprintf(e.name, sizeof(e.name), "%s", name);

    if (run_file(&e, header_job, &e) != ESP_OK)
    {
        return ESP_ERR_TIMEOUT;     /* not read: says nothing of the file */
    }

    return (e.entries == entries) ? ESP_OK : ESP_FAIL;
}

/* ---- lookup: a job a /data file, every code against it ---------------------------------- */

typedef struct
{
    const ap_dbf_t     *e;
    const char *const  *codes;
    int                 n;
    int                 left;
    ap_dtc_dbf_hit_t    hit;
    void               *hit_ctx;
    bool                done[AP_DTC_DBF_QUERY_MAX];
} lookup_t;

static bool base_code(const char *code, char base[6])
{
    size_t n = (code != NULL) ? strlen(code) : 0;

    /* a database keys on the 5 characters: "P2463-1F" is "P2463" */
    if (n < 5 || (n > 5 && code[5] != '-'))
    {
        return false;
    }

    memcpy(base, code, 5);
    base[5] = '\0';
    return true;
}

static esp_err_t lookup_job(void *arg)
{
    lookup_t *j = arg;
    char desc[AP_DTC_DESC_MAX + 1];
    char base[6];
    FILE *f = open_db(j->e);

    if (f == NULL)
    {
        return ESP_OK;
    }

    for (int i = 0; i < j->n; i++)
    {
        if (!j->done[i] && base_code(j->codes[i], base) &&
            ap_dtc_db_find(read_at, f, j->e->size, base, desc,
                           sizeof(desc)))
        {
            j->done[i] = true;
            j->left--;
            j->hit(j->hit_ctx, i, desc);
        }
    }

    (void)filesystem_fclose(f);
    return ESP_OK;
}

void ap_dtc_dbf_lookup(const char *const *codes, int n,
                       ap_dtc_dbf_hit_t hit, void *ctx)
{
    if (codes == NULL || n <= 0 || hit == NULL)
    {
        return;
    }

    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    lookup_t *j = heap_caps_calloc(1, sizeof(*j), MALLOC_CAP_SPIRAM);
    bool refused = false;

    if (set != NULL && j != NULL)
    {
        j->codes = codes;
        j->n = (n > AP_DTC_DBF_QUERY_MAX) ? AP_DTC_DBF_QUERY_MAX : n;
        j->left = j->n;
        j->hit = hit;
        j->hit_ctx = ctx;

        ap_dtc_dbf_lock();
        refused = (ap_dtc_dbf_enum(set, NULL) != ESP_OK);

        for (int d = 0; d < set->n && j->left > 0 && !refused; d++)
        {
            j->e = &set->f[d];
            if (run_file(j->e, lookup_job, j) != ESP_OK)
            {
                refused = true;
            }
        }

        ap_dtc_dbf_unlock();
    }

    if (refused)
    {
        ESP_LOGW(TAG, "dtc db lookup: the flash worker was refused");
    }

    heap_caps_free(set);
    heap_caps_free(j);
}

/* ---- search: a file at a time, streamed ----------------------------------------------------- */

typedef struct
{
    const ap_dbf_t *e;
    const char     *q;
    int             offset;
    int             limit;
    int             total;
    int             emitted;
    bool            incomplete;     /* a read failed: some of it unseen */
    bool            by_prefix;      /* a code prefix: the codes only    */
    bool            stop;           /* ... past the matching run        */
    char            prefix[6];
    size_t          plen;
    cJSON          *arr;
    char           *buf;
} search_t;

static void search_line(void *ctx, const char *line, size_t len)
{
    search_t *s = ctx;

    if (len < 6 || line[5] != '\t' || len > 5 + 1 + AP_DTC_DESC_MAX)
    {
        return;                     /* the header, or not a line        */
    }

    char code[6];
    char desc[AP_DTC_DESC_MAX + 1];
    size_t dl = len - 6;

    memcpy(code, line, 5);
    code[5] = '\0';
    memcpy(desc, line + 6, dl);
    desc[dl] = '\0';

    if (s->by_prefix)
    {
        /* the codes are sorted: the matches are one run, and the first
           line past it ends the file's search */
        int c = s->stop ? 1 : memcmp(code, s->prefix, s->plen);

        if (c > 0)
        {
            s->stop = true;
        }

        if (c != 0)
        {
            return;
        }
    }
    else if (!ap_dtc_db_match(code, desc, dl, s->q))
    {
        return;
    }

    if (s->total >= s->offset && s->emitted < s->limit)
    {
        cJSON *o = cJSON_CreateObject();

        cJSON_AddStringToObject(o, "code", code);
        cJSON_AddStringToObject(o, "desc", desc);
        cJSON_AddStringToObject(o, "db", s->e->name);
        cJSON_AddItemToArray(s->arr, o);
        s->emitted++;
    }

    s->total++;
}

static esp_err_t search_job(void *arg)
{
    search_t *s = arg;
    FILE *f = open_db(s->e);
    size_t keep = 0;
    bool dropping = false;

    if (f == NULL)
    {
        s->incomplete = true;
        return ESP_OK;
    }

    s->stop = false;

    if (s->by_prefix)
    {
        /* bisect to the first code at or after the prefix, then read the
           run of matches only (2026-12-03) */
        size_t lb = ap_dtc_db_lower_bound(read_at, f, s->e->size,
                                          s->prefix, s->plen);

        if (lb == SIZE_MAX || fseek(f, (long)lb, SEEK_SET) != 0)
        {
            s->incomplete = true;
            lb = s->e->size;
        }

        if (lb >= s->e->size)
        {
            (void)filesystem_fclose(f);
            return ESP_OK;
        }
    }

    while (!s->stop)
    {
        size_t got = fread(s->buf + keep, 1, SEARCH_BUF - keep, f);

        if (ferror(f) || (got == 0 && !feof(f)))
        {
            s->incomplete = true;   /* a torn buffer is not searched    */
            break;
        }

        keep = ap_dtc_db_split(s->buf, keep + got, SEARCH_BUF, got == 0,
                               search_line, s, &dropping);

        if (dropping)
        {
            s->incomplete = true;   /* an overlong line was left out    */
        }

        if (got == 0)
        {
            break;
        }
    }

    (void)filesystem_fclose(f);
    return ESP_OK;
}

esp_err_t ap_dtc_db_search_json(const char *q, const char *db_name,
                                int offset, int limit, cJSON **out)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "items");
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    /* PSRAM: the flash driver copies through its own internal bounce
     * buffer, and internal RAM is the scarce heap on this unit */
    char *buf = heap_caps_malloc(SEARCH_BUF, MALLOC_CAP_SPIRAM);
    search_t s = { .q = q, .offset = offset, .limit = limit, .arr = arr,
                   .buf = buf };
    esp_err_t res = ESP_OK;

    /* ^[PBCU][0-3][0-9A-F]{0,3}$ is a code prefix: bisect, read the run */
    s.by_prefix = ap_dtc_db_code_prefix(q, s.prefix, &s.plen);

    if (set == NULL || buf == NULL || arr == NULL)
    {
        res = ESP_ERR_NO_MEM;
    }
    else
    {
        ap_dtc_dbf_lock();
        res = ap_dtc_dbf_enum(set, NULL);

        for (int i = 0; i < set->n && res == ESP_OK; i++)
        {
            if (db_name != NULL && db_name[0] != '\0' &&
                strcmp(set->f[i].name, db_name) != 0)
            {
                continue;
            }

            s.e = &set->f[i];

            if (run_file(s.e, search_job, &s) != ESP_OK)
            {
                res = ESP_ERR_TIMEOUT;      /* the worker was refused */
            }
        }

        if (set->sd_error)
        {
            s.incomplete = true;            /* card databases left out */
        }

        ap_dtc_dbf_unlock();
    }

    heap_caps_free(set);
    heap_caps_free(buf);

    if (res != ESP_OK)
    {
        cJSON_Delete(o);
        return res;
    }

    cJSON_AddNumberToObject(o, "total", s.total);

    if (s.incomplete)
    {
        cJSON_AddBoolToObject(o, "incomplete", true);
    }

    *out = o;
    return ESP_OK;
}

/* ---- list + boot ------------------------------------------------------------ */

esp_err_t ap_dtc_db_list_json(cJSON **out)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "dbs");
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    esp_err_t res = ESP_ERR_NO_MEM;

    if (set != NULL && arr != NULL)
    {
        ap_dtc_dbf_lock();
        res = ap_dtc_dbf_enum(set, NULL);

        if (res == ESP_OK)
        {
            res = ap_dtc_dbf_headers(set);
        }

        ap_dtc_dbf_unlock();
    }

    if (res != ESP_OK)
    {
        cJSON_Delete(o);
        heap_caps_free(set);
        return res;
    }

    for (int i = 0; i < set->n; i++)
    {
        cJSON *e = cJSON_CreateObject();

        cJSON_AddStringToObject(e, "name", set->f[i].name);
        cJSON_AddNumberToObject(e, "entries", set->f[i].entries);
        cJSON_AddNumberToObject(e, "bytes", (double)set->f[i].size);
        cJSON_AddStringToObject(e, "where", set->f[i].sd ? "sd" : "flash");
        cJSON_AddItemToArray(arr, e);
    }

    cJSON_AddNumberToObject(o, "max", AP_DTC_DB_MAX);
    cJSON_AddBoolToObject(o, "sd", set->sd_up);

    if (set->sd_error)
    {
        cJSON_AddBoolToObject(o, "sd_error", true);   /* card unreadable */
    }

    if (set->total > set->n)
    {
        cJSON_AddNumberToObject(o, "hidden", set->total - set->n);
    }

    heap_caps_free(set);
    *out = o;
    return ESP_OK;
}

void ap_dtc_db_load_all(void)
{
    /* nothing is loaded: a database is read where it is needed. The
       boot only says which ones are stored (the card may mount later) */
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);

    if (set == NULL)
    {
        return;
    }

    ap_dtc_dbf_lock();
    (void)ap_dtc_dbf_enum(set, NULL);
    (void)ap_dtc_dbf_headers(set);
    ap_dtc_dbf_unlock();

    for (int i = 0; i < set->n; i++)
    {
        ESP_LOGI(TAG, "dtc db '%s': %d entries, %s", set->f[i].name,
                 set->f[i].entries, set->f[i].sd ? "sd" : "flash");
    }

    heap_caps_free(set);
}
