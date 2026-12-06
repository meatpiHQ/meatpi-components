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
 * @file api_http.c
 * @brief Lifecycle, shared HTTP helpers, and the settings routes
 *        (the /api/settings surface: settings_manager/HTTP_API.md).
 */
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dev_status_manager.h" /* backup metadata: device id */
#include "http_server_manager.h"
#include "log_manager.h"
#include "restart_tracker.h"
#include "security_log.h"
#include "settings_manager.h"

#include "api_http.h"
#include "api_http_private.h"

static const char *TAG = "api_http";

#define API_PUT_BODY_MAX     8192  /* settings objects are well under this */
#define API_BACKUP_BODY_MAX 32768  /* a whole-device backup document       */

/* ---- shared helpers ---------------------------------------------------------- */

esp_err_t api_send_json(httpd_req_t *req, cJSON *obj)
{
    char *body = cJSON_PrintUnformatted(obj);

    cJSON_Delete(obj);

    if (body == NULL)
    {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "oom");
    }

    httpd_resp_set_type(req, "application/json");

    esp_err_t err = httpd_resp_sendstr(req, body);

    free(body);
    return err;
}

esp_err_t api_send_error(httpd_req_t *req, const char *status,
                         const char *msg)
{
    cJSON *obj = cJSON_CreateObject();

    httpd_resp_set_status(req, status);
    cJSON_AddStringToObject(obj, "error", (msg != NULL) ? msg : "error");
    return api_send_json(req, obj);
}

char *api_read_body(httpd_req_t *req, size_t max_len)
{
    size_t len = req->content_len;

    if (len == 0 || len > max_len)
    {
        return NULL;
    }

    char *buf = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (buf == NULL)
    {
        return NULL;
    }

    size_t got = 0;

    while (got < len)
    {
        int r = httpd_req_recv(req, buf + got, len - got);

        if (r <= 0)
        {
            free(buf);
            return NULL;
        }

        got += (size_t)r;
    }

    buf[len] = '\0';
    return buf;
}

int api_recv_body(httpd_req_t *req, char *buf, size_t len)
{
    int r;
    int silent = 0;

    do
    {
        r = httpd_req_recv(req, buf, len);
    }
    while (r == HTTPD_SOCK_ERR_TIMEOUT && ++silent < API_BODY_SILENT_READS);

    return r;
}

/* ---- delayed reboot (response must flush first) ------------------------------- */

typedef struct
{
    int      reason;
    int      source;
    uint32_t flags;
} reboot_req_t;

static reboot_req_t s_reboot_req;
static bool         s_reboot_scheduled;

static void reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1000)); /* ~1 s: let the response flush */
    restart_tracker_restart((restart_tracker_planned_reason_t)
                                s_reboot_req.reason,
                            (restart_tracker_source_t)s_reboot_req.source,
                            s_reboot_req.flags);
}

void api_schedule_reboot(int planned_reason, int source, uint32_t flags)
{
    if (s_reboot_scheduled)
    {
        return; /* first request wins; we are about to go down anyway */
    }

    s_reboot_scheduled = true;
    s_reboot_req = (reboot_req_t){ planned_reason, source, flags };

    /* internal-RAM stack (default heap): the task ends in esp_restart() */
    if (xTaskCreate(reboot_task, "api_reboot", 3072, NULL, 5, NULL) != pdPASS)
    {
        ESP_LOGE(TAG, "reboot task alloc failed; rebooting inline");
        restart_tracker_restart((restart_tracker_planned_reason_t)
                                    planned_reason,
                                (restart_tracker_source_t)source, flags);
    }
}

/* ---- batch-changed flag -------------------------------------------------------- */

static bool s_batch_changed;

void api_settings_note_changed(void)
{
    s_batch_changed = true;
}

void api_http_note_settings_changed(void)
{
    api_settings_note_changed();
}

bool api_settings_take_changed(void)
{
    bool was = s_batch_changed;

    s_batch_changed = false;
    return was;
}

/* ---- /api/settings ------------------------------------------------------------- */

/** The security log's record of a request: the event, what it was about
 *  and the peer's address. Never what was written or read. */
static void seclog(httpd_req_t *req, security_log_event_t event,
                   const char *what)
{
    char who[40];

    http_server_manager_peer_text(req, who, sizeof(who));
    security_log_event(event, SECURITY_LOG_VIA_HTTP, who, what);
}

