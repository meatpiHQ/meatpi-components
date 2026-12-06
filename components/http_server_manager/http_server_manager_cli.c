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
 * @file http_server_manager_cli.c
 * @brief The `http` console command (2026-10-31): the server task's stack
 *        placement and the flash audit, the routes whose requests moved
 *        the SPI flash counters (`-a`: every route that served a request).
 *        Registered from the settings apply hook (there is no `cli`
 *        switch in this component's settings: the command is read-only
 *        diagnostics, and the console itself is behind the device's
 *        console settings). `http tokens` (2026-11-29, issue #1106) lists
 *        the app tokens by name: read-only too, a token is revoked over
 *        the API or by a change of the admin password. `http auth`
 *        (2026-12-04) shows the admin password's state: whether it is
 *        asked for, the cost of its hash, who is logged in and which
 *        addresses sent wrong passwords. Never a secret.
 */
#include <string.h>

#include "esp_attr.h"

#include "cmdline_manager.h"

#include "http_server_manager.h"
#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

/* `http tokens`: who holds an app token, never a secret */
static int cmd_http_tokens(void)
{
    hsm_token_t table[HSM_TOKEN_MAX];
    uint32_t uses[HSM_TOKEN_MAX];
    int n = hsm_tokens_snapshot(table, uses);

    cmdline_printf("app tokens: %d of %d, the admin password is %s\n", n,
                   HSM_TOKEN_MAX, hsm_auth_enabled() ? "on" : "off");

    for (int i = 0; i < HSM_TOKEN_MAX; i++)
    {
        if (table[i].name[0] != '\0')
        {
            cmdline_printf("  %-31s created %lld, used %lu time(s) since "
                           "boot\n", table[i].name,
                           (long long)table[i].created,
                           (unsigned long)uses[i]);
        }
    }

    return 0;
}

/* `http auth`: the admin password's state, never a secret */
static int cmd_http_auth(void)
{
    static hsm_session_t sessions[HSM_SESSION_MAX] EXT_RAM_BSS_ATTR;
    static hsm_throttle_t throttle[HSM_THROTTLE_MAX] EXT_RAM_BSS_ATTR;
    char text[HSM_ADDR_TEXT];
    uint32_t iterations = 0;
    uint32_t last_ms = 0;
    uint32_t now = hsm_login_snapshot(sessions, throttle);

    hsm_tls_state_t tls;

    hsm_tls_state(&tls);
    cmdline_printf("https: %s, port %u; sessions %lu opened, %lu ended, "
                   "%lu handshake(s) that did not end; a request in clear "
                   "from the home network is %s\n",
                   tls.running ? "running" : tls.enabled ? "NOT running"
                                                         : "off (the setting)",
                   (unsigned)tls.port, (unsigned long)tls.opened,
                   (unsigned long)tls.ended, (unsigned long)tls.failed,
                   tls.redirect ? "sent on to https" : "served");

    if (tls.fingerprint[0] != '\0')
    {
        uint32_t stack = 0;
        bool made = false;
        uint32_t left = hsm_cert_task_stack_left(&stack, &made);

        cmdline_printf("  certificate (made on this unit, to %s), SHA-256 "
                       "fingerprint:\n  %s\n", tls.not_after,
                       tls.fingerprint);
        cmdline_printf("  at this start it was %s: %lu of %lu bytes of "
                       "that task's stack never used\n",
                       made ? "made new" : "read from the store",
                       (unsigned long)left, (unsigned long)stack);
    }

    hsm_cred_info(&iterations, &last_ms);
    cmdline_printf("admin password: %s, %s%s\n",
                   hsm_auth_enabled() ? "asked for"
                   : hsm_auth_first() ? "the first one has to be set"
                                      : "not asked for",
                   hsm_cred_present() ? "one is stored" : "none stored",
                   hsm_auth_mandatory() ? ", mandatory on this firmware" : "");

    if (hsm_cred_present())
    {
        cmdline_printf("  stored as PBKDF2-HMAC-SHA256, %lu rounds; the last "
                       "derivation took %lu ms\n", (unsigned long)iterations,
                       (unsigned long)last_ms);
    }

    cmdline_printf("logins (%d at most, gone after %u min without a "
                   "request):\n", HSM_SESSION_MAX,
                   (unsigned)(HSM_SESSION_IDLE_S / 60));

    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        if (sessions[i].used)
        {
            hsm_addr_text(sessions[i].addr, text, sizeof(text));
            cmdline_printf("  %-39s since %lu s, last request %lu s ago\n",
                           text, (unsigned long)(now - sessions[i].created_s),
                           (unsigned long)(now - sessions[i].used_s));
        }
    }

    cmdline_printf("wrong passwords (forgotten %u min after the last):\n",
                   (unsigned)(HSM_THROTTLE_FORGET_S / 60));

    for (int i = 0; i < HSM_THROTTLE_MAX; i++)
    {
        if (throttle[i].used &&
            now - throttle[i].last_fail_s < HSM_THROTTLE_FORGET_S)
        {
            uint32_t left = throttle[i].blocked_until_s - now;

            hsm_addr_text(throttle[i].addr, text, sizeof(text));
            cmdline_printf("  %-39s %u in a row, the last %lu s ago, "
                           "waits %lu s\n", text, (unsigned)throttle[i].fails,
                           (unsigned long)(now - throttle[i].last_fail_s),
                           (unsigned long)(left <= HSM_THROTTLE_CAP_S ? left
                                                                      : 0));
        }
    }

    return 0;
}

