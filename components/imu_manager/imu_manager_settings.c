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
 * @file imu_manager_settings.c
 * @brief settings_manager descriptor for imu_manager: field-table schema
 *        (source of truth for shape/ranges/defaults), on_apply (parses into
 *        the boot-applied config read through the imu_settings_* getters),
 *        on_migrate (delegates to the pure imu_settings_migrate:
 *        imu_manager_migrate.c, host-tested).
 */
#include <stdlib.h>

#include "settings_manager.h"

#include "imu_manager.h" /* imu_manager_register_cli (settings-gated) */

#include "imu_manager_private.h"

static const settings_field_t FIELDS[] =
{
    SETTINGS_BOOL("enabled", true),
    SETTINGS_BOOL("smd", true),               /* sustained -> activity    */
    /* meatpi 2026-09-07: the IMU stays on, but anything a user reads as
       sleep/wake related ships OFF and must not be twitchy once enabled,
       WoM defaults to off with a real-bump threshold; the web UI flags an
       enabled WoM on the Power Saving page (it only publishes imu.bump,
       it does NOT wake the device from sleep_manager's light sleep) */
    SETTINGS_BOOL("wom", false),              /* bumps -> events          */
    SETTINGS_INT("smd_sensitivity", 0, 4, 0), /* 0 = most sensitive       */
    SETTINGS_INT("wom_threshold", 1, 255, 32),/* 1 LSB ~= 3.9 mg; 32 ~ 125 mg */
    SETTINGS_INT("stationary_s", 1, 3600, 3),
    SETTINGS_BOOL("cli", true),
    /* the live data (2026-12-16): the gyro, samples at a fixed rate, the
       streams /ws/imu and Bluetooth FFF9. Keys with defaults, so a stored
       document of version 3 is filled up and no version moves. The numbers
       are the steps the chip has, hence lists */
    SETTINGS_BOOL("live", false),
    SETTINGS_STR_ENUM("live_rate", "25,50,100,200", "50"),       /* per s */
    SETTINGS_STR_ENUM("gyro_range", "250,500,1000,2000", "500"), /* deg/s */
    SETTINGS_STR_ENUM("accel_range", "2,4,8,16", "2"),           /* g     */
};

static imu_settings_t s_config; /* boot-applied settings */
static bool s_configured;

const imu_settings_t *imu_settings_config(void)
{
    return &s_config;
}

bool imu_settings_is_configured(void)
{
    return s_configured;
}

/** A list setting's number; @p def when it is not there. */
static int list_number(const cJSON *settings, const char *key, int def)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(settings, key);

    return cJSON_IsString(item) ? atoi(item->valuestring) : def;
}

static esp_err_t on_apply(const cJSON *settings)
{
    imu_settings_t *c = &s_config;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(settings,
                                                         "enabled");

    c->enabled = cJSON_IsTrue(item);
    item = cJSON_GetObjectItemCaseSensitive(settings, "smd");
    c->smd = cJSON_IsTrue(item);
    item = cJSON_GetObjectItemCaseSensitive(settings, "wom");
    c->wom = cJSON_IsTrue(item);
    item = cJSON_GetObjectItemCaseSensitive(settings, "smd_sensitivity");
    c->smd_sensitivity =
        (uint8_t)(cJSON_IsNumber(item) ? item->valueint : 0);
    item = cJSON_GetObjectItemCaseSensitive(settings, "wom_threshold");
    c->wom_threshold = (uint8_t)(cJSON_IsNumber(item) ? item->valueint : 8);
    item = cJSON_GetObjectItemCaseSensitive(settings, "stationary_s");
    c->stationary_ms =
        1000u * (uint32_t)(cJSON_IsNumber(item) ? item->valueint : 3);
    item = cJSON_GetObjectItemCaseSensitive(settings, "live");
    c->live = cJSON_IsTrue(item);
    c->live_rate = (uint8_t)list_number(settings, "live_rate", 50);
    c->gyro_range = (uint16_t)list_number(settings, "gyro_range", 500);
    c->accel_range = (uint8_t)list_number(settings, "accel_range", 2);

    /* CLI ownership: settings-gated self-registration (reboot-to-apply) */
    if (!cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(settings, "cli")))
    {
        static bool s_cli_registered;

        if (!s_cli_registered && imu_manager_register_cli() == ESP_OK)
        {
            s_cli_registered = true;
        }
    }

    s_configured = true;
    return ESP_OK;
}

static esp_err_t on_migrate(uint32_t from_version, cJSON *settings)
{
    return imu_settings_migrate(from_version, settings);
}

esp_err_t imu_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name = "imu_manager",
        .version = 3, /* v1 WoM-only; v2 SMD-only; v3 both + enables */
        .fields = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply = on_apply,
        .on_migrate = on_migrate,
    };

    return settings_manager_register(&DESC);
}
