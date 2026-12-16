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
 * @file imu_manager_car.h
 * @brief PURE arithmetic between the sensor's axes and the car's: how the
 *        car stands (level), where its front is (forward), and from both
 *        what a driver reads: yaw rate, braking and acceleration,
 *        cornering, pitch, roll. No I2C, no RTOS, time comes in with the
 *        samples; host-testable.
 *
 * WiCAN hangs in the OBD port at whatever angle the car gives it, so the
 * sensor's X, Y and Z say nothing about the car until two directions are
 * known in the sensor's own axes:
 *
 *  - UP, measured while the car stands still on level ground: an
 *    accelerometer at rest reads 1 g along the direction that points up.
 *    The same three seconds give the gyro's zero, what it reads while
 *    nothing turns.
 *  - FORWARD, learned from driving. A car that speeds up or brakes while
 *    it goes straight is pushed along its own length: two such pushes
 *    that agree are the line from bumper to bumper. Which end of it is the
 *    front they cannot say (on a smooth road the brake feels like a start
 *    the other way round), but a bend can: the push of a bend points to
 *    its inside, left in a left turn.
 *
 * Signs, the same everywhere: yaw rate and cornering are positive to the
 * left, acceleration is positive when the car speeds up, pitch is positive
 * with the nose up, roll is positive when the car leans to the right.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    float x;
    float y;
    float z;
} imu_vec_t;

/* ---- a quarter of a second, summed up -------------------------------------- */

#define IMU_BLOCK_US     250000
#define IMU_SLOT_US      38000   /* 40 ms with a sample that came early     */
#define IMU_BLOCK_GAP_US 1000000 /* samples further apart: nothing in
                                    common with what came before          */

/* A car that stands: nothing vibrates more than this (the largest standard
 * deviation of an axis within a block). A running engine shakes the dash
 * by a few hundredths of a g behind the chip's filter; a rolling car also
 * rocks, which the gyro shows best. Reasoned, not measured in a car yet.
 *
 * What is compared are the means of 40 ms, not the samples. The chip's own
 * noise grows with the rate, because its filter opens with it: lying on a
 * desk the bench unit's Z gyro spread by 0.15 degrees a second at 25
 * samples a second, 0.28 at 50 and 0.78 at 200 (0.06 on the other axes),
 * and at 200 the unit was never at rest (2026-12-16). In means of 40 ms it
 * is 0.14 there, and what a body on its springs does (1 to 15 Hz) stays. */
#define IMU_STILL_ACC_G   0.04f
#define IMU_STILL_GYRO_DS 0.6f
#define IMU_STILL_PUSH_G  0.03f /* ... and nothing pushes it              */
#define IMU_STAND_BLOCKS  4     /* blocks like that in a row: it stands   */

/* What pushes is judged by the estimate of "up", which after a few bends may
 * be off by more than that limit (the chip's axes are up to 2 % off square)
 * and would then never be put right. So a reading that does not move for
 * longer is believed as well: 4 s when the push could still be such an
 * error, 10 s whatever it is (no car speeds up that evenly for that long).
 * The price: a car that speeds up by a few hundredths of a g on a road
 * without a tremor reads 0 after 4 s. The other way round every stop after
 * a U-turn would read a push that is not there. */
#define IMU_HOLD_SHIFT_G  0.02f
#define IMU_HOLD_PUSH_G   0.08f
#define IMU_HOLD_BLOCKS   16
#define IMU_HOLD_LONG     40

typedef struct
{
    imu_vec_t acc;      /* mean, g                                       */
    imu_vec_t gyro;     /* mean, degrees a second                        */
    float     acc_dev;  /* the largest standard deviation of an axis     */
    float     gyro_dev;
    float     dt;       /* how long the block was, s                     */
    bool      steady;   /* both deviations within the limits above       */
} imu_block_t;

typedef struct
{
    uint32_t n;
    float    mean[6];
} imu_mean_t;

