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
 * @file event_manager_defer.c
 * @brief PURE (host-tested): what "while the unit sleeps" means for a rule.
 *        The check of a rule's `asleep` / `wake_car` against its action's
 *        class, the gate that says whether a rule that fired runs now, is
 *        kept for a wake or is left alone, and the store of kept actions
 *        (a record a later boot reads: no pointers, an envelope with a CRC).
 *        The target half is event_manager_asleep.c. No IDF types beyond
 *        cJSON's header through the private one.
 */
#include "event_manager_private.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ---- validation -------------------------------------------------------------- */

esp_err_t em_rules_validate_asleep(const em_rule_t *rules, int count,
                                   int (*class_of)(const char *action),
                                   char *err, size_t err_len)
{
    for (int i = 0; i < count; i++)
    {
        const em_rule_t *r = &rules[i];
        int cls = class_of(r->action);

        if (cls < 0)
        {
            continue;               /* an unknown action: said elsewhere  */
        }

        if (r->wake_car && !r->asleep)
        {
            snprintf(err, err_len, "%s: wake_car needs asleep", r->name);
            return ESP_ERR_INVALID_ARG;
        }

        if (r->wake_car && cls != EM_ASLEEP_CAR)
        {
            snprintf(err, err_len, "%s: '%s' does not reach the car",
                     r->name, r->action);
            return ESP_ERR_INVALID_ARG;
        }

        if (!r->asleep)
        {
            continue;
        }

        if (cls == EM_ASLEEP_NO)
        {
            snprintf(err, err_len, "%s: '%s' cannot run while asleep",
                     r->name, r->action);
            return ESP_ERR_INVALID_ARG;
        }

        if (cls == EM_ASLEEP_CAR && !r->wake_car)
        {
            snprintf(err, err_len, "%s: '%s' reaches the car: wake_car "
                     "needed", r->name, r->action);
            return ESP_ERR_INVALID_ARG;
        }

        if (r->undo)
        {
            snprintf(err, err_len, "%s: asleep and undo are exclusive",
                     r->name);
            return ESP_ERR_INVALID_ARG;
        }
    }

    return ESP_OK;
}

/* ---- the gate ------------------------------------------------------------------ */

em_gate_t em_asleep_gate(event_manager_mode_t mode, bool car,
                         const em_rule_t *r, em_asleep_t cls, em_out_t out)
{
    if (mode == EVENT_MANAGER_AWAKE)
    {
        return EM_GATE_RUN;         /* as ever: the output is not asked   */
    }

    if (!r->asleep || cls == EM_ASLEEP_NO)
    {
        return EM_GATE_SKIP;
    }

    if (cls == EM_ASLEEP_LOCAL)
    {
        return EM_GATE_RUN;
    }

    /* NET and CAR from here on */
    if (out == EM_OUT_OFF || (cls == EM_ASLEEP_CAR && !r->wake_car))
    {
        return EM_GATE_DROP;        /* nobody would take it after a wake  */
    }

    if (mode == EVENT_MANAGER_ASLEEP)
    {
        return EM_GATE_KEEP;
    }

    /* awake only to send */
    if (cls == EM_ASLEEP_CAR && !car)
    {
        return EM_GATE_DROP;        /* this wake is not the car's         */
    }

    return (out == EM_OUT_READY) ? EM_GATE_RUN : EM_GATE_KEEP;
}

/* ---- the store of kept actions --------------------------------------------- */

static uint32_t crc32_of(const uint8_t *p, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= p[i];

        for (int b = 0; b < 8; b++)
        {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }

    return ~crc;
}

static uint32_t store_crc(const em_defer_store_t *s)
{
    return crc32_of((const uint8_t *)s->e, sizeof(s->e)) ^ s->next_seq;
}

bool em_defer_valid(const em_defer_store_t *s)
{
    return s->magic == EM_DEFER_MAGIC && s->version == EM_DEFER_VERSION &&
           s->size == sizeof(*s) && s->crc == store_crc(s);
}

