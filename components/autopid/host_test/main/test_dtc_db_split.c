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
 * @file test_dtc_db_split.c
 * @brief Host suite for the search side of the on-demand DTC database
 *        (autopid_dtc_db_find.c, 2026-12-03): the line splitter that cuts a
 *        read buffer into lines (a line over two reads, no final newline,
 *        an overlong line dropped with its tail) and the ordering of the
 *        files found in the two folders. Run from test_main.c's app_main.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

/* ---- the search's line splitter ------------------------------------------------------------- */

typedef struct
{
    char   text[16][128];
    size_t len[16];
    int    n;
} lines_t;

static void collect(void *ctx, const char *line, size_t len)
{
    lines_t *l = ctx;

    if (l->n < 16 && len < 128)
    {
        memcpy(l->text[l->n], line, len);
        l->text[l->n][len] = '\0';
        l->len[l->n++] = len;
    }
}

void test_dtcfind_split_across_reads_and_no_final_newline(void)
{
    const char *file = "#dtcdb1 3\nP0001\tone\nP0002\ttwo\nP0003\tthree";
    size_t flen = strlen(file);

    /* the file handed over in reads of every size, a 20-byte buffer */
    for (size_t step = 1; step <= flen; step++)
    {
        char buf[20];
        lines_t l = { .n = 0 };
        size_t keep = 0, at = 0;
        bool drop = false;

        while (true)
        {
            size_t want = sizeof(buf) - keep;
            size_t got = (flen - at < step) ? flen - at : step;

            if (got > want)
            {
                got = want;
            }

            memcpy(buf + keep, file + at, got);
            at += got;
            keep = ap_dtc_db_split(buf, keep + got, sizeof(buf), got == 0,
                                   collect, &l, &drop);

            if (got == 0)
            {
                break;
            }
        }

        TEST_ASSERT_EQUAL(4, l.n);
        TEST_ASSERT_EQUAL_STRING("#dtcdb1 3", l.text[0]);
        TEST_ASSERT_EQUAL_STRING("P0002\ttwo", l.text[2]);
        TEST_ASSERT_EQUAL_STRING("P0003\tthree", l.text[3]);     /* last */
    }

    /* a final newline makes no empty extra line out of the rest */
    char b2[] = "a\nb\n";
    lines_t l2 = { .n = 0 };
    bool d2 = false, d3 = false;

    TEST_ASSERT_EQUAL(0, ap_dtc_db_split(b2, 4, sizeof(b2), false, collect,
                                         &l2, &d2));
    TEST_ASSERT_EQUAL(2, l2.n);
    TEST_ASSERT_EQUAL(0, ap_dtc_db_split(b2, 0, sizeof(b2), true, collect,
                                         &l2, &d2));
    TEST_ASSERT_EQUAL(0, l2.len[2]);        /* the empty rest, length 0 */

    /* a rest that fills the buffer (no newline in it) is dropped */
    char b3[8];
    lines_t l3 = { .n = 0 };

    memset(b3, 'x', sizeof(b3));
    TEST_ASSERT_EQUAL(0, ap_dtc_db_split(b3, sizeof(b3), sizeof(b3), false,
                                         collect, &l3, &d3));
    TEST_ASSERT_EQUAL(0, l3.n);
    TEST_ASSERT_TRUE(d3);
}

/* ---- the files found: name order, flash before the card, the cap ------------------------- */

void test_dtcfind_file_set_order_and_cap(void)
{
    ap_dbf_set_t set;

    ap_dtc_dbf_set_init(&set, "b");
    ap_dtc_dbf_set_add(&set, "c", false, 30);
    ap_dtc_dbf_set_add(&set, "a", true, 10);
    ap_dtc_dbf_set_add(&set, "b", true, 21);
    ap_dtc_dbf_set_add(&set, "b", false, 20);
    TEST_ASSERT_EQUAL(4, set.n);
    TEST_ASSERT_EQUAL(4, set.total);
    TEST_ASSERT_EQUAL_STRING("a", set.f[0].name);
    TEST_ASSERT_TRUE(set.f[0].sd);
    TEST_ASSERT_EQUAL_STRING("b", set.f[1].name);
    TEST_ASSERT_FALSE(set.f[1].sd);                 /* flash first   */
    TEST_ASSERT_EQUAL(20, set.f[1].size);
    TEST_ASSERT_EQUAL_STRING("b", set.f[2].name);
    TEST_ASSERT_TRUE(set.f[2].sd);
    TEST_ASSERT_EQUAL_STRING("c", set.f[3].name);
    TEST_ASSERT_TRUE(set.has[0] && set.has[1]);

    /* ten names in a bad order: the first eight by name kept, all
       counted, and a name that falls off is still found by `match` */
    const char *names[] = { "n5", "n9", "n1", "n7", "n3", "n0", "n8", "n2",
                            "n6", "n4" };

    ap_dtc_dbf_set_init(&set, "n9");

    for (int i = 0; i < 10; i++)
    {
        ap_dtc_dbf_set_add(&set, names[i], i % 2 == 1, 100 + (size_t)i);
    }

    TEST_ASSERT_EQUAL(AP_DTC_DB_MAX, set.n);
    TEST_ASSERT_EQUAL(10, set.total);
    TEST_ASSERT_EQUAL_STRING("n0", set.f[0].name);
    TEST_ASSERT_EQUAL_STRING("n7", set.f[7].name);
    TEST_ASSERT_TRUE(set.has[1] && !set.has[0]);    /* n9 on the card */

    for (int i = 1; i < set.n; i++)
    {
        TEST_ASSERT_TRUE(strcmp(set.f[i - 1].name, set.f[i].name) < 0);
    }
}

