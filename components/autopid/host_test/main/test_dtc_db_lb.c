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
 * @file test_dtc_db_lb.c
 * @brief Host suite for the code-prefix search of the on-demand DTC database
 *        (autopid_dtc_db_find.c, 2026-12-03): which queries are a code
 *        prefix, and the lower bound that bisects a stored file to the first
 *        line at or after it. Run from test_main.c's app_main.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

typedef struct
{
    const char *data;
    size_t      len;
    int         reads;
    int         bad;        /* reads outside the file or over 128 bytes */
} mem_t;

static int mem_read(void *ctx, uint32_t off, char *buf, size_t n)
{
    mem_t *m = ctx;

    m->reads++;

    if (off >= m->len || n == 0 || n > 128)
    {
        m->bad++;
        return -1;
    }

    size_t k = (n < m->len - off) ? n : m->len - off;

    memcpy(buf, m->data + off, k);
    return (int)k;
}

static const char *k_five =
    "#dtcdb1 5\n"
    "B1000\tECU internal fault\n"
    "C0035\tLeft front wheel speed\n"
    "P0171\tSystem too lean bank 1\n"
    "P0420\tCatalyst efficiency low\n"
    "U0100\tLost comm with ECM\n";

/* ---- a code prefix: the lower bound -------------------------------------------------------- */

void test_dtcfind_code_prefix_shape(void)
{
    char p[6];
    size_t n = 0;

    TEST_ASSERT_TRUE(ap_dtc_db_code_prefix("b0019", p, &n));
    TEST_ASSERT_EQUAL_STRING("B0019", p);
    TEST_ASSERT_EQUAL(5, n);
    TEST_ASSERT_TRUE(ap_dtc_db_code_prefix("P0", p, &n));
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_TRUE(ap_dtc_db_code_prefix("u01f", p, &n));
    TEST_ASSERT_EQUAL_STRING("U01F", p);
    TEST_ASSERT_TRUE(ap_dtc_db_code_prefix("C3", p, &n));
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("cab", p, &n));  /* a word */
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("bad", p, &n));
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("P4", p, &n));   /* 2nd 0..3 */

    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("p", p, &n));       /* 1 char */
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("", p, &n));
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix(NULL, p, &n));
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("P04200", p, &n));  /* 6 chars */
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("X0420", p, &n));   /* letter */
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("P04G0", p, &n));   /* not hex */
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("P 042", p, &n));
    TEST_ASSERT_FALSE(ap_dtc_db_code_prefix("catalyst", p, &n));
}

/** The expected lower bound, by a plain walk over the lines. */
static size_t lb_expect(const char *d, size_t len, const char *prefix,
                        size_t plen)
{
    size_t at = 0;

    while (at < len && d[at] != '\n')
    {
        at++;
    }

    at++;

    while (at < len)
    {
        if (memcmp(d + at, prefix, plen) >= 0)
        {
            return at;
        }

        while (at < len && d[at] != '\n')
        {
            at++;
        }

        at++;
    }

    return len;
}

static void lb_check(const char *d, size_t len, const char *prefix)
{
    mem_t m;
    size_t plen = strlen(prefix);

    m.data = d;
    m.len = len;
    m.reads = 0;
    m.bad = 0;
    TEST_ASSERT_EQUAL(lb_expect(d, len, prefix, plen),
                      ap_dtc_db_lower_bound(mem_read, &m, len, prefix,
                                            plen));
    TEST_ASSERT_EQUAL(0, m.bad);
}

