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
 * @file ble_manager_status.c
 * @brief The "ble" status, "Bluetooth client connected" (2026-12-15;
 *        event_manager_register_status). The getter is the GATT link's own
 *        flag (ble_manager_is_connected); the edge is announced from the
 *        two places both GATT back-ends call once the link flag is set,
 *        blm_core_on_connect() and blm_core_on_disconnect(). Called from the
 *        host/BT task: publishing never blocks.
 */
#include "event_manager.h"

#include "ble_manager.h"
#include "ble_manager_private.h"

static volatile uint8_t s_edge;

static bool read_status(void)
{
    return ble_manager_is_connected();
}

void blm_status_register(void)
{
    (void)event_manager_register_status("ble", "Bluetooth client connected",
                                        read_status);
}

void blm_status_changed(void)
{
    if (event_manager_status_edge(&s_edge, ble_manager_is_connected()))
    {
        event_manager_status_changed("ble");
    }
}
