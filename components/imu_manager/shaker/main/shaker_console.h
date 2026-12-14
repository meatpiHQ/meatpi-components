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
 * @file shaker_console.h
 * @brief The command line's transport: lines in and lines out on the
 *        board's USB Serial/JTAG port.
 *
 * Request and reply only: the firmware never writes a line nobody asked
 * for, apart from the log (lines that start with a level letter and a
 * time in brackets, which a client skips).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "shaker_prog.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t shaker_console_init(void);

/**
 * Wait for one line and copy it without its end. SHAKER_ERR_TOO_LONG for
 * a line that does not fit: it is dropped up to its end.
 */
shaker_err_t shaker_console_read_line(char *line, size_t size);

/** Echo and a prompt for a person at a terminal; off at the start. */
void shaker_console_set_echo(bool on);
bool shaker_console_echo(void);

/**
 * One line of a reply; the line end is added. Waits up to two seconds for
 * the host to take it; a line is sent whole or not at all.
 */
void shaker_out(const char *format, ...) __attribute__((format(printf, 1, 2)));

/** Lines the host did not take since the start (replies and log lines). */
uint32_t shaker_console_dropped(void);

#ifdef __cplusplus
}
#endif
