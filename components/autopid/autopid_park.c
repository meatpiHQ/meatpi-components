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
 * @file autopid_park.c
 * @brief The chip parked on a second bus (autopid_park.h): the session on
 *        the chip, in the poller task alone. Off unless `park_listen`.
 *
 * Start: the chip onto the bus (ap_bus_row_setup, as a filter's window
 * takes it there), headers on, `ATCAF0`, `ATCRA` (every id), `ATCSM1` (no
 * ACK), the MONITOR claim, `ATMA`. The poller then listens in place of its idle waits
 * (ap_park_listen), and every line that carries the id of an enabled filter
 * of that bus feeds it: the frame is evaluated when its bytes changed or
 * its period passed (ap_park_due).
 *
 * End, when the pause lifts, a job or a scan wants the chip (scan pause, a
 * waiter on the claim), a diagnostic tool or a chip update holds it, the
 * device goes to sleep, the setting goes off, or the tables change where
 * the chip parks: the monitor stopped and drained to the prompt, the claim
 * released, `ATCAF1`; the poller takes the chip home (s_bus_out). An app
 * that writes while the poller holds the chip's turn waits in the driver:
 * the park ends then and takes the chip home before the app's first command
 * goes out (2026-11-25, park_hand_over). An app's byte that reached the
 * monitor anyway (no turn) stopped it: nothing of ours follows it. After
 * giving way the park waits AP_PARK_BACKOFF_US, so a job's next step finds
 * the chip free.
 */
#include "autopid_park.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "battery_monitor.h"
#include "dev_status_manager.h"
#include "obd_chip.h"

#include "autopid_bus.h"
#include "autopid_chain_private.h"
#include "autopid_reply_private.h"
#include "autopid_runner_private.h"
#include "autopid_transport.h"

static const char *TAG = "autopid";

#define AP_PARK_Q_LEN       32
#define AP_PARK_SLICE       pdMS_TO_TICKS(50)
#define AP_PARK_CLAIM       pdMS_TO_TICKS(100)
#define AP_PARK_SETUP       pdMS_TO_TICKS(2000)
#define AP_PARK_DRAIN_US    (1000LL * 1000)
#define AP_PARK_APP_US      (300LL * 1000)        /* an app's STOPPED + '>'  */
#define AP_PARK_BACKOFF_US  (3LL * 1000 * 1000)
#define AP_PARK_RESTART_US  (1000LL * 1000)       /* one ATMA again a second */

typedef struct
{
    uint32_t sessions;
    uint32_t start_failed;
    uint32_t lines;         /* monitor lines read                         */
    uint32_t fed;           /* lines that carried a filter's id           */
    uint32_t published;     /* parameters published from them             */
    uint32_t restarts;      /* the chip ended the monitor by itself       */
    uint32_t handovers;     /* ended for an app that waited for the turn  */
    uint32_t handover_ms;   /* the longest of those: the app's wait       */
    const char *last_end;
    int64_t since_us;       /* this session's start                       */
    int64_t line_us;        /* the last line (0 = none yet)               */
} park_stats_t;

/* settings */
static bool s_on;
static uint8_t s_bus = AP_BUS_SW;

/* the session: the poller task alone */
static bool s_active;
static bool s_prompt;           /* the chip printed its prompt: no monitor */
static bool s_dead;             /* the monitor ended for good: end the park */
static bool s_silent;           /* the chip took ATCSM1 at the last start  */
static uint16_t s_key;
static int64_t s_backoff_until_us;
static int64_t s_restart_us;
static park_stats_t s_stats;

static QueueHandle_t s_q;
static StaticQueue_t s_q_buf;                         /* internal object */
static uint8_t s_q_store[AP_PARK_Q_LEN * sizeof(obd_chunk_t)]
    EXT_RAM_BSS_ATTR;
static ap_park_lines_t s_lines EXT_RAM_BSS_ATTR;
static ap_park_seen_t s_seen[AP_MAX_FILTERS] EXT_RAM_BSS_ATTR;

/* a job's listen (can.send's listen_ms): its few parameters at a time */
#define AP_PARK_JOB_PRM     8
static ap_param_t s_job_prm[AP_PARK_JOB_PRM] EXT_RAM_BSS_ATTR;

