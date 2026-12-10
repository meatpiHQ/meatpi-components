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
 * @file event_manager_asleep.c
 * @brief Rules while the unit sleeps (2026-12-10), the target half: the mode
 *        the sleep manager sets, what a rule with `asleep` does in it, the
 *        store of actions kept for a wake and their delivery after one.
 *        The decisions are pure (event_manager_defer.c, host-tested).
 *
 * Asleep every output is off, so an action that needs the network or the
 * car cannot run: its rendered `with` and its trigger are kept in PSRAM
 * .noinit (a wake is a restart) and the wake hook is asked. After the wake
 * the dispatcher runs each kept action once its output is ready, one
 * attempt per boot in a short wake. The store is touched under s_lock by
 * the dispatcher, the workers and the task that sets the mode.
 *
 * What bounds it: three wakes for what a rule has undelivered (a newer
 * firing inherits the wakes spent), EM_DEFER_TRIES_MAX runs that fail, and
 * a kept action whose rule is gone, switched off or another by now is
 * given up.
 */
#include "event_manager.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "event_manager_private.h"

static const char *TAG = "event_manager";

/* awake as on any day, an action that failed is tried again this often */
#define EM_KEPT_RETRY_US (60 * 1000000LL)
/* a planned restart waits this long for a change of the store to end */
#define EM_RESTART_WAIT_MS 200

static em_defer_store_t s_store EXT_RAM_NOINIT_ATTR;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;               /* internal object    */

static volatile uint8_t s_mode;                    /* event_manager_mode_t */
static volatile bool s_car;
static volatile bool s_dispatching;
static event_manager_wake_fn_t s_wake;
static int s_asleep_rules;

/* a bit per slot, under s_lock: the attempt of this boot was made / runs */
static uint8_t s_tried;
static uint8_t s_running;
static int64_t s_retry_us;
static uint16_t s_warned;           /* a bit per rule: "not kept" was said */
/* the trigger keys of a kept action on its way: the event of a job points
   here, not into the store (a newer firing may take the entry meanwhile).
   Written by the pump when a slot's run begins, and no run of a slot begins
   while one is on its way. */
static char s_keys[EM_DEFER_MAX][EM_KV_MAX][EM_KEY_LEN] EXT_RAM_BSS_ATTR;
static uint32_t s_kept;
static uint32_t s_sent;
static uint32_t s_dropped;

/** Push the store out to PSRAM so that it survives the wake's restart. */
static void commit(void)
{
    (void)esp_cache_msync(&s_store, sizeof(s_store),
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                          ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

void em_asleep_boot(void)
{
    if (s_lock != NULL)
    {
        return;
    }

    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);

    if (!em_defer_valid(&s_store))
    {
        /* a cold start or another layout says nothing; a record of this
           layout that fails its check had something in it */
        if (s_store.magic == EM_DEFER_MAGIC &&
            s_store.version == EM_DEFER_VERSION)
        {
            ESP_LOGW(TAG, "the actions kept for a wake are lost (their "
                     "record did not pass its check)");
        }

        em_defer_reset(&s_store);
        commit();
        return;
    }

    int n = em_defer_count(&s_store);

    if (n > 0)
    {
        ESP_LOGI(TAG, "%d action(s) kept while the unit slept wait to be "
                 "run", n);
    }
}

event_manager_mode_t em_asleep_mode(bool *car)
{
    if (car != NULL)
    {
        *car = s_car;
    }

    return (event_manager_mode_t)s_mode;
}

void em_asleep_count_rules(int n)
{
    s_asleep_rules = n;
}

void em_asleep_dispatching(bool on)
{
    s_dispatching = on;
}

void event_manager_set_wake_hook(event_manager_wake_fn_t fn)
{
    s_wake = fn;
}

bool event_manager_asleep_busy(void)
{
    return s_asleep_rules > 0 && (s_dispatching || em_events_waiting() > 0);
}

bool event_manager_deferred_pending(void)
{
    /* an action on a worker is still on its way out, or an event waits
       that a rule with `asleep` may answer (what that action published: a
       second rule reports the reply of a request to the chip) */
    bool pending = em_jobs_active() > 0 ||
                   (s_asleep_rules > 0 &&
                    (s_dispatching || em_events_waiting() > 0));

    if (s_lock == NULL)
    {
        /* asked before the engine has started (the sleep task comes up
           first): what an earlier boot kept still waits for its run */
        return pending || (em_defer_valid(&s_store) &&
                           em_defer_count(&s_store) > 0);
    }

    lock();

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        uint8_t bit = (uint8_t)(1u << i);

        if (s_store.e[i].used && ((s_running & bit) || !(s_tried & bit)))
        {
            pending = true;
        }
    }

    unlock();
    return pending;
}

