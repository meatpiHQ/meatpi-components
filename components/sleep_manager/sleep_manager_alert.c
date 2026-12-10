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
 * @file sleep_manager_alert.c
 * @brief PURE (host-tested), 2026-12-10: the low-battery warning's tracker,
 *        the guards of a wake that is asked for while the unit sleeps, the
 *        record that carries a sleep across a short wake's restart, and the
 *        short wake's own decision (stay, back to sleep, a normal wake).
 *        The target half is sleep_manager_wake.c. No IDF, no RTOS.
 */
#include <stddef.h>
#include <string.h>

#include "sleep_manager_private.h"

static bool reached(uint32_t deadline, uint32_t now)
{
    return (int32_t)(now - deadline) >= 0;
}

/* ---- settings v5 ---------------------------------------------------------- */

bool sm_migrated_v5(uint32_t from_version, int idx, const char **key,
                    int *value, bool *is_bool)
{
    static const struct
    {
        const char *key;
        int         value;
        bool        is_bool;
    } ADDED[] =
    {
        { "batt_alert",    0,     true  }, /* off: a sleep feature ships off */
        { "batt_alert_mv", 12100, false },
        { "wake_gap_min",  30,    false },
        { "car_wake_mv",   12200, false },
    };

    if (from_version >= 5 || idx < 0 ||
        idx >= (int)(sizeof(ADDED) / sizeof(ADDED[0])))
    {
        return false;
    }

    *key = ADDED[idx].key;
    *value = ADDED[idx].value;
    *is_bool = ADDED[idx].is_bool;
    return true;
}

/* ---- the low-battery warning --------------------------------------------- */

void sm_alert_init(sm_alert_t *a, bool said)
{
    a->said = said;
    a->below = false;
    a->t_trip = 0;
}

sm_alert_edge_t sm_alert_eval(sm_alert_t *a, float level_v, float volts,
                              uint32_t now_ms)
{
    if (volts >= level_v + SM_ALERT_REARM_V)
    {
        a->below = false;

        if (a->said)
        {
            a->said = false;
            return SM_ALERT_OK;
        }

        return SM_ALERT_NONE;
    }

    if (a->said)
    {
        return SM_ALERT_NONE;       /* once per fall                       */
    }

    if (volts >= level_v)
    {
        a->below = false;           /* the hold starts over                */
        return SM_ALERT_NONE;
    }

    if (!a->below)
    {
        a->below = true;
        a->t_trip = now_ms + SM_ALERT_HOLD_MS;
        return SM_ALERT_NONE;
    }

    if (!reached(a->t_trip, now_ms))
    {
        return SM_ALERT_NONE;
    }

    a->below = false;
    a->said = true;
    return SM_ALERT_LOW;
}

/* ---- the wake that is asked for ----------------------------------------- */

void sm_wake_init(sm_wake_t *w)
{
    memset(w, 0, sizeof(*w));
}

void sm_wake_resumed(sm_wake_t *w, const sm_cfg_t *cfg, uint32_t now_ms)
{
    w->gap = true;
    w->t_gap = now_ms + cfg->gap_ms;
}

void sm_wake_window(sm_wake_t *w, uint32_t now_ms)
{
    w->window = true;
    w->t_window = now_ms + SM_LAST_WORD_MS;
}

void sm_wake_shut(sm_wake_t *w, bool on)
{
    w->shut = on;
}

/* A deadline that has passed is taken down at once: left standing, the
   32-bit clock would read it as ahead again 24.86 days later (a car parked
   for five weeks). */
static void expire(sm_wake_t *w, uint32_t now_ms)
{
    if (w->window && reached(w->t_window, now_ms))
    {
        w->window = false;
    }

    if (w->gap && reached(w->t_gap, now_ms))
    {
        w->gap = false;
    }
}

esp_err_t sm_wake_ask(sm_wake_t *w, const sm_cfg_t *cfg, uint8_t flags,
                      float volts, uint32_t now_ms)
{
    /* once the protection has acted the battery counts as under the floor
       until it is back, whatever a reading in the floor's hysteresis says */
    bool floor = volts <= SM_CRITICAL_V || w->shut;

    expire(w, now_ms);

    if (floor && !w->window)
    {
        return ESP_ERR_NOT_ALLOWED; /* the battery comes first             */
    }

    flags &= (uint8_t)(SM_WAKE_NET | SM_WAKE_CAR);

    if ((flags & SM_WAKE_CAR) != 0 && volts < cfg->car_v)
    {
        flags &= (uint8_t)~SM_WAKE_CAR;
    }

    if (flags == 0)
    {
        return ESP_ERR_NOT_ALLOWED;
    }

    w->want |= flags;

    if (floor)
    {
        w->last = true;             /* the one wake under the floor        */
    }

    return ESP_OK;
}

uint8_t sm_wake_due(sm_wake_t *w, const sm_cfg_t *cfg, float volts,
                    uint32_t now_ms)
{
    uint8_t flags;

    expire(w, now_ms);              /* every pass: see expire()            */

    if (w->want == 0)
    {
        return 0;
    }

    if (w->last)
    {
        /* said before the wake begins: a wake that fails still was it */
        flags = (uint8_t)((w->want & SM_WAKE_NET) | SM_WAKE_LAST);
        w->want = 0;
        w->last = false;
        w->window = false;
        return flags;
    }

    if (volts <= SM_CRITICAL_V || w->shut)
    {
        w->want = 0;                /* it fell while the gap ran: no wake  */
        return 0;
    }

    if (w->gap)
    {
        return 0;
    }

    if ((w->want & SM_WAKE_CAR) != 0 && volts < cfg->car_v)
    {
        w->want &= (uint8_t)~SM_WAKE_CAR;

        if (w->want == 0)
        {
            return 0;
        }
    }

    flags = w->want;
    w->want = 0;
    return flags;
}