static int cmd_http(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "tokens") == 0)
    {
        return cmd_http_tokens();
    }

    if (argc > 1 && strcmp(argv[1], "auth") == 0)
    {
        return cmd_http_auth();
    }

    bool all = (argc > 1 && strcmp(argv[1], "-a") == 0);
    size_t count = 0;
    const hsm_audit_row_t *rows = hsm_audit_rows(&count);
    uint32_t requests = 0;
    uint32_t served = 0;
    uint32_t touched = 0;

    cmdline_printf("stack: %s, %u B (the watermark: system -t)\n",
                   HSM_STACK_PSRAM ? "PSRAM" : "internal",
                   (unsigned)HSM_STACK_BYTES);
    cmdline_printf("%-7s %-36s %8s %7s %7s %7s\n", "method", "route",
                   "requests", "reads", "writes", "erases");

    for (size_t i = 0; i < count; i++)
    {
        const hsm_audit_row_t *r = &rows[i];

        if (r->requests == 0)
        {
            continue;
        }

        requests += r->requests;
        served++;

        bool flash = hsm_audit_row_touched_flash(r);

        if (flash)
        {
            touched++;
        }

        if (!all && !flash)
        {
            continue;
        }

        const httpd_uri_t *u = hsm_route_at(i);

        cmdline_printf("%-7s %-36s %8lu %7lu %7lu %7lu\n",
                       (u != NULL) ? http_method_str(u->method) : "GET",
                       (u != NULL) ? u->uri : "/* (the asset server)",
                       (unsigned long)r->requests,
                       (unsigned long)r->ops.reads,
                       (unsigned long)r->ops.writes,
                       (unsigned long)r->ops.erases);
    }

    cmdline_printf("%lu requests on %lu routes since boot, %lu routes moved "
                   "the flash counters%s\n",
                   (unsigned long)requests, (unsigned long)served,
                   (unsigned long)touched,
                   all ? "" : " (http -a lists every route served)");
    return 0;
}

esp_err_t hsm_register_cli(void)
{
    static const esp_console_cmd_t CMD =
    {
        .command = "http",
        .help = "HTTP server: the task's stack placement and the flash audit "
                "per route (-a: every route served); `http tokens`: the app "
                "tokens by name; `http auth`: the admin password's state, "
                "logins and wrong passwords",
        .func = cmd_http,
    };

    return cmdline_manager_register(&CMD);
}
