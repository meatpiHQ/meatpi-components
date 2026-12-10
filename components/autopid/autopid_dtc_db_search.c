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
 * @file autopid_dtc_db_search.c
 * @brief The picker search over the stored DTC databases (2026-12-03; out
 *        of autopid_dtc_db_files.c on 2026-12-11 for the 700-line rule): a
 *        code prefix bisects to its run of lines, any other text reads the
 *        files from end to end.
 *
 *        A /data file is read in SLICES, one flash job a slice
 *        (2026-12-11): the flash worker is the one task every write of the
 *        unit goes through (a settings save, a Bluetooth bond, the
 *        update), and a whole file in one job made them wait for the
 *        search. Between two slices whoever waits gets the worker. The
 *        file stays open over its slices and the database lock is held, so
 *        no store replaces it meanwhile. A card file is read in line on
 *        the caller's task, as every card file is.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_attr.h"

#include "cJSON.h"
#include "filesystem.h"

#include "autopid.h"
#include "autopid_private.h"

#define SEARCH_BUF   16384              /* one read of a file             */
#define SEARCH_SLICE (4 * SEARCH_BUF)   /* bytes of a file read in one job */

/* under the database lock: one search at a time. PSRAM: the flash driver
   copies through its own internal bounce buffer */
static char s_buf[SEARCH_BUF] EXT_RAM_BSS_ATTR;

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
    /* one file over its slices */
    FILE           *f;
    size_t          keep;           /* bytes of a cut line kept in s_buf */
    bool            dropping;       /* inside an overlong line           */
    bool            done;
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

/** Open the file and stand at the first byte to read: the line after the
 *  header, or for a code prefix the first line at or after it (bisected). */
static void search_open(search_t *s)
{
    size_t from = 0;

    s->f = ap_dtc_dbf_open(s->e);

    if (s->f == NULL)
    {
        s->incomplete = true;
        s->done = true;
        return;
    }

    if (s->by_prefix)
    {
        from = ap_dtc_db_lower_bound(ap_dtc_dbf_read_at, s->f, s->e->size,
                                     s->prefix, s->plen);

        if (from == SIZE_MAX)
        {
            s->incomplete = true;   /* torn, or no database */
            from = s->e->size;
        }
    }

    if (from >= s->e->size ||
        lseek(fileno(s->f), (off_t)from, SEEK_SET) < 0)
    {
        s->incomplete = s->incomplete || from < s->e->size;
        s->done = true;
    }
}

/** One slice of one file. The first call opens it, the one that reaches
 *  its end (or the end of a prefix's run) closes it and sets `done`. */
static esp_err_t search_job(void *arg)
{
    search_t *s = arg;
    size_t read_now = 0;

    if (s->f == NULL)
    {
        search_open(s);
    }

    while (!s->done && read_now < SEARCH_SLICE)
    {
        ssize_t got = read(fileno(s->f), s_buf + s->keep,
                           SEARCH_BUF - s->keep);

        if (got < 0)
        {
            s->incomplete = true;   /* a torn buffer is not searched */
            s->done = true;
            break;
        }

        s->keep = ap_dtc_db_split(s_buf, s->keep + (size_t)got, SEARCH_BUF,
                                  got == 0, search_line, s, &s->dropping);

        if (s->dropping)
        {
            s->incomplete = true;   /* an overlong line was left out */
        }

        read_now += (size_t)got;

        if (got == 0 || s->stop)
        {
            s->done = true;
        }
    }

    if (s->done && s->f != NULL)
    {
        (void)filesystem_fclose(s->f);
        s->f = NULL;
    }

    return ESP_OK;
}

esp_err_t ap_dtc_db_search_json(const char *q, const char *db_name,
                                int offset, int limit, cJSON **out)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "items");
    search_t s = { .q = q, .offset = offset, .limit = limit, .arr = arr };

    if (arr == NULL)
    {
        cJSON_Delete(o);
        return ESP_ERR_NO_MEM;
    }

    /* ^[PBCU][0-3][0-9A-F]{0,3}$ is a code prefix: bisect, read the run */
    s.by_prefix = ap_dtc_db_code_prefix(q, s.prefix, &s.plen);

    ap_dtc_dbf_lock();

    ap_dbf_set_t *set = ap_dtc_dbf_set();
    esp_err_t res = ap_dtc_dbf_enum(set, NULL);

    for (int i = 0; i < set->n && res == ESP_OK; i++)
    {
        if (db_name != NULL && db_name[0] != '\0' &&
            strcmp(set->f[i].name, db_name) != 0)
        {
            continue;
        }

        s.e = &set->f[i];
        s.f = NULL;
        s.keep = 0;
        s.dropping = false;
        s.stop = false;
        s.done = false;

        while (!s.done && res == ESP_OK)
        {
            if (ap_dtc_dbf_run(s.e, search_job, &s) != ESP_OK)
            {
                res = ESP_ERR_TIMEOUT;      /* the worker was refused */
            }
        }

        if (s.f != NULL)
        {
            (void)filesystem_fclose(s.f);   /* refused in the middle */
            s.f = NULL;
        }
    }

    if (set->sd_error)
    {
        s.incomplete = true;                /* card databases left out */
    }

    ap_dtc_dbf_unlock();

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
