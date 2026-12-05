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
 * @file first_setup_cli.c
 * @brief The console command `setup`: the mode as it is, and the button's
 *        two gestures for whoever has no finger on it (a bench, a factory
 *        test fixture). Registered at the settings' apply behind `cli`
 *        (standard 6b), so it is there in every boot; outside the mode it
 *        says that the mode is off and gives no gesture. In the mode the
 *        console is the serial port: no network path reaches it before
 *        the window is open, and the window's web server refuses the
 *        console's WebSocket like every other route.
 */
#include "first_setup.h"

#include <string.h>

#include "esp_console.h"

#include "cmdline_manager.h"

#include "first_setup_private.h"

static int cmd_setup(int argc, char **argv)
{
    first_setup_status_t st;

    if (first_setup_status(&st) != ESP_OK)
    {
        cmdline_printf("status unavailable\n");
        return 1;
    }

    if (st.phase == FIRST_SETUP_OFF)
    {
        cmdline_printf("factory default mode: off (it runs only on a device "
                       "that is not set up)\n");

        if (argc >= 2)
        {
            cmdline_printf("nothing to open and nothing to confirm\n");
            return 1;
        }

        cmdline_printf("OK\n");
        return 0;
    }

    if (argc >= 2 && strcmp(argv[1], "open") == 0)
    {
        if (first_setup_open("the console") != ESP_OK)
        {
            cmdline_printf("the window is open already, or the passwords "
                           "are stored\n");
            return 1;
        }

        cmdline_printf("the setup window opens\nOK\n");
        return 0;
    }

    if (argc >= 2 && strcmp(argv[1], "press") == 0)
    {
        if (first_setup_press("the console") != ESP_OK)
        {
            cmdline_printf("nothing waits for the press: the page has not "
                           "sent its passwords\n");
            return 1;
        }

        cmdline_printf("the press is given\nOK\n");
        return 0;
    }

    if (argc >= 2)
    {
        cmdline_printf("usage: setup [open|press]\n");
        return 1;
    }

    cmdline_printf("factory default mode: %s\n",
                   first_setup_phase_name(st.phase));

    if (st.phase == FIRST_SETUP_OPEN || st.phase == FIRST_SETUP_PENDING)
    {
        cmdline_printf("  the window closes in %lu s\n",
                       (unsigned long)st.left_s);
    }

    cmdline_printf("  admin password: %s\n",
                   st.admin_set ? "one is stored, the page asks for the "
                                  "access point's password alone"
                                : "none stored, the page asks for both");

    if (st.error[0] != '\0')
    {
        cmdline_printf("  the last store failed: %s\n", st.error);
    }

    cmdline_printf("OK\n");
    return 0;
}

esp_err_t first_setup_register_cli(void)
{
    static const esp_console_cmd_t CMD =
    {
        .command = "setup",
        .help = "factory default mode: the state; `setup open` opens the "
                "setup window (as holding the button 5 s), `setup press` "
                "confirms the passwords (as a short press)",
        .func = cmd_setup,
    };

    return cmdline_manager_register(&CMD);
}
