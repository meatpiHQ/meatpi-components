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
 * @file sleep_manager_events.c
 * @brief event_manager glue: `sleep.entering {volts, cause, wake_after_s}`
 *        (published BEFORE teardown so rules get a final MQTT/HTTP shot;
 *        the last two keys since 2026-12-01) and `sleep.state {state,
 *        volts}` transitions.
 */
#include <stdio.h>

#include "event_manager.h"

#include "sleep_manager_private.h"

const char *sm_state_name(sleep_manager_state_t st)
{
    switch (st)
    {
        case SLEEP_MANAGER_LOW_VOLTAGE:  return "low_voltage";
        case SLEEP_MANAGER_SLEEPING:     return "sleeping";
        case SLEEP_MANAGER_WAKE_PENDING: return "wake_pending";
        default:                         return "normal";
    }
}

void sm_events_register(void)
{
    static const em_key_decl_t ENTER_KEYS[] =
    {
        { "volts", EM_VAL_F64 },
        /* 2026-12-01: why (delay / critical / request / guard / test), and
           the wake time of a sleep a client asked for (0: none) */
        { "cause", EM_VAL_STR },
        { "wake_after_s", EM_VAL_I64 },
    };
    static const em_source_decl_t ENTERING =
    {
        .source = "sleep", .name = "entering",
        .description = "the device is about to power down into light "
                       "sleep; last chance for rules to publish (fired "
                       "BEFORE radios stop). cause: delay, critical, "
                       "request, guard or test",
        .keys = ENTER_KEYS, .n_keys = 3,
    };
    static const em_key_decl_t STATE_KEYS[] =
    {
        { "state", EM_VAL_STR },
        { "volts", EM_VAL_F64 },
    };
    static const em_source_decl_t STATE =
    {
        .source = "sleep", .name = "state",
        .description = "sleep ladder transition "
                       "(normal/low_voltage/sleeping/wake_pending)",
        .keys = STATE_KEYS, .n_keys = 2,
    };

    /* 2026-12-10. The source is "battery": these are what the user's rules
       are about, and the sleep manager is who reads the battery while the
       unit sleeps (battery_monitor's sampler stands still then). */
    static const em_key_decl_t LOW_KEYS[] =
    {
        { "volts", EM_VAL_F64 },
        { "level", EM_VAL_F64 },
    };
    static const em_source_decl_t LOW =
    {
        .source = "battery", .name = "low",
        .description = "the battery was under the level of the low-battery "
                       "warning for a minute (Power Saving, the warning "
                       "switched on); once per fall, awake or asleep",
        .keys = LOW_KEYS, .n_keys = 2,
    };
    static const em_key_decl_t PROTECT_KEYS[] =
    {
        { "volts", EM_VAL_F64 },
    };
    static const em_source_decl_t PROTECT =
    {
        .source = "battery", .name = "protect",
        .description = "the battery protection acted: under 11.90 V for "
                       "5 minutes; once per discharge, awake (the unit then "
                       "sleeps) or asleep",
        .keys = PROTECT_KEYS, .n_keys = 1,
    };

    (void)event_manager_declare_source(&ENTERING);
    (void)event_manager_declare_source(&STATE);
    (void)event_manager_declare_source(&LOW);
    (void)event_manager_declare_source(&PROTECT);
}

void sm_events_battery_low(float volts, float level)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "battery");
    snprintf(ev.name, sizeof(ev.name), "low");
    ev.kv[0] = em_kv_f64("volts", (double)volts);
    ev.kv[1] = em_kv_f64("level", (double)level);
    ev.n = 2;
    (void)event_manager_publish(&ev);
}

void sm_events_battery_protect(float volts)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "battery");
    snprintf(ev.name, sizeof(ev.name), "protect");
    ev.kv[0] = em_kv_f64("volts", (double)volts);
    ev.n = 1;
    (void)event_manager_publish(&ev);
}

void sm_events_entering(float volts, const char *cause, uint32_t wake_after_s)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "sleep");
    snprintf(ev.name, sizeof(ev.name), "entering");
    ev.kv[0] = em_kv_f64("volts", (double)volts);
    ev.kv[1] = em_kv_str("cause", cause);
    ev.kv[2] = em_kv_i64("wake_after_s", (int64_t)wake_after_s);
    ev.n = 3;
    (void)event_manager_publish(&ev);
}

void sm_events_state(const char *state, float volts)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "sleep");
    snprintf(ev.name, sizeof(ev.name), "state");
    ev.kv[0] = em_kv_str("state", state);
    ev.kv[1] = em_kv_f64("volts", (double)volts);
    ev.n = 2;
    (void)event_manager_publish(&ev);
}
