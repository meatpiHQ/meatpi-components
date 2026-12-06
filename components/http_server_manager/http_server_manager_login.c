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
 * @file http_server_manager_login.c
 * @brief The routes of the admin password (2026-12-04): the page's login
 *        and logout, what a client may know before it has logged in, and a
 *        new password. The judge and the tables are in
 *        http_server_manager_gate.c.
 */
#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "cJSON.h"

static const char *TAG = "http_server_manager";

bool hsm_read_body(httpd_req_t *req, char *buf, size_t len)
{
    size_t want = req->content_len;
    size_t got = 0;

    buf[0] = '\0';

    if (want == 0 || want >= len)
    {
        return false;
    }

    while (got < want)
    {
        int r = httpd_req_recv(req, buf + got, want - got);

        if (r <= 0)
        {
            buf[0] = '\0';
            return false;
        }

        got += (size_t)r;
    }

    buf[got] = '\0';
    return true;
}

/** The string member @p key of a JSON object text. false when it is not
 *  there, no string, or does not fit. */
static bool json_string(const cJSON *doc, const char *key, char *out,
                        size_t out_len)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(doc, key);

    out[0] = '\0';

    if (!cJSON_IsString(item) || strlen(item->valuestring) >= out_len)
    {
        return false;
    }

    strcpy(out, item->valuestring);
    return true;
}

#define COOKIE_ATTRS  "; Path=/; HttpOnly; SameSite=Strict"
/* a login over HTTPS: the browser never sends this cookie in clear */
#define COOKIE_SECURE "; Secure"

/* POST /api/auth/login {"password":"..."}: a session for the page. Only
 * the password itself logs in: an app token is an app's, not a browser's. */
static esp_err_t login_post_handler(httpd_req_t *req)
{
    char body[256];
    char password[HSM_PW_MAX + 1];
    char cookie[sizeof(HSM_SESSION_COOKIE_TLS) + HSM_SESSION_HEX +
                sizeof(COOKIE_ATTRS) + sizeof(COOKIE_SECURE) + 4];
    char hex[HSM_SESSION_HEX + 1];
    char text[HSM_ADDR_TEXT];
    uint32_t wait = 0;

    if (!hsm_auth_enabled())
    {
        return hsm_send_json(req, "409 Conflict",
                         hsm_auth_first()
                         ? "{\"error\":\"no admin password is set yet: "
                           "there is nothing to log in to\"}"
                         : "{\"error\":\"the admin password is off: there "
                           "is nothing to log in to\"}");
    }

    cJSON *doc = hsm_read_body(req, body, sizeof(body)) ? cJSON_Parse(body)
                                                        : NULL;
    bool given = json_string(doc, "password", password, sizeof(password));

    cJSON_Delete(doc);
    memset(body, 0, sizeof(body));

    if (!given || password[0] == '\0')
    {
        return hsm_send_json(req, "400 Bad Request",
                         "{\"error\":\"{\\\"password\\\":\\\"...\\\"} is "
                         "needed\"}");
    }

    hsm_pw_verdict_t verdict = hsm_gate_judge_password(req, password, &wait);

    memset(password, 0, sizeof(password));

    if (verdict == HSM_PW_WAIT)
    {
        return hsm_send_wait(req, wait);
    }

    if (verdict == HSM_PW_WRONG)
    {
        snprintf(body, sizeof(body), "{\"error\":\"wrong password\","
                 "\"retry_after\":%lu}", (unsigned long)wait);
        httpd_resp_set_hdr(req, "WWW-Authenticate", "Bearer realm=\"WiCAN\"");
        return hsm_send_json(req, "401 Unauthorized", body);
    }

    hsm_gate_session_new(req, hex);
    if (http_server_manager_req_is_secure(req))
    {
        snprintf(cookie, sizeof(cookie), HSM_SESSION_COOKIE_TLS "=%s"
                 COOKIE_ATTRS COOKIE_SECURE, hex);
    }
    else
    {
        snprintf(cookie, sizeof(cookie), HSM_SESSION_COOKIE "=%s" COOKIE_ATTRS,
                 hex);
    }

    memset(hex, 0, sizeof(hex));
    hsm_gate_peer_text(req, text, sizeof(text));
    ESP_LOGD(TAG, "login from %s", text); /* the security log has the record */
    hsm_security_note(HTTP_SECURITY_LOGIN, text, "");
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);

    esp_err_t err = hsm_send_json(req, "200 OK", "{\"ok\":true}");

    memset(cookie, 0, sizeof(cookie));
    return err;
}

/* POST /api/auth/logout: the session the request's cookie names ends */
static esp_err_t logout_post_handler(httpd_req_t *req)
{
    if (hsm_gate_session_end(req))
    {
        ESP_LOGD(TAG, "logout");
        hsm_security_note_req(HTTP_SECURITY_LOGOUT, req, "");
    }

    httpd_resp_set_hdr(req, "Set-Cookie",
                       http_server_manager_req_is_secure(req)
                       ? HSM_SESSION_COOKIE_TLS "=; Max-Age=0" COOKIE_ATTRS
                         COOKIE_SECURE
                       : HSM_SESSION_COOKIE "=; Max-Age=0" COOKIE_ATTRS);
    return hsm_send_json(req, "200 OK", "{\"ok\":true}");
}

