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
 * @file security_log.c
 * @brief The security log's device half: the queue every caller writes to,
 *        the two rings in external RAM, and the one task that puts an event
 *        into its ring and the ring into its file.
 *
 *        A file is written whole through filesystem_write() (a temp file,
 *        fsync, rename): after a power cut it is the old file or the new
 *        one. The task's stack is in external RAM; the filesystem runs the
 *        flash work on its internal-stack worker for such a caller.
 *
 *        How often a file is written is bounded, because every write is a
 *        few flash blocks: a change at once, a new access record at most
 *        every 5 s, a count that only went up at most every 60 s. Wrong
 *        passwords tried around the clock from changing addresses come to
 *        17,280 writes a day, which the data partition's wear levelling
 *        carries for years.
 *
 *        A record filed before the clock is known (the start's own records
 *        are filed before the clock chip is read) gets its time as soon as
 *        the clock is known, in the same start: the task looks every 2 s
 *        while such a record waits, and at no other time.
 */
#include "security_log.h"

#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "filesystem.h"
#include "log_manager.h"
#include "restart_tracker.h"
#include "rtc_manager.h"

#include "security_log_core.h"
#include "security_log_private.h"

static const char *TAG = "security_log";

#define SL_DIR           "/data/seclog"
#define SL_QUEUE_LEN     24
#define SL_TASK_STACK    6144
#define SL_NEW_ACCESS_MS 5000U  /* a new access record is in its file within */
#define SL_FOLD_MS       60000U /* a count that only went up, within         */
#define SL_RETRY_MS      60000U /* a write that failed is tried again after  */
#define SL_FLUSH_HOOK_MS 1500U  /* a planned restart waits this long at most */
#define SL_CLOCK_POLL_MS 2000U  /* a record without a time: look at the clock */
#define SL_FILE_MAX      (512U * SL_REC_LEN) /* a larger file is not ours    */

/* an item of the queue with this event asks for the files, it is no event */
#define SL_FLUSH_MARK SECURITY_LOG_NONE

static const char *const FILES[SECURITY_LOG_CLASSES] =
{
    SL_DIR "/access.bin",
    SL_DIR "/change.bin",
};

/* external RAM: 2 x 11.8 KB of rings, the file image, the queue, the stack */
static sl_ring_t   s_ring[SECURITY_LOG_CLASSES] EXT_RAM_BSS_ATTR;
static uint8_t     s_image[SECURITY_LOG_CAPACITY * SL_REC_LEN] EXT_RAM_BSS_ATTR;
static uint8_t     s_q_store[SL_QUEUE_LEN * sizeof(security_log_entry_t)]
    EXT_RAM_BSS_ATTR;
static StackType_t s_stack[SL_TASK_STACK] EXT_RAM_BSS_ATTR;

static StaticTask_t      s_tcb;         /* internal: FreeRTOS object */
static StaticQueue_t     s_q_buf;       /* internal: FreeRTOS object */
static StaticSemaphore_t s_lock_buf;    /* internal: FreeRTOS object */
static StaticSemaphore_t s_flushed_buf; /* internal: FreeRTOS object */
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED; /* internal: spinlock */

static QueueHandle_t     s_q EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_lock EXT_RAM_BSS_ATTR;    /* the rings, the counters */
static SemaphoreHandle_t s_flushed EXT_RAM_BSS_ATTR; /* given once per flush mark */
static TaskHandle_t      s_task EXT_RAM_BSS_ATTR;

static uint16_t s_boot EXT_RAM_BSS_ATTR;
static uint32_t s_next_seq EXT_RAM_BSS_ATTR;    /* 1 from security_log_init() on */
static uint32_t s_dropped EXT_RAM_BSS_ATTR;     /* under s_mux: any task counts here */
static uint32_t s_write_fails EXT_RAM_BSS_ATTR; /* under s_lock */
static uint32_t s_bad_records EXT_RAM_BSS_ATTR; /* under s_lock */
static bool     s_loaded EXT_RAM_BSS_ATTR;

/* the writer task's own: which file is behind its ring, and until when */
static bool       s_dirty[SECURITY_LOG_CLASSES] EXT_RAM_BSS_ATTR;
static TickType_t s_due[SECURITY_LOG_CLASSES] EXT_RAM_BSS_ATTR;
/* a record of this start waits for the clock */
static bool       s_untimed EXT_RAM_BSS_ATTR;