static esp_err_t settings_list_handler(httpd_req_t *req)
{
    cJSON *list = NULL;
    esp_err_t err = settings_manager_list(&list);

    if (err != ESP_OK)
    {
        return api_send_error(req, "500 Internal Server Error",
                              "settings unavailable");
    }

    /* enriched for the UI's overview page (2026-07-05): one call answers
       "what components, which are degraded, which await a reboot" */
    cJSON *entry = NULL;

    cJSON_ArrayForEach(entry, list)
    {
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(entry, "name");

        if (cJSON_IsString(name))
        {
            cJSON_AddBoolToObject(entry, "degraded",
                                  settings_manager_is_degraded(
                                      name->valuestring));
            cJSON_AddBoolToObject(entry, "pending_reboot",
                                  settings_manager_is_pending_reboot(
                                      name->valuestring));
        }
    }

    cJSON *resp = cJSON_CreateObject();

    cJSON_AddItemToObject(resp, "components", list);
    return api_send_json(req, resp);
}

static esp_err_t settings_get_handler(httpd_req_t *req)
{
    char name[40];
    bool is_schema = false;

    if (api_util_settings_path(req->uri, name, sizeof(name), &is_schema)
            != ESP_OK)
    {
        return api_send_error(req, "400 Bad Request", "bad settings path");
    }

    cJSON *obj = NULL;
    esp_err_t err = is_schema ? settings_manager_get_schema(name, &obj)
                              : settings_manager_get(name, &obj);

    if (err != ESP_OK)
    {
        return api_send_error(req, "404 Not Found", "unknown component");
    }

    if (!is_schema)
    {
        api_util_redact(name, obj);
        cJSON_AddBoolToObject(obj, "degraded",
                              settings_manager_is_degraded(name));
        cJSON_AddBoolToObject(obj, "pending_reboot",
                              settings_manager_is_pending_reboot(name));
    }

    return api_send_json(req, obj);
}

static esp_err_t settings_put_handler(httpd_req_t *req)
{
    char name[40];
    bool is_schema = false;

    if (api_util_settings_path(req->uri, name, sizeof(name), &is_schema)
            != ESP_OK || is_schema)
    {
        return api_send_error(req, "400 Bad Request", "bad settings path");
    }

    /* current stored object: 404 gate + source for "" password keep-alive */
    cJSON *stored = NULL;

    if (settings_manager_get(name, &stored) != ESP_OK)
    {
        return api_send_error(req, "404 Not Found", "unknown component");
    }

    char *body = api_read_body(req, API_PUT_BODY_MAX);

    if (body == NULL)
    {
        cJSON_Delete(stored);
        return api_send_error(req, "400 Bad Request", "missing/oversized body");
    }

    cJSON *in = cJSON_Parse(body);

    free(body);

    if (!cJSON_IsObject(in))
    {
        cJSON_Delete(in);
        cJSON_Delete(stored);
        return api_send_error(req, "400 Bad Request", "body is not JSON");
    }

    api_util_unredact(name, in, stored);
    cJSON_Delete(stored);

    /* strip the transport's own synthetic GET keys so a UI echoing the GET
       body back never persists them */
    cJSON_DeleteItemFromObjectCaseSensitive(in, "degraded");
    cJSON_DeleteItemFromObjectCaseSensitive(in, "pending_reboot");

    char errbuf[128] = "";
    bool changed = false;
    esp_err_t err = settings_manager_set(name, in, errbuf, sizeof(errbuf),
                                         &changed);

    cJSON_Delete(in);

    if (err != ESP_OK)
    {
        return api_send_error(req, "400 Bad Request",
                              (errbuf[0] != '\0') ? errbuf
                                                  : "validation failed");
    }

    if (changed)
    {
        api_settings_note_changed();
        seclog(req, SECURITY_LOG_SETTINGS, name); /* which document, by whom */
    }

    cJSON *resp = cJSON_CreateObject();

    cJSON_AddBoolToObject(resp, "changed", changed);
    return api_send_json(req, resp);
}

static esp_err_t settings_submit_handler(httpd_req_t *req)
{
    bool reboot = api_settings_take_changed();
    cJSON *resp = cJSON_CreateObject();

    cJSON_AddBoolToObject(resp, "reboot", reboot);

    esp_err_t err = api_send_json(req, resp);

    if (reboot)
    {
        /* no-op submits never reboot (§4.2); changed batches always do */
        api_schedule_reboot(RESTART_TRACKER_PLANNED_REASON_CONFIG_APPLY,
                            RESTART_TRACKER_SOURCE_CONFIG_SERVER, 0);
    }

    return err;
}

/* GET /api/settings/backup: the whole device configuration as ONE document
   (offline backup / device-to-device transfer). Values are NOT redacted:
   passwords ship verbatim, or the backup could not transfer a working
   configuration. The UI must treat the file as sensitive. */
