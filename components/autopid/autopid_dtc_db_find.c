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
 * @file autopid_dtc_db_find.c
 * @brief PURE helpers of the on-demand DTC database (2026-12-03): the
 *        bisecting lookup in a stored file through a reader callback, the
 *        chunked serializer (the same bytes as ap_dtc_db_serialize) and the
 *        upper bound of the entries an upload can hold. Host-tested.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "autopid_private.h"

/* "CODE\t" + the longest description; a read gets a few bytes more */
#define LINE_TEXT_MAX (5 + 1 + AP_DTC_DESC_MAX)
#define LINE_BUF      (LINE_TEXT_MAX + 1 + 8)

/** Read the stored line that starts at @p off into @p buf. A valid line
 *  is "CODE\tDESC" up to a newline or the file's end.
 *  @return its text length (without the newline), or 0 when the read
 *  fails or the line is torn, too long or not of the form. */
static size_t read_line(ap_dtc_db_read_at_t rd, void *ctx, size_t file_len,
                        size_t off, char *buf)
{
    if (off >= file_len)
    {
        return 0;
    }

    size_t want = file_len - off;

    if (want > LINE_BUF)
    {
        want = LINE_BUF;
    }

    int got = rd(ctx, (uint32_t)off, buf, want);

    if (got <= 0 || (size_t)got > want)
    {
        return 0;
    }

    size_t n = 0;

    while (n < (size_t)got && buf[n] != '\n')
    {
        n++;
    }

    if (n == (size_t)got && off + n != file_len)
    {
        return 0;                   /* no newline inside the bound      */
    }

    if (n < 6 || n > LINE_TEXT_MAX || buf[5] != '\t')
    {
        return 0;
    }

    return n;
}

/** The first line start at or after @p from (1 <= from <= file_len): the
 *  offset behind the first newline at or after from - 1.
 *  @return the offset (file_len when no line follows), or SIZE_MAX when
 *  the read fails or no newline is near (a torn file). */
static size_t line_start_from(ap_dtc_db_read_at_t rd, void *ctx,
                              size_t file_len, size_t from)
{
    char buf[LINE_BUF];
    size_t at = from - 1;
    size_t want = file_len - at;

    if (want > sizeof(buf))
    {
        want = sizeof(buf);
    }

    int got = rd(ctx, (uint32_t)at, buf, want);

    if (got <= 0 || (size_t)got > want)
    {
        return SIZE_MAX;
    }

    for (int i = 0; i < got; i++)
    {
        if (buf[i] == '\n')
        {
            return at + (size_t)i + 1;
        }
    }

    return (at + (size_t)got == file_len) ? file_len : SIZE_MAX;
}

static bool give(const char *line, size_t text_len, char *out,
                 size_t out_cap)
{
    size_t d = text_len - 6;

    if (out != NULL && out_cap > 0)
    {
        if (d > out_cap - 1)
        {
            d = out_cap - 1;
        }

        memcpy(out, line + 6, d);
        out[d] = '\0';
    }

    return true;
}

bool ap_dtc_db_find(ap_dtc_db_read_at_t rd, void *ctx, size_t file_len,
                    const char *code, char *out, size_t out_cap)
{
    char buf[LINE_BUF];

    if (rd == NULL || code == NULL || strlen(code) != 5 ||
        file_len < 9 || file_len > UINT32_MAX)
    {
        return false;
    }

    /* header "#dtcdb1 <n>\n": the data starts behind its newline */
    size_t head = (file_len < 32) ? file_len : 32;
    int got = rd(ctx, 0, buf, head);

    if (got < 9 || (size_t)got > head || memcmp(buf, "#dtcdb1 ", 8) != 0)
    {
        return false;
    }

    size_t lo = 0;

    while (lo < (size_t)got && buf[lo] != '\n')
    {
        lo++;
    }

    if (lo == (size_t)got)
    {
        return false;
    }

    lo++;

    /* the target's line start, when the code is there, is in [lo, hi) */
    size_t hi = file_len;

    while (hi - lo >= 2)
    {
        size_t mid = lo + (hi - lo) / 2;
        size_t s = line_start_from(rd, ctx, file_len, mid);

        if (s == SIZE_MAX)
        {
            return false;
        }

        if (s >= hi)
        {
            hi = mid;               /* no line starts in [mid, hi)      */
            continue;
        }

        size_t n = read_line(rd, ctx, file_len, s, buf);

        if (n == 0)
        {
            return false;
        }

        int c = memcmp(code, buf, 5);

        if (c == 0)
        {
            return give(buf, n, out, out_cap);
        }

        if (c < 0)
        {
            hi = mid;               /* nothing starts in [mid, s)       */
        }
        else
        {
            lo = s + 1;
        }
    }

    /* at most one position is left: the first line start at or after lo */
    size_t s = (lo == 0 || lo >= file_len) ? file_len
                                           : line_start_from(rd, ctx,
                                                             file_len, lo);

    if (s == SIZE_MAX || s >= hi)
    {
        return false;
    }

    size_t n = read_line(rd, ctx, file_len, s, buf);

    if (n == 0 || memcmp(code, buf, 5) != 0)
    {
        return false;
    }

    return give(buf, n, out, out_cap);
}