/* ---- the record ------------------------------------------------------------ */

static uint32_t fnv1a(const uint8_t *p, size_t len)
{
    uint32_t h = 2166136261u;

    for (size_t i = 0; i < len; i++)
    {
        h = (h ^ p[i]) * 16777619u;
    }

    return h;
}

static uint32_t resume_check(const sm_resume_t *r)
{
    return fnv1a((const uint8_t *)r, offsetof(sm_resume_t, check));
}

bool sm_resume_valid(const sm_resume_t *r)
{
    return r->magic == SM_RESUME_MAGIC && r->version == SM_RESUME_VERSION &&
           r->check == resume_check(r);
}

void sm_resume_seal(sm_resume_t *r)
{
    r->magic = SM_RESUME_MAGIC;
    r->version = SM_RESUME_VERSION;
    r->check = resume_check(r);
}

void sm_resume_clear(sm_resume_t *r)
{
    memset(r, 0, sizeof(*r));
    sm_resume_seal(r);
}

static uint32_t left_s(uint32_t deadline, uint32_t now_ms)
{
    int32_t left = (int32_t)(deadline - now_ms);

    return (left > 0) ? ((uint32_t)left + 999u) / 1000u : 0;
}

void sm_resume_save(sm_resume_t *r, const sm_policy_t *p, uint8_t wake_flags,
                    uint8_t cause, uint32_t now_ms)
{
    /* what was said stays said; the rest is this wake's */
    r->flags &= (uint8_t)(SM_RES_LOW_SAID | SM_RES_PROTECT_SAID);
    r->flags |= SM_RES_SHORT;
    r->flags |= (wake_flags & SM_WAKE_CAR) ? SM_RES_CAR : 0;
    r->flags |= (wake_flags & SM_WAKE_LAST) ? SM_RES_LAST : 0;
    r->flags |= p->timed ? SM_RES_TIMED : 0;
    r->flags |= p->volt_armed ? SM_RES_VOLT_ARMED : 0;
    r->cause = cause;
    r->timed_left_s = p->timed ? left_s(p->t_wake, now_ms) : 0;
    r->periodic_left_s = left_s(p->t_periodic, now_ms);

    if (r->wakes < UINT16_MAX)
    {
        r->wakes++;
    }

    sm_resume_seal(r);
}

/* a time that was left at the wake, less what the new boot was awake */
static uint32_t deadline_after(uint32_t left_at_wake_s, uint32_t now_ms)
{
    uint32_t left_ms = (left_at_wake_s > UINT32_MAX / 1000u)
                           ? UINT32_MAX : left_at_wake_s * 1000u;

    return now_ms + ((left_ms > now_ms) ? left_ms - now_ms : 0);
}

void sm_resume_policy(const sm_resume_t *r, sm_policy_t *p, const sm_cfg_t *cfg,
                      uint32_t now_ms)
{
    (void)cfg;
    p->state = SLEEP_MANAGER_SLEEPING;
    p->keep = false;                /* a lease ends with any entry          */
    p->timed = (r->flags & SM_RES_TIMED) != 0;
    p->t_wake = deadline_after(r->timed_left_s, now_ms);
    p->t_periodic = deadline_after(r->periodic_left_s, now_ms);
    p->volt_armed = (r->flags & SM_RES_VOLT_ARMED) != 0;
}

static const char *const CAUSES[] =
{
    "delay", "critical", "request", "guard", "test",
};

uint8_t sm_cause_index(const char *cause)
{
    for (size_t i = 0; cause != NULL && i < sizeof(CAUSES) / sizeof(CAUSES[0]);
         i++)
    {
        if (strcmp(cause, CAUSES[i]) == 0)
        {
            return (uint8_t)i;
        }
    }

    return 0;
}

const char *sm_cause_name(uint8_t idx)
{
    return CAUSES[(idx < sizeof(CAUSES) / sizeof(CAUSES[0])) ? idx : 0];
}

/* ---- the short wake --------------------------------------------------------- */

sm_short_verdict_t sm_short_eval(sm_short_t *s, const sm_cfg_t *cfg,
                                 bool volt_armed, bool have_v, float volts,
                                 bool pending, bool client, uint32_t now_ms)
{
    if (client)
    {
        return SM_SHORT_NORMAL;
    }

    /* the battery is back at the wake voltage and stays there for the wake
       delay: the wake by voltage that the sleep would have taken */
    if (have_v && volt_armed && volts >= cfg->wake_v)
    {
        if (!s->rising)
        {
            s->rising = true;
            s->t_stable = now_ms + cfg->wake_hold_ms;
        }
        else if (reached(s->t_stable, now_ms))
        {
            return SM_SHORT_NORMAL;
        }
    }
    else if (have_v)
    {
        s->rising = false;
    }

    if (now_ms >= SM_SHORT_WAKE_MAX_MS)
    {
        return SM_SHORT_SLEEP;      /* the limit, whatever still waits     */
    }

    if (!pending && !s->rising && now_ms >= SM_SHORT_WAKE_MIN_MS)
    {
        return SM_SHORT_SLEEP;
    }

    return SM_SHORT_STAY;
}
