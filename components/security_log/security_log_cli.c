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
 * @file security_log_cli.c
 * @brief `seclog`: the log's numbers and its newest records (20, `-n N`
 *        for more, `-c access|change` for one class). `--flush` writes what
 *        is still in RAM to the files now. No option erases anything.
 *        Self-registered on the settings apply behind the `cli` setting
 *        (standard 6b).
 */
#include "security_log.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "argtable3/argtable3.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"

#include "cmdline_manager.h"

#include "security_log_core.h"
#include "security_log_private.h"

#define SL_CLI_MAX (SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY)

static struct
{
    struct arg_int *count;
    struct arg_str *cls;
    struct arg_lit *flush;
    struct arg_end *end;
} s_args EXT_RAM_BSS_ATTR;

static void print_entry(const security_log_entry_t *e)
{
    char when[40];

    sl_iso(e->time, when);

    if (when[0] == '\0')
    {
        /* the clock was not set: the start and the seconds into it */
        snprintf(when, sizeof(when), "start %u +%" PRIu32 " s", (unsigned)e->boot,
                 e->uptime_s);
    }

    cmdline_printf("[%" PRIu32 "] %s %s %s via %s", e->seq, when,
                   security_log_class_name(sl_class_of(e->event)),
                   security_log_event_name(e->event),
                   security_log_via_name(e->via));

    if (e->who[0] != '\0')
    {
        cmdline_printf(" from %s", e->who);
    }

    if (e->detail[0] != '\0')
    {
        cmdline_printf(" (%s)", e->detail);
    }

    if (e->count > 1)
    {
        cmdline_printf(" x%u over %u s", (unsigned)e->count, (unsigned)e->span_s);
    }

    cmdline_printf("\n");
}

static int cmd_seclog(int argc, char **argv)
{
    int errors = arg_parse(argc, argv, (void **)&s_args);

    if (errors != 0)
    {
        arg_print_errors(stdout, s_args.end, argv[0]);
        return 1;
    }

    int only = -1;

    if (s_args.cls->count > 0)
    {
        if (strcmp(s_args.cls->sval[0], "access") == 0)
        {
            only = SECURITY_LOG_ACCESS;
        }
        else if (strcmp(s_args.cls->sval[0], "change") == 0)
        {
            only = SECURITY_LOG_CHANGE;
        }
        else if (strcmp(s_args.cls->sval[0], "data") == 0)
        {
            only = SECURITY_LOG_DATA;
        }
        else
        {
            cmdline_printf("class is access, change or data\n");
            return 1;
        }
    }

    if (s_args.flush->count > 0)
    {
        cmdline_printf("flush: %s\n", security_log_flush(3000)
                                          ? "the files hold everything"
                                          : "not done in 3 s");
    }

    security_log_stats_t st;

    security_log_stats(&st);
    cmdline_printf("security log: %u access, %u change, %u data (each %u at "
                   "most), start %u, next number %" PRIu32 "\n",
                   (unsigned)st.count[SECURITY_LOG_ACCESS],
                   (unsigned)st.count[SECURITY_LOG_CHANGE],
                   (unsigned)st.count[SECURITY_LOG_DATA],
                   (unsigned)SECURITY_LOG_CAPACITY, (unsigned)st.boot,
                   st.next_seq);
    cmdline_printf("  dropped %" PRIu32 ", write fails %" PRIu32
                   ", bad records %" PRIu32 "%s\n", st.dropped, st.write_fails,
                   st.bad_records, st.loaded ? "" : ", files not read yet");

    size_t want = 20;

    if (s_args.count->count > 0 && s_args.count->ival[0] > 0)
    {
        want = (size_t)s_args.count->ival[0];
    }

    /* external RAM: the records of all rings */
    security_log_entry_t *recs = heap_caps_malloc(
        SL_CLI_MAX * sizeof(security_log_entry_t), MALLOC_CAP_SPIRAM);

    if (recs == NULL)
    {
        cmdline_printf("out of memory\n");
        return 1;
    }

    size_t n = security_log_read(recs, SL_CLI_MAX);
    size_t shown = 0;

    for (size_t i = 0; i < n && shown < want; i++)
    {
        if (only >= 0 && (int)sl_class_of(recs[i].event) != only)
        {
            continue;
        }

        print_entry(&recs[i]);
        shown++;
    }

    heap_caps_free(recs);
    cmdline_printf("OK\n");
    return 0;
}

esp_err_t security_log_register_cli(void)
{
    s_args.count = arg_int0("n", "count", "<n>", "records to print (20)");
    s_args.cls = arg_str0("c", "class", "<access|change|data>", "one class alone");
    s_args.flush = arg_lit0(NULL, "flush", "write the files now");
    s_args.end = arg_end(3);

    static const esp_console_cmd_t CMD =
    {
        .command = "seclog",
        .help = "The security log: logins, refusals, changes and who read "
                "the recorded data, kept across a power cut; -n = how many, "
                "-c = one class, --flush = write the files now",
        .hint = NULL,
        .func = cmd_seclog,
        .argtable = &s_args,
    };

    return cmdline_manager_register(&CMD);
}
