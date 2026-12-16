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
 * @file test_frame.c
 * @brief The bytes of the live data's frames (imu_manager_frame.c), the
 *        example of IMU_STREAM_PROTOCOL.md among them.
 */
#include <math.h>
#include <string.h>

#include "unity.h"

#include "imu_manager_frame.h"

static const imu_frame_scale_t SCALE =
    { .accel_range = 2, .gyro_range = 500, .rate = 50 };

static uint8_t s_buf[IMU_FRAME_MAX];

static uint16_t u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t u32(const uint8_t *p)
{
    return u16(p) | ((uint32_t)u16(p + 2) << 16);
}

static size_t build(const imu_sample_t *s, size_t n, size_t room, size_t *used)
{
    return imu_frame_samples(s_buf, sizeof(s_buf), room, 0, &SCALE, s, n,
                             used);
}

/** @p n samples, 20 ms apart from 1234.5 ms on. */
static void fill(imu_sample_t *s, size_t n, uint8_t status)
{
    memset(s, 0, n * sizeof(*s));

    for (size_t i = 0; i < n; i++)
    {
        s[i].us = 1234500 + (int64_t)i * 20000;
        s[i].acc[0] = (int16_t)(100 + i);
        s[i].acc[2] = 16384;
        s[i].gyro[1] = -655;
        s[i].temp = 3450;
        s[i].car[0] = (int16_t)(740 + i);
        s[i].car[4] = -60;
        s[i].status = status;
    }
}