void ap_park_apply_settings(const cJSON *settings)
{
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(settings,
                                                       "park_listen");
    const cJSON *bus = cJSON_GetObjectItemCaseSensitive(settings, "park_bus");
    ap_row_bus_t b = AP_BUS_SW;

    s_on = cJSON_IsTrue(on);

    if (cJSON_IsString(bus) && ap_bus_parse(bus->valuestring, &b) &&
        b != AP_BUS_OBD)
    {
        s_bus = (uint8_t)b;
    }
}

bool ap_park_on(void)
{
    return s_on;
}

bool ap_park_active(void)
{
    return s_active;
}

void ap_park_tables_new(void)
{
    /* a filter's index names another filter now: its last frame is no
       reason to hold the new one back */
    memset(s_seen, 0, sizeof(s_seen));
}

/** Drain to the prompt within @p us. @return seen. */
static bool park_drain(int64_t us)
{
    int64_t deadline = esp_timer_get_time() + us;
    obd_chunk_t c;

    while (esp_timer_get_time() < deadline)
    {
        if (xQueueReceive(s_q, &c, AP_PARK_SLICE) != pdTRUE)
        {
            continue;
        }

        for (uint16_t i = 0; i < c.len; i++)
        {
            if (c.data[i] == '>')
            {
                return true;
            }
        }
    }

    return false;
}

/* the monitor stopped (unless @p client's byte did that), the chip let go
   and its CAN formatting back: the end of a park and of a job's listen */
static void park_close(bool client)
{
    if (!s_prompt)
    {
        if (client)
        {
            /* the app's byte stopped the monitor: its STOPPED and prompt
               are on the way; nothing of ours may follow its byte */
            (void)park_drain(AP_PARK_APP_US);
        }
        else
        {
            bool done = false;

            for (int attempt = 0; attempt < 2 && !done; attempt++)
            {
                (void)ap_be()->monitor_stop();
                done = park_drain(AP_PARK_DRAIN_US);
            }

            if (!done)
            {
                ESP_LOGW(TAG, "park: no prompt after the monitor stop (x2)");
            }
        }
    }

    ap_be()->unsubscribe(s_q);
    ap_be()->release();

    char resp[64];

    if (client || ap_base_request_tr("ATCAF1", resp, sizeof(resp),
                                     AP_PARK_SETUP, NULL) != ESP_OK)
    {
        /* the baseline restore before the next row type puts it back */
        ap_base_mem()->moved |= AP_SETS_RAW;
    }

    ap_runner_reset(); /* the chip moved under the PID runner */
}

static void park_end(bool client, const char *why)
{
    park_close(client);
    s_active = false;
    s_stats.last_end = why;
    ESP_LOGI(TAG, "park: off %s (%s); %lu lines, %lu fed",
             ap_bus_label(AP_BUS_OF(s_key)), why,
             (unsigned long)s_stats.lines, (unsigned long)s_stats.fed);
}

/* the chip on @p key's bus in one ATMA, its lines on s_q */
/* a park that did not start (2026-12-02): the chip may be on that bus
   with its formatting off. ATCAF1 and the runner's baseline as park_close
   does, and the poller is told to take it home (ap_park_left_bus) */
static bool s_left_bus;

static bool open_failed(void)
{
    char resp[64];

    (void)ap_base_request_tr("ATCAF1", resp, sizeof(resp), AP_PARK_SETUP,
                             NULL);
    ap_runner_reset();
    s_left_bus = true;
    return false;
}

bool ap_park_left_bus(void)
{
    bool left = s_left_bus;

    s_left_bus = false;
    return left;
}