/* ---- the files ---------------------------------------------------------------------- */

/** One class's file into its ring. The boot task (an internal stack). */
static void load_class(security_log_class_t c)
{
    size_t    len = 0;
    size_t    bad = 0;
    uint8_t  *buf = s_image;
    uint8_t  *big = NULL;
    esp_err_t err = filesystem_read(FILES[c], s_image, sizeof(s_image), &len);

    if (err == ESP_ERR_INVALID_SIZE && len <= SL_FILE_MAX)
    {
        /* a file of a build with a larger ring: read all of it, the newest
           records stay (sl_ring_load) */
        big = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);

        if (big != NULL)
        {
            buf = big;
            err = filesystem_read(FILES[c], big, len, &len);
        }
    }

    if (err == ESP_OK)
    {
        (void)sl_ring_load(&s_ring[c], buf, len, &bad);
    }
    else if (err != ESP_ERR_NOT_FOUND)
    {
        /* the file is there and cannot be read: the log starts empty, and
           says so in its first numbers */
        ESP_LOGW(TAG, "the %s file could not be read (%s): that part of the "
                 "log starts empty", security_log_class_name(c),
                 esp_err_to_name(err));
        bad = 1;
    }

    if (bad > 0 && err == ESP_OK)
    {
        ESP_LOGW(TAG, "the %s file: %u record(s) did not check out and were "
                 "left out, %u kept", security_log_class_name(c),
                 (unsigned)bad, (unsigned)s_ring[c].n);
        /* the file is written anew from what was kept, so that this is
           said once and not at every start */
        s_dirty[c] = true;
        s_due[c] = xTaskGetTickCount();
    }

    s_bad_records += (uint32_t)bad;
    heap_caps_free(big);
}

/** A ring to its file. The writer task. True when the file is the ring. */
static bool write_class(security_log_class_t c)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);

    size_t len = sl_ring_image(&s_ring[c], s_image, sizeof(s_image));

    xSemaphoreGive(s_lock);

    esp_err_t err = filesystem_write(FILES[c], s_image, len);

    if (err == ESP_OK)
    {
        return true;
    }

    if (err == ESP_ERR_INVALID_STATE)
    {
        /* the data partition is gone: a factory reset erased it and the
           restart is on its way. Nothing to keep, nothing to report */
        ESP_LOGD(TAG, "the %s file is not written: no data partition",
                 security_log_class_name(c));
        return true;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_write_fails++;
    xSemaphoreGive(s_lock);
    ESP_LOGW(TAG, "the %s file could not be written (%s): tried again in "
             "%u s", security_log_class_name(c), esp_err_to_name(err),
             (unsigned)(SL_RETRY_MS / 1000U));
    return false;
}

/* ---- the writer task ------------------------------------------------------------------ */

/** An event into its ring; its file is due by the class's rule. */
static void take_event(const security_log_entry_t *in)
{
    security_log_entry_t ev = *in;
    security_log_class_t c = sl_class_of(ev.event);

    /* the start's number is known from security_log_start() on, and an
       event may have been filed before it */
    ev.boot = s_boot;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    sl_add_t how = sl_ring_add(&s_ring[c], &ev, s_next_seq);

    if (how == SL_ADDED)
    {
        s_next_seq = (s_next_seq == UINT32_MAX) ? 1U : s_next_seq + 1U;
    }

    xSemaphoreGive(s_lock);

    uint32_t in_ms = 0; /* a change: at once */

    if (c == SECURITY_LOG_ACCESS)
    {
        in_ms = (how == SL_ADDED) ? SL_NEW_ACCESS_MS : SL_FOLD_MS;
    }

    TickType_t due = xTaskGetTickCount() + pdMS_TO_TICKS(in_ms);

    if (!s_dirty[c] || (int32_t)(due - s_due[c]) < 0)
    {
        s_due[c] = due;
    }

    s_dirty[c] = true;

    if (how == SL_ADDED && ev.time == 0)
    {
        s_untimed = true; /* filed before the clock was known */
    }
}

/** The clock is known: the records of this start that were filed before it
 *  get their time, and their files are due by their class's rule. */
