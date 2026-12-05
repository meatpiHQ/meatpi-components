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
 *
 *        A second note beside it (key "was_on", 2026-12-05): whether
 *        Bluetooth was on at the last start. The start that follows the
 *        owner switching it on is the one that opens the pairing window,
 *        and the settings do not say which start that is. Written when it
 *        changes: once when Bluetooth is switched on, once when off. A
 *        device that never had Bluetooth on writes nothing.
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
#define BONDS_NVS_ON  "was_on"

static bool s_forget EXT_RAM_BSS_ATTR;  /* the stored pairings are of another passkey */
static bool s_tag_due EXT_RAM_BSS_ATTR; /* this boot's tag is not the stored one */
static uint32_t s_tag EXT_RAM_BSS_ATTR; /* blm_bond_key_tag of this boot's passkey */
static bool s_first_on EXT_RAM_BSS_ATTR; /* the first start with Bluetooth on */

typedef struct
{
    const char *key;      /* BONDS_NVS_KEY or BONDS_NVS_ON                 */
    bool     write;
    bool     have;        /* read: the key was there                       */
    uint32_t tag;         /* the key's value                               */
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
        err = nvs_set_u32(h, job->key, job->tag);

        if (err == ESP_OK)
        {
            err = nvs_commit(h);
        }
    }
    else
    {
        err = nvs_get_u32(h, job->key, &job->tag);
        job->have = (err == ESP_OK);

        if (err == ESP_ERR_NVS_NOT_FOUND)
        {
            err = ESP_OK;
        }
    }

    nvs_close(h);
    return err;
}

/** Brings the note of the last start to @p on. Returns whether Bluetooth
 *  comes on with this start (the note said off, or there was none). A note
 *  that cannot be read changes nothing and opens nothing. */
static bool note_on(bool on)
{
    tag_job_t job = { .key = BONDS_NVS_ON, .write = false, .have = false, .tag = 0 };
    esp_err_t err = flash_jobs_run(tag_job, &job);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "whether Bluetooth was on at the last start could not be "
                 "read (%s)", esp_err_to_name(err));
        return false;
    }

    bool was = job.have && job.tag != 0;

    if (was == on)
    {
        return false; /* also: off, and never on (nothing is written) */
    }

    job.write = true;
    job.tag = on ? 1 : 0;
    err = flash_jobs_run(tag_job, &job);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "that Bluetooth is %s now could not be noted (%s)",
                 on ? "on" : "off", esp_err_to_name(err));
    }

    return on;
}

bool blm_bonds_first_on(void)
{
    return s_first_on;
}

void blm_bonds_off(void)
{
    s_first_on = false;
    (void)note_on(false);
}

void blm_bonds_boot(uint32_t passkey)
{
    tag_job_t job = { .key = BONDS_NVS_KEY, .write = false, .have = false, .tag = 0 };
    esp_err_t err = flash_jobs_run(tag_job, &job);

    s_tag = blm_bond_key_tag(passkey);
    s_forget = false;
    s_tag_due = false;
    s_first_on = note_on(true);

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
        tag_job_t job = { .key = BONDS_NVS_KEY, .write = true, .have = false,
                          .tag = s_tag };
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
