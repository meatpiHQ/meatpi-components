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
 * @file car_sim.h
 * @brief A simulated car with WiCAN in it, for test_car.c: WiCAN hangs at any
 *        angle, the car stands with its engine running, pulls away, brakes,
 *        turns, climbs; its body squats, the road shakes it, the gyro has a
 *        zero and a noise of its own and axes that are not quite square.
 *        Every sample goes the way imu_manager_live.c sends it.
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "imu_manager_car.h"

#define RAD 0.01745329252f
#define G   9.80665f

typedef struct
{
    float m[3][3]; /* columns: the car's front, left and up in the sensor  */
} mount_t;

typedef struct
{
    mount_t mount;
    float rate;       /* samples a second                                  */
    int64_t us;
    float v;          /* speed, m/s                                        */
    float pitch;      /* the body's, degrees, nose up                      */
    float roll;       /* leaning right                                     */
    float shake_acc;  /* standard deviation, g                             */
    float shake_gyro; /* degrees a second: the body rocks, so what it turns
                         one way it turns back                            */
    imu_vec_t noise_gyro; /* the sensor's own: that one adds up            */
    float way;        /* 0 to 1: how far from one point of the shaking to
                         the next one, SHAKE_S later                       */
    imu_vec_t shake[2]; /* the two points, g                               */
    imu_vec_t rocks[2]; /* ... and the angles the body leans by            */
    imu_vec_t rock;   /* the angle it rocked by at the last sample         */
    imu_vec_t skew;   /* the gyro's axes against the accelerometer's, rad  */
    float squat;      /* degrees of pitch per g of acceleration            */
    imu_vec_t zero;   /* the gyro's                                        */
    imu_vec_t offset; /* the accelerometer's, g                            */
    uint32_t seed;

    /* what imu_manager_live.c does with the samples */
    imu_block_acc_t blocks;
    imu_att_t att;
    imu_measure_t measure;
    imu_learn_t learn;
    imu_level_rec_t rec;
    int learned;      /* how often forward was found                       */
    imu_car_t car;    /* the last sample's values                          */
    int64_t last_us;
} sim_t;

/** How WiCAN hangs: turned about up, then tilted about two axes. */
mount_t mount(float yaw, float a, float b);
/** A direction of the car (front, left, up) in the sensor. */
imu_vec_t to_sensor(const sim_t *s, float x, float y, float z);
/** The chip's own noise at rest, standard deviation in degrees a second, as
 *  read from the bench unit (2026-12-16; 100 a second: in between). Its Z
 *  axis is ten times as noisy as the other two, the more the wider the
 *  filter that goes with the rate. */
void look_at(sim_t *s, float rate);
/**
 * Drive for @p seconds: @p accel g lengthways, @p yaw degrees a second to
 * the left, the road climbing at @p slope degrees and leaning by @p bank to
 * the right. Standing (v = 0, accel = 0) the engine shakes it, a quarter
 * as much as the road.
 */
void drive(sim_t *s, float seconds, float accel, float yaw, float slope,
           float bank);
void stand(sim_t *s, float seconds);

/** An ordinary car on an ordinary road; the mount is the test's. */
sim_t *car(mount_t m);

/** Step 1 of the set-up; fails the test when it does not end in 4 s. */
void set_level(sim_t *s);

/** Pull away to 8 m/s, drive for a while, stop. @p turn: a corner of 90
 *  degrees on the way, +1 to the left, -1 to the right, 0 none. */
void trip(sim_t *s, float accel, float turn);

/** The angle between @p found and a direction of the car, degrees. */
float off(const sim_t *s, imu_vec_t found, float x, float y, float z);
/** How far off what was found is, degrees. */
float forward_error(const sim_t *s);
float up_error(const sim_t *s);
