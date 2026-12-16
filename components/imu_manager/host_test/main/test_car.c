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
 * @file test_car.c
 * @brief The arithmetic of level, forward and the car's values
 *        (imu_manager_car.c) against the simulated car of car_sim.c: what
 *        comes out is held against what the car did.
 */
#include <math.h>
#include <string.h>

#include "unity.h"

#include "car_sim.h"
#include "imu_manager_car.h"

/* ---- blocks --------------------------------------------------------------------------- */

static void test_block_mean_and_deviation(void)
{
    imu_block_acc_t acc = { 0 };
    imu_block_t b = { 0 };
    int full = 0;

    for (int i = 0; i < 27; i++) /* 20 ms apart: the 14th sample closes one */
    {
        /* up and down with every 40 ms, what a sample adds cancels out */
        float up = (((i % 13) / 2) % 2 == 0) ? 1.1f : 0.9f;

        up += (i % 13) % 2 == 0 ? 0.3f : -0.3f;

        if (imu_block_feed(&acc, (imu_vec_t){ 0.0f, 0.0f, up },
                           (imu_vec_t){ 2.0f, 0.0f, 0.0f },
                           1000000 + i * 20000, &b) == IMU_BLOCK_FULL)
        {
            full++;
            TEST_ASSERT_FLOAT_WITHIN(0.04f, 1.0f, b.acc.z);
            TEST_ASSERT_FLOAT_WITHIN(0.002f, 0.1f, b.acc_dev);
            TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, b.gyro.x);
            TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, b.gyro_dev);
            TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.26f, b.dt);
            TEST_ASSERT_FALSE(b.steady); /* 0.1 g of shaking */
        }
    }

    TEST_ASSERT_EQUAL_INT(2, full);
}

static void test_block_gap_starts_over(void)
{
    imu_block_acc_t acc = { 0 };
    imu_block_t b = { 0 };
    const imu_vec_t up = { 0.0f, 0.0f, 1.0f };
    const imu_vec_t no = { 0.0f, 0.0f, 0.0f };

    TEST_ASSERT_EQUAL(IMU_BLOCK_OPEN, imu_block_feed(&acc, up, no, 0, &b));
    TEST_ASSERT_EQUAL(IMU_BLOCK_OPEN, imu_block_feed(&acc, up, no, 20000, &b));
    TEST_ASSERT_EQUAL(IMU_BLOCK_GAP,
                      imu_block_feed(&acc, up, no, 2000000, &b));
    TEST_ASSERT_EQUAL_INT(1, acc.all.n);
}

/* ---- step 1 ------------------------------------------------------------------------------ */

static void test_level_whatever_the_mount(void)
{
    for (int i = 0; i < 24; i++)
    {
        sim_t *s = car(mount(i * 47.0f, i * 31.0f, (i % 5) * 35.0f - 70.0f));

        set_level(s);
        /* the accelerometer's own zero is worth 1.5 degrees here */
        TEST_ASSERT_TRUE_MESSAGE(up_error(s) < 1.8f, "up");
        TEST_ASSERT_FLOAT_WITHIN(0.1f, s->zero.x, s->rec.zero.x);
        TEST_ASSERT_FLOAT_WITHIN(0.1f, s->zero.y, s->rec.zero.y);
        TEST_ASSERT_FLOAT_WITHIN(0.1f, s->zero.z, s->rec.zero.z);
        TEST_ASSERT_TRUE(imu_level_rec_valid(&s->rec));
    }
}

