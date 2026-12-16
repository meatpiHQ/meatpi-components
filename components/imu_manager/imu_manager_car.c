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
 * @file imu_manager_car.c
 * @brief PURE arithmetic between the sensor's axes and the car's
 *        (imu_manager_car.h has the meaning of every value and sign).
 */
#include "imu_manager_car.h"

#include <math.h>
#include <string.h>

#define DEG_TO_RAD 0.01745329252f
#define RAD_TO_DEG 57.2957795131f
#define G_TO_MS2   9.80665f

/* how fast the estimate of "up" follows the accelerometer, per second. The
 * gyro carries it, and its zero is fresh from the last stop, so while the
 * car drives the accelerometer only has to outweigh a few hundredths of a
 * degree a second: the slower, the less a long gentle push is mistaken for
 * a slope */
#define ATT_GAIN_STANDING 1.0f
#define ATT_GAIN_DRIVING  0.05f
#define ATT_GAIN_PUSHED   0.01f /* braking, cornering, pulling away          */
#define ATT_PUSHED_G      0.08f
#define ATT_STANDING_G    0.05f /* a car that sets off leaves the standing
                                   gain with its first sample, not with the
                                   end of the block                          */

#define ZERO_GAIN     0.05f     /* a block: follows within about 5 s of rest */
#define ZERO_DRIFT_DS 3.0f      /* ... never further from what was measured  */

/* ---- vectors ----------------------------------------------------------------- */