static bool park_open(uint16_t key)
{
    char resp[64];

    if (s_q == NULL)
    {
        s_q = xQueueCreateStatic(AP_PARK_Q_LEN, sizeof(obd_chunk_t),
                                 s_q_store, &s_q_buf);

        if (s_q == NULL)
        {
            return false;
        }
    }

    /* the bus as a filter's window takes it; then every id, raw frames */
    if (!ap_bus_row_setup(NULL, key, -1, NULL, NULL, NULL) ||
        ap_base_request_tr("ATH1", resp, sizeof(resp), AP_PARK_SETUP,
                           NULL) != ESP_OK ||
        ap_base_request_tr("ATCRA", resp, sizeof(resp), AP_PARK_SETUP,
                           NULL) != ESP_OK)
    {
        return open_failed();
    }

    (void)ap_base_request_tr("ATCAF0", resp, sizeof(resp), AP_PARK_SETUP,
                             NULL);

    /* silent monitoring: the chip sends no ACK while it listens, on a bus
       it never talks on (2026-11-25, asked on the car: the ELM327 default,
       made sure of, as the HA listener does). Left on: later monitors stay
       silent too, and requests are not monitors */
    s_silent = ap_base_request_tr("ATCSM1", resp, sizeof(resp),
                                  AP_PARK_SETUP, NULL) == ESP_OK &&
               strstr(resp, "OK") != NULL;

    if (ap_be()->claim_monitor(AP_PARK_CLAIM) != ESP_OK)
    {
        return open_failed();
    }

    xQueueReset(s_q);

    if (ap_be()->subscribe(s_q, "autopid_park") != ESP_OK)
    {
        ap_be()->release();
        return open_failed();
    }

    if (ap_be()->send((const uint8_t *)"ATMA\r", 5) != ESP_OK)
    {
        ap_be()->unsubscribe(s_q);
        ap_be()->release();
        return open_failed();
    }

    ap_park_lines_init(&s_lines);
    s_key = key;
    s_prompt = false;
    return true;
}

static bool park_start(uint16_t key)
{
    /* busy from here on (2026-12-02): a job that waits for the idle bit
       (ap_core_scan_pause) must not take the chip while the park sets it
       up; the poller's next idle wait sets the bit again */
    dev_status_manager_clear(DEV_STATUS_BIT_AUTOPID_IDLE);

    if (!park_open(key))
    {
        return false;
    }

    memset(s_seen, 0, sizeof(s_seen));
    s_dead = false;
    s_active = true;
    s_stats.sessions++;
    s_stats.since_us = esp_timer_get_time();
    ESP_LOGI(TAG, "park: listening on %s",
             ap_bus_label(AP_BUS_OF(key)));
    return true;
}

bool ap_park_update(ap_park_in_t *in)
{
    int64_t now = esp_timer_get_time();

    ap_core_lock();
    in->key = ap_park_bus_key(ap_core_config(), ap_core_sched(), s_bus);
    ap_core_unlock();

    in->on = s_on;
    in->backoff = now < s_backoff_until_us;

    bool may = ap_park_may(in);

    if (s_active && (!may || in->key != s_key || s_dead))
    {
        /* an app ends the monitor with its byte: named as the app, not
           as the monitor it ended (car 2026-11-24, A9) */
        const char *why = !in->on ? "switched off"
                        : !in->enabled ? "Automate switched off"
                        : in->paused_voltage && in->pause_all
                            ? "pause mode: everything"
                        : !in->paused_voltage && !in->quiet
                            ? "the pause lifted, or a group was switched on"
                        : in->client ? "an app"
                        : in->busy ? "a job or a tool"
                        : in->waiters ? "a task waits for the chip"
                        : in->sleeping ? "sleep"
                        : s_dead ? "the monitor ended"
                        : "the tables changed";

        park_end(in->client, why);

        if (in->paused_voltage || in->quiet)
        {
            s_backoff_until_us = now + AP_PARK_BACKOFF_US;
        }

        return false;
    }

    if (!s_active && may && !park_start(in->key))
    {
        s_stats.start_failed++;
        s_backoff_until_us = now + AP_PARK_BACKOFF_US;
    }

    return s_active;
}

/* one monitor line: every filter whose id it carries; @p scratch holds @p cap
   of a filter's parameters at a time (the poller's copy buffer holds them
   all; a job's listen has a small one, 2026-11-28) */