static esp_err_t settings_backup_get_handler(httpd_req_t *req)
{
    cJSON *comps = NULL;

    if (settings_manager_export(&comps) != ESP_OK)
    {
        return api_send_error(req, "500 Internal Server Error",
                              "export failed");
    }

    cJSON *doc = cJSON_CreateObject();

    if (doc == NULL)
    {
        cJSON_Delete(comps);
        return api_send_error(req, "500 Internal Server Error",
                              "out of memory");
    }

    cJSON_AddNumberToObject(doc, "wican_backup", 1);
    cJSON_AddStringToObject(doc, "device_id",
                            dev_status_manager_device_id());
    cJSON_AddItemToObject(doc, "components", comps);

    /* hint browsers to save-as (value must outlive the send) */
    static char s_disp[64];

    snprintf(s_disp, sizeof(s_disp),
             "attachment; filename=\"wican-%s-settings.json\"",
             dev_status_manager_device_id());
    httpd_resp_set_hdr(req, "Content-Disposition", s_disp);
    /* every stored secret leaves the device with it */
    seclog(req, SECURITY_LOG_BACKUP_EXPORT, "settings");
    return api_send_json(req, doc);
}

/* POST /api/settings/backup: restore a backup document. ALL-OR-NOTHING:
   pass 1 dry-runs every component (migrate + validate, nothing persisted);
   any failure returns 400 with per-component errors and the device is
   untouched. Pass 2 persists, then reboots (submit semantics) if anything
   changed. Components in the backup this firmware doesn't know are skipped
   and reported. */
static esp_err_t settings_backup_post_handler(httpd_req_t *req)
{
    char *body = api_read_body(req, API_BACKUP_BODY_MAX);

    if (body == NULL)
    {
        return api_send_error(req, "400 Bad Request",
                              "missing/oversized body");
    }

    cJSON *doc = cJSON_Parse(body);

    free(body);

    const cJSON *comps =
        cJSON_GetObjectItemCaseSensitive(doc, "components");

    if (!cJSON_IsObject(doc) ||
        !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(doc,
                                                         "wican_backup")) ||
        !cJSON_IsObject(comps))
    {
        cJSON_Delete(doc);
        return api_send_error(req, "400 Bad Request",
                              "not a WiCAN settings backup");
    }

    cJSON *errors  = cJSON_CreateObject();
    cJSON *skipped = cJSON_CreateArray();

    /* pass 1: dry-run everything, reject the WHOLE document on any error */
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, comps)
    {
        const cJSON *ver  = cJSON_GetObjectItemCaseSensitive(item, "version");
        const cJSON *data = cJSON_GetObjectItemCaseSensitive(item, "data");
        char errbuf[128] = "";

        if (!cJSON_IsNumber(ver) || !cJSON_IsObject(data))
        {
            cJSON_AddStringToObject(errors, item->string,
                                    "entry needs {version, data}");
            continue;
        }

        esp_err_t r = settings_manager_restore(item->string,
                                               (uint32_t)ver->valuedouble,
                                               data, true, errbuf,
                                               sizeof(errbuf), NULL);

        if (r == ESP_ERR_NOT_FOUND)
        {
            cJSON_AddItemToArray(skipped,
                                 cJSON_CreateString(item->string));
        }
        else if (r != ESP_OK)
        {
            cJSON_AddStringToObject(errors, item->string, errbuf);
        }
    }

    if (cJSON_GetArraySize(errors) > 0)
    {
        cJSON *resp = cJSON_CreateObject();

        cJSON_AddStringToObject(resp, "error", "backup rejected");
        cJSON_AddItemToObject(resp, "errors", errors);
        cJSON_AddItemToObject(resp, "skipped", skipped);
        cJSON_Delete(doc);
        httpd_resp_set_status(req, "400 Bad Request");
        return api_send_json(req, resp);
    }

    /* pass 2: persist (write-dedup keeps identical objects wear-free) */
    int  restored    = 0;
    bool any_changed = false;

    cJSON_ArrayForEach(item, comps)
    {
        const cJSON *ver  = cJSON_GetObjectItemCaseSensitive(item, "version");
        const cJSON *data = cJSON_GetObjectItemCaseSensitive(item, "data");
        bool changed = false;

        if (settings_manager_restore(item->string,
                                     (uint32_t)ver->valuedouble, data,
                                     false, NULL, 0, &changed) == ESP_OK)
        {
            restored++;
            any_changed = any_changed || changed;
        }
    }

    cJSON_Delete(doc);
    cJSON_Delete(errors);
    seclog(req, SECURITY_LOG_BACKUP_RESTORE, "settings");

    cJSON *resp = cJSON_CreateObject();

    cJSON_AddNumberToObject(resp, "restored", restored);
    cJSON_AddItemToObject(resp, "skipped", skipped);
    cJSON_AddBoolToObject(resp, "reboot", any_changed);

    esp_err_t err = api_send_json(req, resp);

    if (any_changed)
    {
        api_schedule_reboot(RESTART_TRACKER_PLANNED_REASON_CONFIG_APPLY,
                            RESTART_TRACKER_SOURCE_CONFIG_SERVER, 0);
    }

    return err;
}

