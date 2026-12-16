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
 * @file imu_manager_live.c
 * @brief The live data (setting `live`, off by default): a task reads the
 *        temperature, the acceleration and the rotation in one transfer
 *        `live_rate` times a second, works out what they mean for the car
 *        (imu_manager_car.c), and keeps the last samples in a ring that
 *        GET /api/imu and the streams (imu_manager_stream.c) read at their
 *        own pace. The set-up of level and direction runs here too,
 *        because it looks at the same samples.
 */
#include <math.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "imu_manager.h"
#include "imu_manager_private.h"

static const char *TAG = "imu_manager";

#define GYRO_START_MS   100  /* the gyro needs 30 ms, its filter a few more */
#define READ_FAILS_MAX  5    /* failed reads in a row: wait for the detector
                                task's word that the chip is back            */
#define LATEST_MAX_US   1000000
#define CLOCK_SET_S     1700000000 /* a clock before this was never set      */

/* 256 samples: 1.3 s at 200 a second, 5 s at 50. A link that stalls longer
 * than that loses the oldest ones and counts them. */
#define RING 256

static imu_sample_t s_ring[RING] EXT_RAM_BSS_ATTR;
static uint32_t s_head;              /* samples ever written; under s_mux     */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static TaskHandle_t s_task;
static StaticTask_t s_tcb;                            /* internal: FreeRTOS   */
static StackType_t s_stack[4096] EXT_RAM_BSS_ATTR;
static volatile bool s_run;          /* false: the task parks                 */
static volatile bool s_parked = true;
static imu_live_stats_t s_stats;     /* the task's; read whole by others;
                                        internal: 12 B, touched per sample    */

/* the arithmetic, the sampler task alone */
typedef struct
{
    imu_block_acc_t acc;
    imu_att_t att;
    imu_measure_t measure;
    imu_learn_t learn;
    imu_peak_t peak;
    int64_t last_us;
} live_math_t;

static live_math_t s_math EXT_RAM_BSS_ATTR;
static volatile float s_peak_g;

/* level and direction: the record in use, and what others ask for;
 * internal: 80 B that are copied with interrupts off */
static imu_level_rec_t s_rec;                 /* under s_mux                  */
static bool s_rec_ok;
static bool s_save;                           /* s_rec is to be stored        */
static imu_manager_level_t s_level;           /* what the UI shows            */
static volatile imu_level_cmd_t s_cmd;

/* ---- the record ------------------------------------------------------------------ */

static void level_show(bool failed)
{
    const live_math_t *m = &s_math;
    imu_manager_level_t v = { 0 };

    v.failed = failed;
    v.state = (m->measure.state == IMU_MEASURE_RUNNING)
                  ? IMU_MANAGER_LEVEL_MEASURING
              : !s_rec_ok ? IMU_MANAGER_LEVEL_NONE
              : (s_rec.has_forward != 0) ? IMU_MANAGER_LEVEL_READY
                                         : IMU_MANAGER_LEVEL_FOUND;

    if (v.state == IMU_MANAGER_LEVEL_MEASURING)
    {
        v.progress = imu_measure_progress(&m->measure);
        v.moving = m->measure.moving;
    }

    if (v.state == IMU_MANAGER_LEVEL_FOUND)
    {
        v.starts = m->learn.starts;
        v.bend = imu_learn_bend_seen(&m->learn);
    }

    v.time = s_rec_ok ? s_rec.time : 0;

    portENTER_CRITICAL(&s_mux);
    s_level = v;
    portEXIT_CRITICAL(&s_mux);
}

static void rec_use(const imu_level_rec_t *rec, bool store)
{
    portENTER_CRITICAL(&s_mux);
    s_rec = *rec;
    s_rec_ok = (rec->version != 0);
    s_save = s_save || store;
    portEXIT_CRITICAL(&s_mux);
}

static void level_command(imu_level_cmd_t cmd)
{
    static const imu_level_rec_t NONE = { 0 };
    live_math_t *m = &s_math;

    switch (cmd)
    {
        case IMU_LEVEL_CMD_MEASURE:
            imu_measure_start(&m->measure);
            break;
        case IMU_LEVEL_CMD_CANCEL:
            m->measure.state = IMU_MEASURE_IDLE;
            break;
        case IMU_LEVEL_CMD_CLEAR:
            m->measure.state = IMU_MEASURE_IDLE;
            m->learn.state = IMU_LEARN_OFF;
            rec_use(&NONE, true);
            ESP_LOGI(TAG, "level and direction: cleared");
            break;
        default:
            return;
    }

    level_show(false);
}

