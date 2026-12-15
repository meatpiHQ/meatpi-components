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
 * @file data_logger_reads.c
 * @brief What the export routes served (moved out of data_logger_export.c
 *        on 2026-12-15, when the list of the last requests came): the
 *        counters of `GET /api/logger` `export{}`, the last
 *        DL_EXPORT_READS_KEEP requests (`export.recent[]`), the line in the
 *        log when a reader starts to catch up, and the two hooks of the
 *        composition root (the reader that keeps a counting device awake,
 *        the audit listener).
 *
 * Why the list: a user's Home Assistant stopped filling in the time the car
 * was away, and nothing on the unit said whether it had been asked, from
 * where, or what it had answered (the counters are sums since the boot).
 * Each entry is one answered request: what was asked (`since`), what went
 * out (rows, bytes), how many files the card held, the cursor it ended at,
 * whether the reader was told to come again, and who asked. RAM only: a
 * restart (a wake from sleep is one) starts it empty; the reader's own
 * record lasts longer (the integration's diagnostics).
 *
 * Written on an HTTP server task, read from any task (the status route, the
 * console): a spinlock keeps an entry whole for the copy.
 */
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_attr.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "http_server_manager.h"

#include "data_logger.h"
#include "data_logger_export.h"
#include "data_logger_private.h"

static const char *TAG = "data_logger";

/* a read that carries rows after this long without one is a reader that
   starts to catch up: said once, at I (the requests themselves at D) */
#define DL_READS_QUIET_MS (5u * 60u * 1000u)

/* what the routes served since boot (data_logger_stats fills the public
 * fields from it; plain words, a torn read is a stale counter at worst) */
static struct
{
    uint32_t reads;
    uint32_t rows;
    uint32_t bytes;
    uint32_t last_mono_ms;              /* 0 = never                     */
    uint32_t last_rows_ms;              /* the last read with rows       */
    char     last_cursor[32];
} s_export;

/* the last requests, a ring: s_next is the oldest entry's place once full */
static dl_export_read_t s_recent[DL_EXPORT_READS_KEEP] EXT_RAM_BSS_ATTR;
static uint32_t s_next;
static portMUX_TYPE s_recent_lock = portMUX_INITIALIZER_UNLOCKED;

static data_logger_reader_cb_t s_reader_cb;
static data_logger_audit_cb_t  s_audit_cb EXT_RAM_BSS_ATTR;

void dl_export_note_read(dl_export_read_t *read, struct httpd_req *req)
{
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000) | 1u;
    uint32_t counted = read->gone ? 0 : read->rows;

    read->mono_ms = now;
    read->peer[0] = '\0';

    if (req != NULL)
    {
        http_server_manager_peer_text(req, read->peer, sizeof(read->peer));
    }

    bool starts = read->rows > 0 &&
                  (s_export.last_rows_ms == 0 ||
                   now - s_export.last_rows_ms > DL_READS_QUIET_MS);

    s_export.reads++;
    s_export.rows += counted;
    s_export.bytes += read->bytes;
    s_export.last_mono_ms = now;
    snprintf(s_export.last_cursor, sizeof(s_export.last_cursor), "%lld:%ld",
             (long long)read->end_epoch, read->end_off);

    if (read->rows > 0)
    {
        s_export.last_rows_ms = now;
    }

    taskENTER_CRITICAL(&s_recent_lock);
    s_recent[s_next % DL_EXPORT_READS_KEEP] = *read;
    s_next++;
    taskEXIT_CRITICAL(&s_recent_lock);

    char line[DL_EXPORT_READ_JSON_MAX];

    if (dl_export_read_json(read, now, line, sizeof(line)) < 0)
    {
        line[0] = '\0';
    }

    if (starts)
    {
        ESP_LOGI(TAG, "%s reads the recorded %s again: %s",
                 read->peer[0] != '\0' ? read->peer : "a reader",
                 read->track ? "track" : "rows", line);
    }
    else
    {
        ESP_LOGD(TAG, "%s: %s", read->track ? "gpx" : "export", line);
    }

    if (counted > 0 && s_reader_cb != NULL)
    {
        s_reader_cb(counted);
    }
}

bool dl_export_recent_json(int i, char *out, size_t cap)
{
    dl_export_read_t copy;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000) | 1u;

    if (i < 0 || i >= DL_EXPORT_READS_KEEP)
    {
        return false;
    }

    taskENTER_CRITICAL(&s_recent_lock);

    uint32_t kept = (s_next < DL_EXPORT_READS_KEEP) ? s_next
                                                    : DL_EXPORT_READS_KEEP;
    bool there = (uint32_t)i < kept;

    if (there)
    {
        copy = s_recent[(s_next - kept + (uint32_t)i) % DL_EXPORT_READS_KEEP];
    }

    taskEXIT_CRITICAL(&s_recent_lock);

    return there && dl_export_read_json(&copy, now, out, cap) > 0;
}

void dl_export_stats(data_logger_stats_t *out)
{
    out->export_reads = s_export.reads;
    out->export_rows = s_export.rows;
    out->export_bytes = s_export.bytes;
    out->export_age_s = -1;

    if (s_export.last_mono_ms != 0)
    {
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

        out->export_age_s = (int32_t)((now - s_export.last_mono_ms) / 1000u);
    }

    snprintf(out->export_cursor, sizeof(out->export_cursor), "%s",
             s_export.last_cursor);
}

esp_err_t data_logger_set_reader_cb(data_logger_reader_cb_t cb)
{
    s_reader_cb = cb;
    return ESP_OK;
}

void dl_audit(data_logger_audit_t what, struct httpd_req *req)
{
    char who[40] = ""; /* an IPv6 address written out in full */

    if (s_audit_cb == NULL)
    {
        return;
    }

    if (req != NULL)
    {
        http_server_manager_peer_text(req, who, sizeof(who));
    }

    s_audit_cb(what, who);
}

esp_err_t data_logger_set_audit_cb(data_logger_audit_cb_t cb)
{
    s_audit_cb = cb;
    return ESP_OK;
}
