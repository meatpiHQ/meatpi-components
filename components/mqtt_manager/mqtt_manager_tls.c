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
 * @file mqtt_manager_tls.c
 * @brief The mqtts:// verification material for the esp-mqtt client
 *        configuration: a cert_manager set (CA + optional client cert and
 *        key = mutual TLS), else a raw ca_file read into one PSRAM buffer,
 *        else the built-in certificate bundle. Split out of mqtt_manager.c
 *        on 2026-10-27 (the file passed 700 lines with the pre-restart
 *        hook). Since 2026-12-08 the CA reaches the client through
 *        cert_manager's certificate check (the hook below), which applies
 *        the date rule of a unit whose clock is not set and keeps why a
 *        certificate was refused (mm_tls_refusal).
 */
#include <stddef.h>
#include <stdint.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mqtt_client.h"

#include "cert_manager.h"
#include "filesystem.h"
#include "mqtt_manager_private.h"

static const char *TAG = "mqtt_manager";

#define MM_CA_PEM_MAX 8192 /* a raw ca_file, PEM, in PSRAM */

static char *s_ca_pem; /* PSRAM, loaded once at start when ca_file set */

/* the CA the broker is verified with, parsed once at start and kept for
   the life of the firmware (the client reconnects with it); NULL = the
   built-in bundle */
static const void *s_chain;

/** esp-tls's `crt_bundle_attach` for the broker connection. It runs on
 *  esp-mqtt's own task at every connect, so the CA is given here and not
 *  named per task. */
static esp_err_t attach_trust(void *conf)
{
    cert_manager_trust(NULL); /* forget what the last connect's check found */
    return cert_manager_attach_chain(conf, s_chain);
}

const char *mm_tls_refusal(int tls_code)
{
    /* the TLS library's flags, as numbers (MBEDTLS_X509_BADCERT_*); read
       on esp-mqtt's task, the one that connected */
    uint32_t flags = cert_manager_check_flags();

    /* -0x2700: the certificate check said no. -0x3000: the built-in
       bundle's own callback did (no root of its own signed the chain) */
    if (tls_code != 0x2700 && tls_code != 0x3000)
    {
        return NULL;
    }

    if ((flags & 0x0008u) != 0)
    {
        return "is not signed by a CA the unit trusts for the broker";
    }

    if ((flags & 0x0004u) != 0)
    {
        return "is for another name than the one in the address";
    }

    if ((flags & 0x0001u) != 0)
    {
        return "has expired";
    }

    if ((flags & 0x0200u) != 0)
    {
        return "is not valid yet by the unit's clock";
    }

    return "was not accepted";
}

/** mqtts:// verification, priority order: a cert_manager SET (CA +
 *  optional client cert/key = mutual TLS) > a raw ca_file > the built-in
 *  certificate bundle. */
void mm_configure_tls(esp_mqtt_client_config_t *cfg)
{
    const mm_config_t *mc = mm_settings_config();

    cfg->broker.verification.crt_bundle_attach = attach_trust;
    s_chain = NULL;

    if (mc->cert_set[0] != '\0')
    {
        s_chain = cert_manager_ca_chain(mc->cert_set);

        if (s_chain != NULL)
        {
            const char *ccert;
            const char *ckey;
            size_t ccert_len;
            size_t ckey_len;

            if (cert_manager_get(mc->cert_set, CERT_MANAGER_CLIENT_CERT,
                                 &ccert, &ccert_len) == ESP_OK &&
                cert_manager_get(mc->cert_set, CERT_MANAGER_CLIENT_KEY,
                                 &ckey, &ckey_len) == ESP_OK)
            {
                cfg->credentials.authentication.certificate = ccert;
                cfg->credentials.authentication.certificate_len =
                    ccert_len;
                cfg->credentials.authentication.key = ckey;
                cfg->credentials.authentication.key_len = ckey_len;
                ESP_LOGI(TAG, "mutual TLS via cert set '%s'",
                         mc->cert_set);
            }
            else
            {
                ESP_LOGI(TAG, "server-auth TLS via cert set '%s'",
                         mc->cert_set);
            }

            return;
        }

        /* a CA that is there and cannot be read never comes here: its
           chain trusts no server (cert_manager_ca_chain) */
        ESP_LOGW(TAG, "cert_set '%s' is missing or holds no CA; falling "
                      "back", mc->cert_set);
    }

    if (mc->ca_file[0] != '\0')
    {
        size_t len = 0;

        if (s_ca_pem == NULL)
        {
            s_ca_pem = heap_caps_malloc(MM_CA_PEM_MAX, MALLOC_CAP_SPIRAM |
                                                       MALLOC_CAP_8BIT);
        }

        if (s_ca_pem != NULL &&
            filesystem_read(mc->ca_file, s_ca_pem, MM_CA_PEM_MAX - 1,
                            &len) == ESP_OK)
        {
            s_ca_pem[len] = '\0';
            s_chain = cert_manager_parse_ca(s_ca_pem, len + 1);
        }

        if (s_chain != NULL)
        {
            return; /* a file that does not parse: no broker passes */
        }

        ESP_LOGW(TAG, "ca_file '%s' cannot be loaded; using the "
                      "certificate bundle", mc->ca_file);
    }
}
