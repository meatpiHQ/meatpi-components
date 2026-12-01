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
 * @brief A reply a row did not get whole: said, never silent (2026-12-02,
 *        GitHub issue #1114).
 *
 * LONGER THAN A ROW READS. A row's reply passes three fixed sizes on its
 * way to the expressions:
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
 * (6144 characters, 160 lines, 1280 bytes).
 *
 * ENDED EARLY. The OBD chip ends a reply by itself: `ATST` is its wait for
 * the NEXT frame (600 ms as the prelude sets it, bench 2026-12-02: 550 ms
 * between an ECU's frames are read whole, 650 ms end the reply behind the
 * second frame), and with adaptive timing on, the chip's default, that wait
 * shrinks behind fast traffic (100 ms between frames ended a reply after
 * 67 ms). The row then holds the first frames of a reply whose first frame
 * announced more, and nothing said so either. ap_resp_row_frames reports
 * the bytes announced and the bytes that came. A row that needs the chip
 * to wait longer says so in its init (`ATAT0`, a longer `ATST`): the chip's
 * timeout is the chip's, set by command; the firmware's own wait for the
 * prompt counts silence, not the length of the answer (obd_chip_request).
 *
 * Either way the reply is REPORTED: the values in front of the end are
 * published as before (they are good: frames arrive in order), the poller
 * counts the reply and names the row once in the log, and the test route
 * answers `cut` with the sentence below. A raw row (the chip's CAN
 * formatting off) is not asked whether its reply ended early: no flow
 * control goes out for it, the first frame is all it asks for.
 */
#include "autopid_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"

/* the rows whose last reply was not whole, by their index in the table: a
   row is named in the log once, and again only after a reply of it came
   whole or the tables were loaded (ap_cut_reset) */
static uint8_t       s_said[(AP_MAX_PIDS + 7) / 8] EXT_RAM_BSS_ATTR;
static char          s_row[AP_NAME_LEN] EXT_RAM_BSS_ATTR; /* the last one */
static ap_resp_end_t s_last EXT_RAM_BSS_ATTR;             /* ... and how  */
static uint32_t      s_count;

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

bool ap_cut_short(const ap_resp_end_t *end)
{
    return end != NULL && (end->over || (end->owed > 0 && end->got < end->owed));
}

const char *ap_cut_sentence(const ap_resp_end_t *end, char *out,
                            size_t out_len)
{
    if (end != NULL && !end->over && end->owed > 0 && end->got < end->owed)
    {
        snprintf(out, out_len, "the reply ended early: %u of %u bytes came "
                 "(the next frame did not come within the OBD chip's wait: "
                 "ATST in the row's init sets it, ATAT0 keeps it from "
                 "shrinking)", (unsigned)end->got, (unsigned)end->owed);
        return out;
    }

    snprintf(out, out_len, "the reply is longer than a row reads (%d bytes, "
             "%d frames of 8): what is behind B%d is not read",
             AP_FRAMES_MAX, AP_FRAMES_MAX / 8, AP_FRAMES_MAX - 1);
    return out;
}

bool ap_cut_note(const char *row, int index, const ap_resp_end_t *end)
{
    bool known = (index >= 0 && index < AP_MAX_PIDS);
    uint8_t bit = known ? (uint8_t)(1u << (index & 7)) : 0;

    if (!ap_cut_short(end))
    {
        if (known)
        {
            s_said[index >> 3] &= (uint8_t)~bit;
        }

        return false;
    }

    s_count++;
    s_last = *end;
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
       and not named. The count and the last row are since boot */
    memset(s_said, 0, sizeof(s_said));
}

uint32_t ap_cut_stats(char *row, size_t row_len, ap_resp_end_t *last)
{
    if (row != NULL && row_len > 0)
    {
        snprintf(row, row_len, "%s", s_row);
    }

    if (last != NULL)
    {
        *last = s_last;
    }

    return s_count;
}
