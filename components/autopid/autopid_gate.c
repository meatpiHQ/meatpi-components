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
 * @file autopid_gate.c
 * @brief The groups' gates on the poller task (autopid_gate.h): stepped on
 *        every loop over the cache's values, logged when one moves, and
 *        shown in GET /api/autopid.
 */
#include "autopid_gate.h"

#include "esp_log.h"
#include "esp_timer.h"

#include "autopid_park_hs.h"
#include "autopid_private.h"

static const char *TAG = "autopid";

bool ap_gate_poll(bool *quiet)
{
    int64_t now = esp_timer_get_time();
    bool shut = false;

    ap_core_lock();

    const ap_config_t *cfg = ap_core_config();
    ap_sched_t *st = ap_core_sched();

    for (int g = 0; g < cfg->n_groups; g++)
    {
        uint8_t gate = cfg->groups[g].gate;

        if (gate == 0 || gate > AP_MAX_GATES)
        {
            continue;
        }

        const ap_gate_t *w = &cfg->gates[gate - 1];
        ap_gate_run_t *run = &st->gate[gate - 1];

        if (ap_gate_step(w, run, ap_gate_holds(w, ap_cache_get, now), now))
        {
            /* the group's name only: a value may be a position or a door */
            ESP_LOGI(TAG, "group '%s': %s", cfg->groups[g].name,
                     run->open ? "its when holds, polling"
                               : "its when stopped holding, shut");
        }

        shut |= !run->open && st->group_enabled[g];
    }

    /* quiet: no row the chip asks on the car's bus or through it on another.
       A filter of another bus only listens (the park feeds it), and one of
       the car's bus that the CAN controller feeds needs no chip */
    *quiet = true;

    for (int i = 0; i < cfg->n_pids + cfg->n_filters && *quiet; i++)
    {
        ap_row_class_t c = ap_sched_entry_class(cfg, i);

        if ((c == AP_CLASS_CHIP || c == AP_CLASS_CHIP_BUS) &&
            ap_sched_entry_enabled(st, cfg, i) &&
            (i < cfg->n_pids || !ap_hs_takes(&cfg->filters[i - cfg->n_pids])))
        {
            *quiet = false;
        }
    }

    ap_core_unlock();
    return shut;
}

void ap_gate_json(cJSON *group, int g)
{
    const ap_config_t *cfg = ap_core_config();
    uint8_t gate = cfg->groups[g].gate;

    if (gate == 0 || gate > AP_MAX_GATES)
    {
        return;
    }

    const ap_gate_run_t *run = &ap_core_sched()->gate[gate - 1];
    cJSON *o = cJSON_AddObjectToObject(group, "gate");

    if (o != NULL)
    {
        cJSON_AddBoolToObject(o, "open", run->open);
        /* -1: no change since the tables were loaded (shut since then) */
        cJSON_AddNumberToObject(o, "for_s",
                                (run->since_us == 0)
                                    ? -1
                                    : (double)((esp_timer_get_time() -
                                                run->since_us) / 1000000));
    }
}