static void test_level_waits_for_rest(void)
{
    sim_t *s = car(mount(20, 10, -30));

    s->v = 10.0f;
    imu_measure_start(&s->measure);
    drive(s, 6.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_EQUAL(IMU_MEASURE_RUNNING, s->measure.state);
    TEST_ASSERT_TRUE(s->measure.moving);
    TEST_ASSERT_EQUAL_INT(0, imu_measure_progress(&s->measure));
    stand(s, 1.6f);
    TEST_ASSERT_FALSE(s->measure.moving);
    TEST_ASSERT_TRUE(imu_measure_progress(&s->measure) >= 33);
    stand(s, 2.4f);
    TEST_ASSERT_EQUAL(IMU_MEASURE_DONE, s->measure.state);
    TEST_ASSERT_TRUE(up_error(s) < 1.8f);
}

/* What the chip itself adds grows with the rate. The bench unit, lying on a
 * desk, was never "at rest" at 200 samples a second (2026-12-16). */
static void test_rest_is_rest_at_every_rate(void)
{
    static const float RATES[] = { 25.0f, 50.0f, 100.0f, 200.0f };

    for (int i = 0; i < 4; i++)
    {
        sim_t *s = car(mount(70, -20, 15));

        look_at(s, RATES[i]);
        imu_measure_start(&s->measure);
        stand(s, 4.0f);
        TEST_ASSERT_EQUAL(IMU_MEASURE_DONE, s->measure.state);
        TEST_ASSERT_TRUE(up_error(s) < 1.8f);
        TEST_ASSERT_FLOAT_WITHIN(0.15f, s->zero.z, s->rec.zero.z);
        stand(s, 2.0f);
        TEST_ASSERT_TRUE(imu_att_standing(&s->att));
    }
}

static void test_a_rolling_car_is_not_at_rest_at_any_rate(void)
{
    static const float RATES[] = { 25.0f, 50.0f, 100.0f, 200.0f };

    for (int i = 0; i < 4; i++)
    {
        sim_t *s = car(mount(70, -20, 15));

        look_at(s, RATES[i]);
        s->v = 10.0f;
        imu_measure_start(&s->measure);
        drive(s, 30.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        TEST_ASSERT_EQUAL(IMU_MEASURE_RUNNING, s->measure.state);
    }
}

static void test_level_gives_up_after_a_minute(void)
{
    sim_t *s = car(mount(20, 10, -30));

    s->v = 10.0f;
    imu_measure_start(&s->measure);
    drive(s, 58.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_EQUAL(IMU_MEASURE_RUNNING, s->measure.state);
    drive(s, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_EQUAL(IMU_MEASURE_FAILED, s->measure.state);
    TEST_ASSERT_EQUAL_INT(0, s->rec.version);
}

static void test_level_not_while_it_pulls_away_smoothly(void)
{
    /* an electric car on a smooth road: nothing shakes, the push grows */
    sim_t *s = car(mount(0, 0, 0));

    s->shake_acc = 0.004f;
    s->shake_gyro = 0.05f;
    s->squat = 0.0f;
    stand(s, 1.0f);
    imu_measure_start(&s->measure);

    for (int i = 0; i < 16; i++)
    {
        drive(s, 0.25f, 0.03f * (float)i, 0.0f, 0.0f, 0.0f);
    }

    TEST_ASSERT_EQUAL(IMU_MEASURE_RUNNING, s->measure.state);
}

/* ---- step 2 ------------------------------------------------------------------------------- */

static void test_forward_from_two_starts_and_a_bend(void)
{
    static const float RATES[] = { 25.0f, 50.0f, 100.0f, 200.0f };

    for (int i = 0; i < 24; i++)
    {
        sim_t *s = car(mount(i * 47.0f, i * 31.0f, (i % 5) * 35.0f - 70.0f));
        const float turn = (i % 2 == 0) ? 1.0f : -1.0f;

        look_at(s, RATES[i % 4]);
        set_level(s);
        trip(s, 0.15f + 0.05f * (float)(i % 4), turn);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, s->learned, "one start is not enough");
        TEST_ASSERT_EQUAL_INT(1, s->learn.starts);
        TEST_ASSERT_TRUE(imu_learn_bend_seen(&s->learn));
        trip(s, 0.2f, 0.0f);
        TEST_ASSERT_EQUAL_INT_MESSAGE(1, s->learned, "two that agree are");
        TEST_ASSERT_TRUE_MESSAGE(forward_error(s) < 5.0f, "the car's front");
        TEST_ASSERT_TRUE(imu_level_rec_valid(&s->rec));
        trip(s, 0.2f, turn);
        TEST_ASSERT_EQUAL_INT_MESSAGE(1, s->learned, "done is done");
    }
}

static void test_no_bend_no_forward(void)
{
    /* straight on only: the line is known, its front is not */
    sim_t *s = car(mount(75, -30, 20));

    set_level(s);
    trip(s, 0.2f, 0.0f);
    trip(s, 0.2f, 0.0f);
    trip(s, 0.2f, 0.0f);
    TEST_ASSERT_EQUAL_INT(0, s->learned);
    TEST_ASSERT_EQUAL_INT(2, s->learn.starts);
    TEST_ASSERT_FALSE(imu_learn_bend_seen(&s->learn));
    s->v = 8.0f;
    drive(s, 5.0f, 0.0f, 18.0f, 0.0f, 0.0f);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, s->learned, "the first corner");
    TEST_ASSERT_TRUE(forward_error(s) < 5.0f);
}

static void test_forward_from_an_electric_car(void)
{
    /* even push, hardly a tremor: it must not look like a car that stands */
    sim_t *s = car(mount(200, 40, 15));

    s->shake_acc = 0.006f;
    s->shake_gyro = 0.15f;
    set_level(s);
    trip(s, 0.2f, 1.0f);
    trip(s, 0.2f, -1.0f);
    TEST_ASSERT_EQUAL_INT(1, s->learned);
    TEST_ASSERT_TRUE(forward_error(s) < 5.0f);
}

static void test_reversing_out_is_no_start(void)
{
    sim_t *s = car(mount(90, 0, 0));

    set_level(s);

    for (int i = 0; i < 4; i++)
    {
        stand(s, 3.0f);
        drive(s, 1.6f, -0.15f, 0.0f, 0.0f, 0.0f); /* 2.4 m/s backwards */
        drive(s, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        drive(s, 1.6f, 0.15f, 0.0f, 0.0f, 0.0f);
    }

    stand(s, 3.0f);
    TEST_ASSERT_EQUAL_INT(0, s->learned);
    TEST_ASSERT_EQUAL_INT(0, s->learn.starts);
}

static void test_the_brake_is_not_taken_for_a_start(void)
{
    /* a road so smooth that driving looks like standing: only the brake is
     * ever felt, and it must not turn the car around */
    for (int i = 0; i < 6; i++)
    {
        sim_t *s = car(mount(i * 60.0f, i * 25.0f, 10.0f));

        s->shake_acc = 0.006f;
        s->shake_gyro = 0.15f;
        set_level(s);

        for (int k = 0; k < 2; k++)
        {
            s->v = 12.0f;
            drive(s, 6.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            drive(s, 5.0f, 0.0f, (k == 0) ? 15.0f : -15.0f, 0.0f, 0.0f);
            drive(s, 6.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            drive(s, 12.0f / (0.3f * G), -0.3f, 0.0f, 0.0f, 0.0f);
            stand(s, 4.0f);
        }

        TEST_ASSERT_EQUAL_INT(1, s->learned);
        TEST_ASSERT_TRUE(forward_error(s) < 5.0f);
    }
}

static void test_parking_does_not_tell_the_front(void)
{
    /* backwards round the corner out of a space, again and again */
    sim_t *s = car(mount(90, 0, 0));

    set_level(s);

    for (int i = 0; i < 6; i++)
    {
        stand(s, 3.0f);
        drive(s, 1.0f, -0.14f, 0.0f, 0.0f, 0.0f);
        drive(s, 3.0f, 0.0f, 30.0f, 0.0f, 0.0f);
        drive(s, 1.0f, 0.14f, 0.0f, 0.0f, 0.0f);
    }

    TEST_ASSERT_FALSE(imu_learn_bend_seen(&s->learn));
    TEST_ASSERT_EQUAL_INT(0, s->learned);
}

static void test_a_bend_is_no_start(void)
{
    sim_t *s = car(mount(90, 0, 0));

    set_level(s);

    for (int i = 0; i < 4; i++)
    {
        stand(s, 3.0f);
        drive(s, 4.0f, 0.2f, 12.0f, 0.0f, 0.0f); /* out of a junction */
        drive(s, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        drive(s, s->v / (0.25f * G), -0.25f, 0.0f, 0.0f, 0.0f);
    }

    TEST_ASSERT_EQUAL_INT(0, s->learned);
    TEST_ASSERT_EQUAL_INT(0, s->learn.starts);
}

static void test_a_ramp_is_no_start(void)
{
    /* a car park's ramp at walking pace, down and up: the accelerometer
     * feels 0.14 g along the car, but the gyro saw it tilt */
    sim_t *s = car(mount(90, 0, 0));

    set_level(s);

    for (int i = 0; i < 4; i++)
    {
        stand(s, 3.0f);
        drive(s, 1.0f, 0.08f, 0.0f, 0.0f, 0.0f);
        drive(s, 8.0f, 0.0f, 0.0f, (i % 2 == 0) ? -8.0f : 8.0f, 0.0f);
        drive(s, 3.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        drive(s, s->v / (0.1f * G), -0.1f, 0.0f, 0.0f, 0.0f);
    }

    TEST_ASSERT_EQUAL_INT(0, s->learned);
    TEST_ASSERT_EQUAL_INT(0, s->learn.starts);
}

static void test_reversing_far_does_not_turn_it_round(void)
{
    /* somebody reverses far and fast first: the line is right, and the
     * first corner driven forwards says which end is the front */
    sim_t *s = car(mount(135, 25, 10));

    set_level(s);
    stand(s, 3.0f);
    drive(s, 3.5f, -0.2f, 0.0f, 0.0f, 0.0f);
    drive(s, 5.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    drive(s, 3.5f, 0.2f, 0.0f, 0.0f, 0.0f);
    stand(s, 2.0f);
    TEST_ASSERT_EQUAL_INT(1, s->learn.starts);
    trip(s, 0.2f, -1.0f);
    TEST_ASSERT_EQUAL_INT(1, s->learned);
    TEST_ASSERT_TRUE(forward_error(s) < 5.0f);
}

static void test_a_crooked_start_is_replaced(void)
{
    /* one push that was not the car's own line: the next two settle it */
    sim_t *s = car(mount(135, 25, 10));

    set_level(s);
    s->learn.starts = 1;
    s->learn.line = to_sensor(s, 0.6f, 0.8f, 0.0f);
    trip(s, 0.2f, 1.0f);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, s->learned, "they do not agree");
    TEST_ASSERT_EQUAL_INT(1, s->learn.starts);
    trip(s, 0.2f, 1.0f);
    TEST_ASSERT_EQUAL_INT(1, s->learned);
    TEST_ASSERT_TRUE(forward_error(s) < 5.0f);
}

static void test_a_start_on_a_hill(void)
{
    sim_t *s = car(mount(15, 60, -20));

    set_level(s);

    for (int i = 0; i < 2; i++)
    {
        s->v = 0.0f;
        drive(s, 6.0f, 0.0f, 0.0f, 6.0f, 2.0f); /* stands on it */
        drive(s, 4.0f, 0.2f, 0.0f, 6.0f, 2.0f);
        drive(s, 3.0f, 0.0f, 0.0f, 6.0f, 2.0f);
        drive(s, 4.0f, 0.0f, 18.0f, 6.0f, 2.0f);
        drive(s, s->v / (0.25f * G), -0.25f, 0.0f, 6.0f, 2.0f);
    }

    TEST_ASSERT_EQUAL_INT(1, s->learned);
    TEST_ASSERT_TRUE(forward_error(s) < 5.0f);
}

/* ---- what a driver reads -------------------------------------------------------------------- */

static sim_t *ready_car(void)
{
    sim_t *s = car(mount(160, 35, -25));

    set_level(s);
    trip(s, 0.2f, 1.0f);
    trip(s, 0.2f, -1.0f);
    TEST_ASSERT_EQUAL_INT(1, s->learned);
    s->shake_acc = 0.0f; /* the values of one sample are compared */
    s->shake_gyro = 0.0f;
    s->noise_gyro = (imu_vec_t){ 0.0f, 0.0f, 0.0f };
    s->squat = 0.0f;
    stand(s, 5.0f); /* "up" is put right within 4 s of rest */
    return s;
}

static void test_yaw_before_forward_is_known(void)
{
    sim_t *s = car(mount(160, 35, -25));

    set_level(s);
    s->shake_acc = s->shake_gyro = 0.0f;
    s->v = 10.0f;
    drive(s, 1.0f, 0.0f, 20.0f, 0.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.6f, 20.0f, s->car.yaw);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, s->car.accel);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, s->car.pitch);
}

/* A start of WiCAN (or samples that were missing) with the engine running:
 * no sample is taken for up, the first quarter of a second is. */
static void test_up_is_known_after_a_quarter_second(void)
{
    sim_t *s = ready_car();

    s->shake_acc = 0.2f; /* a rough engine: 0.05 g */

    for (int i = 0; i < 20; i++)
    {
        imu_att_reset(&s->att, s->rec.zero);
        imu_block_reset(&s->blocks);
        stand(s, 0.2f + 0.005f * (float)i);
        stand(s, 0.4f);
        TEST_ASSERT_TRUE(s->att.primed);
        TEST_ASSERT_TRUE(off(s, s->att.grav, 0.0f, 0.0f, 1.0f) < 3.0f);
    }
}

static void test_car_at_rest_reads_zero(void)
{
    sim_t *s = ready_car();

    TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.0f, s->car.yaw);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, s->car.accel);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, s->car.corner);
    TEST_ASSERT_FLOAT_WITHIN(0.3f, 0.0f, s->car.pitch);
    TEST_ASSERT_FLOAT_WITHIN(0.3f, 0.0f, s->car.roll);
}

static void test_car_signs(void)
{
    sim_t *s = ready_car();

    drive(s, 2.0f, 0.3f, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.03f, 0.3f, s->car.accel, "speeds up");
    TEST_ASSERT_FLOAT_WITHIN(0.03f, 0.0f, s->car.corner);

    drive(s, 2.0f, 0.0f, 15.0f, 0.0f, 0.0f); /* left, at 5.9 m/s */
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, 15.0f, s->car.yaw, "left");
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.03f, 0.157f, s->car.corner, "left");

    drive(s, 2.0f, 0.0f, -15.0f, 0.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.5f, -15.0f, s->car.yaw, "right");
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.03f, -0.157f, s->car.corner, "right");

    drive(s, 1.5f, -0.35f, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.03f, -0.35f, s->car.accel, "brakes");
}

