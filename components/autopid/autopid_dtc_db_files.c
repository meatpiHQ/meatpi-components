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
 *
 *        A file is read with one seek and one read of the bytes asked for
 *        (2026-12-11). Until then the stream was set unbuffered and read
 *        through fread, and this C library reads an unbuffered stream one
 *        byte a call: about 3,000 read calls for a code looked up, 600,000
 *        for a search of a 600 KB file (2.2 s for 20 codes and 14 s for
 *        the search on the bench).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_attr.h"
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

/** One lookup: every code against one file after the other. */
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

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;   /* internal: FreeRTOS object */
/* under s_lock, so no call needs a heap block of its own (the report with
   its descriptions is polled by the page): the listing and the lookup */
static ap_dbf_set_t s_set EXT_RAM_BSS_ATTR;
static lookup_t s_lookup EXT_RAM_BSS_ATTR;
/* the listing as it stood with the flash folder alone (under s_lock): a
   card that fails half way through its folder is taken out again by
   going back to it. Taking the card's entries out of the listing was not
   enough: they are kept by name, and eight card names before a flash name
   had pushed that flash database out (found by a host test, 2026-12-11) */
static ap_dbf_set_t s_flash_only EXT_RAM_BSS_ATTR;
/* the card's folder could not be listed at the last call: one line when
   that starts and one when it ends, not one a call (the page polls) */
static bool s_card_bad EXT_RAM_BSS_ATTR;

void ap_dtc_dbf_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
}

