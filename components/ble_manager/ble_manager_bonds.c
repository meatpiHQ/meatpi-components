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
 * @file ble_manager_bonds.c
 * @brief A new passkey ends the stored pairings (2026-12-04, the EU
 *        cybersecurity list's item A7): the note of which passkey the bonds
 *        belong to, and the log lines. The rule is pure
 *        (ble_manager_pairguard.c), the bond store is the backend's.
 *
 *        The note is one u32 in NVS (namespace "blm_bonds", key "key_tag"),
 *        read at the stack bring-up and written when it has to change. Both
 *        go through flash_jobs_run(): the write is asked from the Bluetooth
 *        host task, whose stack is in PSRAM.
 *
 *        Order, so that a power cut in the middle loses nothing: the bonds
 *        are forgotten first, the tag is written after. A unit that lost
 *        its supply in between finds the old tag again, has nothing left to
 *        forget and writes the tag then.
 */
#include "ble_manager_private.h"

#include <stdio.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "nvs.h"

#include "flash_jobs.h"
#include "security_log.h"

static const char *TAG = "ble_manager";

#define BONDS_NVS_NS  "blm_bonds"
#define BONDS_NVS_KEY "key_tag"

static bool s_forget EXT_RAM_BSS_ATTR;  /* the stored pairings are of another passkey */
static bool s_tag_due EXT_RAM_BSS_ATTR; /* this boot's tag is not the stored one */
static uint32_t s_tag EXT_RAM_BSS_ATTR; /* blm_bond_key_tag of this boot's passkey */

typedef struct
{
    bool     write;
    bool     have;        /* read: the key was there                       */
    uint32_t tag;
} tag_job_t;

static esp_err_t tag_job(void *arg)
{
    tag_job_t *job = arg;
    nvs_handle_t h;
    esp_err_t err = nvs_open(BONDS_NVS_NS,
                             job->write ? NVS_READWRITE : NVS_READONLY, &h);

    if (err == ESP_ERR_NVS_NOT_FOUND && !job->write)
    {
        job->have = false; /* no namespace yet: no tag */
        return ESP_OK;
    }

    if (err != ESP_OK)
    {
        return err;
    }

    if (job->write)
    {
        err = nvs_set_u32(h, BONDS_NVS_KEY, job->tag);

        if (err == ESP_OK)
        {
            err = nvs_commit(h);
        }
    }
    else
    {
        err = nvs_get_u32(h, BONDS_NVS_KEY, &job->tag);
        job->have = (err == ESP_OK);

        if (err == ESP_ERR_NVS_NOT_FOUND)
        {
            err = ESP_OK;
        }
    }

    nvs_close(h);
    return err;
}

void blm_bonds_boot(uint32_t passkey)
{
    tag_job_t job = { .write = false, .have = false, .tag = 0 };
    esp_err_t err = flash_jobs_run(tag_job, &job);

    s_tag = blm_bond_key_tag(passkey);
    s_forget = false;
    s_tag_due = false;

    if (err != ESP_OK)
    {
        /* nothing is forgotten on a guess, and nothing is written over a
           note that could not be read */
        ESP_LOGW(TAG, "which passkey the stored pairings belong to could not "
                 "be read (%s): they are kept", esp_err_to_name(err));
        return;
    }

    s_forget = blm_bonds_stale(job.have, job.tag, passkey);
    s_tag_due = !job.have || s_forget;
}

bool blm_bonds_due(void)
{
    return s_forget || s_tag_due;
}

bool blm_bonds_to_forget(void)
{
    return s_forget;
}

void blm_bonds_settle(int forgotten, bool clean)
{
    if (!clean)
    {
        /* the tag stays the old one, so the next start tries again */
        ESP_LOGW(TAG, "the passkey is a new one, but the stored pairings "
                 "could not all be forgotten (%d went): tried again at the "
                 "next start", forgotten);
        return;
    }

    if (s_forget)
    {
        char what[32];

        snprintf(what, sizeof(what), "%d pairing%s forgotten", forgotten,
                 forgotten == 1 ? "" : "s");
        security_log_event(SECURITY_LOG_BLE_PASSKEY, SECURITY_LOG_VIA_DEVICE, "",
                           what);
    }

    if (s_forget && forgotten > 0)
    {
        ESP_LOGW(TAG, "the Bluetooth passkey is a new one: %d stored "
                 "pairing%s forgotten, every phone pairs again with the new "
                 "passkey", forgotten, forgotten == 1 ? "" : "s");
    }
    else if (s_forget)
    {
        ESP_LOGI(TAG, "the Bluetooth passkey is a new one; no stored pairing "
                 "to forget");
    }

    if (s_tag_due)
    {
        tag_job_t job = { .write = true, .have = false, .tag = s_tag };
        esp_err_t err = flash_jobs_run(tag_job, &job);

        if (err != ESP_OK)
        {
            /* the old tag stays: the next start forgets once more, the
               pairings made until then included */
            ESP_LOGW(TAG, "which passkey the stored pairings belong to could "
                     "not be noted (%s): the next start forgets the stored "
                     "pairings once more", esp_err_to_name(err));
            return;
        }
    }

    s_forget = false;
    s_tag_due = false;
}
