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
 * @file autopid_send_reply.c
 * @brief PURE: what the OBD chip said to a frame of can.send, as `reply`
 *        (one line) and as `replies` (one line an entry), host-tested
 *        (autopid_send.h). Apart from autopid_send_core.c, to keep that
 *        file under the 700-line rule (2026-11-21); the setup words and
 *        `wait_ms` too (2026-12-02).
 */
#include "autopid_send.h"

#include <stddef.h>
#include <stdio.h>

/* reply_line() of autopid_send.c until 2026-11-21, moved here to be
   host-tested with the line walk below */
size_t ap_send_reply_join(const char *resp, char *out, size_t cap)
{
    size_t n = 0;

    if (out == NULL || cap == 0)
    {
        return 0;
    }

    for (const char *p = resp; p != NULL && *p != '\0' && n + 1 < cap; p++)
    {
        if (*p == '\r' || *p == '\n')
        {
            if (n > 0 && out[n - 1] != ' ')
            {
                out[n++] = ' ';
            }
        }
        else if (*p != '>')
        {
            out[n++] = *p;
        }
    }

    while (n > 0 && out[n - 1] == ' ')
    {
        n--;
    }

    out[n] = '\0';
    return n;
}

/* The answers one per line (2026-11-21). `reply` held what the chip said
   joined into one line of at most 47 characters: a request to 7DF that
   seven ECUs answered (27 characters each) came back cut in the middle of
   the second answer, the rest in the transcript only. */
const char *ap_send_reply_next(const char *p, char *line, size_t cap)
{
    if (line == NULL || cap == 0)
    {
        return NULL;
    }

    line[0] = '\0';

    while (p != NULL && *p != '\0')
    {
        size_t n = 0;

        for (; *p != '\0' && *p != '\r' && *p != '\n'; p++)
        {
            if (*p != '>' && n + 1 < cap)
            {
                line[n++] = *p;
            }
        }

        while (n > 0 && line[n - 1] == ' ')
        {
            n--;
        }

        line[n] = '\0';

        while (*p == '\r' || *p == '\n')
        {
            p++;
        }

        if (n > 0)
        {
            return p;
        }
    }

    return NULL;
}

/* moved from autopid_send_core.c 2026-12-02 (its 700 lines) */
const char *ap_send_setup(bool precan)
{
    /* ATCAF0: the bytes as given, no ISO 15765 length byte in front.
       ATV1: the data length as given, not padded to eight. ATAT0 + ATST19:
       100 ms for an answer nobody asked for (bench 2026-11-21: the chip
       waits that long at least, and a frame nobody acknowledges reads CAN
       ERROR after 60 ms). */
    return precan ? "ATAT0;ATST19" : "ATCAF0;ATV1;ATAT0;ATST19";
}

const char *ap_send_wait_parse(const cJSON *body, ap_send_where_t where,
                               uint16_t *out)
{
    /* 2026-12-02: a module that answers later than 100 ms (a GM body
       control module read right after a remote command said NO DATA) */
    const cJSON *w = cJSON_GetObjectItemCaseSensitive(body, "wait_ms");

    *out = 0;

    if (w == NULL || (cJSON_IsNumber(w) && w->valuedouble == 0))
    {
        return NULL;
    }

    if (where == AP_SEND_CAN || !cJSON_IsNumber(w) || w->valuedouble < 4 ||
        w->valuedouble > AP_SEND_WAIT_MAX_MS ||
        w->valuedouble != (double)(int)w->valuedouble)
    {
        return "wait_ms needs bus obd, ms, sw or ch, and whole ms 4 to 1020 "
               "(the chip waits in 4 ms steps)";
    }

    *out = (uint16_t)w->valuedouble;
    return NULL;
}

size_t ap_send_wait_word(uint16_t wait_ms, char *out, size_t cap)
{
    unsigned steps = (wait_ms + 3u) / 4u; /* rounded up: never shorter */

    if (steps < 1u)
    {
        steps = 1u;
    }

    if (steps > 0xFFu)
    {
        steps = 0xFFu;
    }

    int n = snprintf(out, cap, "ATST%02X", steps);

    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}