static void level_found(void)
{
    live_math_t *m = &s_math;
    imu_level_rec_t rec = { .version = IMU_LEVEL_REC_VERSION };
    time_t now = time(NULL);

    rec.time = (now > CLOCK_SET_S) ? (int64_t)now : 0;
    rec.up = m->measure.up;
    rec.zero = m->measure.zero;
    imu_att_reset(&m->att, rec.zero);
    imu_learn_begin(&m->learn, rec.up);
    rec_use(&rec, true);
    ESP_LOGI(TAG, "level found: up %.3f %.3f %.3f, gyro zero %.2f %.2f %.2f "
             "deg/s; forward is learned from two starts and a bend",
             rec.up.x, rec.up.y, rec.up.z, rec.zero.x, rec.zero.y,
             rec.zero.z);
}

static void forward_found(void)
{
    imu_level_rec_t rec = s_rec;

    rec.forward = s_math.learn.forward;
    rec.has_forward = 1;
    rec_use(&rec, true);
    ESP_LOGI(TAG, "forward found: %.3f %.3f %.3f", rec.forward.x,
             rec.forward.y, rec.forward.z);
}

static void math_block(const imu_block_t *b)
{
    live_math_t *m = &s_math;
    const uint8_t starts = m->learn.starts;
    const bool bend = imu_learn_bend_seen(&m->learn);
    bool show = false;
    bool failed = false;

    imu_att_block(&m->att, b);

    if (m->measure.state == IMU_MEASURE_RUNNING)
    {
        imu_measure_state_t st = imu_measure_feed(&m->measure, b);

        if (st == IMU_MEASURE_DONE)
        {
            level_found();
        }
        else if (st == IMU_MEASURE_FAILED)
        {
            ESP_LOGW(TAG, "level not found: the car did not stand still for "
                     "3 s within %d s", (int)IMU_MEASURE_LIMIT_S);
            failed = true;
        }

        show = true;
    }
    else if (imu_learn_feed(&m->learn, b, m->att.zero,
                            imu_att_standing(&m->att)))
    {
        forward_found();
        show = true;
    }

    if (show || starts != m->learn.starts ||
        bend != imu_learn_bend_seen(&m->learn))
    {
        level_show(failed);
    }
}

/* ---- the task ------------------------------------------------------------------------ */

static void math_sample(imu_sample_t *s)
{
    const imu_settings_t *c = imu_settings_config();
    const float ka = (float)c->accel_range / 32768.0f;
    const float kg = (float)c->gyro_range / 32768.0f;
    const imu_vec_t acc = { s->acc[0] * ka, s->acc[1] * ka, s->acc[2] * ka };
    const imu_vec_t gyro = { s->gyro[0] * kg, s->gyro[1] * kg,
                             s->gyro[2] * kg };
    live_math_t *m = &s_math;
    imu_block_t b;

    if (m->last_us == 0 || s->us - m->last_us > IMU_BLOCK_GAP_US)
    {
        imu_att_reset(&m->att, m->att.zero); /* turned unseen: start over */
        m->last_us = s->us;
    }

    imu_att_feed(&m->att, acc, gyro, (float)(s->us - m->last_us) * 1e-6f);
    m->last_us = s->us;
    imu_peak_feed(&m->peak, imu_att_shake(&m->att, acc), s->us);
    s_peak_g = imu_peak_get(&m->peak);

    switch (imu_block_feed(&m->acc, acc, gyro, s->us, &b))
    {
        case IMU_BLOCK_FULL:
            math_block(&b);
            break;
        case IMU_BLOCK_GAP:
            imu_learn_gap(&m->learn);
            break;
        default:
            break;
    }

    s->status = (imu_manager_activity() == IMU_MANAGER_ACTIVE) ? IMU_ST_MOVING
                                                               : 0;

    if (s_rec_ok)
    {
        imu_car_t car;

        imu_car_values(&m->att, &s_rec, acc, gyro, &car);
        imu_sample_set_car(s, &car);
        s->status |= IMU_ST_YAW | ((s_rec.has_forward != 0) ? IMU_ST_CAR : 0);
    }
}

