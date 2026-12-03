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
 * @file autopid_park_core.c
 * @brief PURE: the chip parked on a second bus (autopid_park.h): when it
 *        may park, where, which filter a monitor line feeds, the line
 *        splitter, and when a filter's frame is evaluated. Host-tested.
 */
#include "autopid_park.h"

#include <string.h>

#include "autopid_bus.h"
#include "autopid_private.h"
#include "autopid_reply_private.h"

bool ap_park_may(const ap_park_in_t *in)
{
    /* the voltage pause is the time: the chip's rows are off the car's bus
       anyway, and the filters of other buses listen through it (unless
       pause_mode "all" stops them). So is a chip with no row to ask there
       (2026-11-26: its groups switched off, ap_park_quiet) */
    bool idle = in->paused_voltage ? !in->pause_all : in->quiet;

    return in->on && in->enabled && idle &&
           !in->busy && !in->client && !in->sleeping && !in->waiters &&
           !in->backoff &&
           in->key != 0;
}

bool ap_park_app_waits(bool turn, bool has_clock, uint32_t idle_ms)
{
    /* without the turn the app's byte is on the wire already: that is the
       monitor's end (ap_park_listen), not a hand-over */
    return turn && has_clock && ap_sched_client_hold(idle_ms);
}

/* an enabled filter of @p bus in the tables (entry, group and type gates) */
static bool park_filter(const ap_config_t *cfg, const ap_sched_t *st, int f,
                        uint8_t bus)
{
    const ap_filter_t *flt = &cfg->filters[f];

    return flt->bus == bus && flt->enabled &&
           ap_sched_entry_enabled(st, cfg, cfg->n_pids + f);
}

uint16_t ap_park_bus_key(const ap_config_t *cfg, const ap_sched_t *st,
                         uint8_t bus)
{
    if (bus == AP_BUS_OBD || bus >= AP_BUS_COUNT)
    {
        return 0; /* the car's own bus is the chip's rows' */
    }

    for (int f = 0; f < cfg->n_filters; f++)
    {
        if (park_filter(cfg, st, f, bus))
        {
            return ap_filter_bus_key(&cfg->filters[f]);
        }
    }

    return 0;
}

int ap_park_match(const ap_config_t *cfg, const ap_sched_t *st, uint16_t key,
                  const char *line, size_t len, int from, uint8_t *payload,
                  size_t payload_max, size_t *out_len)
{
    if (key == 0 || from < 0)
    {
        return -1;
    }

    for (int f = from; f < cfg->n_filters; f++)
    {
        const ap_filter_t *flt = &cfg->filters[f];

        if (ap_filter_bus_key(flt) != key ||
            !park_filter(cfg, st, f, flt->bus))
        {
            continue;
        }

        if (ap_filter_frame(line, len, flt->frame_id, payload, payload_max,
                            out_len))
        {
            return f;
        }
    }

    return -1;
}

void ap_park_lines_init(ap_park_lines_t *st)
{
    memset(st, 0, sizeof(*st));
}

bool ap_park_lines_feed(ap_park_lines_t *st, const uint8_t *bytes,
                        size_t len, size_t *consumed, bool *prompt)
{
    if (st->ready)
    {
        st->n = 0; /* the line handed out last time was read */
        st->ready = false;
    }

    for (size_t i = 0; i < len; i++)
    {
        char c = (char)bytes[i];

        if (c == '\r' || c == '\n')
        {
            if (st->n == 0 && !st->overflow)
            {
                continue; /* the other half of CR LF, or a blank line */
            }

            bool whole = !st->overflow;

            st->line[st->n] = '\0';
            st->overflow = false;

            if (!whole)
            {
                st->n = 0;
                continue; /* longer than any frame: noise */
            }

            st->ready = true;
            *consumed = i + 1;
            return true; /* the caller reads st->n, then feeds again */
        }

        if (c == '>' && st->n == 0)
        {
            *prompt = true; /* the monitor ended: the chip waits for a
                               command */
            continue;
        }

        if (st->n + 1 >= sizeof(st->line))
        {
            st->overflow = true;
            continue;
        }

        st->line[st->n++] = c;
    }

    *consumed = len;
    return false;
}

bool ap_park_due(ap_park_seen_t *seen, const uint8_t *data, size_t len,
                 uint32_t period_ms, int64_t now_us)
{
    /* FNV-1a over the bytes and their count */
    uint32_t sum = 2166136261u ^ (uint32_t)len;

    for (size_t i = 0; i < len; i++)
    {
        sum = (sum ^ data[i]) * 16777619u;
    }

    int64_t every_us = (int64_t)((period_ms > 0) ? period_ms : 1000) * 1000;

    if (seen->seen && seen->sum == sum && now_us - seen->at_us < every_us)
    {
        return false;
    }

    seen->sum = sum;
    seen->at_us = now_us;
    seen->seen = true;
    return true;
}
