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
 * @file button_manager_press.c
 * @brief Pure press-tracking state machine (host-tested): count
 *        consecutive held ticks, report the long-press exactly once per
 *        press, re-arm on release; the short press at its release
 *        (2026-12-05). No GPIO, no RTOS.
 */
#include "button_manager_private.h"

void btn_press_reset(btn_press_t *p)
{
    p->held_ticks = 0;
    p->fired = false;
}

bool btn_press_step(btn_press_t *p, bool pressed, uint32_t hold_ticks)
{
    if (!pressed)
    {
        btn_press_reset(p); /* release re-arms */
        return false;
    }

    if (p->fired)
    {
        return false; /* still held past the trigger: one shot only */
    }

    p->held_ticks++;

    if (p->held_ticks >= hold_ticks)
    {
        p->fired = true;
        return true;
    }

    return false;
}

btn_event_t btn_press_event(btn_press_t *p, bool pressed, uint32_t hold_ticks,
                            uint32_t short_min, uint32_t short_max)
{
    if (!pressed)
    {
        uint32_t held = p->held_ticks;
        bool fired = p->fired;

        btn_press_reset(p); /* release re-arms */
        return (!fired && held >= short_min && held <= short_max)
                   ? BTN_EVENT_SHORT : BTN_EVENT_NONE;
    }

    return btn_press_step(p, true, hold_ticks) ? BTN_EVENT_LONG : BTN_EVENT_NONE;
}