void em_asleep_stats(event_manager_stats_t *out)
{
    out->mode = s_mode;
    out->asleep_rules = (uint8_t)s_asleep_rules;
    out->kept = s_kept;
    out->kept_sent = s_sent;
    out->kept_dropped = s_dropped;
    out->kept_now = 0;

    if (s_lock != NULL)
    {
        lock();
        out->kept_now = (uint8_t)em_defer_count(&s_store);
        unlock();
    }
}

/** Ask for a wake on account of one kept action. A refusal is the battery
 *  guard's: an action for the car is given up, one for the network waits
 *  for any later wake and asks no more. */
static void ask_wake(int slot, bool car, const char *rule)
{
    if (s_wake == NULL || s_wake(car, rule) != ESP_ERR_NOT_ALLOWED)
    {
        return;
    }

    lock();

    if (car)
    {
        em_defer_take(&s_store, slot);
        s_dropped++;
    }
    else
    {
        em_defer_park(&s_store, slot);
    }

    commit();
    unlock();
    ESP_LOGD(TAG, "%s: no wake at this battery voltage: %s", rule,
             car ? "not run" : "kept for the next wake");
}

void event_manager_set_mode(event_manager_mode_t mode, bool car)
{
    event_manager_mode_t was = (event_manager_mode_t)s_mode;

    s_car = car;
    s_mode = (uint8_t)mode;

    if (mode != EVENT_MANAGER_ASLEEP || was == EVENT_MANAGER_ASLEEP ||
        s_lock == NULL)
    {
        return;
    }

    /* a wake is over: what it left behind */
    bool net = false;
    bool for_car = false;

    lock();
    em_defer_wake_end(&s_store, was == EVENT_MANAGER_SHORT_WAKE);
    commit();
    (void)em_defer_wants_wake(&s_store, &net, &for_car);

    int left = em_defer_count(&s_store);

    unlock();

    if (s_asleep_rules > 0 || left > 0)
    {
        ESP_LOGI(TAG, "asleep: %d rule(s) may run, %d kept action(s) wait "
                 "for a wake", s_asleep_rules, left);
    }

    /* the car and the network are asked for apart: a battery too low for
       the car may still carry a wake that only sends */
    for (int car = 1; car >= 0 && s_wake != NULL; car--)
    {
        if (!(car ? for_car : net) ||
            s_wake(car != 0, "a kept action") != ESP_ERR_NOT_ALLOWED)
        {
            continue;
        }

        lock();
        s_dropped += (uint32_t)em_defer_refuse(&s_store, car != 0);
        commit();
        unlock();
    }
}

void event_manager_before_restart(void)
{
    /* taken and kept: whoever was changing the store is through, and its
       sync with it; nobody begins another change before the restart */
    if (s_lock != NULL)
    {
        (void)xSemaphoreTake(s_lock, pdMS_TO_TICKS(EM_RESTART_WAIT_MS));
    }
}

