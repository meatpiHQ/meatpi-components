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
 * @file shaker_exec.h
 * @brief Runs one command line and writes its reply: data lines of
 *        `key=value` words, then `OK`, or one line `ERR <word> <text>`.
 */
#pragma once

#include "shaker_prog.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHAKER_FW_VERSION "1.0.0"

/**
 * @p read_err is what the console said about the line (SHAKER_OK, or
 * SHAKER_ERR_TOO_LONG for one it had to drop).
 */
void shaker_exec_line(const char *line, shaker_err_t read_err);

#ifdef __cplusplus
}
#endif