void em_defer_seal(em_defer_store_t *s)
{
    s->magic = EM_DEFER_MAGIC;
    s->version = EM_DEFER_VERSION;
    s->size = (uint16_t)sizeof(*s);
    s->reserved = 0;
    s->crc = store_crc(s);
}

void em_defer_reset(em_defer_store_t *s)
{
    memset(s, 0, sizeof(*s));
    em_defer_seal(s);
}

int em_defer_count(const em_defer_store_t *s)
{
    int n = 0;

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        n += s->e[i].used ? 1 : 0;
    }

    return n;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src != NULL ? src : "");
}

int em_defer_put(em_defer_store_t *s, const char *rule, const char *action,
                 em_asleep_t cls, const char *with, const em_event_t *trigger,
                 bool *evicted)
{
    int slot = -1;
    int oldest = 0;

    if (evicted != NULL)
    {
        *evicted = false;
    }

    if (with == NULL || strlen(with) >= EM_DEFER_WITH)
    {
        return -1;
    }

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        const em_defer_entry_t *e = &s->e[i];

        if (e->used && strcmp(e->rule, rule) == 0)
        {
            slot = i;               /* the rule's own entry: the newest wins */
            break;
        }

        if (!e->used && slot < 0)
        {
            slot = i;
        }

        /* the 16-bit age wraps after 65536 kept actions: compared as a
           distance from the next one to give */
        if ((uint16_t)(s->next_seq - e->seq) >
            (uint16_t)(s->next_seq - s->e[oldest].seq))
        {
            oldest = i;
        }
    }

    if (slot < 0)
    {
        slot = oldest;

        if (evicted != NULL)
        {
            *evicted = true;
        }
    }

    em_defer_entry_t *e = &s->e[slot];
    uint8_t asks = (e->used && strcmp(e->rule, rule) == 0) ? e->asks : 0;

    memset(e, 0, sizeof(*e));
    e->used = 1;
    e->asks = asks;                 /* the rule's budget, not the firing's   */
    e->cls = (uint8_t)cls;
    e->seq = s->next_seq++;
    copy_str(e->rule, sizeof(e->rule), rule);
    copy_str(e->action, sizeof(e->action), action);
    copy_str(e->with, sizeof(e->with), with);

    if (trigger != NULL)
    {
        copy_str(e->source, sizeof(e->source), trigger->source);
        copy_str(e->name, sizeof(e->name), trigger->name);
        e->n = (trigger->n <= EM_KV_MAX) ? trigger->n : EM_KV_MAX;

        for (uint8_t k = 0; k < e->n; k++)
        {
            const em_kv_t *kv = &trigger->kv[k];
            em_defer_kv_t *d = &e->kv[k];

            copy_str(d->key, sizeof(d->key), kv->key);
            d->type = (uint8_t)kv->type;

            switch (kv->type)
            {
                case EM_VAL_F64:  d->v.f64 = kv->v.f64; break;
                case EM_VAL_I64:  d->v.i64 = kv->v.i64; break;
                case EM_VAL_BOOL: d->v.b = kv->v.b; break;
                default:
                    copy_str(d->v.str, sizeof(d->v.str), kv->v.str);
                    break;
            }
        }
    }

    em_defer_seal(s);
    return slot;
}

void em_defer_event(const em_defer_entry_t *e, em_event_t *out)
{
    memset(out, 0, sizeof(*out));
    copy_str(out->source, sizeof(out->source), e->source);
    copy_str(out->name, sizeof(out->name), e->name);
    out->n = (e->n <= EM_KV_MAX) ? e->n : EM_KV_MAX;

    for (uint8_t k = 0; k < out->n; k++)
    {
        const em_defer_kv_t *d = &e->kv[k];
        em_kv_t *kv = &out->kv[k];

        kv->key = d->key;

        switch (d->type)
        {
            case EM_VAL_F64:
                kv->type = EM_VAL_F64;
                kv->v.f64 = d->v.f64;
                break;
            case EM_VAL_I64:
                kv->type = EM_VAL_I64;
                kv->v.i64 = d->v.i64;
                break;
            case EM_VAL_BOOL:
                kv->type = EM_VAL_BOOL;
                kv->v.b = d->v.b;
                break;
            default:
                kv->type = EM_VAL_STR;
                snprintf(kv->v.str, sizeof(kv->v.str), "%.*s",
                         (int)sizeof(d->v.str) - 1, d->v.str);
                break;
        }
    }
}

