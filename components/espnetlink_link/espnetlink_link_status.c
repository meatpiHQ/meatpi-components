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
 * @file espnetlink_link_status.c
 * @brief The "link" status, "ESPNetLink dongle connected" (2026-12-15;
 *        event_manager_register_status): the engine's uplink is the
 *        dongle's AP or the USB link to it (the `on_link` of GET
 *        /api/espnetlink). The engine task calls espnl_status_uplink() at
 *        every uplink change, which keeps the flag and announces the edge;
 *        publishing never blocks.
 */
#include "event_manager.h"

#include "espnetlink_link.h"
#include "espnetlink_link_private.h"

static volatile uint8_t s_on_link;

static bool read_status(void)
{
    return __atomic_load_n(&s_on_link, __ATOMIC_ACQUIRE) != 0;
}

void espnl_status_register(void)
{
    (void)event_manager_register_status("link", "ESPNetLink dongle connected",
                                        read_status);
}

espnetlink_uplink_t espnl_status_uplink(espnetlink_uplink_t uplink)
{
    bool on = uplink == ESPNETLINK_UPLINK_ESPNETLINK_AP ||
              uplink == ESPNETLINK_UPLINK_ESPNETLINK_USB;

    __atomic_store_n(&s_on_link, on ? 1 : 0, __ATOMIC_RELEASE);
    event_manager_status_changed("link");   /* a hint; 2026-12-15 */
    return uplink;
}