/* GET /api/auth/state: what the page needs to know before it shows
 * anything. Open to every client: it says whether a password is asked for
 * and whether this request showed one, nothing else. */
static esp_err_t state_get_handler(httpd_req_t *req)
{
    static const char *const HOW[] =
        { "none", "open", "password", "token", "session", "link" };
    char body[520];
    int token_slot = -1;
    int session_slot = -1;
    uint32_t wait = 0;
    hsm_tls_state_t tls;
    hsm_auth_kind_t kind = hsm_gate_judge(req, &token_slot, &session_slot,
                                          &wait);

    hsm_tls_state(&tls);

    /* how long this address has to wait before a password of its is judged
       again: asked after the judge, so a wrong password this very request
       carried is in it. `required` with no password set: the password is
       mandatory and the first one has to be set before anything else */
    wait = hsm_gate_peer_wait(req);
    snprintf(body, sizeof(body), "{\"required\":%s,\"password_set\":%s,"
             "\"authenticated\":%s,\"how\":\"%s\",\"min_length\":%d,"
             "\"retry_after\":%lu,\"mandatory\":%s,\"setup\":%s,"
             "\"https\":{\"enabled\":%s,\"running\":%s,\"port\":%u,"
             "\"secure\":%s,\"plain_http\":\"%s\","
             "\"fingerprint\":\"%s\",\"not_after\":\"%s\"}}",
             (hsm_auth_enabled() || hsm_auth_first()) ? "true" : "false",
             hsm_cred_present() ? "true" : "false",
             kind != HSM_AUTH_NONE ? "true" : "false", HOW[kind],
             HSM_PW_MIN, (unsigned long)wait,
             hsm_auth_mandatory() ? "true" : "false",
             hsm_only_prefix() != NULL ? "true" : "false",
             /* the certificate's fingerprint is no secret (the handshake
                shows the certificate to anybody): whoever wants to trust
                this unit over https reads it here over a link it already
                trusts, and compares */
             tls.enabled ? "true" : "false", tls.running ? "true" : "false",
             (unsigned)tls.port,
             http_server_manager_req_is_secure(req) ? "true" : "false",
             tls.redirect ? "redirect" : "serve", tls.fingerprint,
             tls.fingerprint[0] != '\0' ? tls.not_after : "");
    return hsm_send_json(req, "200 OK", body);
}

/* POST /api/auth/password {"current":"...","new":"..."}: a new admin
 * password, at once and without a restart. While a password is asked for,
 * the current one must be sent along, whatever the request passed the gate
 * with. Every app token and every other login ends. An empty "new" removes
 * the password (the device is open then), unless the product makes the
 * password mandatory: there it can be changed and never removed, and the
 * first one is set here without a current one. */
static esp_err_t password_post_handler(httpd_req_t *req)
{
    char body[320];
    char current[HSM_PW_MAX + 1];
    char next[HSM_PW_MAX + 2];
    char text[HSM_ADDR_TEXT];
    int token_slot = -1;
    int session_slot = -1;
    uint32_t wait = 0;
    hsm_auth_kind_t kind = hsm_gate_judge(req, &token_slot, &session_slot,
                                          &wait);

    if (kind == HSM_AUTH_TOKEN)
    {
        return hsm_send_json(req, "403 Forbidden",
                         "{\"error\":\"an app token cannot change the "
                         "password\"}");
    }

    cJSON *doc = hsm_read_body(req, body, sizeof(body)) ? cJSON_Parse(body)
                                                        : NULL;
    bool has_new = json_string(doc, "new", next, sizeof(next));

    (void)json_string(doc, "current", current, sizeof(current));
    cJSON_Delete(doc);
    memset(body, 0, sizeof(body));

    if (hsm_auth_enabled())
    {
        hsm_pw_verdict_t verdict = hsm_gate_judge_password(req, current,
                                                           &wait);

        memset(current, 0, sizeof(current));

        if (verdict == HSM_PW_WAIT)
        {
            memset(next, 0, sizeof(next));
            return hsm_send_wait(req, wait);
        }

        if (verdict == HSM_PW_WRONG)
        {
            memset(next, 0, sizeof(next));
            snprintf(body, sizeof(body), "{\"error\":\"the current password "
                     "is wrong\",\"retry_after\":%lu}", (unsigned long)wait);
            return hsm_send_json(req, "403 Forbidden", body);
        }
    }

    /* {"new":""}: no password any more. The device is open from then on,
       whatever the switch says, so every login ends, this one included */
    bool remove = has_new && next[0] == '\0';
    bool first = !hsm_cred_present();
    const char *why = !has_new ? "{\"current\":\"...\",\"new\":\"...\"} is needed"
                      : !remove ? hsm_password_rule(next)
                      : hsm_auth_mandatory()
                            ? "the admin password is mandatory: it can be "
                              "changed, not removed"
                            : NULL;

    if (why != NULL)
    {
        memset(next, 0, sizeof(next));
        snprintf(body, sizeof(body), "{\"error\":\"%s\"}", why);
        return hsm_send_json(req, "400 Bad Request", body);
    }

    esp_err_t err = remove ? hsm_cred_clear() : hsm_cred_set(next);

    memset(next, 0, sizeof(next));

    if (err != ESP_OK)
    {
        return hsm_send_json(req, "500 Internal Server Error",
                         "{\"error\":\"the password could not be stored\"}");
    }

    int revoked = hsm_tokens_revoke_all();
    int ended = hsm_gate_sessions_end(remove ? -1 : session_slot);

    hsm_gate_peer_text(req, text, sizeof(text));
    hsm_security_note(remove ? HTTP_SECURITY_PASSWORD_REMOVED
                             : first ? HTTP_SECURITY_PASSWORD_SET
                                     : HTTP_SECURITY_PASSWORD_CHANGED,
                      text, "");
    ESP_LOGI(TAG, "the admin password was %s from %s: %d app token(s) "
             "revoked, %d %slogin(s) ended",
             remove ? "removed" : first ? "set" : "changed",
             text, revoked, ended, remove ? "" : "other ");
    snprintf(body, sizeof(body), "{\"ok\":true,\"required\":%s,"
             "\"password_set\":%s,\"tokens_revoked\":%d,"
             "\"sessions_ended\":%d}",
             hsm_auth_enabled() ? "true" : "false",
             hsm_cred_present() ? "true" : "false", revoked, ended);
    return hsm_send_json(req, "200 OK", body);
}