static void park_line(const char *line, size_t len, ap_param_t *scratch,
                      uint16_t cap)
{
    const ap_config_t *cfg = ap_core_config();
    uint8_t payload[AP_PAYLOAD_MAX];
    size_t plen = 0;
    float volts = 0;
    int from = 0;

    s_stats.lines++;
    s_stats.line_us = esp_timer_get_time();
    (void)battery_monitor_voltage(&volts);

    while (true)
    {
        ap_filter_t flt;
        uint16_t total = 0;

        ap_core_lock();

        int f = ap_park_match(cfg, ap_core_sched(), s_key, line, len, from,
                              payload, sizeof(payload), &plen);
        bool due = (f >= 0) &&
                   ap_park_due(&s_seen[f], payload, plen,
                               cfg->filters[f].period_ms,
                               esp_timer_get_time());

        if (due)
        {
            flt = cfg->filters[f];
            total = (flt.param_count > AP_PARAMS_PER) ? AP_PARAMS_PER
                                                      : flt.param_count;
        }

        ap_core_unlock();

        if (f < 0)
        {
            return;
        }

        s_stats.fed++;
        from = f + 1;

        int64_t now = esp_timer_get_time();

        for (uint16_t base = 0; base < total; base += cap)
        {
            uint16_t n = (total - base > cap) ? cap : (uint16_t)(total - base);
            bool same;

            ap_core_lock(); /* the tables may have changed meanwhile */
            same = cfg->filters[f].frame_id == flt.frame_id &&
                   cfg->filters[f].param_start == flt.param_start &&
                   cfg->filters[f].param_count == flt.param_count;

            if (same)
            {
                memcpy(scratch, &cfg->params[flt.param_start + base],
                       sizeof(ap_param_t) * n);
            }

            ap_core_unlock();

            for (uint16_t i = 0; same && i < n; i++)
            {
                if (scratch[i].enabled &&
                    ap_flt_mux_fits(scratch[i].mux_expr, scratch[i].mux_val,
                                    payload, plen, (double)volts) &&
                    ap_flt_publish(&flt, base + i, &scratch[i], payload, plen,
                                   (double)volts, now))
                {
                    s_stats.published++;
                }
            }
        }
    }
}

/* an app wrote while this task holds the turn: its bytes wait in the driver
   (OBD_CLIENT_TURN_WAIT_MS at most), so the park ends before they go out
   and the chip goes home: the app finds it at its prompt on the car's bus,
   as it finds it behind a row. Nothing else is cleaned for it: its own ATZ
   or ATD does that (Ali's rule, GitHub issue #1078, 2026-11-25) */
static void park_hand_over(void)
{
    int64_t t0 = esp_timer_get_time();
    uint32_t ms;

    park_end(false, "an app");
    ap_bus_leave(NULL);
    s_backoff_until_us = esp_timer_get_time() + AP_PARK_BACKOFF_US;
    ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    s_stats.handovers++;
    s_stats.handover_ms = (ms > s_stats.handover_ms) ? ms
                                                     : s_stats.handover_ms;
}

bool ap_park_listen(uint32_t ticks, ap_param_t *scratch, bool turn)
{
    if (!s_active)
    {
        ulTaskNotifyTake(pdTRUE, ticks);
        return true;
    }

    int64_t end = esp_timer_get_time() +
                  (int64_t)ticks * portTICK_PERIOD_MS * 1000;

    while (esp_timer_get_time() < end)
    {
        if (ulTaskNotifyTake(pdTRUE, 0) > 0)
        {
            return true; /* a job wants the chip, or the tables changed */
        }

        if (ap_park_app_waits(turn, ap_be()->client_idle_ms != NULL,
                              (ap_be()->client_idle_ms != NULL)
                                  ? ap_be()->client_idle_ms()
                                  : UINT32_MAX))
        {
            park_hand_over();
            return false;
        }

        obd_chunk_t c;

        if (xQueueReceive(s_q, &c, AP_PARK_SLICE) == pdTRUE)
        {
            size_t off = 0;

            while (off < c.len)
            {
                size_t used = 0;

                if (!ap_park_lines_feed(&s_lines, c.data + off, c.len - off,
                                        &used, &s_prompt))
                {
                    break;
                }

                off += used;
                park_line(s_lines.line, s_lines.n, scratch, AP_PARAMS_PER);
            }
        }

        if (!s_prompt)
        {
            continue;
        }

        /* the monitor ended. An app's byte (no turn held, or the app's wait
           ran out): the poller ends the park (it sees the app at its next
           look). The chip by itself (BUFFER
           FULL): once more, at most once a second */
        if (ap_be()->client_idle_ms != NULL &&
            ap_sched_client_hold(ap_be()->client_idle_ms()))
        {
            s_dead = true;
            return false;
        }

        if (esp_timer_get_time() - s_restart_us < AP_PARK_RESTART_US)
        {
            s_dead = true; /* twice in a second: end it, start fresh */
            return false;
        }

        s_restart_us = esp_timer_get_time();
        s_prompt = false;
        s_stats.restarts++;
        ap_park_lines_init(&s_lines);
        (void)ap_be()->send((const uint8_t *)"ATMA\r", 5);
    }

    return true;
}

