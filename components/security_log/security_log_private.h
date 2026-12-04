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
 * @file security_log_private.h
 * @brief What the component's files share and nobody else sees.
 */
#ifndef SECURITY_LOG_PRIVATE_H
#define SECURITY_LOG_PRIVATE_H

#include <stdint.h>

#include "esp_err.h"

/** The `security_log` settings component: {cli}, v1. */
esp_err_t sl_settings_register(void);

/** "YYYY-MM-DDTHH:MM:SSZ" of @p epoch, "" for 0 (the clock was not set). */
void sl_iso(uint32_t epoch, char out[24]);

#endif /* SECURITY_LOG_PRIVATE_H */
