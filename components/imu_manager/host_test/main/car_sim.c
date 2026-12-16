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
 * @file car_sim.c
 * @brief See car_sim.h.
 */
#include <math.h>
#include <string.h>

#include "unity.h"

#include "car_sim.h"

static sim_t s_s;

static float noise(sim_t *s)
{
    float sum = 0.0f; /* twelve evenly spread ones: near enough a bell */

    for (int i = 0; i < 12; i++)
    {
        s->seed = s->seed * 1664525u + 1013904223u;
        sum += (float)(s->seed >> 8) / 16777216.0f;
    }

    return sum - 6.0f;
}

/* The road shakes the car the same way however often somebody looks: a new
 * point every 40 ms, a straight line in between. */
#define SHAKE_S 0.04f

/* The engine of a car that stands: four cylinders at 800 turns a minute, a
 * quarter as strong as the road. The chip's filter takes its part. */
#define ENGINE_HZ 26.7f

static float engine(const sim_t *s, float axis)
{
    const float band = (s->rate < 30.0f) ? 16.0f : (s->rate < 60.0f) ? 25.0f
                       : (s->rate < 110.0f) ? 53.0f : 73.0f;
    const float r = ENGINE_HZ / band;
    const double turns = (double)s->us * 1e-6 * (double)ENGINE_HZ;

    return 0.25f * 1.414f / sqrtf(1.0f + r * r * r * r) *
           sinf(6.2831853f * (float)(turns - floor(turns)) + axis);
}

static imu_vec_t spread(sim_t *s, float sd)
{
    imu_vec_t v = { noise(s) * sd, noise(s) * sd, noise(s) * sd };

    return v;
}

static imu_vec_t between(const imu_vec_t p[2], float way)
{
    return (imu_vec_t){ p[0].x + (p[1].x - p[0].x) * way,
                        p[0].y + (p[1].y - p[0].y) * way,
                        p[0].z + (p[1].z - p[0].z) * way };
}

void look_at(sim_t *s, float rate)
{
    s->rate = rate;
    s->noise_gyro = (rate < 30.0f)    ? (imu_vec_t){ 0.03f, 0.03f, 0.15f }
                    : (rate < 60.0f)  ? (imu_vec_t){ 0.04f, 0.05f, 0.28f }
                    : (rate < 110.0f) ? (imu_vec_t){ 0.05f, 0.06f, 0.5f }
                                      : (imu_vec_t){ 0.06f, 0.07f, 0.78f };
}

mount_t mount(float yaw, float a, float b)
{
    float cy = cosf(yaw * RAD), sy = sinf(yaw * RAD);
    float ca = cosf(a * RAD), sa = sinf(a * RAD);
    float cb = cosf(b * RAD), sb = sinf(b * RAD);
    mount_t m =
    {
        {
            { cy * cb, cy * sb * sa - sy * ca, cy * sb * ca + sy * sa },
            { sy * cb, sy * sb * sa + cy * ca, sy * sb * ca - cy * sa },
            { -sb, cb * sa, cb * ca },
        },
    };

    return m;
}

imu_vec_t to_sensor(const sim_t *s, float x, float y, float z)
{
    const float (*m)[3] = s->mount.m;

    return (imu_vec_t){ m[0][0] * x + m[0][1] * y + m[0][2] * z,
                        m[1][0] * x + m[1][1] * y + m[1][2] * z,
                        m[2][0] * x + m[2][1] * y + m[2][2] * z };
}

static void pipeline(sim_t *s, imu_vec_t acc, imu_vec_t gyro)
{
    imu_block_t b;
    float dt = (s->last_us == 0) ? 0.0f : (float)(s->us - s->last_us) * 1e-6f;

    s->last_us = s->us;
    imu_att_feed(&s->att, acc, gyro, dt);

    if (imu_block_feed(&s->blocks, acc, gyro, s->us, &b) == IMU_BLOCK_FULL)
    {
        imu_att_block(&s->att, &b);

        if (s->measure.state == IMU_MEASURE_RUNNING)
        {
            if (imu_measure_feed(&s->measure, &b) == IMU_MEASURE_DONE)
            {
                memset(&s->rec, 0, sizeof(s->rec));
                s->rec.version = IMU_LEVEL_REC_VERSION;
                s->rec.up = s->measure.up;
                s->rec.zero = s->measure.zero;
                imu_att_reset(&s->att, s->rec.zero);
                imu_learn_begin(&s->learn, s->rec.up);
            }
        }
        else if (imu_learn_feed(&s->learn, &b, s->att.zero,
                                imu_att_standing(&s->att)))
        {
            s->rec.forward = s->learn.forward;
            s->rec.has_forward = 1;
            s->learned++;
        }
    }

    if (s->rec.version != 0)
    {
        imu_car_values(&s->att, &s->rec, acc, gyro, &s->car);
    }
}

/** @p want approached from @p now at 5 degrees a second. */
static float creep(float now, float want, float dt)
{
    float d = want - now;
    float most = 5.0f * dt;

    return (d > most) ? most : (d < -most) ? -most : d;
}

