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
 * @file http_server_manager_token.c
 * @brief App tokens (GitHub issue #1106, 2026-11-29): the store and the
 *        routes. With the admin password on, the Home Assistant
 *        integration could not reach the device at all: it had no way to
 *        send the password, and keeping the user's password in another
 *        system is what a token is there to avoid. A client that knows the
 *        password asks once for a token (`POST /api/auth/token`), the
 *        device answers with 128 random bits it shows this one time, and
 *        from then on the token is accepted wherever the password is.
 *
 *        The device keeps the SHA-256 of each token under its name, eight
 *        names at most, in NVS (a record of its own, not a setting: it
 *        changes at run time and must hold at once). A new admin password
 *        signs every app out, at once (hsm_tokens_revoke_all). The record
 *        also carries a tag of the password's record the tokens were made
 *        under, so a store that does not belong to the password on hand
 *        (an NVS partition written from outside, a password set by an
 *        older firmware in between) is dropped at boot. The pure rules are
 *        in http_server_manager_token_core.c.
 */
#include "http_server_manager_private.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "psa/crypto.h"

#include "cJSON.h"
#include "flash_jobs.h"

static const char *TAG = "http_server_manager";

#define TOK_NVS_NS  "hsm_auth"
#define TOK_NVS_KEY "tokens"
#define TOK_VERSION 1u
#define TOK_TAG_LEN 16

typedef struct
{
    uint32_t    version;
    uint8_t     pw_tag[TOK_TAG_LEN];  /* of the password they were made under */
    hsm_token_t tokens[HSM_TOKEN_MAX];
} tok_store_t;

static tok_store_t s_store EXT_RAM_BSS_ATTR;
static hsm_token_t s_undo[HSM_TOKEN_MAX] EXT_RAM_BSS_ATTR; /* a failed save */
static uint32_t    s_uses[HSM_TOKEN_MAX];  /* accepted requests since boot */
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;       /* internal: FreeRTOS object */

_Static_assert(TOK_TAG_LEN == HSM_CRED_TAG_LEN, "the record's tag field");
_Static_assert(HSM_TOKEN_HASH_LEN == HSM_SHA256_LEN, "a token's hash");

/* what tied the stored tokens to the admin password while the settings
   file held it in clear (until 2026-12-04) */
static void password_tag_v1(const char *clear, uint8_t out[TOK_TAG_LEN])
{
    char buf[96];
    uint8_t hash[HSM_TOKEN_HASH_LEN];
    int n = snprintf(buf, sizeof(buf), "wican app tokens:%s", clear);

    memset(out, 0, TOK_TAG_LEN);

    if (n > 0 && (size_t)n < sizeof(buf) && hsm_sha256(buf, (size_t)n, hash))
    {
        memcpy(out, hash, TOK_TAG_LEN);
    }

    memset(buf, 0, sizeof(buf));
}

/* ---- the record in NVS (through flash_jobs: the server task's stack is in
        PSRAM, standard 2) ---------------------------------------------------- */

static esp_err_t save_job(void *arg)
{
    (void)arg;

    nvs_handle_t h;
    esp_err_t err = nvs_open(TOK_NVS_NS, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    err = nvs_set_blob(h, TOK_NVS_KEY, &s_store, sizeof(s_store));

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

static esp_err_t load_job(void *arg)
{
    (void)arg;

    nvs_handle_t h;
    size_t len = sizeof(s_store);

    if (nvs_open(TOK_NVS_NS, NVS_READONLY, &h) != ESP_OK)
    {
        return ESP_ERR_NOT_FOUND; /* no token was ever made */
    }

    esp_err_t err = nvs_get_blob(h, TOK_NVS_KEY, &s_store, &len);

    nvs_close(h);

    if (err != ESP_OK || len != sizeof(s_store) ||
        s_store.version != TOK_VERSION)
    {
        memset(&s_store, 0, sizeof(s_store));
        return ESP_ERR_NOT_FOUND;
    }

    return ESP_OK;
}

void hsm_tokens_boot(void)
{
    uint8_t tag[TOK_TAG_LEN];

    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    (void)psa_crypto_init();
    memset(&s_store, 0, sizeof(s_store));
    (void)flash_jobs_run(load_job, NULL);

    /* a name without its end would run past the field wherever it is read */
    for (int i = 0; i < HSM_TOKEN_MAX; i++)
    {
        s_store.tokens[i].name[HSM_TOKEN_NAME_MAX - 1] = '\0';
    }

    int n = hsm_token_count(s_store.tokens);

    hsm_cred_tag(tag);

    if (n == 0)
    {
        return;
    }

    if (memcmp(s_store.pw_tag, tag, TOK_TAG_LEN) != 0)
    {
        /* the one write of this boot path, and only when something changed
           (standard 11) */
        ESP_LOGW(TAG, "the admin password is not the one %d app token(s) "
                 "were made under: revoked", n);
        memset(s_store.tokens, 0, sizeof(s_store.tokens));
        memcpy(s_store.pw_tag, tag, TOK_TAG_LEN);
        (void)flash_jobs_run(save_job, NULL);
        return;
    }

    ESP_LOGI(TAG, "%d app token(s) stored", n);
}

/* ---- the check ------------------------------------------------------------------ */

int hsm_tokens_find_secret(const char *secret)
{
    uint8_t hash[HSM_TOKEN_HASH_LEN];

    /* only what looks like a token is hashed */
    if (s_lock == NULL || secret == NULL || !hsm_token_format_ok(secret) ||
        !hsm_sha256(secret, HSM_TOKEN_LEN, hash))
    {
        return -1;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    int slot = hsm_token_find_hash(s_store.tokens, hash);

    xSemaphoreGive(s_lock);
    return slot;
}

void hsm_tokens_used(int slot)
{
    if (slot >= 0 && slot < HSM_TOKEN_MAX)
    {
        s_uses[slot]++; /* a counter for the list, read without the lock */
    }
}

/* ---- the table's changes: in RAM and in NVS, or not at all ---------------------- */

static esp_err_t store_commit(void)
{
    s_store.version = TOK_VERSION;
    hsm_cred_tag(s_store.pw_tag);

    esp_err_t err = flash_jobs_run(save_job, NULL);

    if (err != ESP_OK)
    {
        memcpy(s_store.tokens, s_undo, sizeof(s_store.tokens));
        ESP_LOGW(TAG, "the app tokens could not be stored: %s",
                 esp_err_to_name(err));
    }

    return err;
}

static esp_err_t tokens_create(const char *name, char out[HSM_TOKEN_LEN + 1])
{
    uint8_t rnd[HSM_TOKEN_HEX / 2];
    uint8_t hash[HSM_TOKEN_HASH_LEN];

    esp_fill_random(rnd, sizeof(rnd));
    hsm_token_format(rnd, out);

    if (s_lock == NULL || !hsm_sha256(out, HSM_TOKEN_LEN, hash))
    {
        return ESP_FAIL;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_undo, s_store.tokens, sizeof(s_undo));

    int slot = hsm_token_put(s_store.tokens, name, hash, (int64_t)time(NULL));
    esp_err_t err = (slot >= 0) ? store_commit() : ESP_ERR_NO_MEM;

    if (err == ESP_OK)
    {
        s_uses[slot] = 0;
    }

    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t hsm_tokens_revoke(const char *name)
{
    if (s_lock == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_undo, s_store.tokens, sizeof(s_undo));

    esp_err_t err = hsm_token_remove(s_store.tokens, name) ? store_commit()
                                                           : ESP_ERR_NOT_FOUND;

    xSemaphoreGive(s_lock);

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "app token '%s' revoked", name);
    }

    return err;
}

int hsm_tokens_revoke_all(void)
{
    if (s_lock == NULL)
    {
        return 0;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    int n = hsm_token_count(s_store.tokens);

    /* the tag follows the new password's record even when no token was
       stored: store_commit() writes it */
    memcpy(s_undo, s_store.tokens, sizeof(s_undo));
    memset(s_store.tokens, 0, sizeof(s_store.tokens));
    memset(s_uses, 0, sizeof(s_uses));

    if (n > 0 && store_commit() != ESP_OK)
    {
        /* the write failed and store_commit() put the table back: gone
           from RAM all the same, and the stored ones carry the tag of the
           old password's record, so the next boot drops them */
        memset(s_store.tokens, 0, sizeof(s_store.tokens));
    }

    xSemaphoreGive(s_lock);

    if (n > 0)
    {
        ESP_LOGI(TAG, "a new admin password: %d app token(s) revoked", n);
    }

    return n;
}

void hsm_tokens_retag_v1(const char *clear)
{
    uint8_t old_tag[TOK_TAG_LEN];
    uint8_t new_tag[TOK_TAG_LEN];

    /* boot, before the tokens are read for use: one task, no lock yet */
    memset(&s_store, 0, sizeof(s_store));

    if (flash_jobs_run(load_job, NULL) != ESP_OK ||
        hsm_token_count(s_store.tokens) == 0)
    {
        return;
    }

    password_tag_v1(clear, old_tag);
    hsm_cred_tag(new_tag);

    if (memcmp(s_store.pw_tag, old_tag, TOK_TAG_LEN) != 0)
    {
        return; /* not that password's tokens: the boot check judges them */
    }

    memcpy(s_store.pw_tag, new_tag, TOK_TAG_LEN);

    esp_err_t err = flash_jobs_run(save_job, NULL);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "the app tokens could not be carried over to the "
                 "password's new record: %s", esp_err_to_name(err));
    }
}

int hsm_tokens_snapshot(hsm_token_t *out, uint32_t *uses)
{
    memset(out, 0, sizeof(hsm_token_t) * HSM_TOKEN_MAX);
    memset(uses, 0, sizeof(uint32_t) * HSM_TOKEN_MAX);

    if (s_lock == NULL)
    {
        return 0;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(out, s_store.tokens, sizeof(hsm_token_t) * HSM_TOKEN_MAX);
    memcpy(uses, s_uses, sizeof(uint32_t) * HSM_TOKEN_MAX);
    xSemaphoreGive(s_lock);
    return hsm_token_count(out);
}

/* ---- the routes ---------------------------------------------------------------- */

static esp_err_t send_json(httpd_req_t *req, const char *status,
                           const char *body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

/* POST /api/auth/token {"name":"..."}: a token for that name, shown once.
 * Only the admin password itself may ask (sent with the request, or a
 * login made with it): a token that could make tokens would outlive its
 * own revocation. */
static esp_err_t token_post_handler(httpd_req_t *req)
{
    hsm_auth_kind_t kind = hsm_request_auth(req, NULL);

    if (kind == HSM_AUTH_OPEN)
    {
        return send_json(req, "409 Conflict",
                         "{\"error\":\"the admin password is off: no token "
                         "is needed\"}");
    }

    if (kind != HSM_AUTH_PASSWORD && kind != HSM_AUTH_SESSION)
    {
        /* an app token, or the link credential of a paired Bluetooth link */
        return send_json(req, "403 Forbidden",
                         "{\"error\":\"an app token cannot create tokens: "
                         "the admin password is needed\"}");
    }

    char body[256];

    if (!hsm_read_body(req, body, sizeof(body)))
    {
        body[0] = '\0';
    }

    char name[HSM_TOKEN_NAME_MAX] = "";
    cJSON *doc = cJSON_Parse(body);
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(doc, "name");

    if (cJSON_IsString(item) && hsm_token_name_ok(item->valuestring))
    {
        snprintf(name, sizeof(name), "%s", item->valuestring);
    }

    cJSON_Delete(doc);

    if (name[0] == '\0')
    {
        return send_json(req, "400 Bad Request",
                         "{\"error\":\"name: 1 to 31 printable characters, "
                         "no double quote, no backslash\"}");
    }

    char token[HSM_TOKEN_LEN + 1];
    esp_err_t err = tokens_create(name, token);

    if (err == ESP_ERR_NO_MEM)
    {
        ESP_LOGW(TAG, "app token '%s' refused: all %d are in use", name,
                 HSM_TOKEN_MAX);
        return send_json(req, "507 Insufficient Storage",
                         "{\"error\":\"all 8 tokens are in use: revoke one "
                         "first\"}");
    }

    if (err != ESP_OK)
    {
        return send_json(req, "500 Internal Server Error",
                         "{\"error\":\"the token could not be stored\"}");
    }

    char out[HSM_TOKEN_NAME_MAX + HSM_TOKEN_LEN + 32];

    ESP_LOGI(TAG, "app token '%s' created", name);
    hsm_security_note_req(HTTP_SECURITY_TOKEN_CREATED, req, name);
    snprintf(out, sizeof(out), "{\"name\":\"%s\",\"token\":\"%s\"}", name,
             token);
    return send_json(req, "200 OK", out);
}

/* GET /api/auth/tokens: the names, never a secret */
static esp_err_t tokens_get_handler(httpd_req_t *req)
{
    hsm_token_t table[HSM_TOKEN_MAX];
    uint32_t uses[HSM_TOKEN_MAX];
    char body[1024];
    int n;

    (void)hsm_tokens_snapshot(table, uses);
    n = snprintf(body, sizeof(body), "{\"auth_enabled\":%s,\"cap\":%d,"
                 "\"tokens\":[", hsm_auth_enabled() ? "true" : "false",
                 HSM_TOKEN_MAX);

    bool first = true;

    for (int i = 0; i < HSM_TOKEN_MAX && n > 0 && (size_t)n < sizeof(body); i++)
    {
        if (table[i].name[0] == '\0')
        {
            continue;
        }

        n += snprintf(body + n, sizeof(body) - (size_t)n,
                      "%s{\"name\":\"%s\",\"created\":%lld,\"uses\":%lu}",
                      first ? "" : ",", table[i].name,
                      (long long)table[i].created, (unsigned long)uses[i]);
        first = false;
    }

    if (n <= 0 || (size_t)n + 3 > sizeof(body))
    {
        return send_json(req, "500 Internal Server Error",
                         "{\"error\":\"the list does not fit\"}");
    }

    snprintf(body + n, sizeof(body) - (size_t)n, "]}");
    return send_json(req, "200 OK", body);
}

/* DELETE /api/auth/token?name=...: with the admin password any token, with
 * a token only itself (an app that is removed takes its own token along) */
static esp_err_t token_delete_handler(httpd_req_t *req)
{
    int slot = -1;
    hsm_auth_kind_t kind = hsm_request_auth(req, &slot);
    char query[160] = "";
    char name[128] = "";

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "name", name, sizeof(name)) != ESP_OK)
    {
        name[0] = '\0';
    }

    hsm_token_unescape(name);

    if (!hsm_token_name_ok(name))
    {
        return send_json(req, "400 Bad Request",
                         "{\"error\":\"?name=<the token's name>\"}");
    }

    if (kind == HSM_AUTH_LINK)
    {
        /* a paired Bluetooth link is no admin password: an app that pairs
           must not sign the owner's other apps out */
        return send_json(req, "403 Forbidden",
                         "{\"error\":\"the admin password is needed to "
                         "revoke a token\"}");
    }

    if (kind == HSM_AUTH_TOKEN)
    {
        hsm_token_t table[HSM_TOKEN_MAX];
        uint32_t uses[HSM_TOKEN_MAX];

        (void)hsm_tokens_snapshot(table, uses);

        if (slot < 0 || strcmp(table[slot].name, name) != 0)
        {
            return send_json(req, "403 Forbidden",
                             "{\"error\":\"an app token can revoke only "
                             "itself\"}");
        }
    }

    esp_err_t err = hsm_tokens_revoke(name);

    if (err == ESP_OK)
    {
        hsm_security_note_req(HTTP_SECURITY_TOKEN_REVOKED, req, name);
    }

    if (err == ESP_ERR_NOT_FOUND)
    {
        return send_json(req, "404 Not Found",
                         "{\"error\":\"no token of that name\"}");
    }

    if (err != ESP_OK)
    {
        return send_json(req, "500 Internal Server Error",
                         "{\"error\":\"the change could not be stored\"}");
    }

    return send_json(req, "200 OK", "{\"ok\":true}");
}

esp_err_t hsm_tokens_register_routes(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/auth/token", .method = HTTP_POST,
          .handler = token_post_handler },
        { .uri = "/api/auth/token", .method = HTTP_DELETE,
          .handler = token_delete_handler },
        { .uri = "/api/auth/tokens", .method = HTTP_GET,
          .handler = tokens_get_handler },
    };

    return http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));
}