bool hsm_login_route_is_public(const httpd_uri_t *orig)
{
    return orig->handler == login_post_handler ||
           orig->handler == logout_post_handler ||
           orig->handler == state_get_handler;
}

bool hsm_login_route_is_password(const httpd_uri_t *orig)
{
    return orig->handler == password_post_handler;
}

bool hsm_login_route_is_state(const httpd_uri_t *orig)
{
    return orig->handler == state_get_handler;
}

/* ---- the device's own setup (first_setup): no route, no current password.
 * The caller is the composition's setup, behind a button on the device. */

const char *http_server_manager_password_reason(const char *password)
{
    return hsm_password_rule(password);
}

bool http_server_manager_admin_password_set(void)
{
    return hsm_cred_present();
}

typedef struct
{
    const char       *password;
    esp_err_t         err;
    SemaphoreHandle_t done;
} setup_job_t;

static void setup_job(void *arg)
{
    setup_job_t *job = arg;

    /* on the server's task, but not inside a request: the other server may
       be serving one */
    hsm_request_lock();
    job->err = hsm_cred_set(job->password);

    if (job->err == ESP_OK)
    {
        int revoked = hsm_tokens_revoke_all();
        int ended = hsm_gate_sessions_end(-1);

        ESP_LOGI(TAG, "the admin password was set by the device's own setup: "
                 "%d app token(s) revoked, %d login(s) ended", revoked, ended);
        hsm_security_note(HTTP_SECURITY_PASSWORD_SET, "", "setup");
    }

    hsm_request_unlock();

    if (job->done != NULL)
    {
        xSemaphoreGive(job->done);
    }
}

esp_err_t http_server_manager_set_admin_password(const char *password)
{
    static StaticSemaphore_t s_done_buf; /* internal: FreeRTOS object */
    setup_job_t job = { .password = password, .err = ESP_FAIL, .done = NULL };

    if (hsm_password_rule(password) != NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    /* the record, the tokens and the logins belong to the server's task:
       while it runs, the work is done there and waited for (one derivation,
       about a second). Before the start nobody else reads them */
    httpd_handle_t server = hsm_server();

    if (server == NULL)
    {
        setup_job(&job);
        return job.err;
    }

    job.done = xSemaphoreCreateBinaryStatic(&s_done_buf);

    if (httpd_queue_work(server, setup_job, &job) != ESP_OK)
    {
        return ESP_FAIL;
    }

    if (xSemaphoreTake(job.done, pdMS_TO_TICKS(15000)) != pdTRUE)
    {
        /* the job still holds a pointer to this frame: wait it out */
        (void)xSemaphoreTake(job.done, portMAX_DELAY);
    }

    return job.err;
}

esp_err_t hsm_login_register_routes(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/auth/login", .method = HTTP_POST,
          .handler = login_post_handler },
        { .uri = "/api/auth/logout", .method = HTTP_POST,
          .handler = logout_post_handler },
        { .uri = "/api/auth/state", .method = HTTP_GET,
          .handler = state_get_handler },
        { .uri = "/api/auth/password", .method = HTTP_POST,
          .handler = password_post_handler },
    };

    return http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));
}
