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
 * @file autopid_gate_core.c
 * @brief PURE: a group's `when` (autopid_gate.h): its parse, whether its
 *        tests hold, and the gate's step. Host-tested.
 */
#include "autopid_gate.h"

#include <stdio.h>
#include <string.h>

static const char *const s_ops[] = {"==", "!=", ">", ">=", "<", "<="};

static void gate_err(char *err, size_t err_len, const char *what,
                     const char *name)
{
    if (err != NULL && err_len > 0)
    {
        snprintf(err, err_len, "when: %s%s%s", what,
                 (name != NULL) ? " " : "", (name != NULL) ? name : "");
    }
}

/* one list ("any" or "all") of tests */
static bool gate_list(const cJSON *arr, ap_gate_find_fn find, const void *ctx,
                      ap_gate_cond_t *out, uint8_t *n, char *err,
                      size_t err_len)
{
    *n = 0;

    if (arr == NULL)
    {
        return true;
    }

    if (!cJSON_IsArray(arr))
    {
        gate_err(err, err_len, "any / all must be arrays", NULL);
        return false;
    }

    const cJSON *c = NULL;

    cJSON_ArrayForEach(c, arr)
    {
        const cJSON *param = cJSON_GetObjectItemCaseSensitive(c, "param");
        const cJSON *op = cJSON_GetObjectItemCaseSensitive(c, "op");
        const cJSON *val = cJSON_GetObjectItemCaseSensitive(c, "val");

        if (*n >= AP_GATE_CONDS)
        {
            gate_err(err, err_len, "more than 4 tests in a list", NULL);
            return false;
        }

        if (!cJSON_IsString(param) || !cJSON_IsString(op) ||
            !cJSON_IsNumber(val))
        {
            gate_err(err, err_len, "a test is {param, op, val}", NULL);
            return false;
        }

        int slot = find(ctx, param->valuestring);

        if (slot < 0)
        {
            gate_err(err, err_len, "no parameter", param->valuestring);
            return false;
        }

        int o = -1;

        for (int i = 0; i < (int)(sizeof(s_ops) / sizeof(s_ops[0])); i++)
        {
            if (strcmp(op->valuestring, s_ops[i]) == 0)
            {
                o = i;
            }
        }

        if (o < 0)
        {
            gate_err(err, err_len, "op is one of == != > >= < <=, not",
                     op->valuestring);
            return false;
        }

        out[*n].param = (uint16_t)slot;
        out[*n].op = (uint8_t)o;
        out[*n].val = val->valuedouble;
        (*n)++;
    }

    return true;
}

/* hold_s / fresh_s: whole seconds, 0..AP_GATE_MAX_S, absent = 0 */
static bool gate_secs(const cJSON *when, const char *key, uint32_t *ms,
                      char *err, size_t err_len)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(when, key);

    *ms = 0;

    if (v == NULL)
    {
        return true;
    }

    if (!cJSON_IsNumber(v) || v->valuedouble < 0 ||
        v->valuedouble > AP_GATE_MAX_S)
    {
        gate_err(err, err_len, "seconds 0..86400:", key);
        return false;
    }

    *ms = (uint32_t)(v->valuedouble * 1000.0);
    return true;
}

esp_err_t ap_gate_parse(const cJSON *when, ap_gate_find_fn find,
                        const void *ctx, ap_gate_t *out, char *err,
                        size_t err_len)
{
    memset(out, 0, sizeof(*out));

    if (!cJSON_IsObject(when) || find == NULL)
    {
        gate_err(err, err_len, "must be an object", NULL);
        return ESP_ERR_INVALID_ARG;
    }

    if (!gate_list(cJSON_GetObjectItemCaseSensitive(when, "any"), find, ctx,
                   out->any, &out->n_any, err, err_len) ||
        !gate_list(cJSON_GetObjectItemCaseSensitive(when, "all"), find, ctx,
                   out->all, &out->n_all, err, err_len) ||
        !gate_secs(when, "hold_s", &out->hold_ms, err, err_len) ||
        !gate_secs(when, "fresh_s", &out->fresh_ms, err, err_len))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (out->n_any == 0 && out->n_all == 0)
    {
        /* a gate with no test would never open: the group would be dead */
        gate_err(err, err_len, "needs a test in any or all", NULL);
        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}

static bool gate_test(const ap_gate_t *g, const ap_gate_cond_t *c,
                      ap_gate_value_fn get, int64_t now_us)
{
    double v = 0;
    int64_t ts = 0;

    if (!get(c->param, &v, &ts))
    {
        return false; /* never read: no news */
    }

    if (g->fresh_ms > 0 && now_us - ts > (int64_t)g->fresh_ms * 1000)
    {
        return false; /* the bus went quiet: an old "on" is no news */
    }

    switch (c->op)
    {
    case AP_GATE_EQ: return v == c->val;
    case AP_GATE_NE: return v != c->val;
    case AP_GATE_GT: return v > c->val;
    case AP_GATE_GE: return v >= c->val;
    case AP_GATE_LT: return v < c->val;
    case AP_GATE_LE: return v <= c->val;
    default:         return false;
    }
}

bool ap_gate_holds(const ap_gate_t *g, ap_gate_value_fn get, int64_t now_us)
{
    bool any = (g->n_any == 0);

    for (uint8_t i = 0; i < g->n_any && !any; i++)
    {
        any = gate_test(g, &g->any[i], get, now_us);
    }

    if (!any)
    {
        return false;
    }

    for (uint8_t i = 0; i < g->n_all; i++)
    {
        if (!gate_test(g, &g->all[i], get, now_us))
        {
            return false;
        }
    }

    return true;
}

bool ap_gate_step(const ap_gate_t *g, ap_gate_run_t *run, bool holds,
                  int64_t now_us)
{
    if (holds)
    {
        run->held_us = now_us;

        if (!run->open)
        {
            run->open = true;
            run->since_us = now_us;
            return true;
        }

        return false;
    }

    if (run->open && now_us - run->held_us >= (int64_t)g->hold_ms * 1000)
    {
        run->open = false;
        run->since_us = now_us;
        return true;
    }

    return false;
}
