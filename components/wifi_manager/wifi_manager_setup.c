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
 * @file wifi_manager_setup.c
 * @brief The access point of the setup window (wifi_manager_setup_ap()):
 *        what the boot-applied config becomes for it. Pure, host-tested.
 */
#include "wifi_manager_private.h"

void wm_setup_shape(wm_config_t *cfg)
{
    if (cfg == NULL)
    {
        return;
    }

    /* no station: the device joins no network before it is set up */
    cfg->mode = WM_MODE_AP;
    cfg->sta_count = 0;
    /* WPA3 only: the password is the public factory one, and with WPA2
       whoever knows the password and hears a connection start can read it */
    cfg->ap_auth = WM_AP_AUTH_WPA3;
    /* one station: the person at the device */
    cfg->ap_max_connections = 1;
    cfg->ap_hidden = false;
}
