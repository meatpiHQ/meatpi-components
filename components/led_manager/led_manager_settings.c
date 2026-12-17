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
 * @file led_manager_settings.c
 * @brief settings_manager descriptor for led_manager: field-table schema
 *        (source of truth for shape/ranges/defaults) and on_apply (parses
 *        into the boot-applied idle indication + enabled flag; registers
 *        the CLI, settings-gated per standard §6b).
 */
#include <string.h>

#include "settings_manager.h"

#include "led_manager.h" /* led_manager_register_cli (settings-gated) */
#include "led_manager_private.h"
#include "led_manager_bright_core.h"

static const settings_field_t FIELDS[] =
{
    SETTINGS_BOOL("enabled", true),
    SETTINGS_STR_ENUM("idle_mode", "off,solid,blink_slow", "solid"),
    /* startup/idle color rgb(0,204,255): brand cyan (meatpi 2026-07-19) */
    SETTINGS_INT("idle_r", 0, 255, 0),
    SETTINGS_INT("idle_g", 0, 255, 204),
    SETTINGS_INT("idle_b", 0, 255, 255),
    /* 2026-12-16: one global brightness, percent, applied at the output stage
       to every layer (led_manager_bright_core.c: LM_BRIGHT_MIN / MAX /
       DEFAULT, the same 1 / 100 / 100: literals here, the web preview's
       extractor reads numbers). Reboot-to-apply. */
    SETTINGS_INT("brightness", 1, 100, 100),
    SETTINGS_BOOL("cli", true),
    /* 2026-12-15: the status table. Rows top to bottom, the first whose
       `when` holds is shown at the STATUS layer (led_manager_status.c); the
       shape is checked by on_validate (rows hold a nested `when` array). A
       key added with a default: no version bump (the manager fills it).
       Off by default (opt-in): the "Offline" row holds always, so an enabled
       table would take the idle colour away from every existing unit. */
    SETTINGS_BOOL("status_enabled", false),
    SETTINGS_ARRAY_ANY("status", 8, SETTINGS_JSON([
        {"name":"Online","when":[
            {"value":"${status.wifi}","op":"==","val":true},
            {"value":"${status.vpn}","op":"==","val":true}],
         "r":0,"g":255,"b":0,"mode":"solid"},
        {"name":"Wi-Fi, no VPN","when":[
            {"value":"${status.wifi}","op":"==","val":true}],
         "r":255,"g":100,"b":0,"mode":"blink_slow"},
        {"name":"USB device","when":[
            {"value":"${status.usb}","op":"==","val":true}],
         "r":0,"g":255,"b":0,"mode":"blink_slow"},
        {"name":"Offline","when":[],
         "r":255,"g":0,"b":0,"mode":"blink_fast"}])),
};

/* boot-applied settings */
static led_manager_state_t s_idle;
static bool s_enabled;
static bool s_configured;
static int s_brightness = LM_BRIGHT_DEFAULT;

const led_manager_state_t *lm_settings_idle(void)
{
    return &s_idle;
}

bool lm_settings_enabled(void)
{
    return s_enabled;
}

int lm_settings_brightness(void)
{
    return s_brightness;
}

bool lm_settings_is_configured(void)
{
    return s_configured;
}

static esp_err_t on_apply(const cJSON *settings)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(settings,
                                                         "enabled");

    s_enabled = cJSON_IsTrue(item);

    const char *mode = "solid";

    item = cJSON_GetObjectItemCaseSensitive(settings, "idle_mode");

    if (cJSON_IsString(item))
    {
        mode = item->valuestring;
    }

    s_idle.mode = (strcmp(mode, "off") == 0) ? LED_MANAGER_OFF :
                  (strcmp(mode, "blink_slow") == 0) ? LED_MANAGER_BLINK_SLOW :
                  LED_MANAGER_SOLID;

    item = cJSON_GetObjectItemCaseSensitive(settings, "idle_r");
    s_idle.r = (uint8_t)(cJSON_IsNumber(item) ? item->valueint : 0);
    item = cJSON_GetObjectItemCaseSensitive(settings, "idle_g");
    s_idle.g = (uint8_t)(cJSON_IsNumber(item) ? item->valueint : 204);
    item = cJSON_GetObjectItemCaseSensitive(settings, "idle_b");
    s_idle.b = (uint8_t)(cJSON_IsNumber(item) ? item->valueint : 255);

    item = cJSON_GetObjectItemCaseSensitive(settings, "brightness");
    s_brightness = cJSON_IsNumber(item) ? item->valueint : LM_BRIGHT_DEFAULT;

    /* CLI ownership: settings-gated self-registration (reboot-to-apply) */
    if (!cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(settings, "cli")))
    {
        static bool s_cli_registered;

        if (!s_cli_registered && led_manager_register_cli() == ESP_OK)
        {
            s_cli_registered = true;
        }
    }

    s_configured = true;
    return lm_status_apply(settings);
}

static esp_err_t on_validate(const cJSON *settings, char *err, size_t err_len)
{
    esp_err_t rc = lm_bright_check(settings, err, err_len);

    if (rc != ESP_OK)
    {
        return rc;
    }

    return lm_status_check(settings, err, err_len);
}

esp_err_t lm_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name = "led_manager",
        .version = 1,
        .fields = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply = on_apply,
        .on_validate = on_validate,
    };

    return settings_manager_register(&DESC);
}
