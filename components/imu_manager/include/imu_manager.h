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
 * @file imu_manager.h
 * @brief WiCAN motion sensor owner (feature component).
 *
 * Owns the ICM-42670-P IMU (shared bus via i2c_bus; vendored espressif
 * driver) and runs BOTH of its motion detectors side by side. The
 * detector task POLLS INT_STATUS2 every 200 ms: the bits latch until
 * read, so nothing is missed and there is no ISR (meatpi's call: safer,
 * and nothing here is time-critical; the chip's INT1 pin stays wired
 * but unused):
 *
 *  - SMD (DMP/APEX, needs SUSTAINED motion) drives the ACTIVITY state:
 *    "the vehicle is moving": ACTIVE (+ DEV_STATUS_BIT_MOTION) until
 *    quiet for `stationary_s` → STATIONARY. Sleep/drive logic consumes
 *    the dev-status bit.
 *  - WoM (per-sample threshold, PREVIOUS-sample reference so a slope or
 *    orientation change can't latch it) catches single bumps: door
 *    open/close, a knock, vibration. It does NOT touch the activity
 *    state; it is published as an EVENT.
 *
 * EVENTS: any component subscribes a queue (`imu_manager_event_t` items)
 * and reacts, send a CAN frame on a door slam, an MQTT alert on motion,
 * whatever the product wants. Fan-out is drop-and-count per subscriber
 * (never blocks the detector task); WOM publishes are throttled so
 * driving vibration can't flood the queues. Activity transitions are
 * published too, so most consumers never need to poll.
 *
 * The accel runs permanently in low-power mode feeding both detectors
 * (reads work anytime), and the gyro is off.
 *
 * THE LIVE DATA (2026-12-16, the setting `live`, off by default) switches
 * the gyro on and reads temperature, acceleration and rotation together
 * 25 to 200 times a second. The last sample is in GET /api/imu; all of
 * them go out over the WebSocket /ws/imu and the Bluetooth characteristic
 * FFF9 while somebody listens (IMU_STREAM_PROTOCOL.md). Once LEVEL AND
 * DIRECTION are set up (the car stands still for three seconds, then
 * has been driven for a while), they also say what that means for the
 * car: yaw rate, braking and acceleration, cornering, pitch, roll.
 *
 * Axes: the sensor sits on the bottom of the board. Looking at the end
 * with the USB connector, the SD card slot on the left: +X points to the
 * right, +Y away from you (into the OBD port), +Z up. An axis that points
 * up reads +1 g at rest. Rotation follows the right-hand rule.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IMU_MANAGER_MAX_SUBSCRIBERS 4

typedef enum
{
    IMU_MANAGER_STATIONARY = 0,
    IMU_MANAGER_ACTIVE,
    IMU_MANAGER_UNKNOWN,      /* not started / chip absent               */
} imu_manager_activity_t;

typedef enum
{
    IMU_MANAGER_EVENT_WOM = 0,    /* single bump (door, knock, vibration);
                                     throttled to one publish/500 ms     */
    IMU_MANAGER_EVENT_SMD,        /* significant (sustained) motion      */
    IMU_MANAGER_EVENT_ACTIVE,     /* activity transition (SMD-driven)    */
    IMU_MANAGER_EVENT_STATIONARY, /* activity transition                 */
} imu_manager_event_type_t;

typedef struct
{
    imu_manager_event_type_t type;
    uint8_t  wom_axes;   /* WOM only: bit0=Z bit1=Y bit2=X (INT_STATUS2) */
    uint32_t uptime_ms;  /* when the detector task saw it                */
    float    strength_g; /* WOM only: the hardest shake around it, g; 0
                            while the live data is off (not known)       */
} imu_manager_event_t;

/** Register settings ("imu_manager") + log descriptors. No bus traffic. */
esp_err_t imu_manager_init(void);

/** Probe the chip, configure WoM, hook the INT GPIO, start the activity
 *  task. ESP_ERR_INVALID_STATE when unconfigured (§4.3 step 5). */
esp_err_t imu_manager_start(void);
esp_err_t imu_manager_stop(void);

/** Current debounced activity state. */
imu_manager_activity_t imu_manager_activity(void);

/**
 * Attach a subscriber queue (items imu_manager_event_t, caller-owned).
 * Every motion event is fanned out to every subscriber with a
 * zero-timeout send: a full queue drops THAT subscriber's copy (counted,
 * never blocks the detector). Up to IMU_MANAGER_MAX_SUBSCRIBERS;
 * ESP_ERR_NO_MEM when the table is full.
 */
esp_err_t imu_manager_subscribe(QueueHandle_t q);
esp_err_t imu_manager_unsubscribe(QueueHandle_t q);

/** Acceleration in g (accel is always on in LP mode). */
esp_err_t imu_manager_read_accel(float *ax, float *ay, float *az);

/** The last bump; false when there was none since the start. */
bool imu_manager_last_bump(imu_manager_event_t *out);

/** Die temperature in °C. */
esp_err_t imu_manager_read_temp(float *temp);

/* ---- the live data (setting `live`) ---------------------------------------- */

typedef struct
{
    int64_t uptime_us;   /* when the chip was read (esp_timer)           */
    float   temp;        /* °C                                           */
    float   accel[3];    /* g, the sensor's X, Y, Z                      */
    float   gyro[3];     /* degrees a second, as the sensor reads them
                            (its zero is not taken off)                  */
    bool    yaw_valid;   /* level is known                               */
    bool    car_valid;   /* forward too: the four below                  */
    float   yaw_rate;    /* degrees a second, positive to the left       */
    float   push;        /* g, speeding up positive, braking negative    */
    float   corner;      /* g, positive in a left turn                   */
    float   pitch;       /* degrees, positive with the nose up           */
    float   roll;        /* degrees, positive leaning to the right       */
} imu_manager_reading_t;

/** The newest sample. ESP_ERR_INVALID_STATE while the live data is off or
 *  the chip has not answered for a second. */
esp_err_t imu_manager_read_live(imu_manager_reading_t *out);

/** Stop the samples and switch the gyro off, the detectors go on: the way
 *  to sleep (main's prepare callback). A restart brings it back. */
esp_err_t imu_manager_live_stop(void);

typedef enum
{
    IMU_MANAGER_LEVEL_NONE = 0,  /* never set up                         */
    IMU_MANAGER_LEVEL_MEASURING, /* waiting for three seconds of rest    */
    IMU_MANAGER_LEVEL_FOUND,     /* up is known, forward is being learned */
    IMU_MANAGER_LEVEL_READY,     /* both                                 */
} imu_manager_level_state_t;

typedef struct
{
    imu_manager_level_state_t state;
    uint8_t progress;   /* MEASURING: 0 to 100                           */
    bool    moving;     /* MEASURING: the car does not stand still       */
    bool    failed;     /* the last measurement gave up after a minute   */
    uint8_t starts;     /* FOUND: straight starts (or stops) so far that
                           agree, of two                                 */
    bool    bend;       /* FOUND: bends enough were driven               */
    int64_t time;       /* when level was measured, epoch s; 0: unknown  */
} imu_manager_level_t;

/** Measure level and the gyro's zero, then learn forward again. What was
 *  set up before stays in use until the measurement is done.
 *  ESP_ERR_INVALID_STATE while the live data is off or the chip is lost. */
esp_err_t imu_manager_level_measure(void);

/** Stop a measurement; what was set up before stays. */
esp_err_t imu_manager_level_cancel(void);

/** Forget level and direction. */
esp_err_t imu_manager_level_clear(void);
void imu_manager_level_status(imu_manager_level_t *out);

/** WHO_AM_I (0x67 for ICM-42670-P): diagnostics. */
esp_err_t imu_manager_device_id(uint8_t *id);

/**
 * Raw register snapshot for diagnostics (`imu -x`, 2026-11-06: the
 * dump that showed the WoM thresholds never reaching the chip). Bank 0
 * as the chip answers it, then the MREG1 detector registers: those are
 * truthful only while MCLK runs (`mclk_rdy` bit 3), which the start
 * guarantees by keeping PWR_MGMT0.IDLE set.
 */
typedef struct
{
    uint8_t who_am_i;         /* 0x75                                    */
    uint8_t mclk_rdy;         /* 0x00: bit 3 = the internal clock runs   */
    uint8_t int_config;       /* 0x06                                    */
    uint8_t pwr_mgmt0;        /* 0x1F                                    */
    uint8_t gyro_config0;     /* 0x20: range [6:5], rate [3:0]           */
    uint8_t accel_config0;    /* 0x21: the same                          */
    uint8_t gyro_config1;     /* 0x23: filter [2:0]                      */
    uint8_t accel_config1;    /* 0x24: filter [2:0]                      */
    uint8_t apex_config0;     /* 0x25                                    */
    uint8_t apex_config1;     /* 0x26                                    */
    uint8_t wom_config;       /* 0x27                                    */
    uint8_t int_source1;      /* 0x2C                                    */
    uint8_t wom_thr[3];       /* MREG1 0x4B..0x4D: X, Y, Z               */
    uint8_t apex_config9;     /* MREG1 0x48: SMD_SENSITIVITY_SEL [3:1]   */
} imu_manager_regs_t;

/** Read the snapshot above. ESP_ERR_INVALID_STATE before start. */
esp_err_t imu_manager_read_regs(imu_manager_regs_t *out);

/** Register GET /api/imu and POST /api/imu/level (composition root calls it
 *  in HTTP builds). */
esp_err_t imu_manager_register_http(void);

/** Register the `imu` CLI command with cmdline_manager. Called
 *  INTERNALLY on the settings boot apply when the `cli` setting is true
 *  (default): main no longer wires it. */
esp_err_t imu_manager_register_cli(void);

#ifdef __cplusplus
}
#endif
