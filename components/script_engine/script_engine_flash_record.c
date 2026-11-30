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
 * @file script_engine_flash_record.c
 * @brief The flash lock's NVS record ("se_flash"/"commit"): the label of a
 *        commit, written before the script goes on, read at every start.
 *        Every access runs through flash_jobs (an internal stack: the
 *        runner's is in PSRAM). Split from script_engine_flash.c on
 *        2026-11-30, when that file reached the 700-line limit.
 *
 * What the read makes of NVS's answer is se_lock_record_found()
 * (script_engine_flash_core.c, host-tested): a record that cannot be read is
 * a record, and no NVS at all is none.
 */
#include "script_engine_flash.h"

#include <stdio.h>

#include "nvs.h"

#include "flash_jobs.h"

#define SE_NVS_NS  "se_flash"
#define SE_NVS_KEY "commit"

typedef struct
{
    const char   *label; /* write: the label; NULL: erase */
    char         *read;  /* read: where the label goes    */
    size_t        cap;
    se_nvs_said_t said;
} se_record_job_t;

static esp_err_t write_job(void *arg)
{
    se_record_job_t *j = arg;
    nvs_handle_t h;
    esp_err_t err = nvs_open(SE_NVS_NS, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    if (j->label != NULL)
    {
        err = nvs_set_str(h, SE_NVS_KEY, j->label);
    }
    else
    {
        err = nvs_erase_key(h, SE_NVS_KEY);
        err = (err == ESP_ERR_NVS_NOT_FOUND) ? ESP_OK : err;
    }

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

static se_nvs_said_t said_of(esp_err_t err)
{
    switch (err)
    {
        case ESP_OK:
            return SE_NVS_READ;

        case ESP_ERR_NVS_NOT_FOUND: /* the namespace, or the key in it */
            return SE_NVS_NOT_FOUND;

        case ESP_ERR_NVS_NOT_INITIALIZED: /* nvs_flash_init() failed: main */
        case ESP_ERR_NVS_PART_NOT_FOUND:  /* goes on degraded             */
            return SE_NVS_NO_STORE;

        default: /* a label that does not fit, corruption, ... */
            return SE_NVS_ERROR;
    }
}

static esp_err_t read_job(void *arg)
{
    se_record_job_t *j = arg;
    nvs_handle_t h;
    size_t len = j->cap;
    esp_err_t err = nvs_open(SE_NVS_NS, NVS_READONLY, &h);

    if (err == ESP_OK)
    {
        err = nvs_get_str(h, SE_NVS_KEY, j->read, &len);
        nvs_close(h);
    }

    j->said = said_of(err);
    return err;
}

esp_err_t se_record_write(const char *label)
{
    se_record_job_t j = { .label = label };

    return flash_jobs_run(write_job, &j);
}

se_nvs_said_t se_record_read(char *label, size_t cap, esp_err_t *err)
{
    /* a job that could not run at all reads as an error: a record */
    se_record_job_t j = { .read = label, .cap = cap, .said = SE_NVS_ERROR };

    label[0] = '\0';

    esp_err_t e = flash_jobs_run(read_job, &j);

    if (err != NULL)
    {
        *err = e;
    }

    if (j.said == SE_NVS_ERROR)
    {
        snprintf(label, cap, "unreadable");
    }
    else if (j.said != SE_NVS_READ)
    {
        label[0] = '\0';
    }

    return j.said;
}
