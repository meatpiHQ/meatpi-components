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
 * @file led_manager_http.h
 * @brief The two handlers of led_manager_http_status.c, registered by
 *        led_manager_http.c (2026-12-15).
 */
#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

/** GET /api/led: the winner, the status table's row, the parse errors. */
esp_err_t lm_http_get(httpd_req_t *req);

/** POST /api/led/try: a colour at the ALERT layer for a few seconds. */
esp_err_t lm_http_try(httpd_req_t *req);
