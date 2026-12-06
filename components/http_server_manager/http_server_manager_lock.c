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
 * @file http_server_manager_lock.c
 * @brief One request at a time, and the end of a session.
 *
 * With HTTPS (2026-12-05) there are two servers and two tasks. Every
 * handler of every component was written for ONE server task, and many keep
 * their working memory in a static buffer; the logins, the tokens and the
 * flash audit were that task's alone too. So a request is served under one
 * lock from the first gate to the handler's return, and so is the end of a
 * session (the close listeners). What one server does for long (a firmware
 * upload, a client that takes its answer slowly) holds the other up, as it
 * held every other request up when there was one server. A TLS handshake
 * runs outside the lock.
 *
 * Recursive, so that work a handler does through this component's own
 * calls may take it again. Work that another task hands to a server's task
 * (httpd_queue_work) and that touches what the handlers touch takes it too.
 *
 * NOT a mutex (2026-12-06). The kernel lends a task that holds a mutex the
 * priority of a higher task that waits for it, and takes the lent priority
 * back only when the task holds no mutex at all. A handler takes mutexes of
 * other components all the time (a flash write, a setting), and the Wi-Fi
 * task waits for some of them. With a mutex as the request lock the
 * server's task therefore kept priority 23 (its own is 5) from the first
 * such moment to the end of the request: seen on the unit in a firmware
 * upload, which ran on above every task of the application. A binary
 * semaphore has no owner in the kernel's eyes and passes no priority on;
 * the owner and the depth are kept here. Nothing is lost by it: the lock is
 * taken by the two servers' tasks only, and both run at one priority. The
 * component's on-target app holds a handler to it (PRIO).
 */
#include <stdatomic.h>
#include <unistd.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

static const char *TAG = "http_server_manager";

static SemaphoreHandle_t s_lock EXT_RAM_BSS_ATTR;
static StaticSemaphore_t s_lock_buf; /* internal: FreeRTOS object */
static atomic_uintptr_t s_owner;     /* internal: an atomic. The task that
                                        holds the lock, 0 when it is free */
static uint32_t s_depth EXT_RAM_BSS_ATTR; /* the owner's alone */

void hsm_request_lock_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateBinaryStatic(&s_lock_buf);

        if (s_lock != NULL)
        {
            (void)xSemaphoreGive(s_lock); /* a binary semaphore starts taken */
        }
    }
}

void hsm_request_lock(void)
{
    uintptr_t me = (uintptr_t)xTaskGetCurrentTaskHandle();

    if (s_lock == NULL)
    {
        return;
    }

    if (atomic_load(&s_owner) == me)
    {
        s_depth++; /* this task holds it already */
        return;
    }

    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    s_depth = 1;
    atomic_store(&s_owner, me);
}

void hsm_request_unlock(void)
{
    if (s_lock == NULL ||
        atomic_load(&s_owner) != (uintptr_t)xTaskGetCurrentTaskHandle())
    {
        return; /* not this task's to give */
    }

    if (--s_depth == 0)
    {
        atomic_store(&s_owner, 0);
        (void)xSemaphoreGive(s_lock);
    }
}

/* ---- which sessions are WebSockets ----------------------------------------------
 * A WebSocket session passed the gates at its handshake, and a frame
 * carries no HTTP headers to judge again. Which sessions those are is noted
 * here when a handshake's gates pass and forgotten when the session ends.
 * The server's own answer (httpd_ws_get_fd_info) does not serve: it says
 * "no WebSocket" from the moment a close frame arrives or a read fails,
 * BEFORE the handler is called for it. Asked that way (2026-11-18 until
 * 2026-12-05) the gates took a session's last frame for a request without a
 * password and wrote "HTTP/1.1 401" into the stream where the client waits
 * for the answer to its close frame. */
static atomic_uint_fast32_t s_ws_fds; /* internal: an atomic */

void hsm_ws_session_note(int fd)
{
    uint32_t bit;

    if (hsm_fd_bit(fd, &bit))
    {
        atomic_fetch_or(&s_ws_fds, bit);
    }
}

bool hsm_ws_session_is(int fd)
{
    uint32_t bit;

    return hsm_fd_bit(fd, &bit) && (atomic_load(&s_ws_fds) & bit) != 0;
}

/* ---- the end of a session -----------------------------------------------------
 * Installed as both servers' close_fn, which a server calls INSTEAD of
 * close(): the listeners first, then the socket. */
static http_session_close_fn_t
    s_close_hooks[HTTP_SERVER_MANAGER_CLOSE_HOOKS] EXT_RAM_BSS_ATTR;

esp_err_t http_server_manager_register_close_hook(http_session_close_fn_t fn)
{
    if (fn == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    for (int i = 0; i < HTTP_SERVER_MANAGER_CLOSE_HOOKS; i++)
    {
        if (s_close_hooks[i] == fn)
        {
            return ESP_OK;
        }

        if (s_close_hooks[i] == NULL)
        {
            s_close_hooks[i] = fn;
            return ESP_OK;
        }
    }

    ESP_LOGE(TAG, "no room for one more session close hook (%d)",
             HTTP_SERVER_MANAGER_CLOSE_HOOKS);
    return ESP_ERR_NO_MEM;
}

void hsm_session_close(httpd_handle_t hd, int sockfd)
{
    (void)hd;

    hsm_request_lock();

    for (int i = 0; i < HTTP_SERVER_MANAGER_CLOSE_HOOKS; i++)
    {
        if (s_close_hooks[i] != NULL)
        {
            s_close_hooks[i](sockfd);
        }
    }

    hsm_request_unlock();

    /* the number may be another connection's from the next moment on: it
       stops counting as a WebSocket and as a TLS session before it is free */
    uint32_t bit;

    if (hsm_fd_bit(sockfd, &bit))
    {
        atomic_fetch_and(&s_ws_fds, ~bit);
    }

    hsm_tls_session_closed(sockfd);
    close(sockfd);
}
