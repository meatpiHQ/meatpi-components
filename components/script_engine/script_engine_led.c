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
 * @file script_engine_led.c
 * @brief led(r, g, b[, mode]) and led_clear() for scripts (2026-12-15).
 *
 * The same thing as the rule actions led.indicate / led.clear
 * (led_manager_events.c): the ALERT slot of the LED arbiter, never the
 * STATUS or CRITICAL ones. Modes: "solid" (default),
 * "off", "blink_slow", "blink_fast". r, g, b are integers 0..255; anything
 * else raises led_error. Returns true, or nil when the LED refused.
 */
#include "berry.h"

#include "led_manager.h"

#include "script_engine_led_core.h"
#include "script_engine_private.h"

static const led_manager_mode_t MODES[] =
{
    [SE_LED_SOLID] = LED_MANAGER_SOLID,
    [SE_LED_OFF] = LED_MANAGER_OFF,
    [SE_LED_BLINK_SLOW] = LED_MANAGER_BLINK_SLOW,
    [SE_LED_BLINK_FAST] = LED_MANAGER_BLINK_FAST,
};

static void push_result(bvm *vm, esp_err_t err)
{
    if (err == ESP_OK)
    {
        be_pushbool(vm, true);
    }
    else
    {
        be_pushnil(vm);
    }
}

/* led(r, g, b[, mode]) */
static int b_led(bvm *vm)
{
    se_check_budget(vm);

    int top = be_top(vm);

    if (top < 3 || top > 4 || !be_isint(vm, 1) || !be_isint(vm, 2) ||
        !be_isint(vm, 3) || (top == 4 && !be_isstring(vm, 4)))
    {
        be_raise(vm, "led_error", "led(r, g, b[, mode]): integers 0..255 and "
                                  "an optional mode word");
    }

    se_led_mode_t mode;
    const char *why = se_led_check(be_toint(vm, 1), be_toint(vm, 2),
                                   be_toint(vm, 3),
                                   top == 4 ? be_tostring(vm, 4) : NULL, &mode);

    if (why != NULL)
    {
        be_raise(vm, "led_error", why);
    }

    led_manager_state_t st =
    {
        .mode = MODES[mode],
        .r = (uint8_t)be_toint(vm, 1),
        .g = (uint8_t)be_toint(vm, 2),
        .b = (uint8_t)be_toint(vm, 3),
    };

    push_result(vm, led_manager_set(LED_MANAGER_PRIO_ALERT, &st));
    be_return(vm);
}

/* led_clear() */
static int b_led_clear(bvm *vm)
{
    se_check_budget(vm);
    push_result(vm, led_manager_clear(LED_MANAGER_PRIO_ALERT));
    be_return(vm);
}

static void reg(bvm *vm, const char *name, bntvfunc f)
{
    be_pushntvfunction(vm, f);
    be_setglobal(vm, name);
    be_pop(vm, 1);
}

void se_led_bindings_register(bvm *vm)
{
    reg(vm, "led", b_led);
    reg(vm, "led_clear", b_led_clear);
}
