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
 * @file sleep_manager_cli.c
 * @brief The `sleep` CLI command (§6b). `sleep test <secs>` forces a
 *        full sleep entry with a timed wake: the bench smoke. `sleep hold
 *        <min>` is the web UI's "keep awake" button from the console
 *        (Ali, 2026-10-06). `sleep keep <secs> [nopoll]|off` and `sleep
 *        now [secs]` are a client's requests (2026-12-01): the keep-awake
 *        lease (the car stays polled unless `nopoll` follows), and a sleep
 *        with or without a wake time.
 */
#include <stdlib.h>
#include <string.h>

#include "cmdline_manager.h"

#include "sleep_manager.h"

static const char *state_str(sleep_manager_state_t st)
{
    switch (st)
    {
        case SLEEP_MANAGER_LOW_VOLTAGE:  return "low voltage countdown";
        case SLEEP_MANAGER_SLEEPING:     return "sleeping";
        case SLEEP_MANAGER_WAKE_PENDING: return "wake pending";
        default:                         return "normal";
    }
}

static int cmd_sleep(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "test") == 0)
    {
        esp_err_t err = sleep_manager_test_sleep(
            (uint32_t)atoi(argv[2]));

        if (err != ESP_OK)
        {
            cmdline_printf("test sleep refused (%s): enabled + "
                           "4..600 s\n", esp_err_to_name(err));
            return 1;
        }

        cmdline_printf("entering test sleep; the device reboots on "
                       "the wake timer\n");
        return 0;
    }

    if (argc >= 3 && strcmp(argv[1], "hold") == 0)
    {
        esp_err_t err = sleep_manager_hold((uint32_t)atoi(argv[2]));

        if (err == ESP_ERR_NOT_ALLOWED)
        {
            cmdline_printf("hold refused: the holds of this boot are used\n");
            return 1;
        }

        if (err != ESP_OK)
        {
            cmdline_printf("hold refused (%s): 1..30 min, and only while a "
                           "countdown runs\n", esp_err_to_name(err));
            return 1;
        }
    }

    /* a client's requests from the console (2026-12-01) */
    if (argc >= 2 && strcmp(argv[1], "now") == 0)
    {
        esp_err_t err = sleep_manager_request_sleep(
            (argc >= 3) ? (uint32_t)atoi(argv[2]) : 0, "console");

        if (err != ESP_OK)
        {
            cmdline_printf("sleep refused (%s): %s\n", esp_err_to_name(err),
                           (err == ESP_ERR_NOT_ALLOWED)
                               ? "the battery is not under the wake voltage, "
                                 "give a wake time: sleep now <secs>"
                               : (err == ESP_ERR_NOT_FINISHED)
                                     ? "firmware is being written"
                                     : "a wake time is 10..604800 s");
            return 1;
        }

        cmdline_printf("going to sleep in a few seconds\n");
        return 0;
    }

    if (argc >= 3 && strcmp(argv[1], "keep") == 0)
    {
        /* the car stays polled unless `nopoll` follows the seconds */
        bool poll = !(argc >= 4 && strcmp(argv[3], "nopoll") == 0);
        esp_err_t err = (strcmp(argv[2], "off") == 0)
                            ? sleep_manager_keep_awake_end()
                            : sleep_manager_keep_awake((uint32_t)atoi(argv[2]),
                                                       "console", poll);

        if (err != ESP_OK)
        {
            cmdline_printf("keep refused (%s): 1..86400 s [nopoll], or off\n",
                           esp_err_to_name(err));
            return 1;
        }
    }

    sleep_manager_status_t st;

    (void)sleep_manager_status(&st);
    cmdline_printf("sleep: %s, state %s\n",
                   st.enabled ? "enabled" : "disabled",
                   state_str(st.state));
    cmdline_printf("  battery %.2f V (sleep < %.2f, wake >= %.2f)\n",
                   st.voltage, st.sleep_v, st.wake_v);

    if (st.pending == SLEEP_MANAGER_PENDING_CRITICAL)
    {
        cmdline_printf("  sleeps in %lu s (critical floor: under %.2f V "
                       "for %lu s)\n", (unsigned long)st.sleep_in_s,
                       st.critical_v, (unsigned long)st.critical_s);
    }
    else if (st.pending == SLEEP_MANAGER_PENDING_DELAY)
    {
        cmdline_printf("  sleeps in %lu s (sleep delay: under %.2f V)\n",
                       (unsigned long)st.sleep_in_s, st.sleep_v);
    }
    else if (st.pending == SLEEP_MANAGER_PENDING_REQUEST)
    {
        cmdline_printf("  sleeps in %lu s (asked for by %s, wake after "
                       "%lu s)\n", (unsigned long)st.sleep_in_s,
                       (st.request_by[0] != '\0') ? st.request_by : "a client",
                       (unsigned long)st.wake_after_s);
    }

    if (st.keep_awake_s > 0)
    {
        cmdline_printf("  kept awake by %s: %lu s left, the car %s (the "
                       "critical floor still applies)\n",
                       (st.keep_awake_by[0] != '\0') ? st.keep_awake_by
                                                     : "a client",
                       (unsigned long)st.keep_awake_s,
                       st.keep_awake_poll ? "stays polled"
                                          : "not polled under the sleep voltage");
    }

    if (st.hold_s > 0)
    {
        cmdline_printf("  held awake on request: %lu s left, %u of %u holds "
                       "left this boot\n", (unsigned long)st.hold_s,
                       (unsigned)st.holds_left, (unsigned)st.holds_max);
    }

    if (st.activity_s > 0)
    {
        const char *why = (st.activity_why != NULL) ? st.activity_why : "";

        cmdline_printf("  held awake while %s: %lu s left\n",
                       (strcmp(why, "chip_update") == 0)
                           ? "the OBD chip firmware is updated"
                           : (strcmp(why, "fw_update") == 0)
                                 ? "the firmware is updated"
                                 : "the log is read",
                       (unsigned long)st.activity_s);
    }

    if (st.short_wake)
    {
        cmdline_printf("  a short wake to send: sleeps again when it is "
                       "sent, within %lu s\n",
                       (unsigned long)st.short_wake_s);
    }

    if (st.battery_low)
    {
        cmdline_printf("  battery low: the warning under %.2f V was given\n",
                       (double)st.battery_low_v);
    }

    if (st.protect_count > 0)
    {
        cmdline_printf("  battery protection: %s, %.2f V the last time, "
                       "%lu in all\n",
                       st.protect ? "acted, the battery is not back yet"
                                  : "not active",
                       (double)st.protect_v, (unsigned long)st.protect_count);
    }

    cmdline_printf("  short wakes to send %lu\n",
                   (unsigned long)st.alert_wakes);
    cmdline_printf("  naps %lu, chip re-sleeps %lu\n",
                   (unsigned long)st.naps,
                   (unsigned long)st.chip_resleeps);
    return 0;
}

esp_err_t sleep_manager_register_cli(void)
{
    static const esp_console_cmd_t CMD =
    {
        .command = "sleep",
        .help = "Sleep status; `sleep hold <min>` keeps the device awake "
                "(1..30, three per boot); `sleep keep <secs> [nopoll]|off` "
                "keeps it awake as an app would (1..86400; the car stays "
                "polled unless `nopoll`); `sleep now [secs]` puts "
                "it to sleep, with a wake time (10..604800); `sleep test "
                "<secs>` forces a timed test sleep",
        .func = cmd_sleep,
    };

    return cmdline_manager_register(&CMD);
}
