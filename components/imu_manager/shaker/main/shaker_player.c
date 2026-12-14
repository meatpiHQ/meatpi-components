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
 * @file shaker_player.c
 * @brief The player task: one program at a time, every step at its place
 *        on a schedule fixed at the start, and the record of what played.
 */
#include "shaker_player.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "tm6605.h"

#define PLAYER_STACK        4096
#define PLAYER_PRIORITY     10      /* above the command line (1)           */
#define BUZZ_RETRIGGER_US   8000000 /* the chip's long effect ends at 10 s  */
#define STOP_WAIT_MS        500
#define SLEEP_CHUNK_MS      60000

typedef enum
{
    PLAY_NEXT = 0,   /* go on with the next step          */
    PLAY_DONE,       /* the last vibration has ended      */
    PLAY_ABORTED,    /* stopped from the command line     */
} play_result_t;

static const char *TAG = "shaker";

/* no PSRAM in this build (README, "Memory"): all of it is internal RAM */
static StaticTask_t s_tcb;
static StackType_t s_stack[PLAYER_STACK];
static TaskHandle_t s_task;
static StaticSemaphore_t s_lock_buf;
static SemaphoreHandle_t s_lock;

static shaker_prog_t s_prog;
static volatile shaker_state_t s_state;
static volatile uint32_t s_run;
static volatile uint32_t s_stop_run; /* the run a stop was asked for */
static int64_t s_t0_us;
static int64_t s_end_us;
static uint16_t s_step;
static uint32_t s_pass;

static shaker_segment_t s_log[SHAKER_LOG_SEGMENTS];
static uint32_t s_seg_next = 1;
static uint32_t s_seg_held;
static int s_led_gpio = -1;

static void led(bool on)
{
    if (s_led_gpio >= 0)
    {
        gpio_set_level(s_led_gpio, on ? 0 : 1); /* the XIAO's LED is active low */
    }
}

int64_t shaker_player_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* false: a stop was asked for this run */
static bool sleep_until(int64_t deadline_us)
{
    for (;;)
    {
        int64_t left_us = deadline_us - esp_timer_get_time();
        TickType_t ticks;

        if (s_stop_run == s_run)
        {
            return false;
        }

        if (left_us <= 0)
        {
            return true;
        }

        if (left_us < (int64_t)portTICK_PERIOD_MS * 1000)
        {
            /* the piece below one tick: the schedule is in microseconds */
            esp_rom_delay_us((uint32_t)left_us);
            return s_stop_run != s_run;
        }

        ticks = (TickType_t)(left_us / 1000 / portTICK_PERIOD_MS);

        if (ticks > pdMS_TO_TICKS(SLEEP_CHUNK_MS))
        {
            ticks = pdMS_TO_TICKS(SLEEP_CHUNK_MS);
        }

        if (ticks > 1)
        {
            ticks--; /* a delay ends on a tick's edge, not on the deadline */
        }

        ulTaskNotifyTake(pdTRUE, ticks); /* a stop wakes it */
    }
}

/* a new segment in the record; returns its number */
static uint32_t segment_open(const shaker_step_t *step, bool ok, int64_t t_us)
{
    shaker_segment_t *seg;
    uint32_t number;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    number = s_seg_next++;
    seg = &s_log[(number - 1u) % SHAKER_LOG_SEGMENTS];
    seg->seg = number;
    seg->run = s_run;
    seg->kind = step->kind;
    seg->effect = step->effect;
    seg->ok = ok ? 1 : 0;
    seg->measured = 0;
    seg->t_ms = t_us / 1000;
    seg->ms = step->ms;

    if (s_seg_held < SHAKER_LOG_SEGMENTS)
    {
        s_seg_held++;
    }

    xSemaphoreGive(s_lock);
    return number;
}

/* the segment's length as it was: from its play command to its stop */
static void segment_measured(uint32_t number, int64_t start_us, int64_t stop_us)
{
    shaker_segment_t *seg = &s_log[(number - 1u) % SHAKER_LOG_SEGMENTS];

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (seg->seg == number)
    {
        seg->ms = (uint32_t)((stop_us - start_us + 500) / 1000);
        seg->measured = 1;
    }

    xSemaphoreGive(s_lock);
}

/* one effect or one buzz, from its place on the schedule to its end */
static play_result_t play_step(const shaker_step_t *step, int64_t sched_us)
{
    int64_t end_us = sched_us + (int64_t)step->ms * 1000;
    int64_t trigger_us;
    int64_t start_us;
    uint32_t number;
    bool ok = (tm6605_play(step->effect) == ESP_OK);
    bool running = true;

    start_us = esp_timer_get_time();
    trigger_us = start_us;
    number = segment_open(step, ok, start_us);
    led(true);

    while (running)
    {
        int64_t until_us = end_us;

        /* a buzz longer than the chip's long effect is played again in time */
        if (step->kind == SHAKER_STEP_BUZZ && end_us - trigger_us > BUZZ_RETRIGGER_US)
        {
            until_us = trigger_us + BUZZ_RETRIGGER_US;
        }

        if (!sleep_until(until_us))
        {
            tm6605_stop();
            segment_measured(number, start_us, esp_timer_get_time());
            led(false);
            return PLAY_ABORTED;
        }

        if (until_us >= end_us)
        {
            running = false;
        }
        else
        {
            tm6605_stop();
            tm6605_play(step->effect);
            trigger_us = esp_timer_get_time();
        }
    }

    if (step->kind == SHAKER_STEP_BUZZ)
    {
        tm6605_stop();
        segment_measured(number, start_us, esp_timer_get_time());
    }

    led(false);
    return PLAY_NEXT;
}

