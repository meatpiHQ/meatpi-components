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
 * @file autopid_hs.c
 * @brief The filters of the car's own bus read by WiCAN's CAN interface
 *        (autopid_hs.h): the subscriptions and the feed, in the poller task
 *        alone. Off unless `filters_via_can`.
 *
 * One queue, subscribed once per id width with the bits those filters' ids
 * share (ap_hs_mask): can_manager drops the oldest frame when it is full,
 * and only the newest of an id matters. Every loop the poller drains it;
 * a frame feeds each filter with its id (ap_hs_match) at once when its
 * bytes changed, else once per the filter's period (ap_hs_due). The
 * subscriptions follow the tables (a changed mask subscribes again) and
 * come up when the interface does (can_manager may start after AutoPID, or
 * not at all: then the filters keep their chip windows).
 */
#include "autopid_hs.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "battery_monitor.h"
#include "can_manager.h"
#include "dev_status_manager.h"

#include "autopid_bus.h"
#include "autopid_poller.h"
#include "autopid_runner_private.h"

static const char *TAG = "autopid";

#define AP_HS_Q_LEN       64
#define AP_HS_RETRY_US    (2LL * 1000 * 1000)   /* node down: look again */

typedef struct
{
    int      idx;        /* can_manager subscriber index, -1 = none */
    uint32_t filter;
    uint32_t mask;
} hs_sub_t;

typedef struct
{
    uint32_t frames;     /* frames taken from the queue                  */
    uint32_t fed;        /* frames that fed a filter                     */
    uint32_t published;  /* parameters published from them               */
    uint32_t subscribes; /* subscriptions made (the tables moved, the
                            node came up)                                */
} hs_stats_t;

/* the poller's own, read at every one of its passes: PSRAM */
static bool s_on EXT_RAM_BSS_ATTR;         /* the filters_via_can setting */
static bool s_active EXT_RAM_BSS_ATTR;     /* at least one subscription   */
/* internal: .data (an index of -1 says "not subscribed"), 24 bytes */
static hs_sub_t s_sub[2] = { { -1, 0, 0 }, { -1, 0, 0 } }; /* 11, 29 bit */
static int64_t s_retry_us EXT_RAM_BSS_ATTR;
static hs_stats_t s_stats EXT_RAM_BSS_ATTR;
/* can_manager's table of subscribers was full at the last try: said once */
static bool s_full EXT_RAM_BSS_ATTR;

static QueueHandle_t s_q;
static StaticQueue_t s_q_buf;                         /* internal object */
static uint8_t s_q_store[AP_HS_Q_LEN * sizeof(can_core_frame_t)]
    EXT_RAM_BSS_ATTR;
static ap_hs_seen_t s_seen[AP_MAX_FILTERS] EXT_RAM_BSS_ATTR;
static bool s_heard[AP_MAX_FILTERS] EXT_RAM_BSS_ATTR;

void ap_hs_apply_settings(const cJSON *settings)
{
    s_on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(settings,
                                                         "filters_via_can"));
}

static void hs_unsubscribe(int w)
{
    if (s_sub[w].idx >= 0)
    {
        (void)can_manager_unsubscribe_queue(s_sub[w].idx);
        s_sub[w].idx = -1;
    }
}

/* the subscription of width @p w as the tables want it right now */
static void hs_follow(int w, bool want, uint32_t filter, uint32_t mask)
{
    if (!want)
    {
        hs_unsubscribe(w);
        return;
    }

    if (s_sub[w].idx >= 0 && s_sub[w].filter == filter &&
        s_sub[w].mask == mask)
    {
        return;
    }

    hs_unsubscribe(w);

    int idx = -1;
    esp_err_t e = can_manager_subscribe_queue(s_q, filter, mask, w == 1,
                                              false, &idx);

    if (e != ESP_OK)
    {
        /* the node is not up (yet), or its table of 16 subscribers is
           full (this takes two; the bridges, the logger, J1939, a J2534
           channel each and a script take the others): the chip windows go
           on, and it is tried again. A full table is said once, it was a
           silent retry for ever */
        if ((e == ESP_ERR_NO_MEM) != s_full)
        {
            s_full = (e == ESP_ERR_NO_MEM);

            if (s_full)
            {
                ESP_LOGW(TAG, "hs filters: the CAN interface has no "
                              "subscriber place left: the filters keep "
                              "their chip windows");
            }
        }

        s_retry_us = esp_timer_get_time() + AP_HS_RETRY_US;
        return;
    }

    s_full = false;
    (void)can_manager_subscriber_name(idx, "autopid_hs");
    s_sub[w] = (hs_sub_t){ idx, filter, mask };
    s_stats.subscribes++;
    ESP_LOGI(TAG, "hs filters: the CAN interface feeds the %s filters "
                  "(id %lX mask %lX)", (w == 1) ? "29-bit" : "11-bit",
             (unsigned long)filter, (unsigned long)mask);
}