/* ---- the factory reset main supplies (2026-10-26) ------------------------------ */

static api_http_factory_reset_fn s_factory_reset;

esp_err_t api_http_set_factory_reset(api_http_factory_reset_fn fn)
{
    s_factory_reset = fn;
    return ESP_OK;
}

/* POST /api/settings/factory_reset: the device's factory reset (the wipe
   main supplied: the settings partition, the data partition and NVS, the
   SD card kept; the settings partition alone when nothing was supplied,
   the component on its own). Same as the CLI `factoryreset`. Requires the
   explicit confirm token so a stray POST can never wipe a device; the
   UI's dialog supplies it. Responds, then reboots into defaults.
   "full": true (2026-12-04) asks the supplied reset for its full form: the
   backup key dropped, and the SD card's logs and backup copies removed at
   the restart. Anything but a boolean there is refused: a request that
   meant the full reset must not get the plain one without being told. */
static esp_err_t settings_factory_reset_handler(httpd_req_t *req)
{
    char *body = api_read_body(req, 256);
    cJSON *in = (body != NULL) ? cJSON_Parse(body) : NULL;

    free(body);

    const cJSON *confirm =
        cJSON_GetObjectItemCaseSensitive(in, "confirm");
    const cJSON *jfull = cJSON_GetObjectItemCaseSensitive(in, "full");
    bool confirmed = cJSON_IsString(confirm) &&
                     strcmp(confirm->valuestring, "factory-reset") == 0;
    bool full_bad = (jfull != NULL && !cJSON_IsBool(jfull));
    bool full = cJSON_IsTrue(jfull);

    cJSON_Delete(in);

    if (!confirmed)
    {
        return api_send_error(req, "400 Bad Request",
                              "confirmation required: "
                              "{\"confirm\":\"factory-reset\"}");
    }

    if (full_bad)
    {
        return api_send_error(req, "400 Bad Request",
                              "full is true or false");
    }

    if (full && s_factory_reset == NULL)
    {
        return api_send_error(req, "400 Bad Request",
                              "this firmware has no full reset");
    }

    esp_err_t wipe_err = (s_factory_reset != NULL)
                             ? s_factory_reset(full)
                             : settings_manager_factory_reset();

    if (wipe_err != ESP_OK)
    {
        return api_send_error(req, "500 Internal Server Error",
                              "wipe failed");
    }

    cJSON *resp = cJSON_CreateObject();

    cJSON_AddBoolToObject(resp, "reboot", true);
    cJSON_AddBoolToObject(resp, "full", full);

    esp_err_t err = api_send_json(req, resp);

    api_schedule_reboot(RESTART_TRACKER_PLANNED_REASON_FACTORY_RESET,
                        RESTART_TRACKER_SOURCE_WEB_UI, 0);
    return err;
}

esp_err_t api_http_register_settings(void)
{
    /* exact URIs first: the wildcard matcher takes the first hit */
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/settings/submit", .method = HTTP_POST,
          .handler = settings_submit_handler },
        { .uri = "/api/settings/factory_reset", .method = HTTP_POST,
          .handler = settings_factory_reset_handler },
        { .uri = "/api/settings/backup", .method = HTTP_POST,
          .handler = settings_backup_post_handler },
        { .uri = "/api/settings", .method = HTTP_GET,
          .handler = settings_list_handler },
        { .uri = "/api/settings/backup", .method = HTTP_GET,
          .handler = settings_backup_get_handler },
        { .uri = "/api/settings/*", .method = HTTP_GET,
          .handler = settings_get_handler },
        { .uri = "/api/settings/*", .method = HTTP_PUT,
          .handler = settings_put_handler },
    };

    return http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));
}

/* ---- lifecycle ------------------------------------------------------------------ */

static bool s_inited;

esp_err_t api_http_init(void)
{
    if (s_inited)
    {
        return ESP_OK;
    }

    static const log_descriptor_t LOG_DESC = { "api_http", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC);

    esp_err_t err = api_http_register_settings();

    if (err == ESP_OK)
    {
        err = api_http_register_system();
    }

    if (err == ESP_OK)
    {
        err = api_http_register_diag();
    }

    if (err == ESP_OK)
    {
        err = api_http_register_fs();
    }

    if (err == ESP_OK)
    {
        err = api_http_register_ota();
    }

    if (err == ESP_OK)
    {
        err = api_http_register_datapath();
    }

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "route registration failed: %s", esp_err_to_name(err));
        return err;
    }

    s_inited = true;
    ESP_LOGI(TAG,
             "routes registered (/api/settings|status|restart|logs|fs|ota|bridges|sockets|ws)");
    return ESP_OK;
}

esp_err_t api_http_start(void)
{
    return s_inited ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t api_http_stop(void)
{
    return ESP_OK; /* routes live as long as the server; nothing to undo */
}
