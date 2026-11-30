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
 * @file script_engine_cli.c
 * @brief `script` console command: `script stop` kills a running script;
 *        `script test` runs a tiny built-in Berry snippet (proof of life);
 *        `script status` and `script release yes` show and leave the ECU
 *        flash lock (2026-11-30: a lock that outlived its run could be seen
 *        and left over HTTP only). Arbitrary source is best driven via
 *        POST /api/scripts/run.
 */
#include <string.h>

#include "cmdline_manager.h"

#include "script_engine.h"
#include "script_engine_flash.h"
#include "script_engine_private.h"

/* one line on the ECU flash lock, for `script` and `script status` */
static void print_lock(void)
{
    se_lock_state_t s = se_flash_lock_state();
    char label[SE_LABEL_MAX];

    se_flash_lock_label(label, sizeof(label));

    if (s == SE_LOCK_IDLE)
    {
        cmdline_printf("ECU flash lock: idle\n");
        return;
    }

    cmdline_printf("ECU flash lock: %s (\"%s\")\n", se_lock_state_str(s), label);

    if (s == SE_LOCK_COMMITTED)
    {
        cmdline_printf("  a script is writing an ECU: nothing else transmits, "
                       "changes over HTTP are refused\n");
    }
    else
    {
        cmdline_printf("  an ECU flash did not finish: the vehicle bus is "
                       "locked (no polling, no apps)\n"
                       "  until a recovery script ends well or the lock is "
                       "released: script release yes\n");
    }
}

static int cmd_release(bool yes)
{
    if (!yes)
    {
        cmdline_printf("releasing says the ECU may not start; the vehicle bus "
                       "is open again behind it\n"
                       "usage: script release yes\n");
        return 1;
    }

    bool record_kept = false;
    esp_err_t why = ESP_OK;

    if (se_flash_release(&record_kept, &why) != ESP_OK)
    {
        cmdline_printf("nothing to release (a running flash is never "
                       "released)\nERROR\n");
        return 1;
    }

    if (record_kept)
    {
        cmdline_printf("released for this start; the record could not be "
                       "erased (%s): the next start locks again\nOK\n",
                       esp_err_to_name(why));
        return 0;
    }

    cmdline_printf("released\nOK\n");
    return 0;
}

static int cmd_script(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "stop") == 0)
    {
        script_engine_kill();
        cmdline_printf("kill requested\nOK\n");
        return 0;
    }

    if (argc >= 2 && strcmp(argv[1], "status") == 0)
    {
        cmdline_printf("script busy=%s\n", script_engine_busy() ? "yes" : "no");
        print_lock();
        cmdline_printf("OK\n");
        return 0;
    }

    if (argc >= 2 && strcmp(argv[1], "release") == 0)
    {
        return cmd_release(argc >= 3 && strcmp(argv[2], "yes") == 0);
    }

    if (argc >= 3 && strcmp(argv[1], "run") == 0)
    {
        static char out[1024];

        esp_err_t err = script_engine_run_file(argv[2], out, sizeof(out));

        if (err == ESP_ERR_NOT_FOUND)
        {
            cmdline_printf("no such script in " SE_SCRIPTS_DIR "\n");
            return 1;
        }

        if (err == ESP_ERR_NOT_ALLOWED)
        {
            cmdline_printf("an ECU flash holds the lock (script status)\n"
                           "ERROR\n");
            return 1;
        }

        cmdline_printf("%s\n%s\n", out, err == ESP_OK ? "OK" : "ERROR");
        return err == ESP_OK ? 0 : 1;
    }

    if (argc >= 2 && strcmp(argv[1], "test") == 0)
    {
        static char out[512];
        const char *src =
            "log('berry alive')\n"
            "var s = 0\n"
            "for i : 1..10 s = s + i end\n"
            "log('sum 1..10 = ' + str(s))\n";

        esp_err_t err = script_engine_run(src, out, sizeof(out));
        cmdline_printf("%s\n%s\n", out, err == ESP_OK ? "OK" : "ERROR");
        return err == ESP_OK ? 0 : 1;
    }

    cmdline_printf("script busy=%s\n",
                   script_engine_busy() ? "yes" : "no");

    if (se_flash_lock_held())
    {
        print_lock();
    }

    cmdline_printf("usage: script run <name> | test | stop | status | "
                   "release yes\n");
    cmdline_printf("(run source via POST /api/scripts/run)\nOK\n");
    return 0;
}

esp_err_t script_engine_register_cli(void)
{
    static const esp_console_cmd_t CMD =
    {
        .command = "script",
        .help = "Berry scripting: script run <name> | test | stop | status "
                "| release yes",
        .func = cmd_script,
    };

    return cmdline_manager_register(&CMD);
}
