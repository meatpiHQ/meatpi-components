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
 * @file led_manager_bright_core.h
 * @brief The global LED brightness (2026-12-16), the pure part: the setting's
 *        range and the scaling of one colour channel. The AW2023 output stage
 *        calls it for every layer (idle, status, notice, alert, critical).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#define LM_BRIGHT_MIN     1   /* percent */
#define LM_BRIGHT_MAX     100
#define LM_BRIGHT_DEFAULT 100

/** One channel at @p pct percent: (c * pct + 50) / 100, but a channel that is
 *  lit (c > 0) never rounds down to 0 (at least 1). @p pct outside 1..100 is
 *  cut to it. 0 stays 0. */
uint8_t lm_bright_scale(uint8_t c, int pct);

/** The on_validate backstop of the `brightness` setting (the schema refuses
 *  out-of-range values first): ESP_OK when the key is absent (the manager
 *  fills the default) or an integer 1..100; else ESP_ERR_INVALID_ARG with
 *  "brightness must be 1..100 (percent)" in @p err. */
esp_err_t lm_bright_check(const cJSON *settings, char *err, size_t err_len);