void em_defer_take(em_defer_store_t *s, int slot)
{
    if (slot < 0 || slot >= EM_DEFER_MAX || !s->e[slot].used)
    {
        return;
    }

    memset(&s->e[slot], 0, sizeof(s->e[slot]));
    em_defer_seal(s);
}

static bool asks(const em_defer_entry_t *e)
{
    return e->used && !e->parked && e->asks < EM_DEFER_ASKS_MAX;
}

void em_defer_wake_end(em_defer_store_t *s, bool short_wake)
{
    bool changed = false;

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        em_defer_entry_t *e = &s->e[i];

        if (!e->used)
        {
            continue;
        }

        if (short_wake)
        {
            if (asks(e))
            {
                e->asks++;
                changed = true;
            }
        }
        else if (!e->parked || e->asks != 0)
        {
            e->parked = 1;          /* it waits for any later wake          */
            e->asks = 0;            /* another sleep: its rule's budget anew */
            changed = true;
        }
    }

    if (changed)
    {
        em_defer_seal(s);
    }
}

bool em_defer_asks(const em_defer_store_t *s, int slot)
{
    return slot >= 0 && slot < EM_DEFER_MAX && asks(&s->e[slot]);
}

void em_defer_park(em_defer_store_t *s, int slot)
{
    if (slot < 0 || slot >= EM_DEFER_MAX || !s->e[slot].used)
    {
        return;
    }

    s->e[slot].parked = 1;
    em_defer_seal(s);
}

bool em_defer_wants_wake(const em_defer_store_t *s, bool *net, bool *car)
{
    bool n = false;
    bool c = false;

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        const em_defer_entry_t *e = &s->e[i];

        if (asks(e))
        {
            c = c || e->cls == EM_ASLEEP_CAR;
            n = n || e->cls != EM_ASLEEP_CAR;
        }
    }

    if (net != NULL)
    {
        *net = n;
    }

    if (car != NULL)
    {
        *car = c;
    }

    return n || c;
}

int em_defer_refuse(em_defer_store_t *s, bool car)
{
    int given_up = 0;
    bool changed = false;

    for (int i = 0; i < EM_DEFER_MAX; i++)
    {
        em_defer_entry_t *e = &s->e[i];

        if (!asks(e) || (e->cls == EM_ASLEEP_CAR) != car)
        {
            continue;
        }

        if (car)
        {
            memset(e, 0, sizeof(*e)); /* no other wake is the car's        */
            given_up++;
        }
        else
        {
            e->parked = 1;
        }

        changed = true;
    }

    if (changed)
    {
        em_defer_seal(s);
    }

    return given_up;
}

bool em_defer_try(em_defer_store_t *s, int slot)
{
    if (slot < 0 || slot >= EM_DEFER_MAX || !s->e[slot].used ||
        s->e[slot].tries >= EM_DEFER_TRIES_MAX)
    {
        return false;
    }

    s->e[slot].tries++;
    em_defer_seal(s);
    return true;
}

int em_kept_ticket(const em_defer_store_t *s, int slot)
{
    return (slot >= 0 && slot < EM_DEFER_MAX && s->e[slot].used)
               ? (int)(((uint32_t)s->e[slot].seq << 8) | (uint32_t)slot)
               : EM_KEPT_NONE;
}

bool em_kept_is(const em_defer_store_t *s, int ticket, int *slot)
{
    int i = ticket & 0xFF;

    if (ticket < 0 || i >= EM_DEFER_MAX)
    {
        return false;
    }

    *slot = i;                      /* the slot's "running" mark is its own */
    return s->e[i].used && s->e[i].seq == (uint16_t)((uint32_t)ticket >> 8);
}
