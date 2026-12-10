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
 * @file log_manager_levels.c
 * @brief The level table: every component registers its TAG and default
 *        level here; a wildcard level set puts the quiet tags back.
 */
#include "log_manager.h"

#include <string.h>

#include "esp_attr.h"
#include "sdkconfig.h"

static const char *TAG = "log_manager";

/* §12 bounded registry: every component registers its TAG here, and a few
   register a second, quieter one for a stack they wrap. 32 was full by
   2026-11 (56 registrants in the tree) and said nothing: the registrants
   past it lost their level without a line. PSRAM, 36 B a slot. */
#define LM_MAX_LEVELS  96

typedef struct
{
    char            name[32];
    esp_log_level_t level;
} lm_level_slot_t;

static lm_level_slot_t s_levels[LM_MAX_LEVELS] EXT_RAM_BSS_ATTR; /* PSRAM (§2) */
static size_t s_level_count;

esp_err_t log_manager_register(const log_descriptor_t *desc)
{
    if (desc == NULL || desc->name == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_level_count >= LM_MAX_LEVELS)
    {
        /* §12: loud, and latched by the boot_errors net */
        ESP_LOGE(TAG, "level table full (%d): '%s' not registered",
                 LM_MAX_LEVELS, desc->name);
        return ESP_ERR_NO_MEM;
    }

    lm_level_slot_t *slot = &s_levels[s_level_count++];

    strncpy(slot->name, desc->name, sizeof(slot->name) - 1);
    slot->name[sizeof(slot->name) - 1] = '\0';
    slot->level = desc->default_level;
    esp_log_level_set(slot->name, desc->default_level);
    return ESP_OK;
}

/**
 * Put the quiet tags back after a level was set for "*".
 *
 * IDF empties its per-tag list on a wildcard set, so every level a
 * descriptor applied is gone after it: after the one the settings apply
 * at boot (settings_manager_start() comes after every _init()) and after
 * one an operator sends at runtime. For a descriptor at INFO that changes
 * nothing. A descriptor BELOW INFO is a deliberate quieting of a tag that
 * logs per operation (a vendored stack, an IDF client): it holds until
 * someone raises that tag by name, and a wildcard quieter than it wins.
 */
static void lm_keep_quiet_tags(esp_log_level_t wildcard_level)
{
    for (size_t i = 0; i < s_level_count; i++)
    {
        if (s_levels[i].level < ESP_LOG_INFO &&
            s_levels[i].level < wildcard_level)
        {
            esp_log_level_set(s_levels[i].name, s_levels[i].level);
        }
    }
}

esp_err_t log_manager_set_level(const char *name, esp_log_level_t level)
{
    if (name == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    esp_log_level_set(name, level); /* ephemeral: not persisted (§9.4) */

    if (strcmp(name, "*") == 0)
    {
        lm_keep_quiet_tags(level);
    }

    return ESP_OK;
}

void log_manager_levels_capacity(size_t *used, size_t *cap)
{
    if (used != NULL)
    {
        *used = s_level_count;
    }

    if (cap != NULL)
    {
        *cap = LM_MAX_LEVELS;
    }
}