void em_asleep_keep(const em_rule_t *rule, const em_action_t *action,
                    cJSON *with, const em_event_t *ev)
{
    char *text = cJSON_PrintUnformatted(with);
    const char *why = (text == NULL) ? "no memory" : "its rendered `with` "
                                                     "is too long";
    bool evicted = false;
    bool ask = false;
    int slot = -1;

    cJSON_Delete(with);

    if (text != NULL && s_lock != NULL)
    {
        lock();
        slot = em_defer_put(&s_store, rule->name, action->name,
                            action->asleep, text, ev, &evicted);

        if (slot >= 0)
        {
            uint8_t bit = (uint8_t)(1u << slot);

            s_tried &= (uint8_t)~bit;  /* a new firing: a new attempt     */
            s_kept++;
            s_dropped += evicted ? 1u : 0u;
            ask = em_defer_asks(&s_store, slot);
            commit();
        }

        unlock();
    }

    cJSON_free(text);

    if (slot < 0)
    {
        /* W once per rule and boot: asleep the rule may fire every minute */
        int r = (int)(rule - em_settings_rules());
        uint16_t bit = (r >= 0 && r < EM_RULES_MAX) ? (uint16_t)(1u << r) : 0;

        s_dropped++;
        ESP_LOG_LEVEL_LOCAL((s_warned & bit) ? ESP_LOG_DEBUG : ESP_LOG_WARN,
                            TAG, "%s: not kept for a wake (%s, %d bytes at "
                            "most)", rule->name, why, EM_DEFER_WITH - 1);
        s_warned |= bit;
        return;
    }

    ESP_LOGD(TAG, "%s: %s kept for a wake", rule->name, action->name);

    /* the wakes of this rule's undelivered action may be spent: then it
       waits for any later wake and asks for none */
    if (ask && s_mode == EVENT_MANAGER_ASLEEP)
    {
        ask_wake(slot, action->asleep == EM_ASLEEP_CAR, rule->name);
    }
}

bool em_asleep_fire(const em_rule_t *rule, int r, em_rule_state_t *st,
                    const em_event_t *ev, const char *selector, int64_t now_us,
                    event_manager_mode_t mode, bool car, bool *suppressed)
{
    if (em_rule_decide_min(rule, st, ev, selector, now_us, em_value_resolve,
                           suppressed, EM_ASLEEP_GAP_MS) != EM_STEP_RUN)
    {
        return false;
    }

    const em_action_t *action = em_find_action(rule->action);

    if (action == NULL)
    {
        return false;
    }

    em_out_t out = (action->output != NULL) ? action->output() : EM_OUT_READY;
    em_gate_t gate = em_asleep_gate(mode, car, rule, action->asleep, out);

    if (gate == EM_GATE_SKIP || gate == EM_GATE_DROP)
    {
        s_dropped += (gate == EM_GATE_DROP) ? 1u : 0u;
        return false;
    }

    cJSON *with = em_render_action(rule, ev, false);

    if (with == NULL)
    {
        return false;
    }

    /* the action learns that the unit sleeps (the logger lets such a row
       past its closed intake); the engine's word, not the rule's: the
       render took a key of that name out */
    cJSON_AddBoolToObject(with, "asleep", true);

    if (gate == EM_GATE_KEEP)
    {
        em_asleep_keep(rule, action, with, ev);
        return true;
    }

    return em_exec_action(action, with, ev, r, EM_KEPT_NONE);
}

void em_asleep_done(int ticket, bool ok)
{
    int slot = -1;

    if (ticket < 0 || s_lock == NULL)
    {
        return;
    }

    lock();

    /* the entry it ran for, unless a newer firing has the slot by now:
       that one is not this run's to take */
    bool same = em_kept_is(&s_store, ticket, &slot);

    if (slot >= 0)
    {
        s_running &= (uint8_t)~(1u << slot);
    }

    s_sent += ok ? 1u : 0u;

    if (ok && same)
    {
        em_defer_take(&s_store, slot);
        commit();
    }

    unlock();
}

