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
 * @file imu_manager_chip.c
 * @brief Everything that writes to the ICM-42670-P (DS-000451): the
 *        internal clock, the two motion detectors, and the live data's
 *        way of running (gyro on, low noise, a higher rate) against the
 *        ordinary one (gyro off, accelerometer in low power at 50 Hz).
 *        Split from imu_manager.c 2026-12-16.
 */
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "icm42670.h"

#include "i2c_bus.h"

#include "imu_manager.h"
#include "imu_manager_private.h"

static const char *TAG = "imu_manager";

/* bank-0 registers the vendored driver doesn't name */
#define ICM42670_REG_MCLK_RDY    0x00 /* bit 3: the internal clock runs  */
#define ICM42670_REG_INT_CONFIG  0x06
#define ICM42670_REG_TEMP        0x09 /* TEMP, ACCEL XYZ, GYRO XYZ: 14 B */
#define ICM42670_REG_GYRO_CFG0   0x20
#define ICM42670_REG_ACCEL_CFG0  0x21
#define ICM42670_REG_GYRO_CFG1   0x23 /* GYRO_UI_FILT_BW [2:0]           */
#define ICM42670_REG_ACCEL_CFG1  0x24 /* ACCEL_UI_FILT_BW [2:0]          */
#define ICM42670_REG_INT_STATUS2 0x3B /* R/C: SMD_INT bit3, WOM bits 2:0 */
#define ICM42670_REG_WHO_AM_I    0x75

#define MCLK_RDY_RUNNING  0x08 /* MCLK_RDY<3>                            */
#define PWR_MGMT0_IDLE    0x10 /* keep the RC oscillator on with the
                                  sensors off or in LP on the WU osc     */
#define PWR_MGMT0_MODES   0x0F /* GYRO_MODE [3:2], ACCEL_MODE [1:0]      */
#define MODE_SETTLE_MS    2    /* no register write for 200 us after a
                                  sensor changes its mode; one tick of 1 ms
                                  may be over at once, two are not        */

/* MREG1 */
#define ICM42670_MREG1_APEX_CONFIG9 0x48 /* SMD_SENSITIVITY_SEL [3:1]    */

#define INT_CONFIG_INT1_PULSED_PP_HIGH 0x03 /* active-high, push-pull    */
#define INT_SOURCE1_SMD                0x08 /* SMD -> INT1               */
#define INT_SOURCE1_WOM_XYZ            0x07 /* WoM X|Y|Z -> INT1         */
#define APEX_CONFIG0_DMP_MEM_RESET     0x01
#define APEX_CONFIG0_DMP_INIT          0x04
#define APEX_CONFIG1_SMD_EN_ODR_50HZ   0x42 /* SMD_ENABLE | DMP_ODR=50  */
#define APEX_CONFIG1_ODR_50HZ          0x02 /* DMP_ODR=50, nothing on   */
#define WOM_CONFIG_EN_OR_PREV_FIRST    0x03 /* EN, PREVIOUS ref, OR, 1st */
#define APEX_CONFIG9_SMD_SENS_MASK     0x0E /* SMD_SENSITIVITY_SEL [3:1] */

static icm42670_handle_t s_dev;
static uint8_t s_wom_thr_chip[3]; /* the thresholds read back at start   */

/* ---- the internal clock ------------------------------------------------------ */

/* Keep the chip's internal clock (MCLK) running: PWR_MGMT0.IDLE powers
 * the RC oscillator on whatever the sensor modes, then MCLK_RDY<3> says
 * it runs. The MREG banks (the WoM thresholds, the APEX parameters) are
 * reachable only then; the legacy driver refused an MREG access without
 * MCLK_RDY, the InvenSense driver requests the clock around each one.
 * IDLE stays set for the device's life (2026-11-06). */
