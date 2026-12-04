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
 * @file autopid_park_poller.c
 * @brief The poller task's two steps of the park (autopid_park.h): each
 *        loop's decision and the idle wait, parked or not. Out of
 *        autopid_poller.c 2026-12-02 (700-line rule, after beta.17's
 *        keep-awake lease); behaviour unchanged.
 */
#include "autopid_park.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dev_status_manager.h"

#include "autopid_bus.h"
#include "autopid_park_hs.h"
#include "autopid_poller.h"
#include "autopid_private.h"
#include "autopid_transport.h"

bool ap_park_step(ap_park_in_t *in, bool was_parked, bool base_owed,
                  void (*base_back)(bool now), bool *bus_out)
{
    if (!ap_park_on() && !was_parked)
    {
        return false;
    }

    in->enabled = ap_core_enabled();
    in->pause_all = ap_settings_pause_all();
    in->sleeping = (dev_status_manager_get() & DEV_STATUS_BIT_SLEEP) != 0;
    in->waiters = ap_be()->waiters != NULL && ap_be()->waiters() > 0;

    if (!was_parked && base_owed && (in->paused_voltage || in->quiet) &&
        !in->client && !in->busy)
    {
        base_back(true); /* an app's ATS0 etc.: the baseline first */
    }

    bool parked = ap_park_update(in);

    if (was_parked && !parked)
    {
        /* left on that bus (not after a hand-over): home as after a row */
        *bus_out = (ap_bus_now() != AP_BUS_OBD);
    }
    else if (!parked && ap_park_left_bus())
    {
        *bus_out = true; /* a start that failed half way (2026-12-02) */
    }

    return parked;
}

void ap_park_idle(bool parked, uint32_t ticks, ap_param_t *scratch,
                  bool *turn)
{
    if (!parked)
    {
        dev_status_manager_set(DEV_STATUS_BIT_AUTOPID_IDLE);

        if (*turn)
        {
            ap_be()->turn_end(); /* an app never waits for an idle poller */
            *turn = false;
        }

        ulTaskNotifyTake(pdTRUE, ticks);
        return;
    }

    dev_status_manager_clear(DEV_STATUS_BIT_AUTOPID_IDLE);

    if (!*turn && ap_be()->turn_begin != NULL)
    {
        *turn = ap_be()->turn_begin(AP_CLIENT_YIELD_MS);
    }

    (void)ap_park_listen(ticks, scratch, *turn);
}

bool ap_park_quiet(bool *groups_off)
{
    bool quiet = true;

    *groups_off = false;
    ap_core_lock();

    const ap_config_t *cfg = ap_core_config();
    const ap_sched_t *st = ap_core_sched();

    for (int i = 0; i < cfg->n_pids + cfg->n_filters; i++)
    {
        ap_row_class_t c = ap_sched_entry_class(cfg, i);
        bool chip = (c == AP_CLASS_CHIP || c == AP_CLASS_CHIP_BUS) &&
                    (i < cfg->n_pids ||
                     !ap_hs_takes(&cfg->filters[i - cfg->n_pids]));

        if (!chip)
        {
            continue;
        }

        if (ap_sched_entry_enabled(st, cfg, i))
        {
            quiet = false;
            break;
        }

        int g = (i < cfg->n_pids) ? cfg->pids[i].group
                                  : cfg->filters[i - cfg->n_pids].group;

        if (g >= 0 && g < cfg->n_groups && !st->group_enabled[g])
        {
            *groups_off = true;
        }
    }

    ap_core_unlock();
    return quiet;
}
