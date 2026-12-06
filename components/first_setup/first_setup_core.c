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
 * @file first_setup_core.c
 * @brief The rules of the factory default mode that need no hardware: the
 *        button's two gestures, the window's clock, the access point's new
 *        password, the phases' names. Pure: the host suite runs it.
 */
#include <string.h>

#include "first_setup_private.h"

/* ---- the button ------------------------------------------------------------ */

void fs_btn_reset(fs_btn_t *b)
{
    b->down_ms = 0;
    b->fired = false;
}

fs_btn_event_t fs_btn_step(fs_btn_t *b, bool pressed, uint32_t dt_ms)
{
    if (pressed)
    {
        /* no wrap: a button that is held for good stays "held" */
        b->down_ms = (b->down_ms > UINT32_MAX - dt_ms) ? UINT32_MAX
                                                       : b->down_ms + dt_ms;

        if (!b->fired && b->down_ms >= FS_HOLD_MS)
        {
            b->fired = true;
            return FS_BTN_HOLD;
        }

        return FS_BTN_NONE;
    }

    uint32_t held = b->down_ms;
    bool fired = b->fired;

    fs_btn_reset(b);

    /* the release that ends a hold is no press: the hand that opened the
       window must not confirm anything by letting go */
    return (!fired && held >= FS_PRESS_MIN_MS && held <= FS_PRESS_MAX_MS)
               ? FS_BTN_PRESS
               : FS_BTN_NONE;
}

/* ---- the window ------------------------------------------------------------- */

void fs_window_open(fs_window_t *w, uint32_t now_s)
{
    w->opened_s = now_s;
    w->last_s = now_s;
}

void fs_window_request(fs_window_t *w, uint32_t now_s)
{
    w->last_s = now_s;
}

uint32_t fs_window_left_s(const fs_window_t *w, uint32_t now_s)
{
    /* seconds since boot never run backwards; a clock that did would close
       the window, which is the safe side */
    if (now_s < w->opened_s || now_s < w->last_s)
    {
        return 0;
    }

    uint32_t open_for = now_s - w->opened_s;
    uint32_t idle_for = now_s - w->last_s;

    if (open_for >= FS_WINDOW_CAP_S || idle_for >= FS_WINDOW_IDLE_S)
    {
        return 0;
    }

    uint32_t by_cap = FS_WINDOW_CAP_S - open_for;
    uint32_t by_idle = FS_WINDOW_IDLE_S - idle_for;

    return by_cap < by_idle ? by_cap : by_idle;
}

/* ---- the access point's new password ------------------------------------------ */

const char *fs_ap_password_reason(const char *password, const char *factory)
{
    if (password == NULL || password[0] == '\0')
    {
        return "a password for the access point is needed";
    }

    size_t n = strlen(password);

    if (n < FS_AP_PW_MIN)
    {
        return "the access point's password is too short: 8 characters at "
               "least";
    }

    if (n > FS_AP_PW_MAX)
    {
        return "the access point's password is too long: 63 characters at "
               "most";
    }

    for (size_t i = 0; i < n; i++)
    {
        unsigned char c = (unsigned char)password[i];

        if (c < 0x20 || c > 0x7E)
        {
            return "the access point's password takes letters, digits and "
                   "the signs of a plain keyboard only";
        }
    }

    if (factory != NULL && strcmp(password, factory) == 0)
    {
        return "that is the factory password, which is the same on every "
               "WiCAN: choose another";
    }

    return NULL;
}

const char *fs_admin_password_reason(const char *password, const char *factory)
{
    if (password == NULL || password[0] == '\0')
    {
        return "an admin password is needed";
    }

    size_t n = strlen(password);

    if (n < FS_ADMIN_PW_MIN)
    {
        return "the admin password is too short: 8 characters at least";
    }

    if (n > FS_ADMIN_PW_MAX)
    {
        return "the admin password is too long: 64 characters at most";
    }

    if (factory != NULL && strcmp(password, factory) == 0)
    {
        return "that is the factory password, which is the same on every "
               "WiCAN: choose another admin password";
    }

    return NULL;
}

/* ---- names ------------------------------------------------------------------- */

const char *first_setup_phase_name(first_setup_phase_t phase)
{
    switch (phase)
    {
        case FIRST_SETUP_IDLE:    return "idle";
        case FIRST_SETUP_OPENING: return "opening";
        case FIRST_SETUP_OPEN:    return "open";
        case FIRST_SETUP_PENDING: return "pending";
        case FIRST_SETUP_STORED:  return "stored";
        case FIRST_SETUP_OFF:
        default:                  return "off";
    }
}
