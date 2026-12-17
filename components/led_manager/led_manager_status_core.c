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
 * @file led_manager_status_core.c
 * @brief The LED's status table, pure (2026-12-15): validation with the
 *        sentences the settings save answers with, loading, picking the first
 *        row that holds, and deciding whether the arbiter needs a call.
 *        Host-tested (host_test/main/test_status.c).
 */
#include <stdio.h>
#include <string.h>

#include "led_manager_status_core.h"

static const char *const MODES[] =
    { "off", "solid", "blink_slow", "blink_fast", "breathe" };

bool lm_status_mode_parse(const char *name, led_manager_mode_t *out)
{
    for (size_t i = 0; name != NULL && i < sizeof(MODES) / sizeof(MODES[0]); i++)
    {
        if (strcmp(name, MODES[i]) == 0)
        {
            *out = (led_manager_mode_t)i;
            return true;
        }
    }
    return false;
}

const char *lm_status_mode_name(led_manager_mode_t mode)
{
    return ((unsigned)mode <= LED_MANAGER_BREATHE) ? MODES[mode] : "off";
}

static bool channel_ok(const cJSON *item, uint8_t *out)
{
    if (!cJSON_IsNumber(item) || item->valuedouble != (double)item->valueint ||
        item->valueint < 0 || item->valueint > 255)
    {
        return false;
    }
    *out = (uint8_t)item->valueint;
    return true;
}

static bool name_ok(const cJSON *item)
{
    return cJSON_IsString(item) && item->valuestring[0] != '\0' &&
           strlen(item->valuestring) <= LM_STATUS_NAME_MAX;
}

/* "status row 2 (name): " or "status row 2: " when the name is unusable */
static void prefix(char *out, size_t len, int row, const cJSON *name)
{
    if (name_ok(name))
    {
        snprintf(out, len, "status row %d (%s): ", row, name->valuestring);
    }
    else
    {
        snprintf(out, len, "status row %d: ", row);
    }
}

/* A row reads live values only: there is no trigger event in the table, so a
   `key` condition (a trigger field) or `changed` could never hold (2026-12-15).
   The sentence is written into @p err; false when the row has none of them. */
static bool when_needs_trigger(const cJSON *when, const char *pre, char *err,
                               size_t err_len)
{
    const cJSON *c = NULL;

    cJSON_ArrayForEach(c, when)
    {
        const cJSON *op = cJSON_GetObjectItemCaseSensitive(c, "op");

        if (cJSON_GetObjectItemCaseSensitive(c, "key") != NULL)
        {
            snprintf(err, err_len, "%swhen: a status row reads values "
                     "(${...}); \"key\" conditions need a trigger event", pre);
            return true;
        }
        if (cJSON_IsString(op) && strcmp(op->valuestring, "changed") == 0)
        {
            snprintf(err, err_len, "%swhen: a status row reads values "
                     "(${...}); \"changed\" needs a trigger event", pre);
            return true;
        }
    }
    return false;
}