/* ---- an overlong line is dropped whole, its tail too ------------------------ */

/** Hand @p file over in reads of @p step through a buffer of @p cap, as
 *  the search does; @return whether a line was dropped. */
static bool feed(const char *file, size_t flen, size_t step, size_t cap,
                 lines_t *l)
{
    char buf[256];
    size_t keep = 0, at = 0;
    bool drop = false, dropped = false;

    TEST_ASSERT_TRUE(cap <= sizeof(buf));

    while (true)
    {
        size_t got = (flen - at < step) ? flen - at : step;

        if (got > cap - keep)
        {
            got = cap - keep;
        }

        memcpy(buf + keep, file + at, got);
        at += got;
        keep = ap_dtc_db_split(buf, keep + got, cap, got == 0, collect, l,
                               &drop);
        dropped = dropped || drop;

        if (got == 0)
        {
            break;
        }
    }

    return dropped;
}

void test_dtcfind_overlong_line_is_dropped_with_its_tail(void)
{
    /* 40 characters in a line, a buffer of 16: the line fills it before
       its newline comes, and what is left of the line must not turn up
       as a line of its own */
    const char *file =
        "P0001\tok\n"
        "P0002\t0123456789012345678901234567890123\n"
        "P0003\tfine\n";

    for (size_t step = 1; step <= 40; step += 3)
    {
        lines_t l = { .n = 0 };

        TEST_ASSERT_TRUE(feed(file, strlen(file), step, 16, &l));
        TEST_ASSERT_TRUE(l.n == 2 || (l.n == 3 && l.len[2] == 0)); /* + the empty rest */
        TEST_ASSERT_EQUAL_STRING("P0001\tok", l.text[0]);
        TEST_ASSERT_EQUAL_STRING("P0003\tfine", l.text[1]);
    }

    /* the tail of the long line without any newline behind it */
    lines_t l2 = { .n = 0 };

    TEST_ASSERT_TRUE(feed("P0001\tok\nxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", 39, 5,
                          16, &l2));
    TEST_ASSERT_EQUAL(1, l2.n);
}

/* ---- the longest line (102 bytes) last, with no final newline -------------------------------- */

void test_dtcfind_search_longest_line_at_the_end_without_newline(void)
{
    char file[1500];
    char want[AP_DTC_DESC_MAX + 1];
    size_t w = 0;
    const size_t caps[] = { 110, 128, 256 };

    memset(want, 'z', AP_DTC_DESC_MAX);
    want[AP_DTC_DESC_MAX] = '\0';
    w += (size_t)snprintf(file, sizeof(file), "#dtcdb1 9\n");

    for (int i = 0; i < 8; i++)
    {
        w += (size_t)snprintf(file + w, sizeof(file) - w, "P000%d\tshort %d\n",
                              i, i);
    }

    w += (size_t)snprintf(file + w, sizeof(file) - w, "P0009\t%s", want);

    for (size_t ci = 0; ci < sizeof(caps) / sizeof(caps[0]); ci++)
    {
        for (size_t step = 1; step <= 120; step += 7)
        {
            lines_t l = { .n = 0 };

            TEST_ASSERT_FALSE(feed(file, w, step, caps[ci], &l));
            TEST_ASSERT_EQUAL(10, l.n);             /* header + 9 lines */
            TEST_ASSERT_EQUAL(101, l.len[9]);   /* 102 with its newline */
            TEST_ASSERT_EQUAL_MEMORY("P0009\t", l.text[9], 6);
            TEST_ASSERT_EQUAL_STRING(want, l.text[9] + 6);
        }
    }
}

void run_dtc_db_split_tests(void)
{
    RUN_TEST(test_dtcfind_split_across_reads_and_no_final_newline);
    RUN_TEST(test_dtcfind_file_set_order_and_cap);
    RUN_TEST(test_dtcfind_overlong_line_is_dropped_with_its_tail);
    RUN_TEST(test_dtcfind_search_longest_line_at_the_end_without_newline);
}