static void run_program(void)
{
    play_result_t result = PLAY_NEXT;
    int64_t offset_us = 0;

    if (!sleep_until(s_t0_us))
    {
        result = PLAY_ABORTED;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (result == PLAY_NEXT)
    {
        s_state = SHAKER_STATE_PLAYING;
    }

    xSemaphoreGive(s_lock);

    for (uint32_t pass = 0; pass < s_prog.repeat && result == PLAY_NEXT; pass++)
    {
        for (uint16_t idx = 0; idx < s_prog.count && result == PLAY_NEXT; idx++)
        {
            const shaker_step_t *step = &s_prog.steps[idx];
            int64_t sched_us = s_t0_us + offset_us;

            if (!sleep_until(sched_us))
            {
                result = PLAY_ABORTED;
                break;
            }

            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_step = (uint16_t)(idx + 1u);
            s_pass = pass + 1u;
            xSemaphoreGive(s_lock);

            if (shaker_step_is_active(step))
            {
                result = play_step(step, sched_us);
            }

            if (result == PLAY_NEXT && shaker_prog_ends_at(&s_prog, pass, idx))
            {
                result = PLAY_DONE;
            }

            offset_us += (int64_t)shaker_prog_span_ms(&s_prog, pass, idx) * 1000;
        }
    }

    led(false);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state = SHAKER_STATE_IDLE;
    xSemaphoreGive(s_lock);
    ESP_LOGD(TAG, "run %u %s", (unsigned)s_run, result == PLAY_ABORTED ? "stopped" : "done");
}

static void player_task(void *arg)
{
    (void)arg;

    for (;;)
    {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        if (s_state != SHAKER_STATE_IDLE)
        {
            run_program();
        }
    }
}

esp_err_t shaker_player_init(int led_gpio)
{
    if (s_task != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);

    if (led_gpio >= 0)
    {
        const gpio_config_t config =
        {
            .pin_bit_mask = 1ULL << led_gpio,
            .mode = GPIO_MODE_OUTPUT,
        };

        if (gpio_config(&config) == ESP_OK)
        {
            s_led_gpio = led_gpio;
            led(false);
        }
        else
        {
            ESP_LOGW(TAG, "no LED on GPIO %d", led_gpio);
        }
    }

    s_task = xTaskCreateStatic(player_task, "shaker_player", PLAYER_STACK, NULL,
                               PLAYER_PRIORITY, s_stack, &s_tcb);
    return (s_task != NULL) ? ESP_OK : ESP_ERR_NO_MEM;
}

shaker_err_t shaker_player_start(const shaker_prog_t *prog, shaker_run_info_t *info)
{
    uint64_t total_ms = shaker_prog_total_ms(prog);
    int64_t now_us;

    if (shaker_prog_active_count(prog) == 0 || s_task == NULL)
    {
        return SHAKER_ERR_PROG_EMPTY;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (s_state != SHAKER_STATE_IDLE)
    {
        xSemaphoreGive(s_lock);
        return SHAKER_ERR_BUSY;
    }

    now_us = esp_timer_get_time();
    s_prog = *prog;
    s_run++;
    s_t0_us = now_us + (int64_t)prog->delay_ms * 1000;
    s_end_us = s_t0_us + (int64_t)total_ms * 1000;
    s_step = 0;
    s_pass = 0;
    s_state = (prog->delay_ms > 0) ? SHAKER_STATE_ARMED : SHAKER_STATE_PLAYING;
    info->run = s_run;
    info->start_ms = s_t0_us / 1000;
    info->total_ms = total_ms;
    info->active = shaker_prog_active_count(prog);
    xSemaphoreGive(s_lock);
    xTaskNotifyGive(s_task);
    return SHAKER_OK;
}

bool shaker_player_stop(void)
{
    bool was_running;

    if (s_task == NULL)
    {
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    was_running = (s_state != SHAKER_STATE_IDLE);

    if (was_running)
    {
        s_stop_run = s_run;
    }

    xSemaphoreGive(s_lock);

    if (was_running)
    {
        xTaskNotifyGive(s_task);

        for (int i = 0; i < STOP_WAIT_MS && s_state != SHAKER_STATE_IDLE; i++)
        {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }

    /* always: an effect can still ring after its program has ended */
    tm6605_stop();
    return was_running;
}

void shaker_player_status(shaker_player_status_t *out)
{
    int64_t left_us;

    memset(out, 0, sizeof(*out));

    if (s_task == NULL)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->state = s_state;
    out->run = s_run;
    out->segments = s_seg_next - 1u;
    left_us = s_end_us - esp_timer_get_time();

    if (s_state != SHAKER_STATE_IDLE)
    {
        out->step = s_step;
        out->steps = s_prog.count;
        out->pass = s_pass;
        out->passes = s_prog.repeat;
        out->left_ms = (left_us > 0) ? (uint64_t)(left_us / 1000) : 0;
    }

    xSemaphoreGive(s_lock);
    out->stack_free = (uint32_t)uxTaskGetStackHighWaterMark(s_task);
}

size_t shaker_player_log_read(uint32_t from, shaker_segment_t *out, size_t max,
                              uint32_t *next)
{
    size_t copied = 0;
    uint32_t oldest;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    oldest = s_seg_next - s_seg_held;

    if (from < oldest)
    {
        from = oldest;
    }

    while (from < s_seg_next && copied < max)
    {
        out[copied++] = s_log[(from - 1u) % SHAKER_LOG_SEGMENTS];
        from++;
    }

    *next = from;
    xSemaphoreGive(s_lock);
    return copied;
}

void shaker_player_log_clear(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_seg_held = 0;
    xSemaphoreGive(s_lock);
}
