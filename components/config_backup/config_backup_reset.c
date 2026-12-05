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
 * @file config_backup_reset.c
 * @brief A factory reset whose next boots do not run the copies (2026-12-04).
 *
 *        The copy on the SD card is the undo of a factory reset, and it is
 *        held by the boot that follows the reset: the worker reads the
 *        restart record 20 s in and marks the copy before its first sweep
 *        (config_backup_copies.c, issue #987). That rule assumed that the
 *        boot after a reset runs the worker. A firmware with the factory
 *        default mode (the EU cybersecurity list's item A1) does not: a
 *        reset device starts no service until its passwords are set, which
 *        takes a boot or several (a setup window that ran out, a power
 *        cycle in between), and the boot that finally starts the worker
 *        follows a settings restart. Its first sweep would write the fresh
 *        defaults over the copy, and the undo would be gone before the user
 *        saw the page that offers it.
 *
 *        So the fact is carried in NVS: the boot that follows the reset
 *        notes it (the composition root calls
 *        config_backup_note_factory_reset() when it does not start the
 *        component), and the worker of whichever later boot takes the note
 *        and holds the copy. The reset erased NVS before that boot, so a
 *        note found there is never an older reset's.
 */
#include "config_backup.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "nvs.h"

#include "flash_jobs.h"
#include "restart_tracker.h"

#include "config_backup_private.h"

static const char *TAG = "config_backup";

#define NVS_NS    "cfg_backup" /* the key's namespace (config_backup_crypto.c) */
#define NVS_RESET "reset_seen"

bool cb_boot_follows_factory_reset(void)
{
    restart_tracker_record_t r;

    return restart_tracker_get_latest_record(&r) == ESP_OK && r.was_planned &&
           r.planned_reason == RESTART_TRACKER_PLANNED_REASON_FACTORY_RESET;
}

/* The NVS work runs through flash_jobs_run(), as the key's does
   (config_backup_crypto.c): in line on the boot task, which writes the
   note, and on the flash worker for the copies worker, which takes it and
   whose stack is in PSRAM (a flash access from such a stack is an assert
   and a reboot). */

static esp_err_t note_job(void *arg)
{
    (void)arg;

    nvs_handle_t h;
    esp_err_t    err = nvs_open(NVS_NS, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    uint8_t seen = 0;

    /* change-guarded: one write per reset */
    if (nvs_get_u8(h, NVS_RESET, &seen) != ESP_OK || seen != 1)
    {
        err = nvs_set_u8(h, NVS_RESET, 1);

        if (err == ESP_OK)
        {
            err = nvs_commit(h);
        }
    }

    nvs_close(h);
    return err;
}

/** @p arg: a bool, set when the note was there. The note is erased. */
static esp_err_t take_job(void *arg)
{
    bool        *noted = arg;
    nvs_handle_t h;
    esp_err_t    err = nvs_open(NVS_NS, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    uint8_t seen = 0;

    *noted = nvs_get_u8(h, NVS_RESET, &seen) == ESP_OK && seen == 1;

    if (*noted)
    {
        /* taken once: the hold itself lives in the copy's manifest */
        (void)nvs_erase_key(h, NVS_RESET);
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

esp_err_t config_backup_note_factory_reset(void)
{
    if (!cb_boot_follows_factory_reset())
    {
        return ESP_OK;
    }

    esp_err_t err = flash_jobs_run(note_job, NULL);

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "a factory reset is noted: the copy from before it is "
                 "held when the copies start");
    }
    else
    {
        ESP_LOGW(TAG, "the factory reset could not be noted for the copies "
                 "(%s): the card's copy from before it is not held",
                 esp_err_to_name(err));
    }

    return err;
}

bool cb_reset_noted_take(void)
{
    bool noted = false;

    /* an error (no worker for the job, no NVS) reads as "no note": the
       copies run as they did before there was one */
    (void)flash_jobs_run(take_job, &noted);
    return noted;
}