static void test_frame_the_documented_example(void)
{
    /* IMU_STREAM_PROTOCOL.md, "An example": the same bytes */
    static const uint8_t WANT[] =
    {
        0x4C, 0x01, 0x20, 0x00, 0x07, 0x00, 0x1E, 0x00,
        0x01, 0x0E, 0x00, 0x02, 0xF4, 0x01, 0x32, 0x00,
        0x7A, 0x0D, 0x00, 0x00, 0x40, 0xE2, 0x01, 0x00,
        0x05, 0x00, 0x64, 0x00, 0x38, 0xFF, 0x00, 0x40,
        0x0A, 0x00, 0x71, 0xFD, 0xE2, 0x01,
    };
    const imu_sample_t s =
    {
        .us = 123456500, .acc = { 100, -200, 16384 },
        .gyro = { 10, -655, 482 }, .temp = 3450,
    };
    size_t used;
    size_t len = imu_frame_samples(s_buf, sizeof(s_buf), IMU_FRAME_MAX, 7,
                                   &SCALE, &s, 1, &used);

    TEST_ASSERT_EQUAL_size_t(1, used);
    TEST_ASSERT_EQUAL_size_t(sizeof(WANT), len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(WANT, s_buf, sizeof(WANT));
}

static void test_frame_many_samples_and_their_times(void)
{
    imu_sample_t s[4];
    size_t used;

    fill(s, 4, IMU_ST_MOVING);

    size_t len = imu_frame_samples(s_buf, sizeof(s_buf), 4096, 65535, &SCALE,
                                   s, 4, &used);

    TEST_ASSERT_EQUAL_size_t(4, used);
    TEST_ASSERT_EQUAL_size_t(8 + 16 + 4 * 14, len);
    TEST_ASSERT_EQUAL_UINT16(65535, u16(s_buf + 4));
    TEST_ASSERT_EQUAL_UINT16(len - 8, u16(s_buf + 6));
    TEST_ASSERT_EQUAL_UINT8(4, s_buf[8]);
    TEST_ASSERT_EQUAL_UINT8(14, s_buf[9]);
    TEST_ASSERT_EQUAL_HEX8(IMU_ST_MOVING, s_buf[10]);
    TEST_ASSERT_EQUAL_UINT32(1234, u32(s_buf + 20));

    for (int i = 0; i < 4; i++)
    {
        /* 1234.5 ms, 1254.5 ms, ... as tenths behind 1234 */
        TEST_ASSERT_EQUAL_UINT16(5 + 200 * i, u16(s_buf + 24 + 14 * i));
        TEST_ASSERT_EQUAL_UINT16(100 + i, u16(s_buf + 26 + 14 * i));
    }
}

static void test_frame_with_the_cars_values(void)
{
    imu_sample_t s[2];
    size_t used;

    fill(s, 2, IMU_ST_YAW | IMU_ST_CAR);
    TEST_ASSERT_EQUAL_size_t(8 + 16 + 2 * 24, build(s, 2, 4096, &used));
    TEST_ASSERT_EQUAL_UINT8(24, s_buf[9]);
    TEST_ASSERT_EQUAL_HEX8(IMU_ST_YAW | IMU_ST_CAR, s_buf[10]);
    TEST_ASSERT_EQUAL_UINT16(740, u16(s_buf + 24 + 14));
    TEST_ASSERT_EQUAL_UINT16((uint16_t)-60, u16(s_buf + 24 + 22));
    TEST_ASSERT_EQUAL_UINT16(741, u16(s_buf + 48 + 14));
}

static void test_frame_fits_the_link(void)
{
    imu_sample_t s[40];
    size_t used;

    fill(s, 40, IMU_ST_YAW | IMU_ST_CAR);

    /* a phone's MTU of 185: a notification of 182 bytes */
    TEST_ASSERT_EQUAL_size_t(8 + 16 + 6 * 24, build(s, 40, 182, &used));
    TEST_ASSERT_EQUAL_size_t(6, used);

    /* the smallest MTU there is: one sample, in three notifications */
    TEST_ASSERT_EQUAL_size_t(48, build(s, 40, 20, &used));
    TEST_ASSERT_EQUAL_size_t(1, used);

    /* no link carries more than a payload of 480 */
    TEST_ASSERT_TRUE(build(s, 40, 65535, &used) <= IMU_FRAME_MAX);
    TEST_ASSERT_EQUAL_size_t(19, used);
    fill(s, 40, 0);
    TEST_ASSERT_TRUE(build(s, 40, 65535, &used) <= IMU_FRAME_MAX);
    TEST_ASSERT_EQUAL_size_t(33, used);
}

static void test_frame_one_kind_of_sample(void)
{
    /* level is found between two samples: the frame ends before it */
    imu_sample_t s[5];
    size_t used;

    fill(s, 5, 0);
    s[3].status = s[4].status = IMU_ST_YAW;
    (void)build(s, 5, 4096, &used);
    TEST_ASSERT_EQUAL_size_t(3, used);
    (void)build(&s[3], 2, 4096, &used);
    TEST_ASSERT_EQUAL_size_t(2, used);
    TEST_ASSERT_EQUAL_UINT8(24, s_buf[9]);

    /* a hole of 7 s: 16 bits of tenths do not reach that far */
    fill(s, 5, 0);
    s[2].us += 7000000;
    (void)build(s, 3, 4096, &used);
    TEST_ASSERT_EQUAL_size_t(2, used);
}

static void test_frame_refuses_nothing_and_no_room(void)
{
    imu_sample_t s;
    size_t used = 9;

    fill(&s, 1, 0);
    TEST_ASSERT_EQUAL_size_t(0, build(&s, 0, 100, &used));
    TEST_ASSERT_EQUAL_size_t(0, used);
    TEST_ASSERT_EQUAL_size_t(0, imu_frame_samples(s_buf, IMU_FRAME_MAX - 1,
                                                  100, 0, &SCALE, &s, 1,
                                                  &used));
}

static void test_cars_values_on_the_wire(void)
{
    imu_sample_t s = { 0 };
    imu_car_t c = { .yaw = -7.456f, .accel = 0.3124f, .corner = -0.1806f,
                    .pitch = 2.104f, .roll = -0.6f };

    imu_sample_set_car(&s, &c);
    TEST_ASSERT_EQUAL_INT16(-746, s.car[0]);
    TEST_ASSERT_EQUAL_INT16(312, s.car[1]);
    TEST_ASSERT_EQUAL_INT16(-181, s.car[2]);
    TEST_ASSERT_EQUAL_INT16(210, s.car[3]);
    TEST_ASSERT_EQUAL_INT16(-60, s.car[4]);

    c.yaw = 900.0f; /* clipped, not wrapped around */
    c.accel = -90.0f;
    c.corner = NAN;
    imu_sample_set_car(&s, &c);
    TEST_ASSERT_EQUAL_INT16(32767, s.car[0]);
    TEST_ASSERT_EQUAL_INT16(-32767, s.car[1]);
    TEST_ASSERT_EQUAL_INT16(-32767, s.car[2]);
}

void run_frame_tests(void)
{
    RUN_TEST(test_frame_the_documented_example);
    RUN_TEST(test_frame_many_samples_and_their_times);
    RUN_TEST(test_frame_with_the_cars_values);
    RUN_TEST(test_frame_fits_the_link);
    RUN_TEST(test_frame_one_kind_of_sample);
    RUN_TEST(test_frame_refuses_nothing_and_no_room);
    RUN_TEST(test_cars_values_on_the_wire);
}
