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
 * @file tm6605.h
 * @brief Titan Micro TM6605 haptic driver for an LRA motor (I2C).
 *
 * The chip is WRITE-ONLY: it has two registers and answers no read, so
 * nothing here can be read back and the address ACK is the only sign
 * that it is there. It finds the motor's resonance by itself (140 to
 * 220 Hz) and plays fixed waveforms:
 *
 *   0x04  the effect's number (tm6605_effects.h); 123 puts the chip to
 *         sleep
 *   0x0C  1: play, 0: stop
 *
 * An effect that arrives while another one plays is ignored by the chip
 * (datasheet V1.1), so the caller keeps its own clock of what plays.
 * A sleeping chip wakes at any command, and may drop that command: the
 * driver sends a stop first and waits.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TM6605_REG_EFFECT   0x04
#define TM6605_REG_CONTROL  0x0C

typedef struct
{
    int      sda_gpio;
    int      scl_gpio;
    uint32_t scl_hz;
    uint8_t  address;   /* 7 bit: 0x2D */
} tm6605_config_t;

/**
 * Create the bus and look for the chip. ESP_OK with the chip absent too
 * (tm6605_present() says so): the command line stays up to find out why.
 * An error only when the bus itself cannot be made.
 */
esp_err_t tm6605_init(const tm6605_config_t *config);

/** True while the chip acknowledged its last transfer. */
bool tm6605_present(void);

/** Ask for the address ACK now (three tries); updates tm6605_present(). */
esp_err_t tm6605_probe(void);

/** Select an effect and play it. A sleeping chip is woken first. */
esp_err_t tm6605_play(uint8_t effect);

/** Stop what plays. */
esp_err_t tm6605_stop(void);

/** Put the chip to sleep (9.5 uA); the next play wakes it. */
esp_err_t tm6605_sleep(void);

/** Wake a sleeping chip (a stop, then 2 ms). */
esp_err_t tm6605_wake(void);

bool tm6605_asleep(void);

/** One register write as given: for bring-up and diagnostics. */
esp_err_t tm6605_write(uint8_t reg, uint8_t value);

/** The 7 bit addresses that acknowledge on the bus (0x08 to 0x77). */
esp_err_t tm6605_scan(uint8_t *found, size_t max, size_t *count);

/** Transfers that failed since the start (each write is tried twice). */
uint32_t tm6605_i2c_errors(void);

#ifdef __cplusplus
}
#endif
