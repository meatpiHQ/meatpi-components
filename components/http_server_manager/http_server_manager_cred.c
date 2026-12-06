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
 * @file http_server_manager_cred.c
 * @brief The admin password's record (2026-12-04, the EU cybersecurity
 *        list's item E1). The device keeps a salt and the PBKDF2-HMAC-
 *        SHA256 of the password, in NVS (namespace `hsm_auth`, key
 *        `admin`), and the password itself nowhere. Until then the
 *        password stood in clear in the component's settings file.
 *
 *        Not a setting: a new password holds at once, without a restart,
 *        and a settings file (and so a backup) never carries it. The
 *        record is written through flash_jobs: the server task's stack is
 *        in PSRAM.
 *
 *        What a right password costs after its first use: one SHA-256. A
 *        keyed digest of it (the key is 32 random bytes of this boot) is
 *        kept in RAM, so a client that sends the password with every
 *        request does not pay the derivation every time. A wrong password
 *        always pays it, and the gate counts it (session.c).
 */
#include "http_server_manager_private.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "psa/crypto.h"

#include "flash_jobs.h"

static const char *TAG = "http_server_manager";

#define CRED_NVS_NS  "hsm_auth"
#define CRED_NVS_KEY "admin"

static hsm_cred_t s_cred EXT_RAM_BSS_ATTR;  /* version 0 = no record */
static hsm_cred_t s_write EXT_RAM_BSS_ATTR; /* what save_job stores  */
static uint8_t    s_fast_key[HSM_SHA256_LEN] EXT_RAM_BSS_ATTR;
static uint8_t    s_fast[HSM_SHA256_LEN] EXT_RAM_BSS_ATTR;
static bool       s_fast_set EXT_RAM_BSS_ATTR;
static uint32_t   s_last_ms EXT_RAM_BSS_ATTR;

static bool cred_sane(const hsm_cred_t *c)
{
    return c->version == HSM_CRED_VERSION &&
           c->iterations >= HSM_CRED_ITER_MIN &&
           c->iterations <= HSM_CRED_ITER_MAX;
}

