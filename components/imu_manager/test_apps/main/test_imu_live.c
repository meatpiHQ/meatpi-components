/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/**
 * @file test_imu_live.c
 * @brief The last step: live data on, at the fastest rate and the widest
 *        ranges, on a chip that the step before left in its ordinary low
 *        power state. Nothing but this app runs, so the WebSocket component
 *        the stream task asks for a client was never started.
 *
 * The setting is switched on in RAM only (`imu_settings_config()` points at
 * the component's record): the unit's stored settings are not touched.
 */
#include <math.h>
#include <stdio.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "i2c_bus.h"
#include "imu_manager.h"
#include "imu_manager_private.h"

#include "test_imu.h"

#define LIVE_RATE     200
#define LOOK_MS       1000
#define BACK_WAIT_MS  36000 /* a lost chip is asked once per 30 s        */
#define STACK_FLOOR   256   /* bytes a task's stack must keep free       */

#define IMU_ADDR      0x68
#define REG_PWR_MGMT0 0x1F
#define MODES         0x0F /* gyro [3:2], accelerometer [1:0]            */
#define MODES_LIVE    0x0F /* both in low noise                          */
#define MODES_PLAIN   0x02 /* no gyro, the accelerometer in low power    */

/** One second of live data: the rate, 1 g, no rotation, and readings that
 *  are not the same one over and over (a chip that stopped measuring keeps
 *  its last sample in the registers). */
static void look_at_samples(const char *when)
{
    imu_manager_reading_t r = { 0 };
    imu_live_stats_t a;
    imu_live_stats_t b;
    float last = 0.0f;
    int differ = 0;
    int read = 0;

    imu_live_stats(&a);

    int64_t t0 = esp_timer_get_time();

    while (ms_since(t0) < LOOK_MS)
    {
        vTaskDelay(pdMS_TO_TICKS(20));

        if (imu_manager_read_live(&r) == ESP_OK)
        {
            const float sum = r.gyro[0] + r.gyro[1] + r.gyro[2];

            differ += (read > 0 && sum != last) ? 1 : 0;
            last = sum;
            read++;
        }
    }

    imu_live_stats(&b);

    const unsigned n = (unsigned)(b.samples - a.samples);
    const float g = sqrtf(r.accel[0] * r.accel[0] + r.accel[1] * r.accel[1] +
                          r.accel[2] * r.accel[2]);

    printf("LIVE %s samples=%u differ=%d of %d g=%.2f gyro=%.1f %.1f %.1f "
           "errors=%lu\n", when, n, differ, read, (double)g,
           (double)r.gyro[0], (double)r.gyro[1], (double)r.gyro[2],
           (unsigned long)(b.errors - a.errors));
    check(n >= LIVE_RATE * 9 / 10 && n <= LIVE_RATE * 11 / 10,
          "the samples come at the rate that was set");
    check(differ > read / 4, "the chip measures: the readings change");
    check(g > 0.8f && g < 1.2f, "at rest the acceleration is 1 g");
}

static uint8_t modes(void)
{
    imu_manager_regs_t regs = { 0 };

    return (imu_manager_read_regs(&regs) == ESP_OK)
               ? (uint8_t)(regs.pwr_mgmt0 & MODES) : 0xFF;
}

static void stack_floor(const char *task)
{
    TaskHandle_t t = xTaskGetHandle(task);
    const unsigned left =
        (t != NULL) ? (unsigned)uxTaskGetStackHighWaterMark(t) : 0;

    printf("STACK %s free=%u\n", task, left);
    check(left >= STACK_FLOOR, "the task's stack keeps its floor");
}

void step_live(void)
{
    imu_settings_t *c = (imu_settings_t *)imu_settings_config();

    c->live = true;
    c->live_rate = LIVE_RATE;
    c->accel_range = 16;
    c->gyro_range = 2000;

    (void)bus_start(ESP_OK, 0, NULL);
    imu_start(true);
    vTaskDelay(pdMS_TO_TICKS(500));
    look_at_samples("start");

    /* the line low for a while, and the chip switched off behind the
       manager's back (as after a dip of its supply): the live data comes
       back with the gyro */
    i2c_master_dev_handle_t dev = NULL;
    const uint8_t off[2] = { REG_PWR_MGMT0, 0x00 };
    imu_manager_reading_t r;

    pad_force(CONFIG_WICAN_I2C_SDA_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(4000));

    const bool stale = imu_manager_read_live(&r) != ESP_OK;

    printf("LIVE held stale=%d\n", stale);
    check(stale, "no old sample is served as a new one");
    pads_to_i2c();
    vTaskDelay(pdMS_TO_TICKS(100));

    esp_err_t err = i2c_bus_add_device(IMU_ADDR, 400000, &dev);

    if (err == ESP_OK)
    {
        err = i2c_master_transmit(dev, off, sizeof(off), 100);
    }

    printf("LIVE chip off=%d modes=0x%02x\n", err == ESP_OK, modes());

    int64_t t0 = esp_timer_get_time();
    bool back = false;

    while (!back && ms_since(t0) < BACK_WAIT_MS)
    {
        vTaskDelay(pdMS_TO_TICKS(200));
        back = imu_manager_read_live(&r) == ESP_OK;
    }

    printf("LIVE back=%d modes=0x%02x after_ms=%lu\n", back, modes(),
           (unsigned long)ms_since(t0));
    check(back && modes() == MODES_LIVE, "the live data comes back by itself, "
          "with the gyro");
    look_at_samples("back");

    /* the way to sleep: the gyro off, the motion detectors as on a unit
       without live data, and an accelerometer that measures */
    err = imu_manager_live_stop();

    imu_manager_regs_t regs = { 0 };
    float x[2] = { 0.0f };
    float y;
    float z;
    int differ = 0;

    (void)imu_manager_read_regs(&regs);

    for (int i = 0; i < 20; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(40));
        (void)imu_manager_read_accel(&x[i & 1], &y, &z);
        differ += (i > 0 && x[0] != x[1]) ? 1 : 0;
    }

    printf("LIVE stopped=%d modes=0x%02x apex_config1=0x%02x differ=%d "
           "y=%.2f z=%.2f\n", err == ESP_OK, regs.pwr_mgmt0 & MODES,
           regs.apex_config1, differ, (double)y, (double)z);
    check(err == ESP_OK && (regs.pwr_mgmt0 & MODES) == MODES_PLAIN &&
          regs.apex_config1 != 0,
          "stopped: no gyro, low power, the detectors set up");
    check(differ > 2, "stopped: the accelerometer measures");
    check(imu_manager_read_live(&r) != ESP_OK, "stopped: no live reading");

    stack_floor("imu_detector");
    stack_floor("imu_live");
    stack_floor("imu_ws");
}
