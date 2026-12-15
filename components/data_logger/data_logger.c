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
 * @file data_logger.c
 * @brief The lifecycle and the public API (see include/data_logger.h for
 *        the model): init, start, stop, the restart hook, the producers'
 *        entry points and the status. Settings live in
 *        data_logger_settings.c (standard 4.1), the writer task and its
 *        streams in data_logger_writer.c, the card-side file operations in
 *        data_logger_store.c, the clock in data_logger_journal.c (split
 *        2026-10-13: the file had grown to twice the standard's size), the
 *        name table and the record rings in data_logger_envelope.c (split
 *        2026-11-29, issue #1107).
 *
 * Two streams since 2026-07-09 (TASK addendum): params
 * (dl_<epoch>.<ext>, `format` setting) and CAN frames
 * (can_<epoch>.<ext>, `can_format`/`can_log`), each with its own
 * engine instance, rotation and retention. Separate rings so a CAN
 * flood can never evict param records.
 *
 * The clock (2026-10-13, issue #984): every record is stamped with the
 * wall clock AND the monotonic clock; the writer re-bases the records
 * queued before a clock step (data_logger_journal.c).
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include "log_manager.h"
#include "restart_tracker.h"

#include "data_logger_envelope.h"
#include "data_logger_export.h"
#include "data_logger_private.h"

static const char *TAG = "data_logger";

/* the restart tracker's state, read once at start on the main task (the
 * boot count names this boot in the clock journal); PSRAM: it is big */
static restart_tracker_state_t s_rt EXT_RAM_BSS_ATTR;

static data_logger_stats_t s_stats;  /* enabled, running, salvaged; the
                                        streams and the storage counters
                                        are the writer's and the store's */
static bool s_hooked;                /* esp_restart shutdown handler in place */

/* The intake, closed by the sleep entry (2026-12-10, Ali: the unit does not
 * log while it sleeps; issue #1128). Between two naps of a sleep whatever is
 * ready runs for a moment, a rule that writes a row among it: until then such
 * rows queued behind the stopped writer, stamped inside the sleep, and the
 * next boot wrote them. Closed, no producer's row is taken; the next start
 * opens it, which after a sleep is the next boot's (a wake is a restart). */
static volatile bool s_closed;

static void hook_once(void);

/* ---- the CAN front end's way in, the settings' landing point -------------------- */

esp_err_t dl_frame_push(const dl_record_t *rec)
{
    if (!dl_settings_config()->enabled || s_closed ||
        !dl_writer_stream_active(DL_ST_CAN))
    {
        return ESP_ERR_INVALID_STATE;
    }

    return dl_core_push(DL_ST_CAN, rec);
}

/* on_apply's landing point for the writer-owned knobs: the frame ring's
 * live length in the envelope, the engine binding and the stream limits in
 * the writer */
void dl_core_apply(const dl_cfg_t *cfg)
{
    dl_core_frame_ring_len(cfg->ring_len);

    if (cfg->enabled)
    {
        hook_once(); /* records queue from here on, started or not */
    }

    dl_writer_bind(cfg);
}

/* ---- lifecycle -------------------------------------------------------------- */

esp_err_t data_logger_init(void)
{
    static const log_descriptor_t LOG_DESC =
        { "data_logger", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC);

    uint32_t lost = 0;
    uint32_t names_freed = 0;
    uint32_t carried = dl_core_init(&lost, &names_freed);

    if (carried > 0)
    {
        s_stats.salvaged = carried;
        ESP_LOGW(TAG, "salvaged %lu record(s) queued before the last reset",
                 (unsigned long)carried);
    }

    if (lost > 0)
    {
        s_stats.salvage_dropped = lost;
        ESP_LOGW(TAG, "%lu queued record(s) did not reach the PSRAM chip "
                 "whole before the last reset: dropped",
                 (unsigned long)lost);
    }

    if (names_freed > 0)
    {
        ESP_LOGI(TAG, "name table: %lu name(s) of the last run freed",
                 (unsigned long)names_freed);
    }

    /* the last boot's own count, which went with it until 2026-12-10 (issue
       #1128: a sleep longer than the queue holds, `dropped` 0 after the wake) */
    s_stats.dropped_last_boot = dl_core_dropped_last(DL_ST_PARAM);
    s_stats.frames_dropped_last_boot = dl_core_dropped_last(DL_ST_CAN);

    if (s_stats.dropped_last_boot > 0 || s_stats.frames_dropped_last_boot > 0)
    {
        ESP_LOGW(TAG, "the last boot's queues were full: %lu row(s) and %lu "
                 "frame(s) dropped, the oldest ones",
                 (unsigned long)s_stats.dropped_last_boot,
                 (unsigned long)s_stats.frames_dropped_last_boot);
    }

    dl_events_register();
    return dl_settings_register();
}

/* esp_restart() runs this before the reset: user restart, settings
 * apply, OTA, CLI, factory reset: the files are flushed and closed the
 * way sleep entry does it (ROBUSTNESS.md case 7), and what is queued
 * after that (a producer that still ran, a logger a settings write
 * enabled that starts at the next boot) is written to the PSRAM chip
 * with the name table: the reset drops the cache. Panics never get here;
 * the PSRAM envelope and the records' checks cover those (case 6). */
static void dl_on_shutdown(void)
{
    if (s_stats.running)
    {
        ESP_LOGI(TAG, "restart: flushing and closing the log files");
        data_logger_stop();
    }

    dl_core_commit();
}

/* registered once, the first time records can be queued (the logger
 * starts, or a settings write enables it): a build with the logger off
 * leaves the shutdown handler's slot to others (IDF has five) */
static void hook_once(void)
{
    if (!s_hooked && esp_register_shutdown_handler(dl_on_shutdown) == ESP_OK)
    {
        s_hooked = true;
    }
}

esp_err_t data_logger_start(void)
{
    const dl_cfg_t *cfg = dl_settings_config();

    s_closed = false; /* a start takes rows again, whatever closed it */

    if (!dl_settings_is_configured())
    {
        ESP_LOGE(TAG, "unconfigured; not starting");
        return ESP_ERR_INVALID_STATE; /* standard 4.3 step 5 */
    }

    s_stats.enabled = cfg->enabled;

    if (!cfg->enabled)
    {
        ESP_LOGI(TAG, "disabled in settings");
        return ESP_OK;
    }

    /* the boot count names this boot in the clock journal (main task:
       the tracker's state is copied under its lock, into PSRAM) */
    if (restart_tracker_get_state(&s_rt) == ESP_OK)
    {
        dl_journal_set_boot(s_rt.boot_count);
    }

    hook_once();

    if (dl_writer_start() != ESP_OK)
    {
        return ESP_FAIL;
    }

    s_stats.running = true;
    ESP_LOGI(TAG, "started (params=%s%s, can=%s%s, batch %lu, "
             "flush %lu ms)", dl_writer_engine_name(DL_ST_PARAM),
             cfg->autopid_log == 2 ? "+autopid.all"
             : cfg->autopid_log == 1 ? "+autopid.changed" : "",
             dl_writer_stream_active(DL_ST_CAN)
                 ? dl_writer_engine_name(DL_ST_CAN) : "off",
             (dl_writer_stream_active(DL_ST_CAN) && cfg->can.monitor_all)
                 ? "/all-ids" : "",
             (unsigned long)cfg->batch_rows,
             (unsigned long)cfg->flush_ms);
    return ESP_OK;
}

esp_err_t data_logger_stop(void)
{
    s_stats.running = false;
    dl_writer_stop();
    return ESP_OK;
}

esp_err_t data_logger_stop_for_sleep(void)
{
    /* the intake first, the writer behind it: what the writer finds queued
       is from before the sleep, and nothing joins it behind its back */
    s_closed = true;

    if (s_stats.running)
    {
        ESP_LOGI(TAG, "sleep: no row is taken from here on; what is queued "
                 "is written first");
    }

    return data_logger_stop();
}

bool dl_intake_closed(void)
{
    return s_closed;
}

/* ---- public API --------------------------------------------------------------- */

esp_err_t data_logger_register_param(const char *source, const char *name,
                                     dl_param_t *out)
{
    return dl_core_register(source, name, out);
}

void data_logger_capacity(size_t *used, size_t *cap)
{
    uint32_t names = 0;
    uint32_t refused = 0;

    dl_core_names(&names, &refused);
    *used = names;
    *cap = DL_MAX_PARAMS;
}

/* @p asleep: a row the user asked for while the unit sleeps (a rule with
   "Run while WiCAN sleeps", 2026-12-10) passes the closed intake */
static esp_err_t param_push(dl_param_t param, int64_t epoch_ms, double value,
                            uint8_t flags, bool asleep)
{
    if (!dl_core_param_used(param))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!dl_settings_config()->enabled || (s_closed && !asleep))
    {
        return ESP_ERR_INVALID_STATE;
    }

    dl_record_t rec =
    {
        .ts_ms = epoch_ms,
        .u.p = { .value = value, .param = param },
        .kind = DL_REC_PARAM,
        .flags = flags,
        .mono_ms = (uint32_t)(esp_timer_get_time() / 1000),
    };

    return dl_core_push(DL_ST_PARAM, &rec);
}

esp_err_t data_logger_write_at(dl_param_t param, int64_t epoch_ms,
                               double value)
{
    /* an explicit stamp is the producer's word: never re-based */
    return param_push(param, epoch_ms, value, DL_REC_ABS, false);
}

static esp_err_t write_now(dl_param_t param, double value, bool asleep)
{
    struct timeval tv;

    gettimeofday(&tv, NULL);
    return param_push(param,
                      (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000,
                      value, 0, asleep);
}

esp_err_t data_logger_write(dl_param_t param, double value)
{
    return write_now(param, value, false);
}

esp_err_t dl_write_asleep(dl_param_t param, double value)
{
    return write_now(param, value, true);
}

/* the value sinks' common part: the `autopid_log` gate (off: nothing,
 * changed: when the producer says so, all: every sample), the name's
 * lookup and the ring push. No IO. A sink has nobody to answer: a name
 * the table does not take is counted and said there (dl_core_register). */
static void value_sink(const char *source, const char *name, double value,
                       bool changed)
{
    const dl_cfg_t *cfg = dl_settings_config();

    if (cfg->autopid_log == 0 || (cfg->autopid_log == 1 && !changed) ||
        !cfg->enabled || s_closed)
    {
        return; /* closed: no name is taken for a row that is not */
    }

    dl_param_t param;

    if (dl_core_register(source, name, &param) != ESP_OK)
    {
        return; /* counted in names.refused, the first one said */
    }

    (void)data_logger_write(param, value);
}

/* autopid value sink: main wires it to autopid_set_value_sink().
 * Poller/filter task context: the name's lookup + ring push, no IO. */
void data_logger_autopid_sink(const char *name, const char *unit,
                              double value, bool changed)
{
    (void)unit;
    value_sink("autopid", name, value, changed);
}

/* device value sink (2026-11-22): what the unit measures itself, under the
 * name its status push uses, so the record of a drive holds it next to
 * the car's parameters (`device.batt_voltage`). Same gate. */
void data_logger_device_sink(const char *name, double value, bool changed)
{
    value_sink("device", name, value, changed);
}

esp_err_t data_logger_stats(data_logger_stats_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out = s_stats;
    dl_writer_stats(out);   /* the streams and the storage counters */

    out->queued = dl_core_fill(DL_ST_PARAM);
    out->dropped = dl_core_dropped(DL_ST_PARAM);
    out->can_queued = dl_core_fill(DL_ST_CAN) + dl_can_queued();
    out->frames_dropped = dl_core_dropped(DL_ST_CAN);
    out->paused = dl_writer_gated();
    out->names_cap = DL_MAX_PARAMS;
    dl_core_names(&out->names_used, &out->names_refused);

    /* the clock */
    dl_clock_stats_t cs;

    dl_journal_stats(&cs);
    out->clock_valid = cs.valid;
    snprintf(out->clock_source, sizeof(out->clock_source), "%s",
             dl_clock_source_name(cs.source));
    out->clock_steps = cs.steps_this_boot;
    out->clock_rotations = cs.rotations_by_clock;
    out->journal_bytes = cs.journal_bytes;

    /* the params stream as configured, and what the export served */
    const dl_cfg_t *cfg = dl_settings_config();
    static const char *const AP_LOG[] = { "off", "changed", "all" };

    snprintf(out->format, sizeof(out->format), "%s", cfg->format);
    snprintf(out->autopid_log, sizeof(out->autopid_log), "%s",
             AP_LOG[cfg->autopid_log < 3 ? cfg->autopid_log : 0]);
    dl_export_stats(out);
    return ESP_OK;
}

void dl_runtime_gate(bool on)
{
    dl_writer_set_gate(on);
}
