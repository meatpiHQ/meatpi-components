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
 * @file usb_acm_gps_order.c
 * @brief PURE (2026-12-02): the `gps_sources` setting, the order in which
 *        GET /api/gps takes a fix from the USB connector, the ESPNetLink
 *        over the network and the car (usb_acm_gps.h), and the walk
 *        over that order (2026-12-11). Host-tested.
 */
#include "usb_acm_gps.h"

#include <stdio.h>
#include <string.h>

static const char *const WORDS[USB_ACM_GPS_SRC_COUNT] =
{
    [USB_ACM_GPS_SRC_USB]  = "usb",
    [USB_ACM_GPS_SRC_LINK] = "link",
    [USB_ACM_GPS_SRC_CAR]  = "car",
};

const char *usb_acm_gps_src_word(usb_acm_gps_src_t src)
{
    return (src >= 0 && src < USB_ACM_GPS_SRC_COUNT) ? WORDS[src] : "";
}

static void fail(char *err, int err_len, const char *what, const char *w,
                 int wlen)
{
    if (err != NULL && err_len > 0)
    {
        snprintf(err, (size_t)err_len, "gps_sources: %s \"%.*s\" (usb, link, car)",
                 what, wlen, w);
    }
}

bool usb_acm_gps_order_parse(const char *text, usb_acm_gps_src_t *order,
                             int *n, char *err, int err_len)
{
    bool seen[USB_ACM_GPS_SRC_COUNT] = { false };
    const char *p = (text != NULL) ? text : "";

    *n = 0;

    while (*p == ' ')
    {
        p++;
    }

    if (*p == '\0')
    {
        return true; /* an empty list: no source at all */
    }

    while (true)
    {
        const char *w = p;

        while (*p != '\0' && *p != ',')
        {
            p++;
        }

        const char *e = p;

        while (w < e && *w == ' ')
        {
            w++;
        }

        while (e > w && e[-1] == ' ')
        {
            e--;
        }

        int wlen = (int)(e - w);
        int src = -1;

        for (int s = 0; s < USB_ACM_GPS_SRC_COUNT; s++)
        {
            if ((int)strlen(WORDS[s]) == wlen && strncmp(w, WORDS[s], wlen) == 0)
            {
                src = s;
            }
        }

        if (src < 0)
        {
            fail(err, err_len, wlen ? "unknown source" : "an empty item", w,
                 wlen);
            *n = 0;
            return false;
        }

        if (seen[src])
        {
            fail(err, err_len, "a source twice", w, wlen);
            *n = 0;
            return false;
        }

        seen[src] = true;
        order[(*n)++] = (usb_acm_gps_src_t)src;

        if (*p == '\0')
        {
            return true;
        }

        p++; /* the comma */
    }
}

usb_acm_gps_src_t usb_acm_gps_order_first(const usb_acm_gps_src_t *order, int n,
                                          usb_acm_gps_ask_t ask, void *ctx,
                                          usb_acm_gps_t *out)
{
    memset(out, 0, sizeof(*out));

    for (int i = 0; order != NULL && ask != NULL && i < n; i++)
    {
        usb_acm_gps_t fix;

        if (order[i] < 0 || order[i] >= USB_ACM_GPS_SRC_COUNT)
        {
            continue;
        }

        memset(&fix, 0, sizeof(fix));

        if (ask(order[i], &fix, ctx) && fix.valid)
        {
            *out = fix;
            return order[i];
        }
    }

    return USB_ACM_GPS_SRC_COUNT;
}