typedef struct
{
    bool       open;
    int64_t    start_us;
    int64_t    last_us;
    int64_t    slot_us;   /* where the slot that is being filled began     */
    imu_mean_t all;       /* every sample of the block                     */
    imu_mean_t slot;      /* those of the slot                             */
    imu_mean_t slots;     /* the finished slots' means ...                 */
    float      m2[6];     /* ... and how far they lie apart                */
} imu_block_acc_t;

typedef enum
{
    IMU_BLOCK_OPEN = 0, /* goes on                                       */
    IMU_BLOCK_FULL,     /* @p out is a finished block                    */
    IMU_BLOCK_GAP,      /* samples are missing: start over               */
} imu_block_result_t;

void imu_block_reset(imu_block_acc_t *b);
imu_block_result_t imu_block_feed(imu_block_acc_t *b, imu_vec_t acc,
                                  imu_vec_t gyro, int64_t us,
                                  imu_block_t *out);

/* ---- what is kept (imu_manager_level.c stores it) ---------------------------- */

#define IMU_LEVEL_REC_VERSION 1

typedef struct
{
    uint8_t   version;
    uint8_t   has_forward; /* 0 / 1                                      */
    uint8_t   reserved[6];
    int64_t   time;        /* when level was measured, epoch s; 0: the
                              clock was not set                          */
    imu_vec_t up;          /* unit vector in the sensor's axes           */
    imu_vec_t zero;        /* the gyro at rest, degrees a second         */
    imu_vec_t forward;     /* unit vector, square to up                  */
} imu_level_rec_t;

/** A record read back from flash: right version, unit vectors, square. */
bool imu_level_rec_valid(const imu_level_rec_t *r);

/* ---- step 1: level ------------------------------------------------------------- */

#define IMU_MEASURE_BLOCKS  12   /* steady blocks in a row: 3 s            */
#define IMU_MEASURE_LIMIT_S 60.0f
#define IMU_MEASURE_SHIFT_G 0.02f /* blocks that differ more: it creeps    */
#define IMU_ZERO_LIMIT_DS   5.0f /* a gyro that reads more at rest is not
                                    at rest (the chip: 1, and 0.015 a K)  */

typedef enum
{
    IMU_MEASURE_IDLE = 0,
    IMU_MEASURE_RUNNING,
    IMU_MEASURE_DONE,   /* up and zero are valid                         */
    IMU_MEASURE_FAILED, /* never 3 s of rest within the limit            */
} imu_measure_state_t;

typedef struct
{
    imu_measure_state_t state;
    uint8_t   blocks;   /* steady ones in a row                          */
    bool      moving;   /* the last block was not steady                 */
    float     waited_s;
    imu_vec_t acc_sum;
    imu_vec_t gyro_sum;
    imu_vec_t up;
    imu_vec_t zero;
} imu_measure_t;

void imu_measure_start(imu_measure_t *m);
imu_measure_state_t imu_measure_feed(imu_measure_t *m, const imu_block_t *b);

/** 0 to 100 for a progress bar. */
uint8_t imu_measure_progress(const imu_measure_t *m);

/* ---- step 2: forward ------------------------------------------------------------ */

#define IMU_LEARN_SPEED_MS     4.0f  /* 14 km/h gained or lost ...         */
#define IMU_LEARN_LIMIT_S      8.0f  /* ... within this time               */
#define IMU_LEARN_HEADING_DEG  8.0f  /* "straight on"                      */
#define IMU_LEARN_STRAIGHT     0.85f /* speed gained over speed summed up  */
#define IMU_LEARN_AGREE_DEG    15.0f /* two pushes that mean one line      */
#define IMU_LEARN_STARTS       2

/* A bend that counts: a car that reverses out of a parking space turns as
 * fast, but at a speed that hardly pushes it (1.4 m/s: 0.07 g). A corner
 * taken at 25 km/h is worth about 15 (degrees times g). */
#define IMU_LEARN_TURN_DS      5.0f
#define IMU_LEARN_TURN_G       0.1f
#define IMU_LEARN_BEND         10.0f
#define IMU_LEARN_BEND_SQUARE  0.7f  /* its push is square to the line     */

