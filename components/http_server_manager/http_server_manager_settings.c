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
 * @file http_server_manager_settings.c
 * @brief settings_manager descriptor for http_server_manager: the switch
 *        of the admin password (`auth_enabled`, off by default; when on,
 *        every inbound HTTP request and WebSocket handshake must show the
 *        password, an app token or a login session). Reboot-to-apply like
 *        all settings.
 *
 *        Version 2 (2026-12-04): the password is no setting any more. In
 *        version 1 the file held it in clear (`auth_password`); the device
 *        now keeps a salted hash in a record of its own
 *        (http_server_manager_cred.c) and a new password is set with
 *        `POST /api/auth/password`. The step from version 1 makes that
 *        record from the stored password and takes the password out of the
 *        file.
 *
 *        Version 3 (2026-12-05): `https` (the HTTPS server, on) and
 *        `plain_http` (what a request in clear from the home network gets:
 *        `serve` or `redirect`). Two new keys that take their defaults in
 *        a stored file of version 2: nothing to carry over.
 *
 *        Where the product makes the password mandatory
 *        (http_server_manager_set_password_mandatory()) the switch has no
 *        say. A stored `auth_enabled` false is still read and written
 *        without complaint: every unit that never had a password holds it,
 *        and so does every backup of one.
 */
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"

#include "settings_manager.h"

#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

static const char *TAG = "http_server_manager";

static const settings_field_t FIELDS[] =
{
    /* the gate switch: off = open device (the historic behavior) */
    SETTINGS_BOOL("auth_enabled", false),
    /* version 3 (2026-12-05): the HTTPS server beside the one in clear */
    SETTINGS_BOOL("https", true),
    /* a request in clear from the home network or the VPN: served, or sent
       on to https. The unit itself, its own access point and the USB link
       are served in clear whatever this says */
    SETTINGS_STR_ENUM("plain_http", "serve,redirect", "serve"),
};

static bool s_enabled;
/* the product's rule, set once before the start */
static bool s_mandatory EXT_RAM_BSS_ATTR;
/* the setup window: the one prefix that answers */
static char s_only[24] EXT_RAM_BSS_ATTR;
static bool s_applied;   /* the boot apply ran: a later migration is a
                            backup being restored, not the boot pass */

void http_server_manager_set_password_mandatory(bool mandatory)
{
    s_mandatory = mandatory;
}

bool hsm_auth_mandatory(void)
{
    return s_mandatory;
}

esp_err_t http_server_manager_serve_only(const char *prefix)
{
    if (prefix == NULL || prefix[0] == '\0')
    {
        s_only[0] = '\0';
        return ESP_OK;
    }

    size_t n = strlen(prefix);

    if (prefix[0] != '/' || prefix[n - 1] != '/' || n >= sizeof(s_only))
    {
        return ESP_ERR_INVALID_ARG;
    }

    memcpy(s_only, prefix, n + 1);
    ESP_LOGW(TAG, "the setup window: only the page and the routes under %s "
             "answer", s_only);
    return ESP_OK;
}

const char *hsm_only_prefix(void)
{
    return s_only[0] != '\0' ? s_only : NULL;
}

bool hsm_auth_enabled(void)
{
    return hsm_ask(s_mandatory, s_enabled, hsm_cred_present()) ==
           HSM_ASK_CREDENTIAL;
}

bool hsm_auth_first(void)
{
    return hsm_ask(s_mandatory, s_enabled, hsm_cred_present()) ==
           HSM_ASK_FIRST;
}

static esp_err_t on_validate(const cJSON *settings, char *err,
                             size_t err_len)
{
    return hsm_settings_check(settings, err, err_len);
}

/* Version 1 -> 2 (the document's part is hsm_settings_migrate, pure and
 * host-tested). The settings manager calls this at boot for a stored file
 * of version 1, and when a backup of version 1 is restored (a dry run
 * included). Only the boot pass may touch the record: there the password
 * becomes the record BEFORE the manager writes the file without it, and a
 * power cut in between repeats the step with the same outcome. A restored
 * backup of version 1 loses its `auth_password`: the device keeps the
 * password it has (README "A backup does not hold the admin password"). */
static esp_err_t on_migrate(uint32_t from_version, cJSON *settings)
{
    char clear[HSM_PW_MAX + 1];
    esp_err_t err = hsm_settings_migrate(from_version, settings, clear,
                                         sizeof(clear));

    if (err == ESP_ERR_INVALID_SIZE)
    {
        /* longer than version 1 could store: no password of this device */
        ESP_LOGW(TAG, "the settings file held a password longer than %d "
                 "bytes: it is not carried over", HSM_PW_MAX);
        err = ESP_OK;
    }

    if (err == ESP_OK && clear[0] != '\0' && !s_applied)
    {
        esp_err_t kept = hsm_cred_import_v1(clear);

        if (kept == ESP_OK)
        {
            hsm_tokens_retag_v1(clear);
            ESP_LOGI(TAG, "the admin password of the settings file is now "
                     "a salted hash in a record of its own");
        }
        else
        {
            /* no way back: the manager stores the migrated file or the
               defaults, neither holds the password */
            ESP_LOGW(TAG, "the admin password of the settings file could "
                     "not be carried over (%s): set it again",
                     esp_err_to_name(kept));
        }
    }

    memset(clear, 0, sizeof(clear));
    return err;
}

static esp_err_t on_apply(const cJSON *settings)
{
    s_enabled = cJSON_IsTrue(
        cJSON_GetObjectItemCaseSensitive(settings, "auth_enabled"));
    s_applied = true;

    const cJSON *https = cJSON_GetObjectItemCaseSensitive(settings, "https");
    const cJSON *plain = cJSON_GetObjectItemCaseSensitive(settings,
                                                          "plain_http");

    /* read at the server's start, which follows the boot's apply pass */
    hsm_tls_configure(!cJSON_IsFalse(https),
                      cJSON_IsString(plain) && plain->valuestring != NULL &&
                          strcmp(plain->valuestring, "redirect") == 0);

    /* the password's record, then the app tokens (2026-11-29, issue
       #1106): tokens made under another password are dropped there */
    hsm_cred_boot();
    hsm_tokens_boot();
    hsm_login_boot();

    if (s_mandatory && !hsm_cred_present())
    {
        ESP_LOGW(TAG, "no admin password is stored: the page asks for one, "
                 "every other request is refused until it is set");
    }
    else if (s_enabled && !hsm_cred_present())
    {
        ESP_LOGW(TAG, "\"Require a password\" is on and no password is "
                 "stored: the device is open until one is set");
    }

    /* the `http` console command (2026-10-31): registered once, at the
       boot apply; no `cli` switch here, the command is read-only */
    static bool s_cli_registered;

    if (!s_cli_registered && hsm_register_cli() == ESP_OK)
    {
        s_cli_registered = true;
    }

    return ESP_OK;
}

esp_err_t hsm_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name = "http_server_manager",
        .version = 3,
        .fields = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply = on_apply,
        .on_validate = on_validate,
        .on_migrate = on_migrate,
    };

    return settings_manager_register(&DESC);
}
