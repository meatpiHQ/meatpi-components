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
 * @file settings_manager_json.c
 * @brief Two walks over a settings document with a bound of their own: how
 *        deep it nests, and whether two documents are equal. Pure logic:
 *        host-testable on the linux target.
 *
 * Why they exist (2026-12-03, CVE-2026-67216 of cJSON 1.7.19): a settings
 * document may hold keys no schema describes, with any value under them.
 * cJSON_Compare() walks two objects once from each side and does so again at
 * every level, so its time doubles with each level of nesting: 20 levels took
 * 4.8 s on the unit, 30 would take about an hour, with the settings lock
 * held. A document is therefore refused when it nests deeper than
 * SM_JSON_MAX_DEPTH (the deepest real one has 4 levels), and the manager
 * compares with sm_json_equal(), which visits every member once.
 */
#include "settings_manager.h"

#include <float.h>
#include <math.h>
#include <string.h>

#include "settings_manager_private.h"

/* a scalar is level 0; an object or array is one level more than the deepest
   thing it holds. @p left = the levels still allowed at @p item. The walk
   stops at the bound, so its own recursion never exceeds it. */
static bool depth_within(const cJSON *item, int left)
{
    if (!cJSON_IsObject(item) && !cJSON_IsArray(item))
    {
        return true;
    }

    if (left <= 0)
    {
        return false;
    }

    const cJSON *child = NULL;

    cJSON_ArrayForEach(child, item)
    {
        if (!depth_within(child, left - 1))
        {
            return false;
        }
    }

    return true;
}

bool sm_json_depth_ok(const cJSON *doc, int max_depth)
{
    return depth_within(doc, max_depth);
}

/* the library's own rule for two numbers */
static bool number_equal(double a, double b)
{
    double fa = fabs(a);
    double fb = fabs(b);

    return fabs(a - b) <= ((fa > fb) ? fa : fb) * DBL_EPSILON;
}

static bool string_equal(const char *a, const char *b)
{
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

bool sm_json_equal_within(const cJSON *a, const cJSON *b, int max_depth)
{
    if (a == NULL || b == NULL || ((a->type & 0xFF) != (b->type & 0xFF)))
    {
        return false;
    }

    switch (a->type & 0xFF)
    {
        case cJSON_False:
        case cJSON_True:
        case cJSON_NULL:
            return true;

        case cJSON_Number:
            return number_equal(a->valuedouble, b->valuedouble);

        case cJSON_String:
        case cJSON_Raw:
            return string_equal(a->valuestring, b->valuestring);

        case cJSON_Array:
        {
            if (max_depth <= 0)
            {
                return false;
            }

            const cJSON *x = a->child;
            const cJSON *y = b->child;

            for (; x != NULL && y != NULL; x = x->next, y = y->next)
            {
                if (!sm_json_equal_within(x, y, max_depth - 1))
                {
                    return false;
                }
            }

            return x == y; /* both ended: the same length */
        }

        case cJSON_Object:
        {
            if (max_depth <= 0)
            {
                return false;
            }

            /* every member of a has an equal partner in b: ONE walk into
               each pair. Then b may hold no name a lacks, which needs a
               look-up only, no second walk. The member counts must match
               too: an object that holds a name twice is not equal to one
               that holds it once (the library calls those two equal). */
            size_t        na = 0;
            size_t        nb = 0;
            const cJSON  *x  = NULL;

            cJSON_ArrayForEach(x, a)
            {
                const cJSON *y = cJSON_GetObjectItemCaseSensitive(b, x->string);

                if (y == NULL || !sm_json_equal_within(x, y, max_depth - 1))
                {
                    return false;
                }

                na++;
            }

            cJSON_ArrayForEach(x, b)
            {
                if (cJSON_GetObjectItemCaseSensitive(a, x->string) == NULL)
                {
                    return false;
                }

                nb++;
            }

            return na == nb;
        }

        default:
            return false;
    }
}

bool sm_json_equal(const cJSON *a, const cJSON *b)
{
    return sm_json_equal_within(a, b, SM_JSON_MAX_DEPTH);
}

bool settings_manager_json_equal(const cJSON *a, const cJSON *b)
{
    return sm_json_equal(a, b);
}
