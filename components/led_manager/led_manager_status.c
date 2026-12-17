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
 * @file led_manager_status.c
 * @brief The LED's status table at run time (2026-12-15): the glue over the
 *        pure table (led_manager_status_core.c).
 *
 * One small task (PSRAM stack, no internal RAM) looks at the table once a
 * second and at once after a status.changed (event_manager's observer wakes
 * it), picks the first row whose `when` holds (event_manager_eval_when) and
 * sets it at the STATUS layer when the row or its colour/mode changed. The
 * same task lets go of a timed preview (POST /api/led/try). It runs where
 * nothing else waits for it: the dispatcher and the httpd are never asked to
 * do the I2C write, and while the LED is stopped (the unit sleeps) it only
 * waits, so it does not wake the CPU through the naps.
 */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "event_manager.h"

#include "led_manager_private.h"
#include "led_manager_status_core.h"

#define STATUS_PERIOD_MS 1000

static lm_status_table_t s_tab EXT_RAM_BSS_ATTR;
static lm_status_shown_t s_shown = { .row = -1 };
static int s_pick = -1;           /* the row that holds, shown or not */
static bool s_enabled;            /* `status_enabled` (default off), boot-applied */
static bool s_active;             /* the LED runs (not stopped for sleep) */

/* a timed preview: when it ends and what the ALERT layer held before it */
static bool s_try_pending;
static int64_t s_try_deadline_us;
static lm_preview_t s_try_tok;

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;       /* internal: FreeRTOS object */
static TaskHandle_t s_task;
static StaticTask_t s_tcb;                 /* internal: FreeRTOS object */
static StackType_t s_stack[8192] EXT_RAM_BSS_ATTR; /* eval_when needs ~3 KB */

esp_err_t lm_status_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
    return ESP_OK;
}

/* ---- settings ------------------------------------------------------------------ */

esp_err_t lm_status_apply(const cJSON *settings)
{
    const cJSON *en = cJSON_GetObjectItemCaseSensitive(settings,
                                                       "status_enabled");
    const cJSON *rows = cJSON_GetObjectItemCaseSensitive(settings, "status");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_enabled = cJSON_IsTrue(en);   /* opt-in: absent = off (2026-12-15) */

    esp_err_t err = lm_status_load(&s_tab, rows);

    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t lm_status_check(const cJSON *settings, char *err, size_t len)
{
    return lm_status_validate(
        cJSON_GetObjectItemCaseSensitive(settings, "status"),
        event_manager_eval_when, err, len);
}

/* ---- the evaluation ------------------------------------------------------------- */

static void evaluate(void)
{
    led_manager_state_t st;
    lm_status_act_t act;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_pick = lm_status_pick(&s_tab, event_manager_eval_when);
    act = lm_status_decide(&s_shown, &s_tab, s_pick, &st);
    xSemaphoreGive(s_lock);

    if (act == LM_STATUS_SET &&
        led_manager_set(LED_MANAGER_PRIO_STATUS, &st) != ESP_OK)
    {
        s_shown.row = -2;      /* not shown: the next pass sets it again */
    }
    else if (act == LM_STATUS_CLEAR)
    {
        (void)led_manager_clear(LED_MANAGER_PRIO_STATUS);
    }
}

/* ms until the preview ends (0 = now), or -1 when there is none */
static int64_t try_left_ms(void)
{
    int64_t left = -1;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_try_pending)
    {
        left = (s_try_deadline_us - esp_timer_get_time() + 999) / 1000;
        left = (left < 0) ? 0 : left;
    }
    xSemaphoreGive(s_lock);
    return left;
}

/* the preview is over: give back the ALERT layer it found. Under the table
   lock, so a new preview cannot slip in between the check and the end (lock
   order: table, then the LED's; the LED's never calls back here) */
static void try_expire(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_try_pending && esp_timer_get_time() >= s_try_deadline_us)
    {
        s_try_pending = false;
        lm_alert_preview_end(&s_try_tok);
    }
    xSemaphoreGive(s_lock);
}

static void status_task(void *arg)
{
    (void)arg;

    while (true)
    {
        TickType_t wait = (s_active && s_enabled)
                              ? pdMS_TO_TICKS(STATUS_PERIOD_MS)
                              : portMAX_DELAY;
        int64_t left = try_left_ms();

        if (left >= 0 && pdMS_TO_TICKS(left) < wait)
        {
            wait = pdMS_TO_TICKS(left);
        }

        (void)ulTaskNotifyTake(pdTRUE, wait);
        try_expire();
        if (s_active && s_enabled)
        {
            evaluate();
        }
    }
}

static void wake(void)
{
    if (s_task != NULL)
    {
        xTaskNotifyGive(s_task);
    }
}

void lm_status_resume(void)
{
    if (s_task == NULL)
    {
        s_task = xTaskCreateStatic(status_task, "led_status",
                                   sizeof(s_stack) / sizeof(s_stack[0]),
                                   NULL, 3, s_stack, &s_tcb);
        event_manager_set_status_observer(wake);
    }
    s_active = true;
    wake();             /* look now: the LED was dark, the table may have moved */
}

void lm_status_pause(void)
{
    s_active = false;   /* the task then waits for a resume (or a preview end) */
}

/* ---- the preview ----------------------------------------------------------------- */

esp_err_t lm_status_try(const led_manager_state_t *st, int seconds)
{
    if (s_task == NULL || !s_active)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    /* a second preview over a running one keeps what the first found */
    esp_err_t err = lm_alert_preview_begin(st, &s_try_tok);

    if (err == ESP_OK)
    {
        s_try_pending = true;
        s_try_deadline_us = esp_timer_get_time() + (int64_t)seconds * 1000000;
    }
    xSemaphoreGive(s_lock);
    if (err == ESP_OK)
    {
        wake();
    }
    return err;
}

/* ---- GET /api/led: the status object ----------------------------------------------- */

cJSON *lm_status_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *errs = cJSON_CreateArray();

    if (o == NULL || errs == NULL)
    {
        cJSON_Delete(o);
        cJSON_Delete(errs);
        return NULL;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON_AddBoolToObject(o, "enabled", s_enabled);
    cJSON_AddNumberToObject(o, "row", s_enabled ? s_pick : -1);
    cJSON_AddStringToObject(o, "name", (s_enabled && s_pick >= 0)
                                           ? s_tab.row[s_pick].name : "");
    for (int i = 0; i < s_tab.n; i++)
    {
        if (s_tab.row[i].error[0] == '\0')
        {
            continue;
        }

        cJSON *e = cJSON_CreateObject();

        if (e == NULL)
        {
            break;
        }
        cJSON_AddNumberToObject(e, "row", i);
        cJSON_AddStringToObject(e, "error", s_tab.row[i].error);
        cJSON_AddItemToArray(errs, e);
    }
    xSemaphoreGive(s_lock);

    cJSON_AddItemToObject(o, "error_rows", errs);
    return o;
}