static float dot(imu_vec_t a, imu_vec_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static imu_vec_t cross(imu_vec_t a, imu_vec_t b)
{
    return (imu_vec_t){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                        a.x * b.y - a.y * b.x };
}

/** a + b * k */
static imu_vec_t add(imu_vec_t a, imu_vec_t b, float k)
{
    return (imu_vec_t){ a.x + b.x * k, a.y + b.y * k, a.z + b.z * k };
}

static float length(imu_vec_t a)
{
    return sqrtf(dot(a, a));
}

static imu_vec_t scaled(imu_vec_t a, float k)
{
    return (imu_vec_t){ a.x * k, a.y * k, a.z * k };
}

/** Length 1; a vector without a length stays as it is. */
static imu_vec_t unit(imu_vec_t a)
{
    float n = length(a);

    return (n > 1e-6f) ? scaled(a, 1.0f / n) : a;
}

/** The part of @p a that is square to the unit vector @p up. */
static imu_vec_t level_part(imu_vec_t a, imu_vec_t up)
{
    return add(a, up, -dot(a, up));
}

/** A direction that stands still in the world, seen from a sensor that
 *  turned by @p gyro (degrees a second) for @p dt. */
static imu_vec_t turned(imu_vec_t v, imu_vec_t gyro, float dt)
{
    float n = length(v);
    imu_vec_t t = add(v, cross(v, gyro), DEG_TO_RAD * dt);

    return scaled(unit(t), n);
}

/* ---- blocks ------------------------------------------------------------------- */

void imu_block_reset(imu_block_acc_t *b)
{
    memset(b, 0, sizeof(*b));
}

/** One more value; @p m2 (may be NULL) sums up the squares of the distance
 *  from the mean. Welford: no difference of large sums. */
static void mean_add(imu_mean_t *m, const float v[6], float *m2)
{
    m->n++;

    for (int i = 0; i < 6; i++)
    {
        float d = v[i] - m->mean[i];

        m->mean[i] += d / (float)m->n;

        if (m2 != NULL)
        {
            m2[i] += d * (v[i] - m->mean[i]);
        }
    }
}

/** The slot is full: its mean counts. One that the end of the block cut
 *  off does not, a few samples are as noisy as one. */
static void slot_close(imu_block_acc_t *b, int64_t us)
{
    if (b->slot.n > 0 && us - b->slot_us >= IMU_SLOT_US)
    {
        mean_add(&b->slots, b->slot.mean, b->m2);
        memset(&b->slot, 0, sizeof(b->slot));
    }
}

imu_block_result_t imu_block_feed(imu_block_acc_t *b, imu_vec_t acc,
                                  imu_vec_t gyro, int64_t us,
                                  imu_block_t *out)
{
    const float v[6] = { acc.x, acc.y, acc.z, gyro.x, gyro.y, gyro.z };
    imu_block_result_t res = IMU_BLOCK_OPEN;

    if (b->open &&
        (us - b->last_us > IMU_BLOCK_GAP_US || us < b->last_us))
    {
        imu_block_reset(b);
        res = IMU_BLOCK_GAP;
    }

    slot_close(b, us);

    if (b->open && us - b->start_us >= IMU_BLOCK_US && b->slots.n >= 2)
    {
        float dev[2] = { 0.0f, 0.0f };

        for (int i = 0; i < 6; i++)
        {
            float s = sqrtf(b->m2[i] / (float)b->slots.n);

            if (s > dev[i / 3])
            {
                dev[i / 3] = s;
            }
        }

        const float *mean = b->all.mean;

        out->acc = (imu_vec_t){ mean[0], mean[1], mean[2] };
        out->gyro = (imu_vec_t){ mean[3], mean[4], mean[5] };
        out->acc_dev = dev[0];
        out->gyro_dev = dev[1];
        out->dt = (float)(us - b->start_us) * 1e-6f;
        out->steady = dev[0] <= IMU_STILL_ACC_G && dev[1] <= IMU_STILL_GYRO_DS;
        imu_block_reset(b);
        res = IMU_BLOCK_FULL;
    }

    if (!b->open)
    {
        b->open = true;
        b->start_us = us;
    }

    if (b->slot.n == 0)
    {
        b->slot_us = us;
    }

    b->last_us = us;
    mean_add(&b->all, v, NULL);
    mean_add(&b->slot, v, NULL);
    return res;
}

/* ---- the record ----------------------------------------------------------------- */

static bool is_unit(imu_vec_t v)
{
    float n = length(v); /* NAN fails both comparisons */

    return n > 0.99f && n < 1.01f;
}

bool imu_level_rec_valid(const imu_level_rec_t *r)
{
    if (r->version != IMU_LEVEL_REC_VERSION || r->has_forward > 1 ||
        !is_unit(r->up) || !(length(r->zero) < 2.0f * IMU_ZERO_LIMIT_DS))
    {
        return false;
    }

    return r->has_forward == 0 ||
           (is_unit(r->forward) && fabsf(dot(r->forward, r->up)) < 0.02f);
}

/* ---- step 1: level ----------------------------------------------------------------- */

void imu_measure_start(imu_measure_t *m)
{
    memset(m, 0, sizeof(*m));
    m->state = IMU_MEASURE_RUNNING;
}

imu_measure_state_t imu_measure_feed(imu_measure_t *m, const imu_block_t *b)
{
    if (m->state != IMU_MEASURE_RUNNING)
    {
        return m->state;
    }

    float g = length(b->acc);
    bool ok = b->steady && length(b->gyro) < IMU_ZERO_LIMIT_DS &&
              g > 0.8f && g < 1.2f;

    /* steady by itself, but not where the last one was: it creeps */
    if (ok && m->blocks > 0)
    {
        imu_vec_t mean = scaled(m->acc_sum, 1.0f / (float)m->blocks);

        ok = length(add(b->acc, mean, -1.0f)) < IMU_MEASURE_SHIFT_G;
    }

    m->moving = !ok;
    m->waited_s += b->dt;

    if (!ok)
    {
        m->blocks = 0;
        m->acc_sum = (imu_vec_t){ 0 };
        m->gyro_sum = (imu_vec_t){ 0 };
        m->state = (m->waited_s >= IMU_MEASURE_LIMIT_S) ? IMU_MEASURE_FAILED
                                                        : IMU_MEASURE_RUNNING;
        return m->state;
    }

    m->acc_sum = add(m->acc_sum, b->acc, 1.0f);
    m->gyro_sum = add(m->gyro_sum, b->gyro, 1.0f);
    m->blocks++;

    if (m->blocks >= IMU_MEASURE_BLOCKS)
    {
        m->up = unit(m->acc_sum);
        m->zero = scaled(m->gyro_sum, 1.0f / (float)m->blocks);
        m->state = IMU_MEASURE_DONE;
    }

    return m->state;
}

uint8_t imu_measure_progress(const imu_measure_t *m)
{
    return (uint8_t)((100u * m->blocks) / IMU_MEASURE_BLOCKS);
}

/* ---- step 2: forward ------------------------------------------------------------------ */

static void learn_wait(imu_learn_t *l)
{
    l->state = IMU_LEARN_WAIT;
}

void imu_learn_begin(imu_learn_t *l, imu_vec_t up)
{
    memset(l, 0, sizeof(*l));
    l->up = up;
    learn_wait(l);
}

void imu_learn_gap(imu_learn_t *l)
{
    if (l->state != IMU_LEARN_OFF && l->state != IMU_LEARN_DONE)
    {
        learn_wait(l); /* a good start that was kept stays */
    }
}

/** Nothing rocks and nothing turns. */
static bool quiet(const imu_block_t *b, imu_vec_t zero)
{
    return b->steady && length(add(b->gyro, zero, -1.0f)) < 1.0f;
}

/** ... and the accelerometer reads what it read while the car stood. */
static bool as_before(const imu_learn_t *l, const imu_block_t *b,
                      imu_vec_t zero)
{
    return quiet(b, zero) &&
           length(add(b->acc, l->base, -1.0f)) < IMU_STILL_PUSH_G;
}

/** A straight push: the first is kept, a second one that agrees settles the
 *  line from bumper to bumper, one that does not takes its place. */
static void learn_take(imu_learn_t *l)
{
    imu_vec_t dir = unit(level_part(l->speed, l->up));
    float d = dot(dir, l->line);

    if (l->starts > 0 && fabsf(d) >= cosf(IMU_LEARN_AGREE_DEG * DEG_TO_RAD))
    {
        l->line = unit(level_part(add(l->line, dir, (d < 0.0f) ? -1.0f : 1.0f),
                                  l->up));
        l->starts = IMU_LEARN_STARTS;
    }
    else
    {
        l->line = dir;
        l->starts = 1;
    }

    learn_wait(l);
}

/** The push of a bend points to its inside: summed up as if every bend went
 *  to the left, what comes out is the car's left. */
static void learn_bend(imu_learn_t *l, const imu_block_t *b, imu_vec_t zero)
{
    float turn = dot(add(b->gyro, zero, -1.0f), l->up);
    imu_vec_t push = level_part(b->acc, l->up);

    if (fabsf(turn) >= IMU_LEARN_TURN_DS && length(push) >= IMU_LEARN_TURN_G)
    {
        l->bend = add(l->bend, push, turn * b->dt);
    }
}

bool imu_learn_bend_seen(const imu_learn_t *l)
{
    return length(l->bend) >= IMU_LEARN_BEND;
}

/** The line and the bends together: forward is square to the car's left. */
static bool learn_finish(imu_learn_t *l)
{
    float d = dot(cross(l->bend, l->up), l->line);

    if (l->starts < IMU_LEARN_STARTS || fabsf(d) < IMU_LEARN_BEND ||
        fabsf(d) < IMU_LEARN_BEND_SQUARE * length(l->bend))
    {
        return false;
    }

    l->forward = scaled(l->line, (d < 0.0f) ? -1.0f : 1.0f);
    l->state = IMU_LEARN_DONE;
    return true;
}

static void learn_start(imu_learn_t *l)
{
    l->state = IMU_LEARN_START;
    l->grav = l->base;
    l->speed = (imu_vec_t){ 0 };
    l->path = 0.0f;
    l->heading = 0.0f;
    l->t = 0.0f;
}

/** The car sets off (or brakes): sum up the speed it gains. Gravity is taken off as it
 *  was while the car stood, turned along with the car since: a ramp that
 *  begins right behind the stop is not taken for acceleration. */
static void learn_sum(imu_learn_t *l, const imu_block_t *b, imu_vec_t zero)
{
    imu_vec_t w = add(b->gyro, zero, -1.0f);

    l->grav = turned(l->grav, w, b->dt);

    imu_vec_t push = level_part(add(b->acc, l->grav, -1.0f), l->up);

    l->speed = add(l->speed, push, G_TO_MS2 * b->dt);
    l->path += length(push) * G_TO_MS2 * b->dt;
    l->heading += dot(w, l->up) * b->dt;
    l->t += b->dt;

    float v = length(l->speed);

    if (fabsf(l->heading) > IMU_LEARN_HEADING_DEG || l->t > IMU_LEARN_LIMIT_S)
    {
        learn_wait(l); /* a bend, or too slow to tell from a slope */
    }
    else if (v >= IMU_LEARN_SPEED_MS && v >= IMU_LEARN_STRAIGHT * l->path)
    {
        learn_take(l);
    }
}

bool imu_learn_feed(imu_learn_t *l, const imu_block_t *b, imu_vec_t zero,
                    bool standing)
{
    if (l->state == IMU_LEARN_OFF || l->state == IMU_LEARN_DONE)
    {
        return false;
    }

    learn_bend(l, b, zero);

    switch (l->state)
    {
        case IMU_LEARN_WAIT:
            if (standing)
            {
                l->base = b->acc;
                l->state = IMU_LEARN_STANDING;
            }

            break;

        case IMU_LEARN_STANDING:
            if (as_before(l, b, zero))
            {
                l->base = add(l->base, add(b->acc, l->base, -1.0f), 0.1f);
                break;
            }

            learn_start(l);
            learn_sum(l, b, zero);
            break;

        case IMU_LEARN_START:
            if (as_before(l, b, zero))
            {
                learn_wait(l); /* stands as it stood: a door, a shove */
                break;
            }

            learn_sum(l, b, zero);
            break;

        default:
            break;
    }

    return learn_finish(l);
}

/* ---- what a driver reads ------------------------------------------------------------------ */

void imu_att_reset(imu_att_t *a, imu_vec_t zero)
{
    memset(a, 0, sizeof(*a));
    a->zero = zero;
    a->zero_rec = zero;
}

/** How hard the car is pushed sideways or lengthways, g. Only the part that
 *  is square to gravity: a chip whose reading at rest is 1.03 g long (its
 *  zero offset) is not pushed. */
static float push_of(const imu_att_t *a, imu_vec_t acc)
{
    return length(level_part(acc, a->grav));
}

void imu_att_feed(imu_att_t *a, imu_vec_t acc, imu_vec_t gyro, float dt)
{
    float g = length(acc);

    if (!a->primed)
    {
        return; /* the first block says where up is */
    }

    a->grav = turned(a->grav, add(gyro, a->zero, -1.0f), dt);

    if (g < 0.5f)
    {
        return; /* nothing to lean on: the gyro carries it */
    }

    float push = push_of(a, acc);
    float gain = (push > ATT_PUSHED_G) ? ATT_GAIN_PUSHED
                 : (imu_att_standing(a) && push < ATT_STANDING_G)
                     ? ATT_GAIN_STANDING
                     : ATT_GAIN_DRIVING;
    float k = gain * dt;

    if (k > 1.0f)
    {
        k = 1.0f;
    }

    imu_vec_t want = scaled(acc, 1.0f / g);

    a->grav = unit(add(a->grav, add(want, a->grav, -1.0f), k));
}

bool imu_att_standing(const imu_att_t *a)
{
    return a->steady >= IMU_STAND_BLOCKS;
}

/** How many blocks in a row, this one among them, read the same. */
static uint8_t hold_count(imu_att_t *a, const imu_block_t *b)
{
    if (a->held == 0 ||
        length(add(b->acc, a->hold, -1.0f)) >= IMU_HOLD_SHIFT_G)
    {
        a->held = 0;
        a->hold = b->acc;
    }

    if (a->held < UINT8_MAX)
    {
        a->held++;
    }

    return a->held;
}

void imu_att_block(imu_att_t *a, const imu_block_t *b)
{
    if (!a->primed && length(b->acc) > 0.5f)
    {
        /* a quarter of a second, not one sample: a running engine tilts a
         * single one by degrees, and it took 4 s of rest to put that right */
        a->grav = unit(b->acc);
        a->primed = true;
    }

    if (!a->primed || !quiet(b, a->zero))
    {
        a->steady = 0;
        a->held = 0;
        return;
    }

    /* quiet is not enough: a car that speeds up evenly on a smooth road (an
     * electric one) is quiet too, but something pushes it */
    uint8_t held = hold_count(a, b);
    float push = push_of(a, b->acc);

    if (push >= IMU_STILL_PUSH_G)
    {
        a->steady = 0;

        if (held >= IMU_HOLD_LONG ||
            (held >= IMU_HOLD_BLOCKS && push < IMU_HOLD_PUSH_G))
        {
            a->grav = unit(b->acc); /* the estimate was off, not the car */
            a->steady = IMU_STAND_BLOCKS;
        }

        return;
    }

    if (!imu_att_standing(a))
    {
        a->steady++;
        return;
    }

    /* the car stands: what the gyro reads now is its zero, which moves with
     * the chip's temperature */
    imu_vec_t next = add(a->zero, add(b->gyro, a->zero, -1.0f), ZERO_GAIN);

    if (length(add(next, a->zero_rec, -1.0f)) < ZERO_DRIFT_DS)
    {
        a->zero = next;
    }
}

float imu_att_shake(const imu_att_t *a, imu_vec_t acc)
{
    return a->primed ? length(add(acc, a->grav, -1.0f)) : 0.0f;
}

void imu_car_values(const imu_att_t *a, const imu_level_rec_t *r,
                    imu_vec_t acc, imu_vec_t gyro, imu_car_t *out)
{
    memset(out, 0, sizeof(*out));
    out->yaw = dot(add(gyro, a->zero, -1.0f), r->up);

    if (r->has_forward == 0 || !a->primed)
    {
        return;
    }

    imu_vec_t left = cross(r->up, r->forward);
    imu_vec_t push = add(acc, a->grav, -1.0f);
    float nose = dot(a->grav, r->forward);

    nose = (nose > 1.0f) ? 1.0f : (nose < -1.0f) ? -1.0f : nose;
    out->accel = dot(push, r->forward);
    out->corner = dot(push, left);
    out->pitch = asinf(nose) * RAD_TO_DEG;
    out->roll = atan2f(dot(a->grav, left), dot(a->grav, r->up)) * RAD_TO_DEG;
}

/* ---- how hard the last bump was -------------------------------------------------------------- */

void imu_peak_feed(imu_peak_t *p, float shake, int64_t us)
{
    if (us - p->half_us >= IMU_PEAK_HALF_US)
    {
        /* two halves back nothing is left of the older one */
        p->before = (us - p->half_us >= 2 * IMU_PEAK_HALF_US) ? 0.0f : p->now;
        p->now = 0.0f;
        p->half_us = us;
    }

    if (shake > p->now)
    {
        p->now = shake;
    }
}

float imu_peak_get(const imu_peak_t *p)
{
    return (p->now > p->before) ? p->now : p->before;
}
