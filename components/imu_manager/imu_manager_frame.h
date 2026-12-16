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
 * @file imu_manager_frame.h
 * @brief PURE: one sample as the live data keeps it, and the frames it
 *        travels in (IMU_STREAM_PROTOCOL.md is the contract for apps). No
 *        RTOS, no links; host-testable.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "imu_manager_car.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- a sample -------------------------------------------------------------- */

#define IMU_ST_MOVING  0x01 /* the activity state says "active"             */
#define IMU_ST_YAW     0x02 /* level is known: the yaw rate is valid        */
#define IMU_ST_CAR     0x04 /* forward too: all five of the car's values    */

/* units on the wire of the car's values */
#define IMU_WIRE_YAW   100.0f  /* 0.01 degrees a second                     */
#define IMU_WIRE_G     1000.0f /* 0.001 g                                   */
#define IMU_WIRE_ANGLE 100.0f  /* 0.01 degrees                              */

typedef struct
{
    int64_t us;      /* esp_timer, when the chip was read                  */
    int16_t acc[3];  /* counts: value = count * range / 32768              */
    int16_t gyro[3];
    int16_t temp;    /* 0.01 degrees Celsius                               */
    int16_t car[5];  /* yaw, accel, corner, pitch, roll in the units above */
    uint8_t status;  /* IMU_ST_*                                           */
} imu_sample_t;

/** The car's values in the units of the wire, clipped to 16 bits. */
void imu_sample_set_car(imu_sample_t *s, const imu_car_t *car);

/* ---- a frame ------------------------------------------------------------------- */

#define IMU_FRAME_MAGIC    0x4C
#define IMU_FRAME_VERSION  0x01
#define IMU_FRAME_SAMPLES  0x20 /* type: IMU samples                        */
#define IMU_FRAME_HDR      8
#define IMU_FRAME_PAYLOAD  480  /* the most one frame carries               */
#define IMU_FRAME_MAX      (IMU_FRAME_HDR + IMU_FRAME_PAYLOAD)

#define IMU_SAMPLES_HDR    16   /* before the first sample                  */
#define IMU_SAMPLE_RAW     14   /* bytes of a sample                        */
#define IMU_SAMPLE_CAR     24   /* ... with the car's values                */

typedef struct
{
    uint8_t  accel_range; /* g                                             */
    uint16_t gyro_range;  /* degrees a second                              */
    uint16_t rate;        /* samples a second, the setting                 */
} imu_frame_scale_t;

/**
 * Build one frame of up to @p n samples into @p buf.
 *
 * @p room is the largest whole frame the link wants (one notification, one
 * message); at least one sample goes in even when it does not fit there: a
 * frame carries its own length and may be cut. Samples whose state (car's
 * values there or not) differs from the first one's wait for the next
 * frame, and so does one more than 6 s behind the first.
 *
 * @return the frame's length; *@p used = how many samples it took (0 and 0
 *         for no samples or a buffer under IMU_FRAME_MAX).
 */
size_t imu_frame_samples(uint8_t *buf, size_t cap, size_t room, uint16_t seq,
                         const imu_frame_scale_t *scale,
                         const imu_sample_t *s, size_t n, size_t *used);

#ifdef __cplusplus
}
#endif
