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
 * @file data_destinations.c
 * @brief Lifecycle, the applied-config / runtime-state caches (mutex-
 *        guarded, PSRAM), the poster task and the status/test surface.
 *
 * The poster (PSRAM stack: every payload source is RAM: the autopid
 * snapshot cache, the PSRAM config copy, dev_status getters; outbound
 * I/O goes through mqtt_manager / http_client_manager; stats are
 * cache-only) laps once a second (or at once when a test is requested):
 * for each enabled destination that is DUE it checks the link the type
 * needs (broker connected for MQTT, a network for HTTP/ABRP), a down
 * link is a SKIPPED lap (counted, never a failure, never backed off:
 * the next lap after the link returns delivers), an attempt is booked
 * through the pure scheduler (success resets backoff; the 3rd
 * consecutive failure starts doubling the interval from 10 s up to
 * max(8 x period, 60 s)). Failures log ONCE per outage at W (the
 * transition), recoveries at I; attempts at D (§10). A row's own "when to
 * send" rules (2026-12-14, data_destinations_gate.c) come after the links:
 * a lap they hold back is skipped the same way. The status document is
 * built in data_destinations_status.c.
 *
 * STACK RULE (found on the bench 2026-09-19: the first build overflowed
 * the MAIN task's stack in _start): the applied table is ~10 KB, so it is
 * never copied onto a caller's stack, readers borrow it under the lock
 * (dd_config_lock/peek/unlock) or copy ONE destination (~1.3 KB, poster
 * only, on its 32 KB stack).
 */
#include "data_destinations.h"

#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "dev_status_manager.h"
#include "autopid.h"
#include "log_manager.h"
#include "mqtt_manager.h"
#include "wifi_manager.h" /* "active on" (2026-11-08) */

#include "data_destinations_private.h"

static const char *TAG = "data_destinations";

/* The poster's stack in BYTES (StackType_t is one byte on xtensa), PSRAM:
 * TLS handshakes run on the caller's stack under an already-deep cJSON
 * build. 8 KB until 2026-11-16, written down as 32 (the README, Memory). */
#define DD_STACK_BYTES (32 * 1024)
#define DD_TEST_WAIT_MS 20000

static dd_config_t s_cfg EXT_RAM_BSS_ATTR;
static dd_state_t  s_state[DD_MAX] EXT_RAM_BSS_ATTR;
static bool        s_configured;

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;

static TaskHandle_t  s_task;
static StaticTask_t  s_tcb;
static StackType_t   s_stack[DD_STACK_BYTES] EXT_RAM_BSS_ATTR;
static volatile bool s_run;

/* one-shot test job: index in, result out, signalled by the poster */
static SemaphoreHandle_t s_test_done;
static StaticSemaphore_t s_test_done_buf;
static volatile int      s_test_idx = -1;
static data_destinations_result_t s_test_result EXT_RAM_BSS_ATTR;

/* the poster's per-lap working copy of ONE destination (PSRAM, not stack) */
static dd_dest_t s_work EXT_RAM_BSS_ATTR;

/* logged-state per destination for the offline transitions */
static bool s_offline_logged[DD_MAX];
/* ... and for the "not on a selected network" ones (2026-11-08) */
static bool s_network_logged[DD_MAX];
/* ... and for the rule "only while the car answers" (2026-12-14) */
static bool s_car_logged[DD_MAX];

/* the device-wide ABRP pacer (poster task only): the start of the last
   ABRP request, the requests (rows and Tests alike) that waited for the
   gap and the time they waited */
static int64_t  s_abrp_last_start_us;
static uint32_t s_abrp_waits;
static uint32_t s_abrp_waited_ms;

void dd_config_lock(void)
{
    if (s_lock != NULL)
    {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

void dd_config_unlock(void)
{
    if (s_lock != NULL)
    {
        xSemaphoreGive(s_lock);
    }
}

const dd_config_t *dd_config_peek(void)
{
    return &s_cfg;
}

void dd_format_utc(char out[DD_TS_LEN])
{
    time_t now = 0;
    struct tm utc;

    out[0] = '\0';
    time(&now);
    gmtime_r(&now, &utc);
    strftime(out, DD_TS_LEN, "%Y-%m-%dT%H:%M:%SZ", &utc);
}

/* ---- caches ---------------------------------------------------------------- */

void dd_config_store(const dd_config_t *cfg)
{
    dd_config_lock();
    s_cfg = *cfg;
    memset(s_state, 0, sizeof(s_state));
    dd_conn_config(cfg);
    dd_config_unlock();
    s_configured = true;
}

bool dd_config_is_configured(void)
{
    return s_configured;
}

size_t dd_config_count(void)
{
    dd_config_lock();

    size_t n = s_cfg.n;

    dd_config_unlock();
    return n;
}

int dd_config_find(const char *name)
{
    int idx = -1;

    dd_config_lock();

    for (size_t i = 0; name != NULL && i < s_cfg.n; i++)
    {
        if (strcmp(s_cfg.dest[i].name, name) == 0)
        {
            idx = (int)i;
        }
    }

    dd_config_unlock();
    return idx;
}

bool dd_state_get(size_t i, dd_state_t *out)
{
    if (out == NULL || i >= DD_MAX)
    {
        return false;
    }

    dd_config_lock();
    *out = s_state[i];
    dd_config_unlock();
    return true;
}

const dd_state_t *dd_state_peek(size_t i)
{
    return i < DD_MAX ? &s_state[i] : NULL;
}

bool dd_poster_running(void)
{
    return s_task != NULL;
}

void dd_abrp_pacer_get(int64_t *last_start_us, uint32_t *waits,
                       uint32_t *waited_ms)
{
    *last_start_us = s_abrp_last_start_us;
    *waits = s_abrp_waits;
    *waited_ms = s_abrp_waited_ms;
}

/* ---- the poster --------------------------------------------------------------- */

static bool link_up(dd_type_t type)
{
    if (type == DD_TYPE_MQTT)
    {
        return mqtt_manager_connected();
    }

    return dev_status_manager_any_set(DEV_STATUS_NETWORK_CONNECTED_MASK);
}

/** The print of autopid's values now (dd_data_print); false when the
 *  snapshot could not be made. */
static bool values_print(uint64_t *out)
{
    cJSON *snap = NULL;

    if (autopid_snapshot(&snap) != ESP_OK || snap == NULL)
    {
        return false;
    }

    char *text = cJSON_PrintUnformatted(snap);

    cJSON_Delete(snap);

    if (text == NULL)
    {
        return false;
    }

    *out = dd_data_print(text);
    cJSON_free(text);
    return true;
}

/** The row's "when to send" rules on a lap that is due with its links up
 *  (2026-12-14): true = held back, booked and stored. @p print receives the
 *  print of the values the lap saw, kept by the row after a delivery. The
 *  car rule logs one I line per transition, like a link. */
static bool rules_hold(size_t i, const dd_dest_t *d, dd_state_t *st,
                       int64_t now, uint64_t *print)
{
    bool car = !d->only_car_online || autopid_ecu_online();

    if (d->only_on_change && car && !values_print(print))
    {
        st->have_print = false; /* no values to compare: this lap sends */
    }

    dd_gate_t gate = dd_gate(d, st, car, *print);
    bool silent = gate == DD_GATE_CAR_SILENT;

    if (d->only_car_online && silent != s_car_logged[i])
    {
        s_car_logged[i] = silent;
        ESP_LOGI(TAG, "%s: %s", d->name,
                 silent ? "the car is silent: sending waits"
                        : "the car answers again");
    }

    if (gate == DD_GATE_SEND)
    {
        return false;
    }

    dd_sched_skip_gate(st, gate, d->period_s, now);
    dd_config_lock();
    s_state[i] = *st;
    dd_config_unlock();
    return true;
}

/** One destination's lap (d = the poster's PSRAM working copy): skip
 *  (link down, another network, a rule of the row), or deliver + book. */
static void run_one(size_t i, const dd_dest_t *d, bool forced,
                    data_destinations_result_t *res)
{
    int64_t now = esp_timer_get_time();
    dd_state_t st;

    (void)dd_state_get(i, &st);

    if (!forced && !dd_sched_due(&st, now))
    {
        return;
    }

    if (!link_up(d->type))
    {
        if (forced && res != NULL)
        {
            res->ok = false;
            snprintf(res->error, sizeof(res->error), "%s",
                     d->type == DD_TYPE_MQTT ? "mqtt: broker not connected"
                                             : "network down");
        }

        dd_sched_skip(&st, d->period_s, now);
        st.have_print = false; /* the lap after the outage sends */
        dd_conn_close(i);

        if (!s_offline_logged[i])
        {
            ESP_LOGW(TAG, "%s: %s - waiting", d->name,
                     d->type == DD_TYPE_MQTT ? "broker not connected"
                                             : "no network");
            s_offline_logged[i] = true;
        }

        dd_config_lock();
        s_state[i] = st;
        dd_config_unlock();
        return;
    }

    if (s_offline_logged[i])
    {
        ESP_LOGI(TAG, "%s: link back", d->name);
        s_offline_logged[i] = false;
    }

    /* "active on these networks" (2026-11-08): a row restricted to named
       WiFi networks waits while the station is on another one, or on no
       WiFi at all (the ESPNetLink or USB Ethernet alone): a skipped lap
       like a down link, never a failure, one I line per transition */
    if (!wifi_manager_sta_on_network(d->networks))
    {
        if (forced && res != NULL)
        {
            res->ok = false;
            snprintf(res->error, sizeof(res->error),
                     "not on a selected network");
        }

        dd_sched_skip_network(&st, d->period_s, now);
        st.have_print = false;
        dd_conn_close(i);

        if (!s_network_logged[i])
        {
            char ssid[33] = "";

            (void)wifi_manager_get_sta_ssid(ssid, sizeof(ssid));
            ESP_LOGI(TAG, "%s: not on a selected network (%s) - waiting",
                     d->name, ssid[0] != '\0' ? ssid : "no WiFi");
            s_network_logged[i] = true;
        }

        dd_config_lock();
        s_state[i] = st;
        dd_config_unlock();
        return;
    }

    if (s_network_logged[i])
    {
        ESP_LOGI(TAG, "%s: on a selected network again", d->name);
        s_network_logged[i] = false;
    }

    /* the row's own rules: wait for the car, wait for a change. A Test is
       never held back */
    uint64_t print = 0;

    if (!forced && rules_hold(i, d, &st, now, &print))
    {
        return;
    }

    if (d->type == DD_TYPE_ABRP)
    {
        /* one ABRP request per DD_ABRP_MIN_GAP_MS per device, the Test
           button included: Iternio allows 2 per second per api_key, and no
           table or click pattern may pass a fifth of that */
        uint32_t wait = dd_pace_wait_ms(s_abrp_last_start_us, now);

        if (wait > 0)
        {
            /* the row WAITS for the gap (at most 2.5 s, on the poster):
               skipping the lap instead starved the third ABRP row of a
               table for good, it was always checked right after a sibling
               had sent (the live bench, 2026-10-13) */
            s_abrp_waits++;
            s_abrp_waited_ms += wait;
            vTaskDelay(pdMS_TO_TICKS(wait));
            now = esp_timer_get_time();
        }

        s_abrp_last_start_us = now;
    }

    int prev_status = st.last_status;
    data_destinations_result_t r = { 0 };
    bool ok = dd_post_one(d, &st, dd_conn_of(i), &r);

    /* the period counts from the START of the delivery (`now` is the lap's
       time before dd_post_one): booked from its end, a 5 s ABRP row sent a
       point every 7.5 s (its 1.8 s TLS round trip plus the queue) where
       Iternio wants one every 5 s (the live bench, 2026-10-13); a delivery
       slower than its period is simply followed by the next one */
    st.last_status = r.status;

    if (ok)
    {
        dd_format_utc(st.last_ok_time);
        st.last_error[0] = '\0';

        if (d->only_on_change && !forced)
        {
            /* the print was taken BEFORE the payload was built: a value
               that moved in between is sent once more, never lost */
            st.sent_print = print;
            st.have_print = true;
        }

        if (st.ever_tried && !st.was_ok)
        {
            ESP_LOGI(TAG, "%s: delivering again (status %d)", d->name,
                     r.status);
        }

        ESP_LOGD(TAG, "%s: ok status %d in %u ms", d->name, r.status,
                 (unsigned)r.elapsed_ms);
    }
    else
    {
        snprintf(st.last_error, sizeof(st.last_error), "%s", r.error);
        dd_format_utc(st.last_error_time);

        if (!st.ever_tried || st.was_ok)
        {
            ESP_LOGW(TAG, "%s: delivery failed: %s", d->name, r.error);
        }
        else
        {
            ESP_LOGD(TAG, "%s: still failing: %s", d->name, r.error);
        }
    }

    if (!ok && r.status == 429)
    {
        /* a rate limit (Iternio: 2 requests per second per api_key): the
           ladder's cap at once, not after three tries */
        dd_sched_rate_limited(&st, d->period_s, now);

        if (prev_status != 429)
        {
            ESP_LOGW(TAG, "%s: rate limited (HTTP 429): backing off to %us",
                     d->name, (unsigned)(st.backoff_ms / 1000));
        }
    }
    else
    {
        dd_sched_after(&st, d->period_s, ok,
                       forced ? now : dd_conn_from(i, &st, d->period_s, now));

        if (!ok && st.consec_failures == DD_BACKOFF_AFTER)
        {
            ESP_LOGW(TAG, "%s: %u consecutive failures - backing off to %us",
                     d->name, (unsigned)st.consec_failures,
                     (unsigned)(st.backoff_ms / 1000));
        }
    }

    dd_config_lock();
    s_state[i] = st;
    dd_config_unlock();

    if (res != NULL)
    {
        *res = r;
    }
}

/** Copy destination @p i into the poster's working buffer; false when
 *  out of range or disabled (unless @p even_disabled). */
static bool take_dest(size_t i, bool even_disabled)
{
    bool ok = false;

    dd_config_lock();

    if (i < s_cfg.n && (even_disabled || s_cfg.dest[i].enabled))
    {
        s_work = s_cfg.dest[i];
        ok = true;
    }

    dd_config_unlock();
    return ok;
}

static void poster_task(void *arg)
{
    (void)arg;

    vTaskDelay(pdMS_TO_TICKS(3000)); /* let the links come up */

    while (s_run)
    {
        /* a test request wakes the lap early */
        (void)ulTaskNotifyTake(
            pdTRUE, pdMS_TO_TICKS(dd_conn_wait_ms(esp_timer_get_time())));

        int test_idx = s_test_idx;

        if (test_idx >= 0)
        {
            data_destinations_result_t r = { 0 };

            if (take_dest((size_t)test_idx, true))
            {
                run_one((size_t)test_idx, &s_work, true, &r);
            }
            else
            {
                r.ok = false;
                snprintf(r.error, sizeof(r.error), "unknown destination");
            }

            s_test_result = r;
            s_test_idx = -1;
            xSemaphoreGive(s_test_done);
        }

        dd_config_lock();

        bool enabled = s_cfg.enabled;
        size_t n = s_cfg.n;

        dd_config_unlock();
        dd_conn_lap(enabled);

        if (!enabled)
        {
            continue;
        }

        for (size_t i = 0; i < n && s_run; i++)
        {
            if (take_dest(i, false))
            {
                run_one(i, &s_work, false, NULL);
            }
        }
    }

    dd_conn_lap(false);
    ESP_LOGD(TAG, "poster stack hw %u",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    s_task = NULL;
    vTaskDelete(NULL);
}

/* ---- public surface ---------------------------------------------------------- */

esp_err_t data_destinations_test(const char *name,
                                 data_destinations_result_t *out)
{
    if (name == NULL || out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_configured || s_task == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    int idx = dd_config_find(name);

    if (idx < 0)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (s_test_idx >= 0)
    {
        return ESP_ERR_INVALID_STATE; /* one test at a time */
    }

    /* drain a stale completion, then post the job */
    (void)xSemaphoreTake(s_test_done, 0);
    s_test_idx = idx;
    xTaskNotifyGive(s_task);

    if (xSemaphoreTake(s_test_done, pdMS_TO_TICKS(DD_TEST_WAIT_MS)) != pdTRUE)
    {
        s_test_idx = -1;
        return ESP_ERR_TIMEOUT;
    }

    *out = s_test_result;
    return ESP_OK;
}

/* ---- lifecycle ---------------------------------------------------------------- */

esp_err_t data_destinations_init(void)
{
    static const log_descriptor_t LOG_DESC =
    { "data_destinations", ESP_LOG_INFO };

    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    if (s_test_done == NULL)
    {
        s_test_done = xSemaphoreCreateBinaryStatic(&s_test_done_buf);
    }

    log_manager_register(&LOG_DESC);
    return dd_settings_register();
}

esp_err_t data_destinations_start(void)
{
    if (!s_configured)
    {
        return ESP_ERR_INVALID_STATE; /* §4.3 step 5 */
    }

    if (s_task != NULL)
    {
        return ESP_OK;
    }

    size_t n;
    size_t on = 0;
    bool enabled;

    dd_config_lock();
    n = s_cfg.n;
    enabled = s_cfg.enabled;

    for (size_t i = 0; i < n; i++)
    {
        on += s_cfg.dest[i].enabled ? 1 : 0;
    }

    dd_config_unlock();

    ESP_LOGI(TAG, "up (enabled=%d, %u destinations, %u on)", enabled,
             (unsigned)n, (unsigned)on);

    s_run = true;
    s_task = xTaskCreateStatic(poster_task, "data_dest", DD_STACK_BYTES,
                               NULL, 4, s_stack, &s_tcb);
    return s_task != NULL ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t data_destinations_stop(void)
{
    s_run = false; /* the task exits on its next lap */

    if (s_task != NULL)
    {
        xTaskNotifyGive(s_task);
    }

    return ESP_OK;
}
