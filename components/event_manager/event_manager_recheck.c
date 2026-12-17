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
 * @file event_manager_recheck.c
 * @brief The dispatcher's pass between events, once every EM_RECHECK_US
 *        (out of event_manager.c on 2026-12-11 for the 700-line rule): an
 *        owner's request to apply the active while rules again, the undo
 *        of an active while rule whose live values no longer hold or whose
 *        hold ran out, and a while rule that was let go for a stale value
 *        taking hold again. The decisions are pure (event_manager_eval.c,
 *        host-tested); this file runs the actions. Dispatcher only.
 */
#include <string.h>

#include "esp_timer.h"

#include "event_manager_private.h"

void em_recheck_pass(void)
{
    const em_rule_t *rules = em_settings_rules();
    char again[EM_NAME_LEN];
    int64_t since_us = 0;

    /* the hint is cleared here whatever the mode: an edge that happened asleep
       is found by the first pass awake (the last value did not move) */
    if (em_asleep_mode(NULL) != EVENT_MANAGER_AWAKE)
    {
        (void)em_status_take_dirty();
    }

    /* not while the unit sleeps or is awake only to send: a rule without
       `asleep` is not looked at then, and one with it has no undo. A
       request to apply again waits for the unit to be awake too (it is
       taken here, and not before: taking it consumes it) */
    if (em_asleep_mode(NULL) != EVENT_MANAGER_AWAKE)
    {
        return;
    }

    /* status providers: what changed since the last second (2026-12-15) */
    em_status_poll();

    /* an owner reset what its active while rules set (new AutoPID tables):
       their action again (2026-12-03), unless a rule fired since the
       request: it did it on the new tables already (a hold counts once) */
    if (em_reapply_take(again, sizeof(again), &since_us))
    {
        for (int r = 0; r < em_rule_count(); r++)
        {
            const em_rule_state_t *st = em_rule_state(r);

            if (rules[r].enabled && rules[r].undo && st->active &&
                st->last_fired_us < since_us &&
                strcmp(rules[r].action, again) == 0)
            {
                (void)em_run_action(&rules[r], r, &st->last_ev, false);
            }
        }
    }

    for (int r = 0; r < em_rule_count() &&
                    em_asleep_mode(NULL) == EVENT_MANAGER_AWAKE; r++)
    {
        em_rule_state_t *st = em_rule_state_rw(r);
        int64_t now = esp_timer_get_time();

        if (em_rule_recheck(&rules[r], st, now, em_value_resolve))
        {
            (void)em_run_action(&rules[r], r, &st->last_ev, true);
        }
        else if (em_rule_rearm(&rules[r], st, now, em_value_resolve) &&
                 em_run_action(&rules[r], r, &st->last_ev, false))
        {
            /* let go for a stale value, and the value is back as it was:
               no event tells (a value is announced when it changes) */
            em_rule_applied(&rules[r], st);
        }
    }
}
