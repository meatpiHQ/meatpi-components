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
 * @file imu_manager_level.c
 * @brief Where level and direction are kept: one NVS record. Not a
 *        setting: the device finds these numbers itself, and a settings
 *        page that was open while it did would write the old ones back
 *        with its next Submit. Written twice per set-up (level found,
 *        forward found) and erased when it is cleared; a factory reset
 *        erases it with the rest of NVS.
 */
#include "esp_log.h"
#include "nvs.h"

#include "flash_jobs.h"

#include "imu_manager_private.h"

static const char *TAG = "imu_manager";

#define LEVEL_NAMESPACE "imu_mgr"
#define LEVEL_KEY       "level"

static esp_err_t load_job(void *arg)
{
    imu_level_rec_t *rec = arg;
    size_t len = sizeof(*rec);
    nvs_handle_t h;
    esp_err_t err = nvs_open(LEVEL_NAMESPACE, NVS_READONLY, &h);

    if (err != ESP_OK)
    {
        return err; /* never written */
    }

    err = nvs_get_blob(h, LEVEL_KEY, rec, &len);
    nvs_close(h);
    return (err == ESP_OK && len != sizeof(*rec)) ? ESP_ERR_INVALID_SIZE : err;
}

static esp_err_t store_job(void *arg)
{
    const imu_level_rec_t *rec = arg;
    nvs_handle_t h;
    esp_err_t err = nvs_open(LEVEL_NAMESPACE, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    if (rec->version != 0)
    {
        err = nvs_set_blob(h, LEVEL_KEY, rec, sizeof(*rec));
    }
    else
    {
        err = nvs_erase_key(h, LEVEL_KEY);
        err = (err == ESP_ERR_NVS_NOT_FOUND) ? ESP_OK : err;
    }

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

bool imu_level_load(imu_level_rec_t *rec)
{
    return flash_jobs_run(load_job, rec) == ESP_OK && imu_level_rec_valid(rec);
}

void imu_level_store(imu_level_rec_t *rec)
{
    esp_err_t err = flash_jobs_run(store_job, rec);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "level and direction were not saved (%s): they are "
                 "gone after a restart", esp_err_to_name(err));
    }
}
