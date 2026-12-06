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
 * @file first_setup_http.c
 * @brief The setup window's two routes (HTTP_API.md):
 *        GET  /api/setup/state      the phase, the time left, what is asked
 *        POST /api/setup/passwords  the two passwords; nothing is stored
 *                                   before the button is pressed
 *        They exist only in the factory default mode, and the web server
 *        lets nothing else through while the window is open
 *        (http_server_manager_serve_only()).
 */
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"

#include "cJSON.h"

#include "http_server_manager.h"

#include "first_setup_private.h"

#define FS_BODY_MAX 384

static esp_err_t send_doc(httpd_req_t *req, const char *status, cJSON *doc)
{
    char *text = (doc != NULL) ? cJSON_PrintUnformatted(doc) : NULL;

    cJSON_Delete(doc);

    if (text == NULL)
    {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"error\":\"no memory\"}");
    }

    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    esp_err_t err = httpd_resp_sendstr(req, text);

    cJSON_free(text);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status,
                            const char *why)
{
    cJSON *doc = cJSON_CreateObject();

    if (doc != NULL)
    {
        cJSON_AddStringToObject(doc, "error", why);
    }

    return send_doc(req, status, doc);
}

static cJSON *state_doc(void)
{
    first_setup_status_t st;
    cJSON *doc = cJSON_CreateObject();

    if (doc == NULL || first_setup_status(&st) != ESP_OK)
    {
        cJSON_Delete(doc);
        return NULL;
    }

    cJSON_AddStringToObject(doc, "phase", first_setup_phase_name(st.phase));
    cJSON_AddNumberToObject(doc, "left_s", st.left_s);
    cJSON_AddBoolToObject(doc, "admin_set", st.admin_set);
    cJSON_AddNumberToObject(doc, "ap_min", FS_AP_PW_MIN);
    cJSON_AddNumberToObject(doc, "ap_max", FS_AP_PW_MAX);
    cJSON_AddNumberToObject(doc, "admin_min", FS_ADMIN_PW_MIN);
    cJSON_AddNumberToObject(doc, "admin_max", FS_ADMIN_PW_MAX);
    cJSON_AddStringToObject(doc, "error", st.error);
    return doc;
}

static esp_err_t state_get_handler(httpd_req_t *req)
{
    fs_page_request();
    return send_doc(req, "200 OK", state_doc());
}

/** The body as text; false when there is none or it is too long. */
static bool read_body(httpd_req_t *req, char *buf, size_t cap)
{
    size_t len = req->content_len;
    size_t got = 0;
    int waits = 0;

    if (len == 0 || len >= cap)
    {
        return false;
    }

    while (got < len)
    {
        int n = httpd_req_recv(req, buf + got, len - got);

        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++waits < 3)
        {
            continue;
        }

        if (n <= 0)
        {
            return false;
        }

        got += (size_t)n;
    }

    buf[len] = '\0';
    return true;
}

/** What a member of the body is. */
typedef enum
{
    MEMBER_NONE,     /* not sent                                         */
    MEMBER_TEXT,     /* a string that fits: copied                       */
    MEMBER_LONG,     /* a string that does not fit: never cut (a password
                        that is cut would be another password)           */
    MEMBER_NOT_TEXT, /* sent, and no string (a number, null, a list)     */
} member_t;

/** The string member @p key of @p doc into @p out, and what it was. The
 *  parsed copy of the string is wiped: the document is freed after this,
 *  and a freed password would stay readable in the heap. */
static member_t member(cJSON *doc, const char *key, char *out, size_t cap)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(doc, key);

    out[0] = '\0';

    if (item == NULL)
    {
        return MEMBER_NONE;
    }

    if (!cJSON_IsString(item) || item->valuestring == NULL)
    {
        return MEMBER_NOT_TEXT;
    }

    size_t   len = strlen(item->valuestring);
    member_t what = MEMBER_LONG;

    if (len < cap)
    {
        memcpy(out, item->valuestring, len + 1);
        what = MEMBER_TEXT;
    }

    memset(item->valuestring, 0, len);
    return what;
}

static esp_err_t passwords_post_handler(httpd_req_t *req)
{
    char body[FS_BODY_MAX];
    char ap[FS_AP_PW_MAX + 2];        /* one more than fits: "too long" is */
    char admin[FS_ADMIN_PW_MAX + 2];  /* said by the rule, not by a cut    */

    fs_page_request();

    cJSON *doc = read_body(req, body, sizeof(body)) ? cJSON_Parse(body) : NULL;

    memset(body, 0, sizeof(body));

    if (doc == NULL)
    {
        return send_error(req, "400 Bad Request",
                          "{\"ap_password\":\"...\",\"admin_password\":"
                          "\"...\"} is needed");
    }

    member_t got_ap = member(doc, "ap_password", ap, sizeof(ap));
    member_t got_admin = member(doc, "admin_password", admin, sizeof(admin));

    cJSON_Delete(doc);

    const char *why;

    if (got_ap == MEMBER_NOT_TEXT || got_admin == MEMBER_NOT_TEXT)
    {
        why = "a password must be a text in quotes (a JSON string)";
    }
    else if (got_ap == MEMBER_LONG)
    {
        why = "the access point's password is too long: 63 characters at "
              "most";
    }
    else if (got_admin == MEMBER_LONG)
    {
        why = "the admin password is too long: 64 characters at most";
    }
    else
    {
        why = fs_take_passwords(got_ap == MEMBER_TEXT ? ap : NULL,
                                got_admin == MEMBER_TEXT ? admin : NULL);
    }

    memset(ap, 0, sizeof(ap));
    memset(admin, 0, sizeof(admin));

    if (why != NULL)
    {
        return send_error(req, "400 Bad Request", why);
    }

    cJSON *answer = state_doc();

    if (answer != NULL)
    {
        cJSON_AddBoolToObject(answer, "ok", true);
    }

    return send_doc(req, "200 OK", answer);
}

esp_err_t fs_register_routes(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = FIRST_SETUP_ROUTE_PREFIX "state", .method = HTTP_GET,
          .handler = state_get_handler },
        { .uri = FIRST_SETUP_ROUTE_PREFIX "passwords", .method = HTTP_POST,
          .handler = passwords_post_handler },
    };

    return http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));
}
