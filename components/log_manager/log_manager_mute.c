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
 * @file log_manager_mute.c
 * @brief Is a formatted log line the one a component named (its tag, whole,
 *        and a part of its text)? PURE: the matcher behind
 *        log_manager_mute(), compiled directly by the host unit tests.
 */
#include <string.h>

#include "log_manager_private.h"

bool lm_line_is(const char *line, size_t len, const char *tag,
                const char *text)
{
    size_t i = 0;

    if (line == NULL || tag == NULL || text == NULL)
    {
        return false;
    }

    size_t tag_len = strlen(tag);
    size_t text_len = strlen(text);

    if (tag_len == 0 || text_len == 0)
    {
        return false;
    }

    /* the optional colour prefix: ESC [ ... m */
    if (len > 2 && line[0] == '\033' && line[1] == '[')
    {
        for (i = 2; i < len && line[i] != 'm'; i++)
        {
        }

        i = (i < len) ? i + 1 : len;
    }

    /* the level letter, " (", the time, ") " */
    if (i + 3 >= len || line[i + 1] != ' ' || line[i + 2] != '(')
    {
        return false;
    }

    for (i += 3; i < len && line[i] != ')'; i++)
    {
    }

    if (i + 2 >= len || line[i + 1] != ' ')
    {
        return false;
    }

    i += 2;

    /* the tag, whole: "httpd" is not "httpd_txrx" */
    if (i + tag_len + 2 > len || memcmp(line + i, tag, tag_len) != 0 ||
        line[i + tag_len] != ':' || line[i + tag_len + 1] != ' ')
    {
        return false;
    }

    /* the text, anywhere in what the line says after its tag */
    for (i += tag_len + 2; i + text_len <= len; i++)
    {
        if (memcmp(line + i, text, text_len) == 0)
        {
            return true;
        }
    }

    return false;
}
