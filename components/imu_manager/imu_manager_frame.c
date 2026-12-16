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
 * @file imu_manager_frame.c
 * @brief PURE: the bytes of a live data frame (IMU_STREAM_PROTOCOL.md).
 */
#include "imu_manager_frame.h"

#include <math.h>

static int16_t wire(float v, float unit)
{
    float x = roundf(v * unit);

    if (!(x > -32767.0f)) /* NAN too */
    {
        return -32767;
    }

    return (x > 32767.0f) ? 32767 : (int16_t)x;
}

void imu_sample_set_car(imu_sample_t *s, const imu_car_t *car)
{
    s->car[0] = wire(car->yaw, IMU_WIRE_YAW);
    s->car[1] = wire(car->accel, IMU_WIRE_G);
    s->car[2] = wire(car->corner, IMU_WIRE_G);
    s->car[3] = wire(car->pitch, IMU_WIRE_ANGLE);
    s->car[4] = wire(car->roll, IMU_WIRE_ANGLE);
}

static uint8_t *put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

static uint8_t *put32(uint8_t *p, uint32_t v)
{
    return put16(put16(p, (uint16_t)v), (uint16_t)(v >> 16));
}

size_t imu_frame_samples(uint8_t *buf, size_t cap, size_t room, uint16_t seq,
                         const imu_frame_scale_t *scale,
                         const imu_sample_t *s, size_t n, size_t *used)
{
    *used = 0;

    if (n == 0 || cap < IMU_FRAME_MAX)
    {
        return 0;
    }

    const uint8_t kind = s[0].status & (IMU_ST_YAW | IMU_ST_CAR);
    const size_t size = (kind != 0) ? IMU_SAMPLE_CAR : IMU_SAMPLE_RAW;
    size_t most = (room > IMU_FRAME_MAX) ? IMU_FRAME_MAX : room;

    most = (most > IMU_FRAME_HDR + IMU_SAMPLES_HDR + size)
               ? (most - IMU_FRAME_HDR - IMU_SAMPLES_HDR) / size
               : 1;

    const uint32_t ts_ms = (uint32_t)(s[0].us / 1000);
    const int64_t base_us = (s[0].us / 1000) * 1000;
    uint8_t *p = buf + IMU_FRAME_HDR + IMU_SAMPLES_HDR;
    size_t count = 0;

    while (count < n && count < most)
    {
        const imu_sample_t *x = &s[count];
        int64_t behind = (x->us - base_us) / 100; /* 0.1 ms */

        if ((x->status & (IMU_ST_YAW | IMU_ST_CAR)) != kind || behind < 0 ||
            behind > 60000)
        {
            break;
        }

        p = put16(p, (uint16_t)behind);

        for (int i = 0; i < 3; i++)
        {
            p = put16(p, (uint16_t)x->acc[i]);
        }

        for (int i = 0; i < 3; i++)
        {
            p = put16(p, (uint16_t)x->gyro[i]);
        }

        for (int i = 0; kind != 0 && i < 5; i++)
        {
            p = put16(p, (uint16_t)x->car[i]);
        }

        count++;
    }

    const size_t len = IMU_SAMPLES_HDR + count * size;
    uint8_t *h = buf;

    *h++ = IMU_FRAME_MAGIC;
    *h++ = IMU_FRAME_VERSION;
    *h++ = IMU_FRAME_SAMPLES;
    *h++ = 0; /* flags */
    h = put16(h, seq);
    h = put16(h, (uint16_t)len);

    *h++ = (uint8_t)count;
    *h++ = (uint8_t)size;
    *h++ = s[count - 1].status; /* the newest one's */
    *h++ = scale->accel_range;
    h = put16(h, scale->gyro_range);
    h = put16(h, scale->rate);
    h = put16(h, (uint16_t)s[count - 1].temp);
    h = put16(h, 0); /* reserved */
    (void)put32(h, ts_ms);

    *used = count;
    return IMU_FRAME_HDR + len;
}