void ap_dtc_dbf_lock(void)
{
    ap_dtc_dbf_init();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

void ap_dtc_dbf_unlock(void)
{
    xSemaphoreGive(s_lock);
}

ap_dbf_set_t *ap_dtc_dbf_set(void)
{
    return &s_set;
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
    char base[AP_DTC_DB_NAME_LEN];

    switch (ap_dtc_dbf_entry(name, is_dir, size, base))
    {
        case AP_DBF_ENTRY_DB:
            ap_dtc_dbf_set_add(c->set, base, c->sd, size);
            break;

        case AP_DBF_ENTRY_TOO_LARGE:
            c->set->too_large++;
            c->set->sd_too_large += c->sd ? 1 : 0;
            break;

        default:
            break;
    }

    return ESP_OK;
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
    s_flash_only = *set;
    c.sd = true;
    e = filesystem_list(DIR_SD, enum_cb, &c);
    set->sd_up = (e != ESP_ERR_INVALID_STATE);

    bool bad = (e != ESP_OK && e != ESP_ERR_NOT_FOUND &&
                e != ESP_ERR_INVALID_STATE);

    if (bad)
    {
        *set = s_flash_only;
        set->sd_up = false;
        set->sd_error = true;
    }

    if (bad != s_card_bad)
    {
        s_card_bad = bad;

        if (bad)
        {
            ESP_LOGW(TAG, "dtc db: the card's folder cannot be listed (%d): "
                     "its databases are left out until it reads again",
                     (int)e);
        }
        else
        {
            ESP_LOGI(TAG, "dtc db: the card's folder is listed again");
        }
    }

    return ESP_OK;
}

/* ---- one file: a flash job for /data, in line for the card ------------------------------ */

esp_err_t ap_dtc_dbf_run(const ap_dbf_t *e, esp_err_t (*fn)(void *),
                         void *arg)
{
    /* the card needs no internal stack (the file system runs its streams
       in line), so a card file is read on the caller's own task */
    return e->sd ? fn(arg) : flash_jobs_run(fn, arg);
}

int ap_dtc_dbf_read_at(void *ctx, uint32_t off, char *buf, size_t len)
{
    int fd = fileno((FILE *)ctx);
    size_t got = 0;

    if (fd < 0 || lseek(fd, (off_t)off, SEEK_SET) < 0)
    {
        return -1;
    }

    while (got < len)
    {
        ssize_t r = read(fd, buf + got, len - got);

        if (r < 0)
        {
            return -1;
        }

        if (r == 0)
        {
            break;                  /* the end of the file */
        }

        got += (size_t)r;
    }

    return (int)got;
}

FILE *ap_dtc_dbf_open(const ap_dbf_t *e)
{
    char path[64];

    ap_dtc_dbf_path(path, sizeof(path), e->name, e->sd);

    /* opened as a stream because the file system hands out streams; it is
       read through its descriptor only (ap_dtc_dbf_read_at), so the C
       library allocates no buffer for it */
    return filesystem_open(path, "rb");
}

/** The entry count of the header "#dtcdb1 <n>\n", -1 when it is not one. */
static int header_entries(FILE *f)
{
    char b[32];
    int got = ap_dtc_dbf_read_at(f, 0, b, sizeof(b) - 1);

    if (got < 9 || memcmp(b, "#dtcdb1 ", 8) != 0)
    {
        return -1;
    }

    b[got] = '\0';
    return atoi(b + 8);
}

/** ESP_ERR_NOT_FOUND when the file cannot be opened: that says nothing of
 *  what is in it, and `entries` stays as it was. */
static esp_err_t header_job(void *arg)
{
    ap_dbf_t *e = arg;
    FILE *f = ap_dtc_dbf_open(e);

    if (f == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }

    e->entries = header_entries(f);
    (void)filesystem_fclose(f);
    return ESP_OK;
}

esp_err_t ap_dtc_dbf_headers(ap_dbf_set_t *set)
{
    esp_err_t res = ESP_OK;

    for (int i = 0; i < set->n; i++)
    {
        if (ap_dtc_dbf_run(&set->f[i], header_job, &set->f[i]) ==
            ESP_ERR_NO_MEM)
        {
            res = ESP_ERR_TIMEOUT;  /* the worker was refused */
        }
    }

    return res;
}

esp_err_t ap_dtc_dbf_check(const char *name, bool sd, int entries)
{
    ap_dbf_t e = { .sd = sd, .entries = -1 };

    snprintf(e.name, sizeof(e.name), "%s", name);

    if (ap_dtc_dbf_run(&e, header_job, &e) != ESP_OK)
    {
        return ESP_ERR_TIMEOUT;     /* not read: says nothing of the file */
    }

    return (e.entries == entries) ? ESP_OK : ESP_FAIL;
}

/* ---- lookup: a job a /data file, every code against it ---------------------------------- */

static esp_err_t lookup_job(void *arg)
{
    lookup_t *j = arg;
    char desc[AP_DTC_DESC_MAX + 1];
    char base[6];
    FILE *f = ap_dtc_dbf_open(j->e);

    if (f == NULL)
    {
        return ESP_OK;
    }

    for (int i = 0; i < j->n; i++)
    {
        if (!j->done[i] && ap_dtc_dbf_base_code(j->codes[i], base) &&
            ap_dtc_db_find(ap_dtc_dbf_read_at, f, j->e->size, base, desc,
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

    ap_dtc_dbf_lock();

    lookup_t *j = &s_lookup;

    memset(j, 0, sizeof(*j));
    j->codes = codes;
    j->n = (n > AP_DTC_DBF_QUERY_MAX) ? AP_DTC_DBF_QUERY_MAX : n;
    j->left = j->n;
    j->hit = hit;
    j->hit_ctx = ctx;

    esp_err_t res = ap_dtc_dbf_enum(&s_set, NULL);

    for (int d = 0; d < s_set.n && j->left > 0 && res == ESP_OK; d++)
    {
        j->e = &s_set.f[d];

        if (ap_dtc_dbf_run(j->e, lookup_job, j) == ESP_ERR_NO_MEM)
        {
            res = ESP_ERR_TIMEOUT;
        }
    }

    ap_dtc_dbf_unlock();

    if (res != ESP_OK)
    {
        /* the flash worker says its own word when it is refused, and a
           folder that cannot be read fails the list route: here it is a
           code without its text for this call */
        ESP_LOGD(TAG, "dtc db lookup: the databases were not read (%s)",
                 res == ESP_ERR_TIMEOUT ? "the flash worker was refused"
                                        : "storage read error");
    }
}

/* ---- list + boot ------------------------------------------------------------ */

esp_err_t ap_dtc_db_list_json(cJSON **out)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "dbs");

    if (arr == NULL)
    {
        cJSON_Delete(o);
        return ESP_ERR_NO_MEM;
    }

    ap_dtc_dbf_lock();

    ap_dbf_set_t *set = &s_set;
    esp_err_t res = ap_dtc_dbf_enum(set, NULL);

    if (res == ESP_OK)
    {
        res = ap_dtc_dbf_headers(set);
    }

    for (int i = 0; i < set->n && res == ESP_OK; i++)
    {
        cJSON *e = cJSON_CreateObject();

        cJSON_AddStringToObject(e, "name", set->f[i].name);

        if (set->f[i].entries >= 0)
        {
            cJSON_AddNumberToObject(e, "entries", set->f[i].entries);
        }
        else
        {
            /* a `.db` file that does not start as a database (one put
               there by hand), or one that could not be opened */
            cJSON_AddBoolToObject(e, "unreadable", true);
        }

        cJSON_AddNumberToObject(e, "bytes", (double)set->f[i].size);
        cJSON_AddStringToObject(e, "where", set->f[i].sd ? "sd" : "flash");
        cJSON_AddItemToArray(arr, e);
    }

    if (res == ESP_OK)
    {
        cJSON_AddNumberToObject(o, "max", AP_DTC_DB_MAX);
        cJSON_AddBoolToObject(o, "sd", set->sd_up);

        if (set->sd_error)
        {
            cJSON_AddBoolToObject(o, "sd_error", true); /* card unreadable */
        }

        if (set->total > set->n)
        {
            cJSON_AddNumberToObject(o, "hidden", set->total - set->n);
        }

        if (set->too_large > 0)
        {
            /* `.db` files larger than a database can be: not listed, not
               searched, in no count */
            cJSON_AddNumberToObject(o, "too_large", set->too_large);
        }
    }

    ap_dtc_dbf_unlock();

    if (res != ESP_OK)
    {
        cJSON_Delete(o);
        return res;
    }

    *out = o;
    return ESP_OK;
}

void ap_dtc_db_load_all(void)
{
    /* nothing is loaded: a database is read where it is needed. The
       boot only says which ones are stored (the card may mount later) */
    ap_dtc_dbf_lock();
    (void)ap_dtc_dbf_enum(&s_set, NULL);
    (void)ap_dtc_dbf_headers(&s_set);

    for (int i = 0; i < s_set.n; i++)
    {
        ESP_LOGI(TAG, "dtc db '%s': %d entries, %s", s_set.f[i].name,
                 s_set.f[i].entries, s_set.f[i].sd ? "sd" : "flash");
    }

    ap_dtc_dbf_unlock();
}