static void set_times(void)
{
    uint32_t now = (uint32_t)time(NULL);
    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000LL);

    for (int c = 0; c < SECURITY_LOG_CLASSES; c++)
    {
        xSemaphoreTake(s_lock, portMAX_DELAY);

        size_t n = sl_ring_set_times(&s_ring[c], s_boot, now, up);

        xSemaphoreGive(s_lock);

        if (n == 0)
        {
            continue;
        }

        TickType_t due = xTaskGetTickCount() +
                         pdMS_TO_TICKS((c == SECURITY_LOG_ACCESS)
                                           ? SL_NEW_ACCESS_MS : 0U);

        if (!s_dirty[c] || (int32_t)(due - s_due[c]) < 0)
        {
            s_due[c] = due;
        }

        s_dirty[c] = true;
        ESP_LOGI(TAG, "the clock is known: %u %s record(s) of this start "
                 "have their time", (unsigned)n, security_log_class_name(c));
    }

    s_untimed = false;
}

/** How long the task may sleep: until the first file that is due. */
static TickType_t next_wait(void)
{
    TickType_t now = xTaskGetTickCount();
    /* a record that waits for the clock: look again soon */
    TickType_t wait = s_untimed ? pdMS_TO_TICKS(SL_CLOCK_POLL_MS)
                                : portMAX_DELAY;

    for (int c = 0; c < SECURITY_LOG_CLASSES; c++)
    {
        if (!s_dirty[c])
        {
            continue;
        }

        int32_t left = (int32_t)(s_due[c] - now);

        if (left <= 0)
        {
            return 0;
        }

        if ((TickType_t)left < wait)
        {
            wait = (TickType_t)left;
        }
    }

    return wait;
}

/** Write what is due (@p all: whatever is behind). */
static void write_due(bool all)
{
    TickType_t now = xTaskGetTickCount();

    for (int c = 0; c < SECURITY_LOG_CLASSES; c++)
    {
        if (!s_dirty[c] || (!all && (int32_t)(now - s_due[c]) < 0))
        {
            continue;
        }

        if (write_class((security_log_class_t)c))
        {
            s_dirty[c] = false;
        }
        else
        {
            s_due[c] = xTaskGetTickCount() + pdMS_TO_TICKS(SL_RETRY_MS);
        }
    }
}

