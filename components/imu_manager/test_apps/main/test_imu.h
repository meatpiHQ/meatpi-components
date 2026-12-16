/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/**
 * @file test_imu.h
 * @brief What the steps of the test app share (test_imu_main.c has them).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/** A check that does not hold prints its line and fails the step. */
void check(bool ok, const char *what);
uint32_t ms_since(int64_t t0_us);

/** i2c_bus_start() with its verdict checked; returns how long it took. */
uint32_t bus_start(esp_err_t want, uint8_t want_held, const char *line);

/** imu_manager_start() must come back, in time, with the wanted verdict. */
void imu_start(bool want_ok);

/** The GPIO register drives the pad (open drain), and both back again. */
void pad_force(int pin, int level);
void pads_to_i2c(void);

/** Step 4: live data on (test_imu_live.c). */
void step_live(void);