static esp_err_t mclk_on(void)
{
    uint8_t pwr = 0;
    esp_err_t err = icm42670_read_register(s_dev, ICM42670_PWR_MGMT0, &pwr);

    if (err == ESP_OK && !(pwr & PWR_MGMT0_IDLE))
    {
        err = icm42670_write_register(s_dev, ICM42670_PWR_MGMT0,
                                      (uint8_t)(pwr | PWR_MGMT0_IDLE));
    }

    for (int i = 0; err == ESP_OK && i < 20; i++)
    {
        uint8_t v = 0;

        err = icm42670_read_register(s_dev, ICM42670_REG_MCLK_RDY, &v);

        if (err == ESP_OK && (v & MCLK_RDY_RUNNING))
        {
            return ESP_OK;
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }

    if (err == ESP_OK)
    {
        ESP_LOGE(TAG, "internal clock (MCLK) did not start");
        err = ESP_ERR_TIMEOUT;
    }

    return err;
}

/* ---- the two ways of running --------------------------------------------------- */

/** Change bits of a bank-0 register. */
static esp_err_t update_bits(uint8_t reg, uint8_t mask, uint8_t val)
{
    uint8_t v = 0;
    esp_err_t err = icm42670_read_register(s_dev, reg, &v);

    if (err == ESP_OK)
    {
        err = icm42670_write_register(s_dev, reg,
                                      (uint8_t)((v & ~mask) | val));
    }

    return err;
}

static icm42670_gyro_fs_t gyro_fs(uint16_t range)
{
    return (range >= 2000) ? GYRO_FS_2000DPS
           : (range >= 1000) ? GYRO_FS_1000DPS
           : (range >= 500) ? GYRO_FS_500DPS : GYRO_FS_250DPS;
}

static icm42670_acce_fs_t accel_fs(uint8_t range)
{
    return (range >= 16) ? ACCE_FS_16G
           : (range >= 8) ? ACCE_FS_8G
           : (range >= 4) ? ACCE_FS_4G : ACCE_FS_2G;
}

/* The chip's clock and the ESP32's are not the same, so the chip runs
 * faster than it is read: a sample is never read twice and is at most one
 * period of the chip old. Its low-pass filter sits at half the sample rate
 * (25 a second: at the chip's lowest, 16 Hz). The accelerometer runs at
 * twice the rate and no more: the bump detector compares a sample with the
 * one before it, and the closer those are the less they differ. */
typedef struct
{
    uint8_t rate;
    icm42670_gyro_odr_t gyro;
    icm42670_acce_odr_t accel;
    uint8_t filter; /* 7: 16 Hz, 6: 25 Hz, 4: 53 Hz, 3: 73 Hz            */
} live_plan_t;

static const live_plan_t PLANS[] =
{
    { 25,  GYRO_ODR_100HZ, ACCE_ODR_100HZ, 7 },
    { 50,  GYRO_ODR_200HZ, ACCE_ODR_100HZ, 6 },
    { 100, GYRO_ODR_400HZ, ACCE_ODR_200HZ, 4 },
    { 200, GYRO_ODR_800HZ, ACCE_ODR_400HZ, 3 },
};

static const live_plan_t *plan_of(uint8_t rate)
{
    for (size_t i = 0; i < sizeof(PLANS) / sizeof(PLANS[0]); i++)
    {
        if (PLANS[i].rate == rate)
        {
            return &PLANS[i];
        }
    }

    return &PLANS[1];
}

/** Stop both sensors before they get another way of running.
 *
 * An accelerometer that goes from low power at 50 Hz straight to 400 Hz in
 * low noise stops measuring: its registers keep the last sample, the DMP's
 * initialisation never ends (it waits for samples) and the start fails
 * (bench 2026-12-16, at 200 samples a second: 0 of 9 starts worked, 3 of 3
 * with the sensors stopped first; longer waits alone: 1 of 3). A chip keeps
 * running over a restart of the ESP32, so this is every start with a
 * setting changed. Low power to low power, every ordinary start, changes
 * nothing and is left alone. */
static esp_err_t sensors_stop(uint8_t want)
{
    uint8_t pwr = 0;
    esp_err_t err = icm42670_read_register(s_dev, ICM42670_PWR_MGMT0, &pwr);
    const uint8_t now = pwr & PWR_MGMT0_MODES;

    if (err != ESP_OK || now == 0 ||
        (now == want && want == ACCE_PWR_LOWPOWER))
    {
        return err;
    }

    err = icm42670_write_register(s_dev, ICM42670_PWR_MGMT0,
                                  (uint8_t)(pwr & ~PWR_MGMT0_MODES));
    vTaskDelay(pdMS_TO_TICKS(MODE_SETTLE_MS));
    return err;
}

esp_err_t imu_chip_run(bool live)
{
    const imu_settings_t *settings = imu_settings_config();
    const live_plan_t *plan = plan_of(settings->live_rate);

    if (s_dev == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    /* ordinary: accel low-power @ 50 Hz feeds both detectors (ACCEL_ODR
     * must be >= the DMP_ODR selected in detectors_configure()) */
    const icm42670_cfg_t cfg =
    {
        .acce_fs = live ? accel_fs(settings->accel_range) : ACCE_FS_2G,
        .acce_odr = live ? plan->accel : ACCE_ODR_50HZ,
        .gyro_fs = live ? gyro_fs(settings->gyro_range) : GYRO_FS_2000DPS,
        .gyro_odr = live ? plan->gyro : GYRO_ODR_200HZ,
    };

    const uint8_t want = live ? ((GYRO_PWR_LOWNOISE << 2) | ACCE_PWR_LOWNOISE)
                              : ACCE_PWR_LOWPOWER;
    esp_err_t err = sensors_stop(want);

    if (err == ESP_OK)
    {
        err = icm42670_config(s_dev, &cfg);
    }

    if (err == ESP_OK && live)
    {
        err = update_bits(ICM42670_REG_GYRO_CFG1, 0x07, plan->filter);

        if (err == ESP_OK)
        {
            err = update_bits(ICM42670_REG_ACCEL_CFG1, 0x07, plan->filter);
        }
    }

    if (err == ESP_OK)
    {
        err = icm42670_gyro_set_pwr(s_dev, live ? GYRO_PWR_LOWNOISE
                                                : GYRO_PWR_OFF);
        vTaskDelay(pdMS_TO_TICKS(MODE_SETTLE_MS));
    }

    if (err == ESP_OK)
    {
        err = icm42670_acce_set_pwr(s_dev, live ? ACCE_PWR_LOWNOISE
                                                : ACCE_PWR_LOWPOWER);
        vTaskDelay(pdMS_TO_TICKS(MODE_SETTLE_MS));
    }

    /* the modes as the chip holds them (standard section 3: an ACK is not
     * a write) */
    uint8_t pwr = 0;

    if (err == ESP_OK)
    {
        err = icm42670_read_register(s_dev, ICM42670_PWR_MGMT0, &pwr);
    }

    if (err == ESP_OK && (pwr & PWR_MGMT0_MODES) != want)
    {
        ESP_LOGE(TAG, "power modes: wrote 0x%02x, the chip holds 0x%02x",
                 want, pwr);
        err = ESP_ERR_INVALID_RESPONSE;
    }

    return err;
}

/* ---- detector bring-up --------------------------------------------------------- */

/* SMD: DMP SRAM reset, then the SW init procedure (both self-clear; all
 * APEX enables are ignored while DMP_INIT_EN is set), then the
 * sensitivity. The enable follows in detectors_configure(). */
static esp_err_t smd_prepare(uint8_t sensitivity)
{
    esp_err_t err = icm42670_write_register(s_dev, ICM42670_APEX_CONFIG0,
                                            APEX_CONFIG0_DMP_MEM_RESET);

    if (err == ESP_OK)
    {
        vTaskDelay(pdMS_TO_TICKS(2));
        err = icm42670_write_register(s_dev, ICM42670_APEX_CONFIG0,
                                      APEX_CONFIG0_DMP_INIT);
    }

    uint8_t v = APEX_CONFIG0_DMP_INIT;

    for (int i = 0; err == ESP_OK && i < 20 && (v & APEX_CONFIG0_DMP_INIT);
         i++)
    {
        vTaskDelay(pdMS_TO_TICKS(5));
        err = icm42670_read_register(s_dev, ICM42670_APEX_CONFIG0, &v);
    }

    if (err == ESP_OK && (v & APEX_CONFIG0_DMP_INIT))
    {
        ESP_LOGE(TAG, "DMP init did not complete");
        err = ESP_ERR_TIMEOUT;
    }

    /* robustness knob: 0 = highest detection rate, 4 = fewest false
     * positives (datasheet: high values hurt transport use cases) */
    uint8_t cfg9 = 0;

    if (err == ESP_OK)
    {
        err = icm42670_read_mreg_register(s_dev, 1,
                                          ICM42670_MREG1_APEX_CONFIG9, &cfg9);
    }

    if (err == ESP_OK)
    {
        cfg9 = (uint8_t)((cfg9 & ~APEX_CONFIG9_SMD_SENS_MASK) |
                         ((sensitivity << 1) & APEX_CONFIG9_SMD_SENS_MASK));
        err = icm42670_write_mreg_register(s_dev, 1,
                                           ICM42670_MREG1_APEX_CONFIG9, cfg9);
    }

    return err;
}

/* WoM: per-axis thresholds (MREG bank 1), PREVIOUS-sample reference so an
 * orientation change can't latch it. Off first: WOM_MODE/INT_MODE/INT_DUR
 * cannot change while WOM_EN is set (a soft reboot finds it set) and the
 * thresholds belong before the enable. Every threshold is read back: a
 * mismatch leaves WoM OFF (a chip at the reset value 0 fires on every
 * sample) and fails the start. */
static esp_err_t wom_configure(bool on, uint8_t threshold)
{
    esp_err_t err = icm42670_write_register(s_dev, ICM42670_WOM_CONFIG, 0x00);

    if (err != ESP_OK || !on)
    {
        return err;
    }

    for (int i = 0; err == ESP_OK && i < 3; i++)
    {
        uint8_t reg = (uint8_t)(ICM42670_MREG1_ACCEL_WOM_X_THR + i);
        uint8_t back = 0;

        err = icm42670_write_mreg_register(s_dev, 1, reg, threshold);

        if (err == ESP_OK)
        {
            err = icm42670_read_mreg_register(s_dev, 1, reg, &back);
        }

        if (err == ESP_OK && back != threshold)
        {
            ESP_LOGE(TAG, "WoM threshold %c: wrote %u, the chip holds "
                     "%u; WoM stays off", "XYZ"[i], threshold, back);
            err = ESP_ERR_INVALID_RESPONSE;
        }

        s_wom_thr_chip[i] = back;
    }

    if (err == ESP_OK)
    {
        err = icm42670_write_register(s_dev, ICM42670_WOM_CONFIG,
                                      WOM_CONFIG_EN_OR_PREV_FIRST);
    }

    return err;
}

esp_err_t imu_chip_configure(bool live)
{
    const imu_settings_t *settings = imu_settings_config();
    esp_err_t err = imu_chip_run(live);

    /* --- the internal clock, permanently (2026-11-06): every MREG1
     * access below (the SMD sensitivity, the WoM thresholds) needs MCLK
     * running, and accel LP mode on the wake-up oscillator does not
     * provide it (DS-000451 section 13: LP mode with WUOSC does not
     * support MREG access, "power on the RC oscillator using register
     * field IDLE"). Until this line the threshold writes landed at
     * random: the bench unit held 32/1/1 for a setting of 32, a unit
     * from power-up keeps the reset value 0 on the axes whose write was
     * lost, and imu.bump then fires on every sample (the Nissan Ariya
     * report: axes 7 every 600 ms whatever the threshold). The RC
     * oscillator's current is insignificant here (meatpi): IDLE stays
     * set, which also keeps `imu -x` truthful. ------------------------------- */
    if (err == ESP_OK)
    {
        err = mclk_on();
    }

    if (err == ESP_OK && settings->smd)
    {
        err = smd_prepare(settings->smd_sensitivity);
    }

    if (err == ESP_OK)
    {
        err = icm42670_write_register(s_dev, ICM42670_APEX_CONFIG1,
                                      settings->smd
                                          ? APEX_CONFIG1_SMD_EN_ODR_50HZ
                                          : APEX_CONFIG1_ODR_50HZ);
    }

    if (err == ESP_OK)
    {
        err = wom_configure(settings->wom, settings->wom_threshold);
    }

    /* --- INT1 routing: kept so status latching matches the verified
     * config; the pin itself goes unlistened (we poll INT_STATUS2) ---------- */
    if (err == ESP_OK)
    {
        err = icm42670_write_register(s_dev, ICM42670_REG_INT_CONFIG,
                                      INT_CONFIG_INT1_PULSED_PP_HIGH);
    }

    if (err == ESP_OK)
    {
        uint8_t sources =
            (uint8_t)((settings->smd ? INT_SOURCE1_SMD : 0) |
                      (settings->wom ? INT_SOURCE1_WOM_XYZ : 0));

        err = icm42670_write_register(s_dev, ICM42670_INT_SOURCE1,
                                      sources);
    }

    return err;
}

/* ---- access ------------------------------------------------------------------------ */

esp_err_t imu_chip_create(void)
{
    return icm42670_create(i2c_bus_handle(), ICM42670_I2C_ADDRESS, &s_dev);
}

const uint8_t *imu_chip_wom_thresholds(void)
{
    return s_wom_thr_chip;
}

esp_err_t imu_chip_poll(uint8_t *status2)
{
    return icm42670_read_register(s_dev, ICM42670_REG_INT_STATUS2, status2);
}

static int16_t be16(const uint8_t *p)
{
    return (int16_t)(((uint16_t)p[0] << 8) | p[1]);
}

esp_err_t imu_chip_sample(int16_t *temp, int16_t acc[3], int16_t gyro[3])
{
    uint8_t b[14];
    esp_err_t err = icm42670_read_registers(s_dev, ICM42670_REG_TEMP, b,
                                            sizeof(b));

    if (err != ESP_OK)
    {
        return err;
    }

    /* counts / 128 + 25 degrees, here in hundredths */
    *temp = (int16_t)(((int32_t)be16(&b[0]) * 100) / 128 + 2500);

    for (int i = 0; i < 3; i++)
    {
        acc[i] = be16(&b[2 + 2 * i]);
        gyro[i] = be16(&b[8 + 2 * i]);
    }

    return ESP_OK;
}

esp_err_t imu_manager_read_accel(float *ax, float *ay, float *az)
{
    if (s_dev == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    icm42670_value_t v;
    esp_err_t err = icm42670_get_acce_value(s_dev, &v);

    if (err == ESP_OK)
    {
        *ax = v.x;
        *ay = v.y;
        *az = v.z;
    }

    return err;
}

esp_err_t imu_manager_read_temp(float *temp)
{
    if (s_dev == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    return icm42670_get_temp_value(s_dev, temp);
}

esp_err_t imu_manager_device_id(uint8_t *id)
{
    if (s_dev == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    return icm42670_get_deviceid(s_dev, id);
}

esp_err_t imu_manager_read_regs(imu_manager_regs_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_dev == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    memset(out, 0, sizeof(*out));

    const struct { uint8_t reg; uint8_t *dst; } BANK0[] =
    {
        { ICM42670_REG_WHO_AM_I,   &out->who_am_i      },
        { ICM42670_REG_MCLK_RDY,   &out->mclk_rdy      },
        { ICM42670_REG_INT_CONFIG, &out->int_config    },
        { ICM42670_PWR_MGMT0,      &out->pwr_mgmt0     },
        { ICM42670_REG_GYRO_CFG0,  &out->gyro_config0  },
        { ICM42670_REG_ACCEL_CFG0, &out->accel_config0 },
        { ICM42670_REG_GYRO_CFG1,  &out->gyro_config1  },
        { ICM42670_REG_ACCEL_CFG1, &out->accel_config1 },
        { ICM42670_APEX_CONFIG0,   &out->apex_config0  },
        { ICM42670_APEX_CONFIG1,   &out->apex_config1  },
        { ICM42670_WOM_CONFIG,     &out->wom_config    },
        { ICM42670_INT_SOURCE1,    &out->int_source1   },
    };
    esp_err_t err = ESP_OK;

    for (size_t i = 0; err == ESP_OK && i < sizeof(BANK0) / sizeof(BANK0[0]);
         i++)
    {
        err = icm42670_read_register(s_dev, BANK0[i].reg, BANK0[i].dst);
    }

    /* MREG1: truthful only while MCLK runs (mclk_on() at start keeps it
     * so; the caller reads out->mclk_rdy to know) */
    for (int i = 0; err == ESP_OK && i < 3; i++)
    {
        err = icm42670_read_mreg_register(
            s_dev, 1, (uint8_t)(ICM42670_MREG1_ACCEL_WOM_X_THR + i),
            &out->wom_thr[i]);
    }

    if (err == ESP_OK)
    {
        err = icm42670_read_mreg_register(s_dev, 1, ICM42670_MREG1_APEX_CONFIG9,
                                          &out->apex_config9);
    }

    return err;
}
