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
 * @file event_manager_eval.c
 * @brief PURE rule evaluation (host-tested): `match` equality pre-filter,
 *        the `when` condition list (AND; ==/!=/>/>=/</<=/changed/contains)
 *        over trigger fields AND live values (`value:"${...}"`, rendered
 *        through the caller's resolver), the while-rule transition
 *        (em_rule_step) and its between-events live re-check
 *        (em_rule_recheck), cooldown arithmetic. Parsing lives in
 *        event_manager_rules.c. No IDF types beyond cJSON; time is a
 *        caller-supplied 64-bit µs.
 */
#include "event_manager_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const em_kv_t *em_event_get(const em_event_t *ev, const char *key)
{
    for (uint8_t i = 0; i < ev->n && i < EM_KV_MAX; i++)
    {
        if (ev->kv[i].key != NULL && strcmp(ev->kv[i].key, key) == 0)
        {
            return &ev->kv[i];
        }
    }

    return NULL;
}

/** kv as a number (bools 0/1); false when it is a string. */
static bool kv_num(const em_kv_t *kv, double *out)
{
    switch (kv->type)
    {
        case EM_VAL_F64:  *out = kv->v.f64;            return true;
        case EM_VAL_I64:  *out = (double)kv->v.i64;    return true;
        case EM_VAL_BOOL: *out = kv->v.b ? 1 : 0;      return true;
        default:                                        return false;
    }
}

static bool operand_equals_kv(const em_operand_t *o, const em_kv_t *kv)
{
    double n;

    if (o->is_num)
    {
        return kv_num(kv, &n) && n == o->num;
    }

    return kv->type == EM_VAL_STR && strcmp(kv->v.str, o->str) == 0;
}

bool em_rule_match(const em_rule_t *r, const em_event_t *ev)
{
    for (uint8_t i = 0; i < r->n_match; i++)
    {
        const em_kv_t *kv = em_event_get(ev, r->match[i].key);

        if (kv == NULL || !operand_equals_kv(&r->match[i], kv))
        {
            return false;
        }
    }

    return true;
}

static bool when_holds(const em_when_t *c, const em_kv_t *kv,
                       em_rule_state_t *st, int slot)
{
    double n;

    switch (c->op)
    {
        case EM_OP_EQ:
            return operand_equals_kv(&c->val, kv);
        case EM_OP_NE:
            return !operand_equals_kv(&c->val, kv);
        case EM_OP_GT:
            return kv_num(kv, &n) && n > c->val.num;
        case EM_OP_GE:
            return kv_num(kv, &n) && n >= c->val.num;
        case EM_OP_LT:
            return kv_num(kv, &n) && n < c->val.num;
        case EM_OP_LE:
            return kv_num(kv, &n) && n <= c->val.num;
        case EM_OP_CONTAINS:
            return kv->type == EM_VAL_STR && !c->val.is_num &&
                   strstr(kv->v.str, c->val.str) != NULL;
        case EM_OP_CHANGED:
        {
            if (st == NULL)
            {
                return false;   /* no slots to compare against       */
            }

            /* differs from the previous match-passing occurrence; the
               first one counts as changed (slot invalid) */
            bool is_num = kv_num(kv, &n);
            bool changed;

            if (!st->last[slot].valid)
            {
                changed = true;
            }
            else if (is_num != st->last[slot].is_num)
            {
                changed = true;
            }
            else if (is_num)
            {
                changed = (n != st->last[slot].num);
            }
            else
            {
                changed = (strcmp(kv->v.str, st->last[slot].str) != 0);
            }

            /* slot updates happen for every matched event (caller
               invokes em_rule_when on each) */
            st->last[slot].valid = true;
            st->last[slot].is_num = is_num;
            st->last[slot].num = is_num ? n : 0;

            if (!is_num)
            {
                snprintf(st->last[slot].str, EM_STR_MAX, "%s",
                         (kv->type == EM_VAL_STR) ? kv->v.str : "");
            }

            return changed;
        }
        default:
            return false;
    }
}

/** A rendered live value as a kv: numbers numeric, true/false bools,
 *  anything else a string; "null" (unresolved) or empty = none. */
static bool kv_from_text(const char *txt, em_kv_t *out)
{
    if (txt[0] == '\0' || strcmp(txt, "null") == 0)
    {
        return false;
    }

    out->key = "value";

    if (strcmp(txt, "true") == 0 || strcmp(txt, "false") == 0)
    {
        out->type = EM_VAL_BOOL;
        out->v.b = (txt[0] == 't');
        return true;
    }

    char *end = NULL;
    double n = strtod(txt, &end);

    if (end != txt && *end == '\0')
    {
        out->type = EM_VAL_F64;
        out->v.f64 = n;
        return true;
    }

    out->type = EM_VAL_STR;
    snprintf(out->v.str, EM_STR_MAX, "%s", txt);
    return true;
}

/* a live value's age (fresh_ms), or NULL. internal: one pointer, read at
   every condition of every event */
static em_age_reader_t s_age;

void em_eval_set_age_reader(em_age_reader_t reader)
{
    s_age = reader;
}

/* a live value of @p tpl older than @p fresh_ms (each "${name}" in it) */
static bool stale(const char *tpl, uint32_t fresh_ms)
{
    if (fresh_ms == 0 || s_age == NULL)
    {
        return false;
    }

    for (const char *p = strstr(tpl, "${"); p != NULL; p = strstr(p, "${"))
    {
        const char *e = strchr(p + 2, '}');
        char name[EM_VALUE_LEN];
        uint32_t age = 0;

        if (e == NULL || (size_t)(e - p - 2) >= sizeof(name))
        {
            return false;
        }

        memcpy(name, p + 2, (size_t)(e - p - 2));
        name[e - p - 2] = '\0';

        if (s_age(name, &age) == ESP_OK && age > fresh_ms)
        {
            return true;
        }

        p = e + 1;
    }

    return false;
}

/** The kv a condition looks at: the trigger's field, or the live value
 *  rendered into @p tmp. NULL = not available (the condition fails): a
 *  live value older than @p fresh_ms too (2026-12-03). */
static const em_kv_t *cond_kv(const em_when_t *c, const em_event_t *ev,
                              em_tpl_resolver_t resolver, em_kv_t *tmp,
                              uint32_t fresh_ms)
{
    if (c->value[0] == '\0')
    {
        return em_event_get(ev, c->key);
    }

    if (stale(c->value, fresh_ms))
    {
        return NULL;
    }

    char txt[EM_STR_MAX];

    if (em_template_render(c->value, ev, resolver, txt,
                           sizeof(txt)) != ESP_OK ||
        !kv_from_text(txt, tmp))
    {
        return NULL;
    }

    return tmp;
}

bool em_rule_when_ex(const em_rule_t *r, const em_event_t *ev,
                     em_rule_state_t *st, em_tpl_resolver_t resolver)
{
    bool all = true;

    for (uint8_t i = 0; i < r->n_when; i++)
    {
        em_kv_t tmp;
        const em_kv_t *kv = cond_kv(&r->when[i], ev, resolver, &tmp,
                                    r->fresh_ms);

        if (kv == NULL)
        {
            all = false;    /* keep going: changed slots still update    */
            continue;
        }

        if (!when_holds(&r->when[i], kv, st, i))
        {
            all = false;
        }
    }

    return all;
}

bool em_rule_when(const em_rule_t *r, const em_event_t *ev,
                  em_rule_state_t *st)
{
    return em_rule_when_ex(r, ev, st, NULL);
}

bool em_rule_has_live(const em_rule_t *r)
{
    for (uint8_t i = 0; i < r->n_when; i++)
    {
        if (r->when[i].value[0] != '\0')
        {
            return true;
        }
    }

    return false;
}

bool em_rule_all_live(const em_rule_t *r)
{
    for (uint8_t i = 0; i < r->n_when; i++)
    {
        if (r->when[i].value[0] == '\0' || r->when[i].op == EM_OP_CHANGED)
        {
            return false;       /* the trigger's own field, or `changed` */
        }
    }

    return r->n_when > 0;
}

em_live_t em_rule_live(const em_rule_t *r, const em_rule_state_t *st,
                       em_tpl_resolver_t resolver)
{
    bool old = false;

    for (uint8_t i = 0; i < r->n_when; i++)
    {
        const em_when_t *c = &r->when[i];

        if (c->value[0] == '\0' || c->op == EM_OP_CHANGED)
        {
            continue;
        }

        if (stale(c->value, r->fresh_ms))
        {
            old = true;         /* says nothing of the value: go on */
            continue;
        }

        em_kv_t tmp;
        const em_kv_t *kv = cond_kv(c, &st->last_ev, resolver, &tmp, 0);

        /* no slots needed: `changed` is skipped above */
        if (kv == NULL || !when_holds(c, kv, NULL, i))
        {
            return EM_LIVE_FAILS;
        }
    }

    return old ? EM_LIVE_STALE : EM_LIVE_HOLDS;
}

bool em_rule_live_holds(const em_rule_t *r, const em_rule_state_t *st,
                        em_tpl_resolver_t resolver)
{
    return em_rule_live(r, st, resolver) == EM_LIVE_HOLDS;
}

/* the cooldown with a floor under it (0 = the rule's own alone) */
static bool cooldown_ok(const em_rule_t *r, em_rule_state_t *st,
                        int64_t now_us, uint32_t min_ms)
{
    uint32_t ms = (r->cooldown_ms > min_ms) ? r->cooldown_ms : min_ms;

    if (ms > 0 && st->last_fire_us != 0 &&
        now_us - st->last_fire_us < (int64_t)ms * 1000)
    {
        return false;
    }

    st->last_fire_us = now_us;
    return true;
}

bool em_rule_cooldown_ok(const em_rule_t *r, em_rule_state_t *st,
                         int64_t now_us)
{
    return cooldown_ok(r, st, now_us, 0);
}

/* ---- the while-rule transition + the between-events re-check (pure) ----- */

/* an ACTIVE while-rule whose conditions do not hold: the undo now, or
   once hold_ms has passed since they stopped (2026-12-03) */
static bool release_due(const em_rule_t *r, em_rule_state_t *st,
                        int64_t now_us)
{
    if (r->hold_ms > 0)
    {
        if (st->release_us == 0)
        {
            st->release_us = (now_us != 0) ? now_us : 1;
            return false;
        }

        if (now_us - st->release_us < (int64_t)r->hold_ms * 1000)
        {
            return false;
        }
    }

    st->active = false;
    st->release_us = 0;
    return true;
}

em_step_t em_rule_step(const em_rule_t *r, em_rule_state_t *st, bool holds,
                       const em_event_t *ev, int64_t now_us)
{
    if (!r->undo)
    {
        return holds ? EM_STEP_RUN : EM_STEP_NONE;
    }

    /* an event's "no" stands until the next event only where the live
       re-check cannot judge the rule by itself (a condition on the
       trigger's own field, or `changed`). A rule of live values alone is
       judged by them at every pass (2026-12-11): one event that said no,
       with the value good again before the next announcement, ended the
       rule although its conditions held for the whole hold */
    st->ev_failed = !holds && !em_rule_all_live(r);

    if (holds)
    {
        st->last_ev = *ev;          /* what the live re-check reads      */
        st->release_us = 0;         /* held again: no undo waits         */
        return st->active ? EM_STEP_NONE : EM_STEP_RUN;
    }

    if (st->active && release_due(r, st, now_us))
    {
        st->let_go_stale = false;   /* an event said so, not an old value */
        return EM_STEP_UNDO;
    }

    return EM_STEP_NONE;
}

bool em_rule_recheck(const em_rule_t *r, em_rule_state_t *st,
                     int64_t now_us, em_tpl_resolver_t resolver)
{
    if (!r->enabled || !r->undo || !st->active)
    {
        return false;
    }

    /* between events: what the last event said, and the live values now
       (a trigger that stays silent while SOC drifts); a hold that runs
       out between events ends here too */
    em_live_t live = em_rule_has_live(r) ? em_rule_live(r, st, resolver)
                                         : EM_LIVE_HOLDS;

    if (!st->ev_failed && live == EM_LIVE_HOLDS)
    {
        st->release_us = 0;
        return false;
    }

    if (!release_due(r, st, now_us))
    {
        return false;
    }

    /* let go for nothing but a value's age: em_rule_rearm() looks for its
       return (2026-12-11) */
    st->let_go_stale = !st->ev_failed && live == EM_LIVE_STALE;
    return true;
}

bool em_rule_rearm(const em_rule_t *r, em_rule_state_t *st, int64_t now_us,
                   em_tpl_resolver_t resolver)
{
    if (!r->enabled || !r->undo || st->active || !st->let_go_stale)
    {
        return false;
    }

    switch (em_rule_live(r, st, resolver))
    {
        case EM_LIVE_HOLDS:
            /* back, and as it was. The cooldown counts here as it does
               for an event */
            return cooldown_ok(r, st, now_us, 0);

        case EM_LIVE_FAILS:
            /* back with another value: the rule's own events take it from
               here, as after any undo */
            st->let_go_stale = false;
            return false;

        default:
            return false;       /* still old: wait */
    }
}

/* ---- the engine's whole per-event decision for one rule (pure) ----------- */

em_step_t em_rule_decide(const em_rule_t *r, em_rule_state_t *st,
                         const em_event_t *ev, const char *selector,
                         int64_t now_us, em_tpl_resolver_t resolver,
                         bool *suppressed)
{
    return em_rule_decide_min(r, st, ev, selector, now_us, resolver,
                              suppressed, 0);
}

em_step_t em_rule_decide_min(const em_rule_t *r, em_rule_state_t *st,
                             const em_event_t *ev, const char *selector,
                             int64_t now_us, em_tpl_resolver_t resolver,
                             bool *suppressed, uint32_t min_cooldown_ms)
{
    if (!r->enabled || strcmp(r->on, selector) != 0 || !em_rule_match(r, ev))
    {
        return EM_STEP_NONE;
    }

    /* when-eval also updates the `changed` slots: run it for every matched
       event even if the cooldown then suppresses the action */
    bool holds = em_rule_when_ex(r, ev, st, resolver);
    em_step_t step = em_rule_step(r, st, holds, ev, now_us);

    if (step == EM_STEP_RUN && !cooldown_ok(r, st, now_us, min_cooldown_ms))
    {
        if (suppressed != NULL)
        {
            *suppressed = true;
        }

        return EM_STEP_NONE;
    }

    return step;
}

void em_rule_applied(const em_rule_t *r, em_rule_state_t *st)
{
    st->active = r->undo;
    st->ev_failed = false; /* applied on a holding event */
    st->release_us = 0;
    st->let_go_stale = false;
}