typedef enum
{
    IMU_LEARN_OFF = 0,
    IMU_LEARN_WAIT,     /* for the car to stand                          */
    IMU_LEARN_STANDING,
    IMU_LEARN_START,    /* it sets off or brakes: speed is summed up     */
    IMU_LEARN_DONE,
} imu_learn_state_t;

typedef struct
{
    imu_learn_state_t state;
    imu_vec_t up;
    imu_vec_t base;      /* the reading while it stood                   */
    imu_vec_t grav;      /* ... turned along with the car since          */
    imu_vec_t speed;     /* gained, m/s                                  */
    float     path;      /* the same without its direction               */
    float     heading;   /* turned since, degrees                        */
    float     t;
    uint8_t   starts;    /* pushes that agree, 0 to IMU_LEARN_STARTS     */
    imu_vec_t line;      /* their direction, forwards or backwards       */
    imu_vec_t bend;      /* the pushes of all bends, turned to the left:
                            degrees times g                              */
    imu_vec_t forward;   /* DONE: unit vector, square to up              */
} imu_learn_t;

void imu_learn_begin(imu_learn_t *l, imu_vec_t up);
void imu_learn_gap(imu_learn_t *l); /* samples are missing: stand again   */

/** One block, after imu_att_block() had it: @p zero is the gyro's zero in
 *  use, @p standing is imu_att_standing(). The attitude says whether the
 *  car stands, because only with the gyro's help does an even push read as
 *  a push and not as a slope. True once, when forward was found. */
bool imu_learn_feed(imu_learn_t *l, const imu_block_t *b, imu_vec_t zero,
                    bool standing);

/** Bends enough were driven to tell the front from the back. */
bool imu_learn_bend_seen(const imu_learn_t *l);

/* ---- what a driver reads ---------------------------------------------------------- */

typedef struct
{
    float yaw;    /* degrees a second, left positive                     */
    float accel;  /* g, speeding up positive, braking negative           */
    float corner; /* g, positive in a left turn                          */
    float pitch;  /* degrees, nose up positive                           */
    float roll;   /* degrees, leaning right positive                     */
} imu_car_t;

typedef struct
{
    bool      primed;
    imu_vec_t grav;      /* up as the sensor sees it now, unit vector    */
    imu_vec_t zero;      /* the gyro's zero in use, follows the chip's
                            temperature while the car stands             */
    imu_vec_t zero_rec;  /* as it was measured                           */
    uint8_t   steady;    /* blocks in a row without a push               */
    uint8_t   held;      /* blocks in a row that read what `hold` does   */
    imu_vec_t hold;
} imu_att_t;

void imu_att_reset(imu_att_t *a, imu_vec_t zero);
void imu_att_feed(imu_att_t *a, imu_vec_t acc, imu_vec_t gyro, float dt);
void imu_att_block(imu_att_t *a, const imu_block_t *b);

/** The car stands: for a second nothing rocked, turned or pushed. */
bool imu_att_standing(const imu_att_t *a);

/** The acceleration that is not gravity, as a length in g. */
float imu_att_shake(const imu_att_t *a, imu_vec_t acc);

/** Only `yaw` is set while @p r has no forward. */
void imu_car_values(const imu_att_t *a, const imu_level_rec_t *r,
                    imu_vec_t acc, imu_vec_t gyro, imu_car_t *out);

/* ---- how hard the last bump was ------------------------------------------------------ */

/** The largest shake of the last 250 to 500 ms: the bump detector is asked
 *  every 200 ms, so the bump it reports lies within. */
#define IMU_PEAK_HALF_US 250000

typedef struct
{
    int64_t half_us;
    float   now;
    float   before;
} imu_peak_t;

void imu_peak_feed(imu_peak_t *p, float shake, int64_t us);
float imu_peak_get(const imu_peak_t *p);

#ifdef __cplusplus
}
#endif