static void test_a_hill_is_pitch_not_acceleration(void)
{
    sim_t *s = ready_car();

    s->v = 15.0f;
    drive(s, 6.0f, 0.0f, 0.0f, 6.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.6f, 6.0f, s->car.pitch, "nose up");
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.0f, s->car.accel);
    drive(s, 8.0f, 0.0f, 0.0f, -4.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.6f, -4.0f, s->car.pitch, "nose down");
    drive(s, 4.0f, 0.0f, 0.0f, 0.0f, 5.0f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.6f, 5.0f, s->car.roll, "leans right");
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.0f, s->car.corner);
    drive(s, 4.0f, 0.0f, 0.0f, 0.0f, -5.0f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.6f, -5.0f, s->car.roll, "leans left");
}

static void test_a_long_gentle_push_stays_a_push(void)
{
    /* 0.12 g for eight seconds: not taken for a slope bit by bit */
    sim_t *s = ready_car();

    drive(s, 8.0f, 0.12f, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.025f, 0.12f, s->car.accel);
    TEST_ASSERT_FLOAT_WITHIN(1.5f, 0.0f, s->car.pitch);

    /* a push no larger than an error of "up" is absorbed in the end, but
     * slowly */
    s = ready_car();
    s->shake_gyro = 1.0f; /* on a road, not on glass */
    drive(s, 6.0f, 0.06f, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.025f, 0.06f, s->car.accel);
}

