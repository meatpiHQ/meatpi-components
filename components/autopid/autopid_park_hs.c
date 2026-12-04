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
 * @file autopid_park_hs.c
 * @brief The filters of the car's own bus read by WiCAN's CAN controller
 *        (autopid_park_hs.h): the subscriptions and the feed, in the poller
 *        task alone. Off unless `park_hs_filters` (its own switch: a car
 *        with one bus needs no `park_listen`, GitHub issue #1109).
 *
 * One queue, subscribed once per id width with the bits those filters' ids
 * share (ap_hs_mask): can_manager drops the oldest frame when it is full,
 * and only the newest of an id matters. Every loop the poller drains it;
 * a frame feeds each filter with its id (ap_hs_match) at once when its
 * bytes changed, else once per the filter's period (ap_park_due), as the
 * parked listener does. The subscriptions follow the tables (a changed
 * mask subscribes again) and come up when the node does (can_manager may
 * start after AutoPID, or not at all: then the filters keep their chip
 * windows).
 */
#include "autopid_park_hs.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "battery_monitor.h"
#include "can_manager.h"

#include "autopid_bus.h"
#include "autopid_park.h"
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

static bool s_on;                  /* the park_hs_filters setting */
static bool s_active;              /* at least one subscription   */
static hs_sub_t s_sub[2] = { { -1, 0, 0 }, { -1, 0, 0 } }; /* 11, 29 bit */
static int64_t s_retry_us;
static hs_stats_t s_stats;

static QueueHandle_t s_q;
static StaticQueue_t s_q_buf;                         /* internal object */
static uint8_t s_q_store[AP_HS_Q_LEN * sizeof(can_core_frame_t)]
    EXT_RAM_BSS_ATTR;
static ap_park_seen_t s_seen[AP_MAX_FILTERS] EXT_RAM_BSS_ATTR;
static bool s_heard[AP_MAX_FILTERS] EXT_RAM_BSS_ATTR;

void ap_hs_apply_settings(const cJSON *settings)
{
    s_on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(settings,
                                                         "park_hs_filters"));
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

    if (can_manager_subscribe_queue(s_q, filter, mask, w == 1, false,
                                    &idx) != ESP_OK)
    {
        s_retry_us = esp_timer_get_time() + AP_HS_RETRY_US;
        return; /* the node is not up (yet): the chip windows go on */
    }

    (void)can_manager_subscriber_name(idx, "autopid_hs");
    s_sub[w] = (hs_sub_t){ idx, filter, mask };
    s_stats.subscribes++;
    ESP_LOGI(TAG, "hs filters: the CAN controller feeds the %s filters "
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

        int f = ap_hs_match(cfg, ap_core_sched(), fr->id, fr->ext, from);
        bool due = (f >= 0) &&
                   ap_park_due(&s_seen[f], fr->data, fr->dlc,
                               cfg->filters[f].period_ms,
                               esp_timer_get_time());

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

void ap_hs_update(ap_param_t *scratch)
{
    bool on = s_on;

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

    /* "park" exists only while park_listen is on; this switch is its own */
    cJSON *park = cJSON_GetObjectItemCaseSensitive(stats, "park");

    if (park == NULL)
    {
        park = cJSON_AddObjectToObject(stats, "park");
    }

    cJSON *h = (park != NULL) ? cJSON_AddObjectToObject(park, "hs") : NULL;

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