void drive(sim_t *s, float seconds, float accel, float yaw,
                  float slope, float bank)
{
    const float dt = 1.0f / s->rate;
    const int n = (int)(seconds * s->rate + 0.5f);

    for (int i = 0; i < n; i++)
    {
        float dp = creep(s->pitch, slope + s->squat * accel, dt);
        float dr = creep(s->roll, bank, dt);

        s->pitch += dp;
        s->roll += dr;
        s->v += accel * G * dt;

        const float sp = sinf(s->pitch * RAD), cp = cosf(s->pitch * RAD);
        const float sr = sinf(s->roll * RAD), cr = cosf(s->roll * RAD);
        const imu_vec_t up = { sp, sr * cp, cr * cp }; /* the world's */
        const float corner = s->v * yaw * RAD / G;
        imu_vec_t acc = to_sensor(s, accel + up.x, corner + up.y, up.z);
        /* nose up is a turn about the car's right, leaning right one
         * about its front */
        imu_vec_t gyro = to_sensor(s, yaw * up.x + dr / dt,
                                   yaw * up.y - dp / dt, yaw * up.z);
        const bool stands = fabsf(s->v) < 0.01f && accel == 0.0f;
        const float k = stands ? 0.0f : 1.0f;
        const float e1 = stands ? engine(s, 0.0f) : 0.0f;
        const float e2 = stands ? engine(s, 2.0f) : 0.0f;
        const float e3 = stands ? engine(s, 4.0f) : 0.0f;

        s->way += dt / SHAKE_S;

        if (s->way > 0.999f)
        {
            s->way -= 1.0f;
            s->shake[0] = s->shake[1];
            s->rocks[0] = s->rocks[1];
            /* on the line between two points it is less: 0.82 of it */
            s->shake[1] = spread(s, s->shake_acc * k / 0.82f);
            s->rocks[1] = spread(s, s->shake_gyro * k * SHAKE_S / 1.414f);
        }

        const imu_vec_t shake = between(s->shake, s->way);
        const imu_vec_t rock = between(s->rocks, s->way);

        acc.x += s->offset.x + shake.x + e1 * s->shake_acc;
        acc.y += s->offset.y + shake.y + e2 * s->shake_acc;
        acc.z += s->offset.z + shake.z + e3 * s->shake_acc;

        const imu_vec_t w =
        {
            gyro.x + (rock.x - s->rock.x) / dt + e2 * s->shake_gyro,
            gyro.y + (rock.y - s->rock.y) / dt + e3 * s->shake_gyro,
            gyro.z + (rock.z - s->rock.z) / dt + e1 * s->shake_gyro,
        };
        const imu_vec_t e = s->skew;

        s->rock = rock;
        gyro.x = w.x + e.y * w.z - e.z * w.y + s->zero.x
                 + noise(s) * s->noise_gyro.x;
        gyro.y = w.y + e.z * w.x - e.x * w.z + s->zero.y
                 + noise(s) * s->noise_gyro.y;
        gyro.z = w.z + e.x * w.y - e.y * w.x + s->zero.z
                 + noise(s) * s->noise_gyro.z;
        s->us += (int64_t)(dt * 1e6f);
        pipeline(s, acc, gyro);
    }
}

void stand(sim_t *s, float seconds)
{
    s->v = 0.0f;
    drive(s, seconds, 0.0f, 0.0f, 0.0f, 0.0f);
}

sim_t *car(mount_t m)
{
    sim_t *s = &s_s;

    memset(s, 0, sizeof(*s));
    s->mount = m;
    look_at(s, 50.0f);
    s->us = 5000000;
    s->shake_acc = 0.05f;
    s->shake_gyro = 1.0f;
    s->skew = (imu_vec_t){ 0.015f, -0.02f, 0.01f };
    s->squat = 4.0f; /* the nose lifts when it pulls away */
    s->zero = (imu_vec_t){ 0.8f, -0.6f, 0.4f };
    s->offset = (imu_vec_t){ 0.01f, -0.015f, 0.02f };
    s->seed = 12345;
    return s;
}

void set_level(sim_t *s)
{
    imu_measure_start(&s->measure);
    stand(s, 4.0f);
    TEST_ASSERT_EQUAL(IMU_MEASURE_DONE, s->measure.state);
}

void trip(sim_t *s, float accel, float turn)
{
    stand(s, 4.0f);
    drive(s, 8.0f / (accel * G), accel, 0.0f, 0.0f, 0.0f);
    drive(s, 3.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    drive(s, (turn == 0.0f) ? 1.0f : 5.0f, 0.0f, 18.0f * turn, 0.0f,
          -3.0f * turn);
    drive(s, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    drive(s, s->v / (0.25f * G), -0.25f, 0.0f, 0.0f, 0.0f);
    stand(s, 2.0f);
}

float off(const sim_t *s, imu_vec_t found, float x, float y, float z)
{
    imu_vec_t v = to_sensor(s, x, y, z);
    float d = v.x * found.x + v.y * found.y + v.z * found.z;

    return acosf((d > 1.0f) ? 1.0f : d) / RAD;
}

float forward_error(const sim_t *s)
{
    return off(s, s->rec.forward, 1.0f, 0.0f, 0.0f);
}

float up_error(const sim_t *s)
{
    return off(s, s->rec.up, 0.0f, 0.0f, 1.0f);
}
