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
 * @file http_server_manager_sink.c
 * @brief Where the server's security events go (2026-12-04): one listener,
 *        set by the composition root, which files them in the security log
 *        (the log's component registers routes here, so this component
 *        cannot depend on it). Without a listener the events are the log
 *        lines they always were and nothing else.
 */
#include "http_server_manager.h"

#include <stddef.h>

#include "esp_attr.h"

#include "http_server_manager_private.h"

static http_security_sink_fn_t s_sink EXT_RAM_BSS_ATTR;

void http_server_manager_set_security_sink(http_security_sink_fn_t fn)
{
    s_sink = fn;
}

void hsm_security_note(http_security_event_t event, const char *peer,
                       const char *detail)
{
    http_security_sink_fn_t fn = s_sink;

    if (fn != NULL)
    {
        fn(event, peer != NULL ? peer : "", detail != NULL ? detail : "");
    }
}

void hsm_security_note_req(http_security_event_t event, httpd_req_t *req,
                           const char *detail)
{
    char text[HSM_ADDR_TEXT];

    if (s_sink == NULL)
    {
        return;
    }

    hsm_gate_peer_text(req, text, sizeof(text));
    hsm_security_note(event, text, detail);
}

void http_server_manager_peer_text(httpd_req_t *req, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0)
    {
        return;
    }

    out[0] = '\0';

    if (req != NULL)
    {
        hsm_gate_peer_text(req, out, out_len);
    }
}