/* ---- chunked serializer ------------------------------------------------------ */

void ap_dtc_db_ser_begin(ap_dtc_db_ser_t *st, const char *scratch,
                         const ap_dtc_db_item_t *items, int n)
{
    memset(st, 0, sizeof(*st));
    st->scratch = scratch;
    st->items = items;
    st->n = n;
    st->len = (size_t)snprintf(st->line, sizeof(st->line),
                               "#dtcdb1 %d\n", n);
}

size_t ap_dtc_db_ser_next(ap_dtc_db_ser_t *st, char *out, size_t cap)
{
    size_t w = 0;

    while (w < cap)
    {
        if (st->pos >= st->len)
        {
            if (st->next >= st->n)
            {
                break;
            }

            const ap_dtc_db_item_t *it = &st->items[st->next++];
            size_t d = (it->len > AP_DTC_DESC_MAX) ? AP_DTC_DESC_MAX
                                                   : it->len;

            memcpy(st->line, it->code, 5);
            st->line[5] = '\t';
            memcpy(st->line + 6, st->scratch + it->off, d);
            st->len = 6 + d;
            st->line[st->len++] = '\n';
            st->pos = 0;
        }

        size_t k = st->len - st->pos;

        if (k > cap - w)
        {
            k = cap - w;
        }

        memcpy(out + w, st->line + st->pos, k);
        st->pos += k;
        w += k;
    }

    return w;
}

/* ---- the entries an upload can hold ------------------------------------------ */

size_t ap_dtc_db_entries_bound(const char *in, size_t in_len)
{
    size_t bound;
    size_t i = 0;

    while (i < in_len && (in[i] == ' ' || in[i] == '\t' ||
                          in[i] == '\r' || in[i] == '\n'))
    {
        i++;
    }

    if (i < in_len && (in[i] == '{' || in[i] == '['))
    {
        /* an entry takes at least `"CODE":""` (10 bytes) in a map and
           more in an array's object, so n entries need n * 10 bytes */
        bound = in_len / 10;
    }
    else
    {
        /* a line makes one entry at most, and takes at least the 5 code
           characters and a newline (the last line may lack it) */
        size_t lines = 1;

        for (size_t k = 0; k < in_len; k++)
        {
            lines += (in[k] == '\n') ? 1 : 0;
        }

        bound = (in_len + 1) / 6;

        if (lines < bound)
        {
            bound = lines;
        }
    }

    bound += 1;

    return (bound > AP_DTC_DB_ENTRIES_MAX) ? AP_DTC_DB_ENTRIES_MAX : bound;
}

/* ---- the files found, and the search's line splitter (2026-12-03) --------------- */

void ap_dtc_dbf_set_init(ap_dbf_set_t *set, const char *match)
{
    memset(set, 0, sizeof(*set));
    set->match = match;
}

void ap_dtc_dbf_set_add(ap_dbf_set_t *set, const char *name, bool sd,
                        size_t size)
{
    int pos = 0;

    set->total++;
    set->sd_total += sd ? 1 : 0;

    if (set->match != NULL && strcmp(set->match, name) == 0)
    {
        set->has[sd ? 1 : 0] = true;
    }

    /* by name, the flash copy first when both places hold one */
    while (pos < set->n)
    {
        int c = strcmp(set->f[pos].name, name);

        if (c > 0 || (c == 0 && set->f[pos].sd && !sd))
        {
            break;
        }

        pos++;
    }

    if (pos >= AP_DTC_DB_MAX)
    {
        return;                     /* the highest names fall off       */
    }

    int last = (set->n < AP_DTC_DB_MAX) ? set->n : AP_DTC_DB_MAX - 1;

    for (int i = last; i > pos; i--)
    {
        set->f[i] = set->f[i - 1];
    }

    ap_dbf_t *e = &set->f[pos];

    snprintf(e->name, sizeof(e->name), "%s", name);
    e->sd = sd;
    e->size = size;
    e->entries = -1;

    if (set->n < AP_DTC_DB_MAX)
    {
        set->n++;
    }
}