static void test_an_estimate_that_is_off_is_put_right(void)
{
    /* after a rough drive "up" is off by more than a push: the car that
     * stands must not be taken for one that is pushed for ever */
    sim_t *s = ready_car();

    s->att.grav = to_sensor(s, sinf(4.0f * RAD), 0.0f, cosf(4.0f * RAD));
    s->att.steady = 0;
    s->att.held = 0;
    stand(s, 5.0f);
    TEST_ASSERT_TRUE(imu_att_standing(&s->att));
    TEST_ASSERT_FLOAT_WITHIN(0.3f, 0.0f, s->car.pitch);

    s->att.grav = to_sensor(s, sinf(20.0f * RAD), 0.0f, cosf(20.0f * RAD));
    s->att.steady = 0;
    s->att.held = 0;
    stand(s, 5.0f);
    TEST_ASSERT_FALSE_MESSAGE(imu_att_standing(&s->att), "could be a push");
    stand(s, 7.0f);
    TEST_ASSERT_TRUE(imu_att_standing(&s->att));
    TEST_ASSERT_FLOAT_WITHIN(0.3f, 0.0f, s->car.pitch);
}

static void test_half_an_hour_in_town(void)
{
    /* stop and go with bends, hills, road and engine: what the car reads
     * whenever it stands level again */
    sim_t *s = ready_car();
    float worst_yaw = 0.0f;
    float worst_pitch = 0.0f;

    s->shake_acc = 0.05f;
    s->shake_gyro = 1.0f;
    s->squat = 4.0f;

    for (int i = 0; i < 36; i++)
    {
        float left = (i % 2 == 0) ? 1.0f : -1.0f;

        /* the chip warms up: its zero wanders by 1 degree a second */
        s->zero.x += 0.03f;
        s->zero.z -= 0.02f;
        drive(s, 5.0f, 0.2f, 0.0f, 0.0f, 0.0f);
        drive(s, 15.0f, 0.0f, 0.0f, (float)(i % 5) - 2.0f, 0.0f);
        drive(s, 6.0f, 0.0f, 15.0f * left, 0.0f, 0.0f);
        drive(s, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        drive(s, s->v / (0.25f * G), -0.25f, 0.0f, 0.0f, 0.0f);
        stand(s, 12.0f);

        /* without the shaking: the mean over a second */
        float yaw = 0.0f;
        float pitch = 0.0f;

        for (int k = 0; k < 50; k++)
        {
            stand(s, 0.02f);
            yaw += s->car.yaw / 50.0f;
            pitch += s->car.pitch / 50.0f;
        }

        worst_yaw = fmaxf(worst_yaw, fabsf(yaw));
        worst_pitch = fmaxf(worst_pitch, fabsf(pitch));
    }

    TEST_ASSERT_TRUE_MESSAGE(worst_yaw < 0.2f, "yaw rate at rest");
    TEST_ASSERT_TRUE_MESSAGE(worst_pitch < 0.5f, "pitch at rest");
}

/* ---- the record, the bump ------------------------------------------------------ */

static void test_record_is_checked(void)
{
    imu_level_rec_t r = { .version = IMU_LEVEL_REC_VERSION,
                          .up = { 0.0f, 0.6f, 0.8f } };

    TEST_ASSERT_TRUE(imu_level_rec_valid(&r));
    r.has_forward = 1;
    TEST_ASSERT_FALSE_MESSAGE(imu_level_rec_valid(&r), "no forward in it");
    r.forward = (imu_vec_t){ 0.0f, 0.8f, 0.6f };
    TEST_ASSERT_FALSE_MESSAGE(imu_level_rec_valid(&r), "not square to up");
    r.forward = (imu_vec_t){ 1.0f, 0.0f, 0.0f };
    TEST_ASSERT_TRUE(imu_level_rec_valid(&r));
    r.zero.y = NAN;
    TEST_ASSERT_FALSE(imu_level_rec_valid(&r));
    r.zero.y = 0.0f;
    r.up.x = NAN;
    TEST_ASSERT_FALSE(imu_level_rec_valid(&r));
    r.up = (imu_vec_t){ 0.0f, 0.0f, 0.0f };
    TEST_ASSERT_FALSE(imu_level_rec_valid(&r));
    r.up = (imu_vec_t){ 0.0f, 0.6f, 0.8f };
    r.version = 2;
    TEST_ASSERT_FALSE(imu_level_rec_valid(&r));
}

static void test_peak_holds_a_bump_for_the_detector(void)
{
    imu_peak_t p = { 0 };
    int64_t us = 10000000;

    for (int i = 0; i < 50; i++, us += 20000)
    {
        imu_peak_feed(&p, 0.02f, us);
    }

    imu_peak_feed(&p, 0.7f, us); /* the knock: one sample */
    us += 20000;

    for (int i = 0; i < 10; i++, us += 20000) /* 200 ms later: still seen */
    {
        imu_peak_feed(&p, 0.02f, us);
        TEST_ASSERT_EQUAL_FLOAT(0.7f, imu_peak_get(&p));
    }

    for (int i = 0; i < 20; i++, us += 20000)
    {
        imu_peak_feed(&p, 0.02f, us);
    }

    TEST_ASSERT_EQUAL_FLOAT_MESSAGE(0.02f, imu_peak_get(&p), "and forgotten");
    us += 5000000; /* samples were missing */
    imu_peak_feed(&p, 0.01f, us);
    TEST_ASSERT_EQUAL_FLOAT(0.01f, imu_peak_get(&p));
}

void run_car_tests(void)
{
    RUN_TEST(test_block_mean_and_deviation);
    RUN_TEST(test_block_gap_starts_over);
    RUN_TEST(test_level_whatever_the_mount);
    RUN_TEST(test_level_waits_for_rest);
    RUN_TEST(test_rest_is_rest_at_every_rate);
    RUN_TEST(test_a_rolling_car_is_not_at_rest_at_any_rate);
    RUN_TEST(test_level_gives_up_after_a_minute);
    RUN_TEST(test_level_not_while_it_pulls_away_smoothly);
    RUN_TEST(test_forward_from_two_starts_and_a_bend);
    RUN_TEST(test_no_bend_no_forward);
    RUN_TEST(test_forward_from_an_electric_car);
    RUN_TEST(test_reversing_out_is_no_start);
    RUN_TEST(test_the_brake_is_not_taken_for_a_start);
    RUN_TEST(test_parking_does_not_tell_the_front);
    RUN_TEST(test_a_bend_is_no_start);
    RUN_TEST(test_a_ramp_is_no_start);
    RUN_TEST(test_reversing_far_does_not_turn_it_round);
    RUN_TEST(test_a_crooked_start_is_replaced);
    RUN_TEST(test_a_start_on_a_hill);
    RUN_TEST(test_yaw_before_forward_is_known);
    RUN_TEST(test_up_is_known_after_a_quarter_second);
    RUN_TEST(test_car_at_rest_reads_zero);
    RUN_TEST(test_car_signs);
    RUN_TEST(test_a_hill_is_pitch_not_acceleration);
    RUN_TEST(test_a_long_gentle_push_stays_a_push);
    RUN_TEST(test_an_estimate_that_is_off_is_put_right);
    RUN_TEST(test_half_an_hour_in_town);
    RUN_TEST(test_record_is_checked);
    RUN_TEST(test_peak_holds_a_bump_for_the_detector);
}