static esp_err_t save_job(void *arg)
{
    (void)arg;

    nvs_handle_t h;
    esp_err_t err = nvs_open(CRED_NVS_NS, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    err = nvs_set_blob(h, CRED_NVS_KEY, &s_write, sizeof(s_write));

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

static esp_err_t load_job(void *arg)
{
    hsm_cred_t *out = arg;
    nvs_handle_t h;
    size_t len = sizeof(*out);

    if (nvs_open(CRED_NVS_NS, NVS_READONLY, &h) != ESP_OK)
    {
        return ESP_ERR_NOT_FOUND; /* nothing was ever stored there */
    }

    esp_err_t err = nvs_get_blob(h, CRED_NVS_KEY, out, &len);

    nvs_close(h);
    return (err == ESP_OK && len == sizeof(*out)) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static void cred_load(void)
{
    hsm_cred_t got;

    memset(&got, 0, sizeof(got));
    (void)psa_crypto_init();

    if (flash_jobs_run(load_job, &got) == ESP_OK && cred_sane(&got))
    {
        s_cred = got;
    }
    else
    {
        memset(&s_cred, 0, sizeof(s_cred));
    }
}

void hsm_cred_boot(void)
{
    cred_load();
    esp_fill_random(s_fast_key, sizeof(s_fast_key));
    s_fast_set = false;

    if (hsm_cred_present())
    {
        ESP_LOGI(TAG, "the admin password is stored as a salted hash "
                 "(PBKDF2-HMAC-SHA256, %lu rounds)",
                 (unsigned long)s_cred.iterations);
    }
}

bool hsm_cred_present(void)
{
    return s_cred.version == HSM_CRED_VERSION;
}

/** The keyed digest of @p secret under this boot's key. */
static bool fast_digest(const char *secret, uint8_t out[HSM_SHA256_LEN])
{
    uint8_t buf[HSM_SHA256_LEN + 160];
    size_t n = strlen(secret);

    if (n > sizeof(buf) - HSM_SHA256_LEN)
    {
        return false;
    }

    memcpy(buf, s_fast_key, HSM_SHA256_LEN);
    memcpy(buf + HSM_SHA256_LEN, secret, n);

    bool ok = hsm_sha256(buf, HSM_SHA256_LEN + n, out);

    memset(buf, 0, sizeof(buf));
    return ok;
}

static bool derive(const hsm_cred_t *c, const char *secret,
                   uint8_t out[HSM_SHA256_LEN])
{
    int64_t t0 = esp_timer_get_time();
    bool ok = hsm_pbkdf2_sha256(secret, c->salt, sizeof(c->salt),
                                c->iterations, out);

    s_last_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    return ok;
}

bool hsm_cred_check(const char *secret)
{
    uint8_t fast[HSM_SHA256_LEN];
    uint8_t hash[HSM_SHA256_LEN];

    if (!hsm_cred_present() || secret == NULL || secret[0] == '\0' ||
        !fast_digest(secret, fast))
    {
        return false;
    }

    if (s_fast_set && hsm_flat_equal(fast, s_fast, sizeof(fast)))
    {
        return true;
    }

    if (!derive(&s_cred, secret, hash) ||
        !hsm_flat_equal(hash, s_cred.hash, sizeof(hash)))
    {
        return false;
    }

    memcpy(s_fast, fast, sizeof(s_fast));
    s_fast_set = true;
    return true;
}

esp_err_t hsm_cred_set(const char *password)
{
    hsm_cred_t next;

    if (hsm_password_rule(password) != NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(&next, 0, sizeof(next));
    next.version = HSM_CRED_VERSION;
    next.iterations = HSM_CRED_ITER;
    esp_fill_random(next.salt, sizeof(next.salt));
    (void)psa_crypto_init();

    if (!derive(&next, password, next.hash))
    {
        return ESP_FAIL;
    }

    s_write = next;

    esp_err_t err = flash_jobs_run(save_job, NULL);

    memset(&s_write, 0, sizeof(s_write));

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "the admin password could not be stored: %s",
                 esp_err_to_name(err));
        return err;
    }

    s_cred = next;
    s_fast_set = false;
    return ESP_OK;
}

static esp_err_t erase_job(void *arg)
{
    (void)arg;

    nvs_handle_t h;
    esp_err_t err = nvs_open(CRED_NVS_NS, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    err = nvs_erase_key(h, CRED_NVS_KEY);

    if (err == ESP_ERR_NVS_NOT_FOUND)
    {
        err = ESP_OK; /* nothing stored is what was asked for */
    }

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

esp_err_t hsm_cred_clear(void)
{
    esp_err_t err = flash_jobs_run(erase_job, NULL);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "the admin password could not be removed: %s",
                 esp_err_to_name(err));
        return err;
    }

    memset(&s_cred, 0, sizeof(s_cred));
    memset(s_fast, 0, sizeof(s_fast));
    s_fast_set = false;
    return ESP_OK;
}

esp_err_t hsm_cred_import_v1(const char *clear)
{
    hsm_cred_t next;
    uint8_t hash[HSM_SHA256_LEN];

    if (clear == NULL || clear[0] == '\0' || strlen(clear) > HSM_PW_MAX)
    {
        return ESP_ERR_INVALID_ARG;
    }

    cred_load();

    /* the step is repeated when the power went between this write and the
       settings file's: the record on hand already is this password */
    if (hsm_cred_present() && derive(&s_cred, clear, hash) &&
        hsm_flat_equal(hash, s_cred.hash, sizeof(hash)))
    {
        return ESP_OK;
    }

    /* a password of that firmware may be shorter than today's rule asks
       (4 characters were enough): it is kept as it is */
    memset(&next, 0, sizeof(next));
    next.version = HSM_CRED_VERSION;
    next.iterations = HSM_CRED_ITER;
    esp_fill_random(next.salt, sizeof(next.salt));

    if (!derive(&next, clear, next.hash))
    {
        return ESP_FAIL;
    }

    s_write = next;

    esp_err_t err = flash_jobs_run(save_job, NULL);

    memset(&s_write, 0, sizeof(s_write));

    if (err == ESP_OK)
    {
        s_cred = next;
    }

    return err;
}

void hsm_cred_tag(uint8_t out[HSM_CRED_TAG_LEN])
{
    static const char LABEL[] = "wican app tokens v2:";
    uint8_t buf[sizeof(LABEL) + HSM_CRED_SALT_LEN + HSM_SHA256_LEN];
    uint8_t hash[HSM_SHA256_LEN];

    memset(out, 0, HSM_CRED_TAG_LEN);

    if (!hsm_cred_present())
    {
        return;
    }

    memcpy(buf, LABEL, sizeof(LABEL));
    memcpy(buf + sizeof(LABEL), s_cred.salt, HSM_CRED_SALT_LEN);
    memcpy(buf + sizeof(LABEL) + HSM_CRED_SALT_LEN, s_cred.hash,
           HSM_SHA256_LEN);

    if (hsm_sha256(buf, sizeof(buf), hash))
    {
        memcpy(out, hash, HSM_CRED_TAG_LEN);
    }
}

void hsm_cred_info(uint32_t *iterations, uint32_t *last_ms)
{
    if (iterations != NULL)
    {
        *iterations = hsm_cred_present() ? s_cred.iterations : 0;
    }

    if (last_ms != NULL)
    {
        *last_ms = s_last_ms;
    }
}