size_t ap_dtc_db_split(char *buf, size_t end, size_t cap, bool final,
                       ap_dtc_db_line_fn fn, void *ctx, bool *dropping)
{
    size_t pos = 0;

    if (*dropping)
    {
        /* the tail of an overlong line: up to and with its newline */
        while (pos < end && buf[pos] != '\n')
        {
            pos++;
        }

        if (pos >= end)
        {
            return 0;               /* all of it belongs to that line   */
        }

        pos++;
        *dropping = false;
    }

    for (size_t i = pos; i < end; i++)
    {
        if (buf[i] == '\n')
        {
            fn(ctx, buf + pos, i - pos);
            pos = i + 1;
        }
    }

    if (final)
    {
        fn(ctx, buf + pos, end - pos);
        return 0;
    }

    size_t keep = end - pos;

    if (keep >= cap)
    {
        *dropping = true;           /* no valid line is that long       */
        return 0;
    }

    memmove(buf, buf + pos, keep);
    return keep;
}

/* ---- a code prefix: the fast search (2026-12-03) ---------------------------------- */

bool ap_dtc_db_code_prefix(const char *q, char out[6], size_t *plen)
{
    size_t n = (q != NULL) ? strlen(q) : 0;

    if (n < 2 || n > 5)
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        char c = q[i];

        if (c >= 'a' && c <= 'z')
        {
            c = (char)(c - 'a' + 'A');
        }

        /* a code's second character is 0..3 (SAE J2012), so a word such
         * as "cab" or "bad" stays a text search */
        bool ok = (i == 0) ? (c == 'P' || c == 'B' || c == 'C' || c == 'U')
                  : (i == 1) ? (c >= '0' && c <= '3')
                             : ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'));

        if (!ok)
        {
            return false;
        }

        out[i] = c;
    }

    out[n] = '\0';
    *plen = n;
    return true;
}

size_t ap_dtc_db_lower_bound(ap_dtc_db_read_at_t rd, void *ctx,
                             size_t file_len, const char *prefix,
                             size_t plen)
{
    char buf[LINE_BUF];

    if (rd == NULL || prefix == NULL || plen == 0 || plen > 5 ||
        file_len < 9 || file_len > UINT32_MAX)
    {
        return SIZE_MAX;
    }

    /* header "#dtcdb1 <n>\n": the data starts behind its newline */
    size_t head = (file_len < 32) ? file_len : 32;
    int got = rd(ctx, 0, buf, head);

    if (got < 9 || (size_t)got > head || memcmp(buf, "#dtcdb1 ", 8) != 0)
    {
        return SIZE_MAX;
    }

    size_t lo = 0;

    while (lo < (size_t)got && buf[lo] != '\n')
    {
        lo++;
    }

    if (lo == (size_t)got)
    {
        return SIZE_MAX;
    }

    lo++;

    /* ans: the first line known to be at or after the prefix (file_len =
       none yet); the line starts left to look at are in [lo, hi) */
    size_t ans = file_len;
    size_t hi = file_len;

    while (hi > lo)
    {
        size_t s;

        if (hi - lo >= 2)
        {
            size_t mid = lo + (hi - lo) / 2;

            s = line_start_from(rd, ctx, file_len, mid);

            if (s != SIZE_MAX && s >= hi)
            {
                hi = mid;           /* no line starts in [mid, hi)      */
                continue;
            }
        }
        else
        {
            /* one position left: the first line start at or after lo */
            s = (lo >= file_len) ? file_len
                                 : line_start_from(rd, ctx, file_len, lo);

            if (s != SIZE_MAX && s >= hi)
            {
                break;
            }
        }

        if (s == SIZE_MAX || read_line(rd, ctx, file_len, s, buf) == 0)
        {
            return SIZE_MAX;        /* torn */
        }

        if (memcmp(buf, prefix, plen) >= 0)
        {
            ans = s;                /* a line at or after the prefix    */

            if (hi - lo < 2)
            {
                break;
            }

            hi = (s > lo) ? s : lo; /* look further left of it          */
        }
        else
        {
            lo = s + 1;
        }
    }

    return ans;
}