void test_dtcfind_lower_bound_edges(void)
{
    const char *five = k_five;      /* B1000 C0035 P0171 P0420 U0100 */
    size_t len = strlen(five);
    const char *probes[] = { "A0", "B", "B1", "B1000", "B1001", "B2", "C",
                             "C0035", "C1", "P", "P0", "P01", "P0171",
                             "P0172", "P0420", "P05", "U", "U0100", "U0101",
                             "U1", "Z9" };

    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++)
    {
        lb_check(five, len, probes[i]);
    }

    /* the first line is at the data start, "after all" is the length */
    mem_t m;

    m.data = five; m.len = len; m.reads = 0; m.bad = 0;
    TEST_ASSERT_EQUAL(10, ap_dtc_db_lower_bound(mem_read, &m, len, "A0", 2));
    TEST_ASSERT_EQUAL(len, ap_dtc_db_lower_bound(mem_read, &m, len, "U1", 2));
    TEST_ASSERT_EQUAL(10, ap_dtc_db_lower_bound(mem_read, &m, len, "B1000",
                                                5));

    /* one entry, none, no final newline */
    const char *one = "#dtcdb1 1\nP0420\tx\n";
    const char *none = "#dtcdb1 0\n";
    const char *nonl = "#dtcdb1 2\nP0420\tx\nP0421\tno newline";

    lb_check(one, strlen(one), "P0420");
    lb_check(one, strlen(one), "P0");
    lb_check(one, strlen(one), "P1");
    lb_check(one, strlen(one), "B0");
    lb_check(none, strlen(none), "P0");
    lb_check(nonl, strlen(nonl), "P0421");
    lb_check(nonl, strlen(nonl), "P0422");
    lb_check(nonl, strlen(nonl), "P04");

    /* refused: no reader, a bad header, a prefix of 0 or 6 */
    m.data = nonl; m.len = strlen(nonl);
    TEST_ASSERT_EQUAL(SIZE_MAX, ap_dtc_db_lower_bound(NULL, &m, 20, "P0", 2));
    TEST_ASSERT_EQUAL(SIZE_MAX, ap_dtc_db_lower_bound(mem_read, &m,
                                                      strlen(nonl), "P0", 0));
    TEST_ASSERT_EQUAL(SIZE_MAX, ap_dtc_db_lower_bound(mem_read, &m,
                                                      strlen(nonl), "P04200",
                                                      6));
    m.data = "junk junk junk"; m.len = 14;
    TEST_ASSERT_EQUAL(SIZE_MAX, ap_dtc_db_lower_bound(mem_read, &m, 14, "P0",
                                                      2));
}

void test_dtcfind_lower_bound_runs_in_a_big_file(void)
{
    size_t cap = 6000 * 40 + 64;
    char *buf = malloc(cap);
    char code[6];
    size_t w;
    mem_t m;

    TEST_ASSERT_NOT_NULL(buf);
    w = (size_t)snprintf(buf, cap, "#dtcdb1 6000\n");

    /* P0000, P0002 ... P2EDE: 6000 even codes */
    for (int i = 0; i < 6000; i++)
    {
        w += (size_t)snprintf(buf + w, cap - w, "P%04X\tentry %d\n", i * 2, i);
    }

    m.data = buf;
    m.len = w;

    /* every kind of prefix, the run it makes counted against the walk */
    const char *probes[] = { "A0", "P", "P0", "P00", "P001", "P0010", "P0011",
                             "P1", "P1F", "P2E", "P2EDE", "P2EDF", "P3",
                             "U", "B0", "P2EDD" };

    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++)
    {
        size_t plen = strlen(probes[i]);
        size_t want = lb_expect(buf, w, probes[i], plen);

        m.reads = 0;
        m.bad = 0;
        TEST_ASSERT_EQUAL(want, ap_dtc_db_lower_bound(mem_read, &m, w,
                                                      probes[i], plen));
        TEST_ASSERT_EQUAL(0, m.bad);
        TEST_ASSERT_TRUE(m.reads <= 45);
    }

    /* a prefix that spans many lines: P1 = 0x1000..0x1FFF, 2048 even codes */
    size_t a = lb_expect(buf, w, "P1", 2);
    size_t run = 0;

    for (size_t at = a; at < w; )
    {
        if (memcmp(buf + at, "P1", 2) != 0)
        {
            break;
        }

        run++;

        while (at < w && buf[at] != '\n')
        {
            at++;
        }

        at++;
    }

    TEST_ASSERT_EQUAL(2048, run);

    /* every exact code, the lower bound sits on its own line */
    for (int i = 0; i < 6000; i += 13)
    {
        snprintf(code, sizeof(code), "P%04X", i * 2);
        m.reads = 0;
        size_t at = ap_dtc_db_lower_bound(mem_read, &m, w, code, 5);

        TEST_ASSERT_TRUE(at < w);
        TEST_ASSERT_EQUAL_MEMORY(code, buf + at, 5);
    }

    /* the file cut at many lengths: no read outside, never a wrong hit */
    for (size_t cut = 9; cut < 400; cut++)
    {
        m.len = cut;
        m.bad = 0;
        (void)ap_dtc_db_lower_bound(mem_read, &m, cut, "P0010", 5);
        TEST_ASSERT_EQUAL(0, m.bad);
    }

    free(buf);
}

void run_dtc_db_lb_tests(void)
{
    RUN_TEST(test_dtcfind_code_prefix_shape);
    RUN_TEST(test_dtcfind_lower_bound_edges);
    RUN_TEST(test_dtcfind_lower_bound_runs_in_a_big_file);
}
