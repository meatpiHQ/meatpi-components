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
 * @file event_manager_status_core.c
 * @brief The status providers' table, the pure part (2026-12-15): ids,
 *        labels, readers, the `status.changed` event's shape and the edge
 *        helper the providers use so that only a real change is announced.
 *        Host-tested (host_test/main/test_status.c).
 *
 * The table is written at init (components register in their init) and only
 * read after: the count is published after the entry, so a task that asks
 * while another still registers sees whole entries only.
 */
#include <stdio.h>
#include <string.h>

#include "event_manager_private.h"

static em_status_t s_tab[EM_STATUS_MAX];
static int s_n;

static bool id_ok(const char *id)
{
    size_t n = (id != NULL) ? strlen(id) : 0;

    if (n == 0 || n >= EM_STATUS_ID_LEN)
    {
        return false;
    }
    for (size_t i = 0; i < n; i++)
    {
        char c = id[i];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
        {
            return false;
        }
    }
    return true;
}

esp_err_t em_status_add(const char *id, const char *label, em_status_read_t read)
{
    if (!id_ok(id) || label == NULL || label[0] == '\0' ||
        strlen(label) >= EM_STATUS_LABEL_LEN || read == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    int n = __atomic_load_n(&s_n, __ATOMIC_ACQUIRE);

    if (em_status_find(id) != NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (n >= EM_STATUS_MAX)
    {
        return ESP_ERR_NO_MEM;
    }

    snprintf(s_tab[n].id, sizeof(s_tab[n].id), "%s", id);
    snprintf(s_tab[n].label, sizeof(s_tab[n].label), "%s", label);
    s_tab[n].read = read;
    s_tab[n].last = 0;
    __atomic_store_n(&s_n, n + 1, __ATOMIC_RELEASE);
    return ESP_OK;
}

int em_status_count(void)
{
    return __atomic_load_n(&s_n, __ATOMIC_ACQUIRE);
}

const em_status_t *em_status_at(int i)
{
    return (i >= 0 && i < em_status_count()) ? &s_tab[i] : NULL;
}

const em_status_t *em_status_find(const char *id)
{
    for (int i = 0; id != NULL && i < em_status_count(); i++)
    {
        if (strcmp(s_tab[i].id, id) == 0)
        {
            return &s_tab[i];
        }
    }
    return NULL;
}

int em_status_index(const char *id)
{
    for (int i = 0; id != NULL && i < em_status_count(); i++)
    {
        if (strcmp(s_tab[i].id, id) == 0)
        {
            return i;
        }
    }
    return -1;
}

bool em_status_observe(int i, bool *ready)
{
    if (i < 0 || i >= em_status_count())
    {
        return false;
    }

    bool now = s_tab[i].read();

    if (ready != NULL)
    {
        *ready = now;
    }
    return event_manager_status_edge(&s_tab[i].last, now);
}

void em_status_reset(void)
{
    __atomic_store_n(&s_n, 0, __ATOMIC_RELEASE);
}

void em_status_fill(em_event_t *ev, const char *id, bool ready)
{
    memset(ev, 0, sizeof(*ev));
    snprintf(ev->source, sizeof(ev->source), "status");
    snprintf(ev->name, sizeof(ev->name), "changed");
    ev->kv[0].key = "id";
    ev->kv[0].type = EM_VAL_STR;
    snprintf(ev->kv[0].v.str, sizeof(ev->kv[0].v.str), "%s", id);
    ev->kv[1].key = "ready";
    ev->kv[1].type = EM_VAL_BOOL;
    ev->kv[1].v.b = ready;
    ev->n = 2;
}

bool event_manager_status_edge(volatile uint8_t *last, bool now)
{
    uint8_t n = now ? 1 : 0;

    return __atomic_exchange_n(last, n, __ATOMIC_ACQ_REL) != n;
}