/* the index of a rule by its name, for the per-rule counters; -1 = gone */
static int rule_index(const char *name)
{
    for (int r = 0; r < em_rule_count(); r++)
    {
        if (strcmp(em_rule_name(r), name) == 0)
        {
            return r;
        }
    }

    return -1;
}

/* settings apply at a boot, and a wake is a boot: the rule of a kept action
   may be gone, switched off, without `asleep` or with another action now */
static bool rule_stands(const em_defer_entry_t *e)
{
    int r = rule_index(e->rule);
    const em_rule_t *rule = (r >= 0) ? &em_settings_rules()[r] : NULL;

    return rule != NULL && rule->enabled && rule->asleep &&
           strcmp(rule->action, e->action) == 0;
}

void em_asleep_pump(void)
{
    event_manager_mode_t mode = (event_manager_mode_t)s_mode;

    if (mode == EVENT_MANAGER_ASLEEP || s_lock == NULL)
    {
        return;
    }

    int64_t now = esp_timer_get_time();

    for (int slot = 0; slot < EM_DEFER_MAX; slot++)
    {
        uint8_t bit = (uint8_t)(1u << slot);
        const em_action_t *action = NULL;
        cJSON *with = NULL;
        em_event_t ev;
        char rule[EM_NAME_LEN];
        int ticket = EM_KEPT_NONE;
        bool first = false;

        lock();

        /* a day awake has time: what failed is tried again */
        if (mode == EVENT_MANAGER_AWAKE && s_tried != 0 &&
            now - s_retry_us >= EM_KEPT_RETRY_US)
        {
            s_retry_us = now;
            s_tried = 0;
        }

        em_defer_entry_t *e = &s_store.e[slot];

        if (e->used && !((s_tried | s_running) & bit))
        {
            action = em_find_action(e->action);

            em_out_t out = (action != NULL && action->output != NULL)
                               ? action->output() : EM_OUT_READY;
            /* an action for the car runs in the short wake that was
               granted for it and in no other wake */
            bool stale = action == NULL || out == EM_OUT_OFF ||
                         !rule_stands(e) ||
                         (e->cls == EM_ASLEEP_CAR &&
                          !(mode == EVENT_MANAGER_SHORT_WAKE && s_car));

            if (stale)
            {
                ESP_LOGD(TAG, "%s: kept %s given up", e->rule, e->action);
                em_defer_take(&s_store, slot);
                s_dropped++;
                commit();
                action = NULL;
            }
            else if (out == EM_OUT_WAIT)
            {
                action = NULL;      /* asked again on the next pass      */
            }
            else if (!em_defer_try(&s_store, slot))
            {
                ESP_LOGW(TAG, "%s: kept %s given up after %d tries", e->rule,
                         e->action, EM_DEFER_TRIES_MAX);
                em_defer_take(&s_store, slot);
                s_dropped++;
                commit();
                action = NULL;
            }
            else
            {
                /* the try is counted before it runs: an action that takes
                   the unit down is not run at every boot for good */
                commit();
                first = e->tries == 1;
                with = cJSON_Parse(e->with);
                em_defer_event(e, &ev);

                for (uint8_t k = 0; k < ev.n; k++)
                {
                    snprintf(s_keys[slot][k], EM_KEY_LEN, "%s",
                             ev.kv[k].key);
                    ev.kv[k].key = s_keys[slot][k];
                }

                snprintf(rule, sizeof(rule), "%s", e->rule);
                ticket = em_kept_ticket(&s_store, slot);
                s_tried |= bit;
                s_retry_us = now;

                if (with != NULL)
                {
                    s_running |= bit;
                }
                else
                {
                    action = NULL;  /* no memory: the next wake's turn   */
                }
            }
        }

        unlock();

        if (action != NULL)
        {
            ESP_LOG_LEVEL_LOCAL(first ? ESP_LOG_INFO : ESP_LOG_DEBUG, TAG,
                                "%s: running %s, kept while the unit slept",
                                rule, action->name);
            (void)em_exec_action(action, with, &ev, rule_index(rule), ticket);
        }
    }
}