bool ap_park_job_listen(uint8_t bus, uint32_t ms, ap_park_heard_t *out)
{
    uint32_t lines = s_stats.lines;
    uint32_t fed = s_stats.fed;
    uint32_t published = s_stats.published;
    uint16_t key;

    memset(out, 0, sizeof(*out));
    ap_core_lock();
    key = ap_park_bus_key(ap_core_config(), ap_core_sched(), bus);
    ap_core_unlock();

    if (key == 0)
    {
        out->why = "no enabled filter on that bus";
        return false;
    }

    if (s_active || !park_open(key))
    {
        out->why = "the chip did not start the monitor";
        return false;
    }

    int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;

    while (esp_timer_get_time() < end && !s_prompt)
    {
        obd_chunk_t c;

        if (xQueueReceive(s_q, &c, AP_PARK_SLICE) != pdTRUE)
        {
            continue;
        }

        size_t off = 0;

        while (off < c.len)
        {
            size_t used = 0;

            if (!ap_park_lines_feed(&s_lines, c.data + off, c.len - off,
                                    &used, &s_prompt))
            {
                break;
            }

            off += used;
            park_line(s_lines.line, s_lines.n, s_job_prm, AP_PARK_JOB_PRM);
        }
    }

    park_close(false);
    out->lines = s_stats.lines - lines;
    out->fed = s_stats.fed - fed;
    out->published = s_stats.published - published;
    ESP_LOGI(TAG, "can.send: listened %lu ms on %s; %lu lines, %lu fed",
             (unsigned long)ms, ap_bus_label(AP_BUS_OF(key)),
             (unsigned long)out->lines, (unsigned long)out->fed);
    return true;
}

void ap_park_status_json(cJSON *stats)
{
    if (!s_on)
    {
        return;
    }

    cJSON *p = cJSON_AddObjectToObject(stats, "park");

    if (p == NULL)
    {
        return;
    }

    cJSON_AddStringToObject(p, "bus", ap_bus_word(s_bus));
    cJSON_AddBoolToObject(p, "active", s_active);
    cJSON_AddNumberToObject(p, "active_s",
                            s_active ? (double)((esp_timer_get_time() -
                                                 s_stats.since_us) /
                                                1000000)
                                     : 0);
    cJSON_AddNumberToObject(p, "sessions", s_stats.sessions);
    cJSON_AddNumberToObject(p, "start_failed", s_stats.start_failed);
    cJSON_AddNumberToObject(p, "lines", s_stats.lines);
    cJSON_AddNumberToObject(p, "fed", s_stats.fed);
    cJSON_AddNumberToObject(p, "published", s_stats.published);
    cJSON_AddNumberToObject(p, "restarts", s_stats.restarts);
    cJSON_AddBoolToObject(p, "silent", s_silent);
    cJSON_AddNumberToObject(p, "handovers", s_stats.handovers);
    cJSON_AddNumberToObject(p, "handover_ms", s_stats.handover_ms);
    /* a quiet bus or a monitor gone quiet: seconds since the last line
       (car 2026-11-24: single-wire falls silent as the car settles) */
    cJSON_AddNumberToObject(p, "line_age_s",
                            (s_stats.line_us != 0)
                                ? (double)((esp_timer_get_time() -
                                            s_stats.line_us) / 1000000)
                                : -1);
    cJSON_AddStringToObject(p, "last_end",
                            (s_stats.last_end != NULL) ? s_stats.last_end
                                                       : "");
}