static void writer(void *arg)
{
    (void)arg;

    while (true)
    {
        security_log_entry_t e;
        bool                 flush = false;
        int                  taken = 0;

        /* what waits in the queue goes into the rings first, so that one
           write carries a burst; a full queue's worth at most per round, so
           that a flood cannot keep a file that is due from being written */
        while (taken < SL_QUEUE_LEN &&
               xQueueReceive(s_q, &e, (taken == 0) ? next_wait() : 0) == pdTRUE)
        {
            taken++;

            if (e.event == SL_FLUSH_MARK)
            {
                flush = true;
                break;
            }

            take_event(&e);
        }

        if (s_untimed && rtc_manager_time_valid())
        {
            set_times();
        }

        write_due(flush);

        if (flush)
        {
            xSemaphoreGive(s_flushed);
            ESP_LOGD(TAG, "writer stack_hw=%u B",
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
        }
    }
}

/* ---- the public surface ----------------------------------------------------------------- */

void security_log_event(security_log_event_t event, security_log_via_t via,
                        const char *who, const char *detail)
{
    security_log_entry_t e;

    if (s_q == NULL || event == SECURITY_LOG_NONE)
    {
        return; /* before init: nobody to tell */
    }

    uint32_t now = rtc_manager_time_valid() ? (uint32_t)time(NULL) : 0U;

    /* the start's number: the writer's (take_event) */
    sl_make(&e, (uint8_t)event, (uint8_t)via, who, detail, now,
            (uint32_t)(esp_timer_get_time() / 1000000LL), 0);

    if (xQueueSend(s_q, &e, 0) != pdTRUE)
    {
        portENTER_CRITICAL(&s_mux);
        s_dropped++;
        portEXIT_CRITICAL(&s_mux);
    }
}

size_t security_log_read(security_log_entry_t *out, size_t max)
{
    if (out == NULL || max == 0 || s_lock == NULL)
    {
        return 0;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    size_t n = sl_merge(&s_ring[SECURITY_LOG_ACCESS], &s_ring[SECURITY_LOG_CHANGE],
                        out, max);

    xSemaphoreGive(s_lock);
    return n;
}

void security_log_stats(security_log_stats_t *out)
{
    if (out == NULL)
    {
        return;
    }

    memset(out, 0, sizeof(*out));

    if (s_lock == NULL)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (int c = 0; c < SECURITY_LOG_CLASSES; c++)
    {
        out->count[c] = s_ring[c].n;
    }

    out->next_seq = s_next_seq;
    out->boot = s_boot;
    out->write_fails = s_write_fails;
    out->bad_records = s_bad_records;
    out->loaded = s_loaded;
    xSemaphoreGive(s_lock);

    portENTER_CRITICAL(&s_mux);
    out->dropped = s_dropped;
    portEXIT_CRITICAL(&s_mux);
}

bool security_log_flush(uint32_t timeout_ms)
{
    security_log_entry_t mark;

    if (s_task == NULL || xTaskGetCurrentTaskHandle() == s_task)
    {
        return false;
    }

    memset(&mark, 0, sizeof(mark)); /* event SL_FLUSH_MARK */
    (void)xSemaphoreTake(s_flushed, 0); /* an answer nobody waited for */

    /* behind everything reported so far: the mark is answered when those
       are in their rings and the rings in their files */
    if (xQueueSend(s_q, &mark, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
    {
        return false;
    }

    return xSemaphoreTake(s_flushed, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

/** A planned restart: what was reported is written before the device goes. */
static void on_pre_restart(restart_tracker_planned_reason_t reason,
                           restart_tracker_source_t source, uint32_t flags)
{
    (void)reason;
    (void)source;
    (void)flags;

    if (!security_log_flush(SL_FLUSH_HOOK_MS))
    {
        ESP_LOGW(TAG, "the log was not written in %u ms before this restart: "
                 "its last events may be missing", (unsigned)SL_FLUSH_HOOK_MS);
    }
}

/* ---- lifecycle ---------------------------------------------------------------------------- */

esp_err_t security_log_init(void)
{
    static const log_descriptor_t LOG_DESC = { "security_log", ESP_LOG_INFO };

    if (s_q != NULL)
    {
        return ESP_OK;
    }

    log_manager_register(&LOG_DESC);

    s_next_seq = 1U;
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    s_flushed = xSemaphoreCreateBinaryStatic(&s_flushed_buf);
    s_q = xQueueCreateStatic(SL_QUEUE_LEN, sizeof(security_log_entry_t),
                             s_q_store, &s_q_buf);

    if (s_lock == NULL || s_flushed == NULL || s_q == NULL)
    {
        s_q = NULL;
        return ESP_ERR_NO_MEM;
    }

    return sl_settings_register();
}

esp_err_t security_log_start(void)
{
    if (s_task != NULL)
    {
        return ESP_OK;
    }

    if (s_q == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    /* nobody reads before the task runs, and the task does not run yet:
       the rings are filled without the lock, the numbers under it */
    for (int c = 0; c < SECURITY_LOG_CLASSES; c++)
    {
        load_class((security_log_class_t)c);
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_next_seq = sl_next_seq(&s_ring[SECURITY_LOG_ACCESS],
                             &s_ring[SECURITY_LOG_CHANGE]);
    s_boot = sl_next_boot(&s_ring[SECURITY_LOG_ACCESS],
                          &s_ring[SECURITY_LOG_CHANGE]);
    s_loaded = true;
    xSemaphoreGive(s_lock);

    s_task = xTaskCreateStatic(writer, "security_log",
                               sizeof(s_stack) / sizeof(s_stack[0]), NULL, 3,
                               s_stack, &s_tcb);

    if (s_task == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = restart_tracker_add_pre_restart_hook(on_pre_restart);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "no pre-restart hook (%s): a planned restart can lose "
                 "the last access events", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "started: %u access and %u change record(s), start %u, "
             "next number %lu", (unsigned)s_ring[SECURITY_LOG_ACCESS].n,
             (unsigned)s_ring[SECURITY_LOG_CHANGE].n, (unsigned)s_boot,
             (unsigned long)s_next_seq);
    return ESP_OK;
}