static esp_err_t validate_row(const cJSON *item, int row, lm_when_fn judge,
                              char *err, size_t err_len)
{
    static const char *const KEYS[] = { "r", "g", "b" };
    char pre[LM_STATUS_NAME_MAX + 32];
    char why[LM_STATUS_ERR_LEN];
    uint8_t ch;
    led_manager_mode_t mode;
    bool out;
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
    const cJSON *when = cJSON_GetObjectItemCaseSensitive(item, "when");
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(item, "mode");

    prefix(pre, sizeof(pre), row, name);
    if (!name_ok(name))
    {
        snprintf(err, err_len, "%sname must be 1..%d characters", pre,
                 LM_STATUS_NAME_MAX);
        return ESP_ERR_INVALID_ARG;
    }
    for (int k = 0; k < 3; k++)
    {
        if (!channel_ok(cJSON_GetObjectItemCaseSensitive(item, KEYS[k]), &ch))
        {
            snprintf(err, err_len, "%s%s must be 0..255", pre, KEYS[k]);
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (!cJSON_IsString(m) || !lm_status_mode_parse(m->valuestring, &mode))
    {
        snprintf(err, err_len, "%smode must be one of off, solid, blink_slow, "
                 "blink_fast, breathe", pre);
        return ESP_ERR_INVALID_ARG;
    }
    if (!cJSON_IsArray(when))
    {
        snprintf(err, err_len, "%swhen must be an array of conditions ([] = "
                 "always)", pre);
        return ESP_ERR_INVALID_ARG;
    }
    if (when_needs_trigger(when, pre, err, err_len))
    {
        return ESP_ERR_INVALID_ARG;
    }
    why[0] = '\0';
    if (judge != NULL && cJSON_GetArraySize(when) > 0 &&
        judge(when, &out, why, sizeof(why)) != ESP_OK)
    {
        snprintf(err, err_len, "%swhen: %s", pre,
                 (why[0] != '\0') ? why : "cannot be checked");
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t lm_status_validate(const cJSON *rows, lm_when_fn judge, char *err,
                             size_t err_len)
{
    int row = 0;
    const cJSON *item = NULL;

    if (!cJSON_IsArray(rows))
    {
        snprintf(err, err_len, "status must be an array of rows");
        return ESP_ERR_INVALID_ARG;
    }
    if (cJSON_GetArraySize(rows) > LM_STATUS_ROWS_MAX)
    {
        snprintf(err, err_len, "status holds at most %d rows",
                 LM_STATUS_ROWS_MAX);
        return ESP_ERR_INVALID_ARG;
    }
    cJSON_ArrayForEach(item, rows)
    {
        row++;
        if (!cJSON_IsObject(item))
        {
            snprintf(err, err_len, "status row %d: must be an object", row);
            return ESP_ERR_INVALID_ARG;
        }
        if (validate_row(item, row, judge, err, err_len) != ESP_OK)
        {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return ESP_OK;
}

void lm_status_free(lm_status_table_t *t)
{
    for (int i = 0; i < LM_STATUS_ROWS_MAX; i++)
    {
        cJSON_Delete(t->row[i].when);
    }
    memset(t, 0, sizeof(*t));
}

/* one validated row into @p r; ESP_ERR_INVALID_ARG when it is not valid */
static esp_err_t load_row(lm_status_row_t *r, const cJSON *item)
{
    static const char *const KEYS[] = { "r", "g", "b" };
    uint8_t ch[3];
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(item, "mode");
    const cJSON *when = cJSON_GetObjectItemCaseSensitive(item, "when");

    for (int k = 0; k < 3; k++)
    {
        if (!channel_ok(cJSON_GetObjectItemCaseSensitive(item, KEYS[k]),
                        &ch[k]))
        {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (!name_ok(name) || !cJSON_IsString(mode) || !cJSON_IsArray(when) ||
        !lm_status_mode_parse(mode->valuestring, &r->st.mode))
    {
        return ESP_ERR_INVALID_ARG;
    }
    r->when = cJSON_Duplicate(when, true);
    if (r->when == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    snprintf(r->name, sizeof(r->name), "%s", name->valuestring);
    r->st.r = ch[0];
    r->st.g = ch[1];
    r->st.b = ch[2];
    return ESP_OK;
}

esp_err_t lm_status_load(lm_status_table_t *t, const cJSON *rows)
{
    const cJSON *item = NULL;

    lm_status_free(t);
    cJSON_ArrayForEach(item, rows)
    {
        if (t->n >= LM_STATUS_ROWS_MAX)
        {
            break;
        }

        esp_err_t err = load_row(&t->row[t->n], item);

        if (err != ESP_OK)
        {
            lm_status_free(t);
            return err;
        }
        t->n++;
    }
    return ESP_OK;
}

int lm_status_pick(lm_status_table_t *t, lm_when_fn judge)
{
    for (int i = 0; i < t->n; i++)
    {
        lm_status_row_t *r = &t->row[i];
        bool holds = true;

        r->error[0] = '\0';
        if (cJSON_GetArraySize(r->when) > 0 &&
            judge(r->when, &holds, r->error, sizeof(r->error)) != ESP_OK)
        {
            if (r->error[0] == '\0')
            {
                snprintf(r->error, sizeof(r->error), "cannot be checked");
            }
            continue;                           /* skipped */
        }
        if (holds)
        {
            return i;
        }
    }
    return -1;
}

lm_status_act_t lm_status_decide(lm_status_shown_t *shown,
                                 const lm_status_table_t *t, int pick,
                                 led_manager_state_t *out)
{
    if (pick < 0 || pick >= t->n)
    {
        bool was = shown->set;

        shown->row = -1;
        shown->set = false;
        return was ? LM_STATUS_CLEAR : LM_STATUS_KEEP;
    }

    const led_manager_state_t *st = &t->row[pick].st;

    if (shown->set && shown->row == pick && shown->st.mode == st->mode &&
        shown->st.r == st->r && shown->st.g == st->g && shown->st.b == st->b)
    {
        return LM_STATUS_KEEP;
    }
    shown->row = pick;
    shown->st = *st;
    shown->set = true;
    *out = *st;
    return LM_STATUS_SET;
}

esp_err_t lm_try_parse(const cJSON *in, led_manager_state_t *st, int *seconds,
                       char *err, size_t err_len)
{
    static const char *const KEYS[] = { "r", "g", "b" };
    uint8_t ch[3];
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(in, "mode");
    const cJSON *sec = cJSON_GetObjectItemCaseSensitive(in, "seconds");

    for (int k = 0; k < 3; k++)
    {
        if (!channel_ok(cJSON_GetObjectItemCaseSensitive(in, KEYS[k]), &ch[k]))
        {
            snprintf(err, err_len, "%s must be 0..255", KEYS[k]);
            return ESP_ERR_INVALID_ARG;
        }
    }
    st->mode = LED_MANAGER_SOLID;
    if (m != NULL && (!cJSON_IsString(m) ||
                      !lm_status_mode_parse(m->valuestring, &st->mode)))
    {
        snprintf(err, err_len, "mode must be one of off, solid, blink_slow, "
                 "blink_fast, breathe");
        return ESP_ERR_INVALID_ARG;
    }
    *seconds = LM_TRY_SECONDS_DEFAULT;
    if (sec != NULL)
    {
        if (!cJSON_IsNumber(sec) || sec->valuedouble != (double)sec->valueint ||
            sec->valueint < 1 || sec->valueint > LM_TRY_SECONDS_MAX)
        {
            snprintf(err, err_len, "seconds must be 1..%d", LM_TRY_SECONDS_MAX);
            return ESP_ERR_INVALID_ARG;
        }
        *seconds = sec->valueint;
    }
    st->r = ch[0];
    st->g = ch[1];
    st->b = ch[2];
    return ESP_OK;
}
