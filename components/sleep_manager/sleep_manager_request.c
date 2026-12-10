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
 * @file sleep_manager_request.c
 * @brief A client's requests (Ali, 2026-12-01: "apps and Home Assistant put
 *        the device to sleep, prevent it from sleeping, put it to sleep and
 *        wake it after a time"): the keep-awake lease, the sleep that is
 *        asked for and its wake time.
 *
 * The rules are pure and host-tested (sleep_manager_policy.c, "A client's
 * requests" in sleep_manager_private.h). This file holds what the rules do
 * not: who asked, the few seconds between a sleep request and its entry
 * (the caller's answer and the last push to Home Assistant get out in
 * them), and the public calls, which land on another task (the web server,
 * the console) and edit the policy under the state task's lock
 * (sm_task_claim()). Nothing here is saved: a restart drops a lease, and a
 * sleep that was asked for ends in the wake's restart.
 */
#include "esp_log.h"

#include "battery_monitor.h"

#include "sleep_manager.h"
#include "sleep_manager_private.h"

static const char *TAG = "sleep_manager";

/* guarded by the state task's lock, all of it */
static struct
{
    bool     pending;           /* a sleep was asked for: its grace runs   */
    uint32_t due_ms;            /* the entry, on the policy's clock        */
    uint32_t wake_after_s;      /* its wake time (0: none); kept once the
                                   sleep is under way, for the status      */
    char     by[SM_BY_LEN];     /* who asked for the sleep                 */
    char     keep_by[SM_BY_LEN]; /* who holds the keep-awake lease         */
} s_req;

/* A lease runs and keeps the car polled: written under the lock (the calls
   below, the state task's pass, an entry), read without it by AutoPID's
   poller once a pass (sleep_manager_keep_awake_polls()). */
static volatile bool s_polls;

/* who asked, for a log line */
static const char *who(const char *by)
{
    return (by[0] != '\0') ? by : "a client";
}

/* ---- called by the state task and the status read, under the lock --------- */

bool sm_request_pending(uint32_t *due_ms)
{
    if (!s_req.pending)
    {
        return false;
    }

    *due_ms = s_req.due_ms;
    return true;
}

uint32_t sm_request_wake_after_s(void)
{
    return s_req.wake_after_s;
}

void sm_request_resumed(uint32_t wake_after_s)
{
    s_req.wake_after_s = wake_after_s;
}

bool sm_request_due(sm_policy_t *p, const sm_cfg_t *cfg, float volts,
                    uint32_t now_ms)
{
    if (!s_req.pending || (int32_t)(now_ms - s_req.due_ms) < 0)
    {
        return false;
    }

    s_req.pending = false;

    /* asked again at the entry: the battery may have risen in the grace */
    if (sm_request_check(p, cfg, volts, s_req.wake_after_s != 0) != SM_REQ_OK)
    {
        ESP_LOGW(TAG, "sleep asked for by %s dropped: %.2f V is not under the "
                 "wake voltage any more and it has no wake time",
                 who(s_req.by), volts);
        s_req.wake_after_s = 0;
        s_req.by[0] = '\0';
        return false;
    }

    sm_request_enter(p, cfg, volts, now_ms, s_req.wake_after_s * 1000u);

    if (s_req.keep_by[0] != '\0')
    {
        s_req.keep_by[0] = '\0'; /* the lease ended with the entry */
    }

    return true;
}

void sm_request_tick(sm_policy_t *p, uint32_t now_ms)
{
    if (sm_keep_expired(p, now_ms))
    {
        ESP_LOGI(TAG, "keep awake of %s ran out", who(s_req.keep_by));
        s_req.keep_by[0] = '\0';
    }

    s_polls = sm_keep_polls(p, now_ms);
}

void sm_request_entering(void)
{
    s_polls = false;
}

bool sleep_manager_keep_awake_polls(void)
{
    return s_polls;
}

void sm_request_status(sleep_manager_status_t *out, const sm_policy_t *p,
                       uint32_t now_ms)
{
    uint32_t left_ms = sm_keep_left_ms(p, now_ms);

    out->keep_awake_s = (left_ms + 999u) / 1000u;
    out->keep_awake_poll = sm_keep_polls(p, now_ms);
    sm_by_copy(out->keep_awake_by, sizeof(out->keep_awake_by),
               (left_ms > 0) ? s_req.keep_by : "");
    out->wake_after_s = s_req.wake_after_s;
    sm_by_copy(out->request_by, sizeof(out->request_by), s_req.by);
}

/* ---- the public calls (another task) ---------------------------------------- */

esp_err_t sleep_manager_keep_awake(uint32_t seconds, const char *by, bool poll)
{
    if (seconds < SM_KEEP_MIN_S || seconds > SM_KEEP_MAX_S)
    {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t now;
    sm_policy_t *p = sm_task_claim(&now);

    if (p == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = ESP_OK;
    bool fresh = false;

    if (p->state == SLEEP_MANAGER_SLEEPING ||
        p->state == SLEEP_MANAGER_WAKE_PENDING)
    {
        err = ESP_ERR_INVALID_STATE;
    }
    else if (s_req.pending)
    {
        err = ESP_ERR_NOT_ALLOWED; /* going to sleep on a client's word */
    }
    else
    {
        /* a lease that changes what it asks for is a new one to the log */
        fresh = sm_keep_left_ms(p, now) == 0 || sm_keep_polls(p, now) != poll;
        sm_keep_set(p, now, seconds * 1000u, poll);
        sm_by_copy(s_req.keep_by, sizeof(s_req.keep_by), by);
        s_polls = poll;
        (void)sm_wake_client(); /* a short wake becomes a normal one */
    }

    sm_task_release();

    /* one I line a lease: its owner renews it every few minutes */
    if (err == ESP_OK && fresh)
    {
        ESP_LOGI(TAG, "kept awake on request of %s for %lu s, the car %s: the "
                 "sleep delay waits, the critical floor does not",
                 who(s_req.keep_by), (unsigned long)seconds,
                 poll ? "stays polled" : "not polled under the sleep voltage");
    }
    else if (err == ESP_OK)
    {
        ESP_LOGD(TAG, "keep awake renewed: %lu s", (unsigned long)seconds);
    }

    return err;
}

esp_err_t sleep_manager_keep_awake_end(void)
{
    uint32_t now;
    sm_policy_t *p = sm_task_claim(&now);

    if (p == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    bool was_on = sm_keep_left_ms(p, now) > 0;

    sm_keep_end(p);
    s_req.keep_by[0] = '\0';
    s_polls = false;
    sm_task_release();

    if (was_on)
    {
        ESP_LOGI(TAG, "keep awake ended on request");
    }

    return ESP_OK;
}

esp_err_t sleep_manager_request_sleep(uint32_t wake_after_s, const char *by)
{
    if (wake_after_s != 0 && (wake_after_s < SM_WAKE_AFTER_MIN_S ||
                              wake_after_s > SM_WAKE_AFTER_MAX_S))
    {
        return ESP_ERR_INVALID_ARG;
    }

    /* firmware being written (the OBD chip's, the device's own image, an
       ECU): the entry would wait for it anyway, say so instead */
    if (sm_update_busy() != NULL)
    {
        return ESP_ERR_NOT_FINISHED;
    }

    float volts = 0.0f;
    bool have_v = battery_monitor_voltage(&volts) == ESP_OK;
    uint32_t now;
    sm_policy_t *p = sm_task_claim(&now);

    if (p == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = ESP_OK;

    /* no reading: only a request with a wake time may pass (nothing proves
       that a voltage wake would be armed) */
    sm_req_verdict_t verdict =
        have_v ? sm_request_check(p, sleep_settings_config(), volts,
                                  wake_after_s != 0)
               : ((wake_after_s != 0) ? SM_REQ_OK : SM_REQ_NEEDS_WAKE_TIME);

    if (p->state == SLEEP_MANAGER_SLEEPING ||
        p->state == SLEEP_MANAGER_WAKE_PENDING || verdict == SM_REQ_ASLEEP)
    {
        err = ESP_ERR_INVALID_STATE;
    }
    else if (verdict == SM_REQ_NEEDS_WAKE_TIME)
    {
        err = ESP_ERR_NOT_ALLOWED;
    }
    else
    {
        s_req.pending = true;
        s_req.due_ms = now + SM_REQUEST_GRACE_MS;
        s_req.wake_after_s = wake_after_s;
        sm_by_copy(s_req.by, sizeof(s_req.by), by);
    }

    sm_task_release();

    if (err != ESP_OK)
    {
        return err;
    }

    if (wake_after_s != 0)
    {
        ESP_LOGI(TAG, "sleep asked for by %s: entry in %u s, wakes after "
                 "%lu s or when the battery rises above the wake voltage",
                 who(s_req.by), SM_REQUEST_GRACE_MS / 1000u,
                 (unsigned long)wake_after_s);
    }
    else
    {
        ESP_LOGI(TAG, "sleep asked for by %s: entry in %u s, wakes when the "
                 "battery rises above the wake voltage", who(s_req.by),
                 SM_REQUEST_GRACE_MS / 1000u);
    }

    return ESP_OK;
}