static void ring_put(const imu_sample_t *s)
{
    portENTER_CRITICAL(&s_mux);
    s_ring[s_head % RING] = *s;
    s_head++;
    portEXIT_CRITICAL(&s_mux);
}

/** Wait at the door while the live data is stopped (the way to sleep) or
 *  the chip is lost. */
static void park(void)
{
    s_parked = true;

    while (!s_run || imu_manager_chip_lost())
    {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    s_parked = false;
    vTaskDelay(pdMS_TO_TICKS(GYRO_START_MS));
}

static void sampler_task(void *arg)
{
    (void)arg;

    const TickType_t period = pdMS_TO_TICKS(1000 / imu_settings_config()->live_rate);
    const int64_t period_us = 1000000 / imu_settings_config()->live_rate;
    TickType_t wake;
    int64_t last_us = 0; /* the sample before, 0: none since the start */
    uint32_t fails = 0;

    park();
    wake = xTaskGetTickCount();

    while (true)
    {
        imu_sample_t s = { 0 };

        (void)xTaskDelayUntil(&wake, period);

        if (!s_run || imu_manager_chip_lost())
        {
            park();
            fails = 0;
            last_us = 0;
            wake = xTaskGetTickCount();
            continue;
        }

        s.us = esp_timer_get_time();

        /* Behind a sample that came late (an erase of the flash) the next
         * one would follow at once, and the chip has nothing new to say
         * yet: the beat starts anew here. Judged by the samples' own times,
         * the tick count lags behind while the flash is busy. */
        if (last_us != 0 && s.us - last_us < period_us / 2)
        {
            wake = xTaskGetTickCount();
            continue;
        }

        if (last_us != 0 && s.us - last_us > period_us * 3 / 2)
        {
            s_stats.late++;
        }

        last_us = s.us;

        if (imu_chip_sample(&s.temp, s.acc, s.gyro) != ESP_OK)
        {
            s_stats.errors++;

            /* the detector task names a lost chip after five failed polls
             * (1.5 s); asking on at this rate would only hold the bus */
            if (++fails >= READ_FAILS_MAX)
            {
                vTaskDelay(pdMS_TO_TICKS(500));
                wake = xTaskGetTickCount();
            }

            continue;
        }

        fails = 0;

        imu_level_cmd_t cmd = s_cmd;

        if (cmd != IMU_LEVEL_CMD_NONE)
        {
            level_command(cmd);

            if (s_cmd == cmd) /* done, unless another one came meanwhile */
            {
                s_cmd = IMU_LEVEL_CMD_NONE;
            }
        }

        math_sample(&s);
        ring_put(&s);
        s_stats.samples++;
    }
}

/* ---- lifecycle --------------------------------------------------------------------------- */

esp_err_t imu_live_start(void)
{
    if (s_task != NULL)
    {
        return ESP_OK;
    }

    imu_level_rec_t rec;

    if (imu_level_load(&rec))
    {
        rec_use(&rec, false);
        imu_att_reset(&s_math.att, rec.zero);

        if (rec.has_forward == 0)
        {
            imu_learn_begin(&s_math.learn, rec.up);
        }
    }

    level_show(false);
    s_run = true;
    /* above the detector task and the web server's workers: a sample that
     * is taken late is a sample at the wrong time */
    s_task = xTaskCreateStatic(sampler_task, "imu_live",
                               sizeof(s_stack) / sizeof(s_stack[0]), NULL, 8,
                               s_stack, &s_tcb);
    return (s_task != NULL) ? ESP_OK : ESP_FAIL;
}

esp_err_t imu_manager_live_stop(void)
{
    if (s_task == NULL || !s_run)
    {
        return ESP_OK;
    }

    s_run = false;

    /* one period and one transfer at most; a chip that does not answer may
     * hold a transfer for 100 ms */
    for (int i = 0; i < 30 && !s_parked; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    if (imu_manager_chip_lost())
    {
        return ESP_OK; /* the detector task sets it up when it is back */
    }

    /* the whole ordinary set-up, not only the modes: the motion detectors
     * go on exactly as on a unit that never had live data on. What the
     * change itself latched is read away, as at a start */
    uint8_t stale = 0;
    esp_err_t err = imu_chip_configure(false);

    if (err == ESP_OK)
    {
        err = imu_chip_poll(&stale);
    }

    return err;
}

bool imu_live_running(void)
{
    return s_task != NULL && s_run;
}

/** From the detector task's tick: writing to flash takes tens of ms, and a
 *  sampler that waits for it would miss samples. */
void imu_live_service(void)
{
    imu_level_rec_t rec;
    bool save;

    portENTER_CRITICAL(&s_mux);
    save = s_save;
    s_save = false;
    rec = s_rec;
    portEXIT_CRITICAL(&s_mux);

    if (save)
    {
        imu_level_store(&rec);
    }
}

/* ---- readers ------------------------------------------------------------------------------- */

uint32_t imu_live_head(void)
{
    return s_head;
}

size_t imu_live_read(uint32_t *cursor, imu_sample_t *out, size_t max,
                     uint32_t *lost)
{
    size_t n = 0;

    *lost = 0;

    while (n < max)
    {
        portENTER_CRITICAL(&s_mux);

        uint32_t behind = s_head - *cursor;

        if (behind > RING)
        {
            *lost += behind - RING;
            *cursor = s_head - RING;
            behind = RING;
        }

        if (behind > 0)
        {
            out[n] = s_ring[*cursor % RING];
        }

        portEXIT_CRITICAL(&s_mux);

        if (behind == 0)
        {
            break;
        }

        (*cursor)++;
        n++;
    }

    return n;
}

float imu_live_peak(void)
{
    return imu_live_running() ? s_peak_g : 0.0f;
}

void imu_live_stats(imu_live_stats_t *out)
{
    *out = s_stats;
}

esp_err_t imu_manager_read_live(imu_manager_reading_t *out)
{
    const imu_settings_t *c = imu_settings_config();
    imu_sample_t s;
    uint32_t head;

    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&s_mux);
    head = s_head;
    s = s_ring[(head - 1) % RING];
    portEXIT_CRITICAL(&s_mux);

    if (!imu_live_running() || head == 0 ||
        esp_timer_get_time() - s.us > LATEST_MAX_US)
    {
        return ESP_ERR_INVALID_STATE;
    }

    memset(out, 0, sizeof(*out));
    out->uptime_us = s.us;
    out->temp = (float)s.temp / 100.0f;

    for (int i = 0; i < 3; i++)
    {
        out->accel[i] = (float)s.acc[i] * (float)c->accel_range / 32768.0f;
        out->gyro[i] = (float)s.gyro[i] * (float)c->gyro_range / 32768.0f;
    }

    out->yaw_valid = (s.status & IMU_ST_YAW) != 0;
    out->car_valid = (s.status & IMU_ST_CAR) != 0;

    if (out->yaw_valid)
    {
        out->yaw_rate = (float)s.car[0] / IMU_WIRE_YAW;
    }

    if (out->car_valid)
    {
        out->push = (float)s.car[1] / IMU_WIRE_G;
        out->corner = (float)s.car[2] / IMU_WIRE_G;
        out->pitch = (float)s.car[3] / IMU_WIRE_ANGLE;
        out->roll = (float)s.car[4] / IMU_WIRE_ANGLE;
    }

    return ESP_OK;
}

/* ---- level and direction, for the UI and apps -------------------------------- */

static esp_err_t command(imu_level_cmd_t cmd)
{
    if (!imu_live_running() || imu_manager_chip_lost())
    {
        return ESP_ERR_INVALID_STATE;
    }

    s_cmd = cmd; /* a newer one replaces one the task has not seen */

    /* the next sample takes it: an answer that still shows the state from
     * before would look like a button that did nothing */
    for (int i = 0; i < 50 && s_cmd != IMU_LEVEL_CMD_NONE; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    return (s_cmd == IMU_LEVEL_CMD_NONE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t imu_manager_level_measure(void)
{
    return command(IMU_LEVEL_CMD_MEASURE);
}

esp_err_t imu_manager_level_cancel(void)
{
    return command(IMU_LEVEL_CMD_CANCEL);
}

esp_err_t imu_manager_level_clear(void)
{
    return command(IMU_LEVEL_CMD_CLEAR);
}

void imu_manager_level_status(imu_manager_level_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_level;
    portEXIT_CRITICAL(&s_mux);
}