/* one frame: every filter with its id */
static void hs_frame(const can_core_frame_t *fr, ap_param_t *scratch)
{
    const ap_config_t *cfg = ap_core_config();
    float volts = 0;
    int from = 0;

    (void)battery_monitor_voltage(&volts);

    while (true)
    {
        ap_filter_t flt;
        uint16_t n = 0;

        ap_core_lock();

        /* a remote frame carries no data: nothing to read (2026-12-11) */
        int f = fr->rtr ? -1
                        : ap_hs_match(cfg, ap_core_sched(), fr->id, fr->ext, from);
        bool due = (f >= 0) &&
                   ap_hs_due(&s_seen[f], fr->data, fr->dlc,
                             cfg->filters[f].period_ms, esp_timer_get_time());

        if (f >= 0)
        {
            s_heard[f] = true;
        }

        if (due)
        {
            flt = cfg->filters[f];
            n = (flt.param_count > AP_PARAMS_PER) ? AP_PARAMS_PER
                                                  : flt.param_count;
            memcpy(scratch, &cfg->params[flt.param_start],
                   sizeof(ap_param_t) * n);
        }

        ap_core_unlock();

        if (f < 0)
        {
            return;
        }

        s_stats.fed++;
        from = f + 1;

        int64_t now = esp_timer_get_time();

        for (uint16_t i = 0; i < n; i++)
        {
            if (scratch[i].enabled &&
                ap_flt_mux_fits(scratch[i].mux_expr, scratch[i].mux_val,
                                fr->data, fr->dlc, (double)volts) &&
                ap_flt_publish(&flt, i, &scratch[i], fr->data, fr->dlc,
                               (double)volts, now))
            {
                s_stats.published++;
            }
        }
    }
}

void ap_hs_update(ap_param_t *scratch, bool paused_voltage)
{
    /* the setting, and whether Automate reads the car at all right now
       (2026-12-11: with Automate switched off, in a voltage pause that
       stops everything and asleep the filters went on being fed, published
       and announced to the rules) */
    bool on = s_on && ap_core_enabled() &&
              !(paused_voltage && ap_settings_pause_all()) &&
              (dev_status_manager_get() & DEV_STATUS_BIT_SLEEP) == 0;

    if (s_q == NULL && on)
    {
        s_q = xQueueCreateStatic(AP_HS_Q_LEN, sizeof(can_core_frame_t),
                                 s_q_store, &s_q_buf);
    }

    if (s_q == NULL)
    {
        return;
    }

    for (int w = 0; w < 2; w++)
    {
        can_manager_subscriber_t sub;

        if (s_sub[w].idx >= 0 && !can_manager_subscriber_get(s_sub[w].idx,
                                                             &sub))
        {
            s_sub[w].idx = -1; /* the node went down (sleep, a restart):
                                  subscribed again when it is up */
        }
    }

    if (on && esp_timer_get_time() >= s_retry_us)
    {
        uint32_t filter[2] = { 0 }, mask[2] = { 0 };
        bool want[2];

        ap_core_lock();
        want[0] = ap_hs_mask(ap_core_config(), ap_core_sched(), false,
                             &filter[0], &mask[0]);
        want[1] = ap_hs_mask(ap_core_config(), ap_core_sched(), true,
                             &filter[1], &mask[1]);
        ap_core_unlock();

        hs_follow(0, want[0], filter[0], mask[0]);
        hs_follow(1, want[1], filter[1], mask[1]);
    }
    else if (!on)
    {
        hs_unsubscribe(0);
        hs_unsubscribe(1);
    }

    bool active = s_sub[0].idx >= 0 || s_sub[1].idx >= 0;

    if (active != s_active)
    {
        s_active = active;
        memset(s_seen, 0, sizeof(s_seen));
        memset(s_heard, 0, sizeof(s_heard));

        if (!active)
        {
            ESP_LOGI(TAG, "hs filters: back to the chip's windows");
        }
    }

    can_core_frame_t fr;

    while (xQueueReceive(s_q, &fr, 0) == pdTRUE)
    {
        if (!s_active)
        {
            continue; /* left over from a subscription just ended */
        }

        s_stats.frames++;
        hs_frame(&fr, scratch);
    }
}

void ap_hs_tables_new(void)
{
    memset(s_seen, 0, sizeof(s_seen));
    memset(s_heard, 0, sizeof(s_heard));
}

bool ap_hs_takes(const ap_filter_t *f)
{
    return s_active && f->bus == AP_BUS_OBD &&
           s_sub[f->is_extended ? 1 : 0].idx >= 0;
}

bool ap_hs_heard(int f)
{
    if (f < 0 || f >= AP_MAX_FILTERS)
    {
        return false;
    }

    bool heard = s_heard[f];

    s_heard[f] = false;
    return heard;
}

void ap_hs_status_json(cJSON *stats)
{
    if (!s_on || stats == NULL)
    {
        return;
    }

    cJSON *h = cJSON_AddObjectToObject(stats, "filters_via_can");

    if (h == NULL)
    {
        return;
    }

    cJSON_AddBoolToObject(h, "active", s_active);
    cJSON_AddNumberToObject(h, "frames", s_stats.frames);
    cJSON_AddNumberToObject(h, "fed", s_stats.fed);
    cJSON_AddNumberToObject(h, "published", s_stats.published);
    cJSON_AddNumberToObject(h, "subscribes", s_stats.subscribes);

    for (int w = 0; w < 2; w++)
    {
        can_manager_subscriber_t sub;

        if (s_sub[w].idx >= 0 && can_manager_subscriber_get(s_sub[w].idx,
                                                            &sub))
        {
            cJSON_AddNumberToObject(h, (w == 1) ? "drops_29" : "drops_11",
                                    sub.drops);
        }
    }
}
