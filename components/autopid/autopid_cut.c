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
 * @file autopid_cut.c
 * @brief A reply longer than a row reads: said, never silent (2026-12-02,
 *        GitHub issue #1114).
 *
 * A row's reply passes three fixed sizes on its way to the expressions:
 *
 *   AP_RESP_MAX    the chip's text. The chip driver copies what fits into
 *                  the caller's buffer and reports nothing; a text that
 *                  fills the buffer ends somewhere in a line.
 *   AP_MAX_LINES   the line table (ap_resp_collect_lines counts the data
 *                  lines behind its end).
 *   AP_FRAMES_MAX  the bytes the expressions index (ap_resp_row_frames
 *                  counts the bytes behind its end).
 *
 * Until this day they were 2048 characters, 64 lines and 256 bytes, the
 * longest replies known then being 28 frames, and none of them said a word:
 * a body control module's record of 483 bytes (70 frames, a Nissan Ariya's
 * door and lock log) gave values for its first 32 frames and nothing for
 * the rest, with the row counted as a good poll. They are 160 frames now
 * (6144 characters, 160 lines, 1280 bytes), and a reply beyond that is
 * REPORTED: the values in front of the cut are published as before (they
 * are good: frames arrive in order), the poller counts the reply and names
 * the row once in the log, and the test route answers `cut` with the
 * sentence below.
 *
 * Not a limit of this file: the whole reply must arrive within the
 * request's time (AP_REQ_TIMEOUT in autopid_runner.c, 1.5 s). A reply that
 * runs into it fails as a request, with nothing published.
 */
#include "autopid_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"

/* the rows whose last reply was cut, by their index in the table: a row is
   named in the log once, and again only after a reply of it came whole or
   the tables were loaded (ap_cut_reset) */
static uint8_t  s_said[(AP_MAX_PIDS + 7) / 8] EXT_RAM_BSS_ATTR;
static char     s_row[AP_NAME_LEN] EXT_RAM_BSS_ATTR; /* the last one cut */
static uint32_t s_count;

bool ap_cut_text(char *resp, size_t size)
{
    if (resp == NULL || size < 2)
    {
        return false;
    }

    size_t len = strlen(resp);

    if (len + 1 < size)
    {
        return false; /* room was left: the chip's text is whole */
    }

    /* the last line is the one the copy ended in: `765 2A 11 2` would be
       read as a frame of three bytes, the last of them 0x02 */
    while (len > 0 && resp[len - 1] != '\r' && resp[len - 1] != '\n')
    {
        len--;
    }

    if (len > 0)
    {
        resp[len] = '\0';
    }

    return true;
}

const char *ap_cut_sentence(char *out, size_t out_len)
{
    snprintf(out, out_len, "the reply is longer than a row reads (%d bytes, "
             "%d frames of 8): what is behind B%d is not read",
             AP_FRAMES_MAX, AP_FRAMES_MAX / 8, AP_FRAMES_MAX - 1);
    return out;
}

bool ap_cut_note(const char *row, int index, bool cut)
{
    bool known = (index >= 0 && index < AP_MAX_PIDS);
    uint8_t bit = known ? (uint8_t)(1u << (index & 7)) : 0;

    if (!cut)
    {
        if (known)
        {
            s_said[index >> 3] &= (uint8_t)~bit;
        }

        return false;
    }

    s_count++;
    snprintf(s_row, sizeof(s_row), "%s", (row != NULL) ? row : "");

    if (!known)
    {
        return true; /* no row to remember it for: say it */
    }

    if ((s_said[index >> 3] & bit) != 0)
    {
        return false; /* said for this row already */
    }

    s_said[index >> 3] |= bit;
    return true;
}

void ap_cut_reset(void)
{
    /* the tables were loaded: an index names another row now, or the same
       one put in again. Found by the bench's second run on one boot
       (2026-12-02): its row came back at the index it had left, was counted
       and not named. The count and the last row's name are since boot */
    memset(s_said, 0, sizeof(s_said));
}

uint32_t ap_cut_stats(char *row, size_t row_len)
{
    if (row != NULL && row_len > 0)
    {
        snprintf(row, row_len, "%s", s_row);
    }

    return s_count;
}
