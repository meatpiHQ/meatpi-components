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
 * @file event_manager_status.c
 * @brief Status providers (2026-12-15): the glue over the pure table
 *        (event_manager_status_core.c).
 *
 * A component registers a yes/no state of its own (event_manager_register_
 * status) and calls event_manager_status_changed() on every edge. The core
 * knows no provider: an add-on that is not built in has no entry. The
 * pieces the rules see:
 *   - the pull value `status.<id>` ("true"/"false"), one prefix registered
 *     here for all of them: `${status.wifi}` in a `when` or a template;
 *   - the event `status.changed {id, ready}`: ONE rule triggers on every
 *     provider;
 *   - GET /api/events/status: [{id, label, ready}] for the UI's pickers.
 * The source and the prefix are declared by event_manager_init, because the
 * registries are not locked: a lazy declare from the first reporting task
 * would race the other declarers. Publishing copies into the queue and never
 * blocks: any task, not ISRs.
 *
 * Edges (2026-12-15): ONE writer. The dispatcher's pass (once a second, and
 * within half a second after a provider's event_manager_status_changed hint)
 * reads every provider (em_status_poll) and announces what differs from the
 * last value it announced, so a provider with no change callback (a fix that
 * ages out, a link or car source) is announced too, and the state after boot
 * is defined (a provider that is on at boot announces its first reading). The
 * provider's call only sets a hint: it never reads, compares or publishes, so
 * it cannot race the pass and puts nothing on its caller's stack. A publish
 * that fails restores the old last value: the next pass announces the edge. The
 * observer (the LED) is told after each announced edge.
 */
#include <stdio.h>
#include <string.h>

#include "event_manager_private.h"

#define STATUS_PREFIX "status."

static esp_err_t read_status(const char *name, char *out, size_t len)
{
    const em_status_t *s = NULL;

    if (name != NULL && strncmp(name, STATUS_PREFIX, 7) == 0)
    {
        s = em_status_find(name + 7);
    }
    if (s == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    snprintf(out, len, "%s", s->read() ? "true" : "false");
    return ESP_OK;
}

void em_status_declare(void)
{
    static const em_key_decl_t KEYS[] =
    {
        { "id", EM_VAL_STR },
        { "ready", EM_VAL_BOOL },
    };
    static const em_source_decl_t CHANGED =
    {
        .source = "status", .name = "changed",
        .description = "a status provider changed (Wi-Fi, VPN, USB, MQTT, ...); "
                       "{id} names it, {ready} is its state now",
        .keys = KEYS, .n_keys = 2,
    };

    (void)event_manager_declare_source(&CHANGED);
    (void)event_manager_register_value(STATUS_PREFIX, read_status);
}

esp_err_t event_manager_register_status(const char *id, const char *label,
                                        em_status_read_t read)
{
    return em_status_add(id, label, read);
}

static void (*s_observer)(void);

void event_manager_set_status_observer(void (*fn)(void))
{
    s_observer = fn;
}

/* a provider says "look again": a hint and nothing else. The read, the
   comparison and the publish belong to the dispatcher's pass (em_status_poll)
   alone, so two tasks never race on the last value and no provider callback
   (the Wi-Fi event task, the NimBLE host) carries an event on its stack */
void event_manager_status_changed(const char *id)
{
    if (em_status_index(id) >= 0)
    {
        em_status_mark_dirty();
    }
}

/* dispatcher only. A failed publish puts the old last value back: the edge is
   found again at the next pass, not lost */
static void announce(int i)
{
    bool ready = false;

    if (em_status_observe(i, &ready))
    {
        em_event_t ev;

        em_status_fill(&ev, em_status_at(i)->id, ready);
        if (event_manager_publish(&ev) != ESP_OK)
        {
            em_status_unobserve(i, ready);
            return;
        }
        if (s_observer != NULL)
        {
            s_observer();
        }
    }
}

void em_status_poll(void)
{
    (void)em_status_take_dirty();   /* taken first: a hint left now is kept */
    for (int i = 0; i < em_status_count(); i++)
    {
        announce(i);
    }
}

cJSON *em_core_status_json(void)
{
    cJSON *arr = cJSON_CreateArray();

    for (int i = 0; arr != NULL && i < em_status_count(); i++)
    {
        const em_status_t *s = em_status_at(i);
        cJSON *o = cJSON_CreateObject();

        if (o == NULL)
        {
            cJSON_Delete(arr);
            return NULL;
        }
        cJSON_AddStringToObject(o, "id", s->id);
        cJSON_AddStringToObject(o, "label", s->label);
        cJSON_AddBoolToObject(o, "ready", s->read());
        cJSON_AddItemToArray(arr, o);
    }
    return arr;
}

esp_err_t event_manager_eval_when(const cJSON *when, bool *out, char *err,
                                  size_t err_len)
{
    return em_eval_when(when, em_value_resolve, out, err, err_len);
}
