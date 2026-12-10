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
 * @file test_dtc_db_names.c
 * @brief The small decisions around the stored DTC databases
 *        (autopid_dtc_db_names.c, 2026-12-11): a name, a folder entry, a
 *        report code's key, why a listing is put back and not thinned
 *        out, how long looked-up descriptions hold, a query value decoded.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

static void test_dbf_name(void)
{
    char longest[AP_DTC_DB_NAME_LEN];
    char too_long[AP_DTC_DB_NAME_LEN + 1];

    memset(longest, 'a', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = '\0';
    memset(too_long, 'a', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = '\0';

    TEST_ASSERT_TRUE(ap_dtc_dbf_name_ok("generic"));
    TEST_ASSERT_TRUE(ap_dtc_dbf_name_ok("0_Over-ride9"));
    TEST_ASSERT_TRUE(ap_dtc_dbf_name_ok("a"));
    TEST_ASSERT_TRUE(ap_dtc_dbf_name_ok(longest));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok(too_long));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok(""));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok(NULL));
    /* nothing a path could be made of */
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok("../evil"));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok("a/b"));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok("a\\b"));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok("a.b"));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok(".."));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok("a b"));
    TEST_ASSERT_FALSE(ap_dtc_dbf_name_ok("caf\xC3\xA9"));
}

static void test_dbf_entry(void)
{
    char base[AP_DTC_DB_NAME_LEN];
    char file[AP_DTC_DB_NAME_LEN + 8];

    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_DB,
                      ap_dtc_dbf_entry("generic.db", false, 1234, base));
    TEST_ASSERT_EQUAL_STRING("generic", base);
    /* an empty file is a database's file (its header is judged elsewhere) */
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_DB, ap_dtc_dbf_entry("x.db", false, 0, base));
    TEST_ASSERT_EQUAL_STRING("x", base);

    /* the size: the largest the store writes is one, a byte more is not */
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_DB,
                      ap_dtc_dbf_entry("big.db", false, AP_DTC_DB_STORED_MAX,
                                       base));
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_TOO_LARGE,
                      ap_dtc_dbf_entry("big.db", false,
                                       AP_DTC_DB_STORED_MAX + 1, base));
    TEST_ASSERT_EQUAL_STRING("big", base);
    /* 20,000 lines of the longest text fit under the bound */
    TEST_ASSERT_TRUE(AP_DTC_DB_STORED_MAX >=
                     sizeof("#dtcdb1 20000\n") - 1 +
                     (size_t)AP_DTC_DB_ENTRIES_MAX * (5 + 1 + AP_DTC_DESC_MAX + 1));

    /* what is no database */
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO,
                      ap_dtc_dbf_entry("generic.db", true, 0, base));
    TEST_ASSERT_EQUAL_STRING("", base);
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO, ap_dtc_dbf_entry(".db", false, 9, base));
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO,
                      ap_dtc_dbf_entry("generic.txt", false, 9, base));
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO,
                      ap_dtc_dbf_entry("generic.DB", false, 9, base));
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO,
                      ap_dtc_dbf_entry("generic.db.tmp", false, 9, base));
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO,
                      ap_dtc_dbf_entry("a b.db", false, 9, base));
    TEST_ASSERT_EQUAL_STRING("", base);
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO, ap_dtc_dbf_entry(NULL, false, 9, base));

    /* the longest name is one, a character more is not (and overruns nothing) */
    memset(file, 'n', AP_DTC_DB_NAME_LEN - 1);
    strcpy(file + AP_DTC_DB_NAME_LEN - 1, ".db");
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_DB, ap_dtc_dbf_entry(file, false, 9, base));
    TEST_ASSERT_EQUAL(AP_DTC_DB_NAME_LEN - 1, strlen(base));
    memset(file, 'n', AP_DTC_DB_NAME_LEN);
    strcpy(file + AP_DTC_DB_NAME_LEN, ".db");
    TEST_ASSERT_EQUAL(AP_DBF_ENTRY_NO, ap_dtc_dbf_entry(file, false, 9, base));
}

static void test_dbf_base_code(void)
{
    char base[6];

    TEST_ASSERT_TRUE(ap_dtc_dbf_base_code("P0420", base));
    TEST_ASSERT_EQUAL_STRING("P0420", base);
    /* a failure type from a UDS source is described by its code */
    TEST_ASSERT_TRUE(ap_dtc_dbf_base_code("P2463-1F", base));
    TEST_ASSERT_EQUAL_STRING("P2463", base);
    TEST_ASSERT_TRUE(ap_dtc_dbf_base_code("U0100-", base));
    /* what no database keys on */
    TEST_ASSERT_FALSE(ap_dtc_dbf_base_code("P042", base));
    TEST_ASSERT_FALSE(ap_dtc_dbf_base_code("P04200", base));
    TEST_ASSERT_FALSE(ap_dtc_dbf_base_code("SPN110-0", base));
    TEST_ASSERT_FALSE(ap_dtc_dbf_base_code("SPN524287-31", base));
    TEST_ASSERT_FALSE(ap_dtc_dbf_base_code("", base));
    TEST_ASSERT_FALSE(ap_dtc_dbf_base_code(NULL, base));
}

static void test_dbf_set_card_names_push_a_flash_name_out(void)
{
    ap_dbf_set_t set;
    ap_dbf_set_t flash_only;

    /* why a card that fails half way is undone by going back to the
       listing of the flash alone: the set keeps the first names, so card
       names that come before a flash name take its place */
    ap_dtc_dbf_set_init(&set, "zflash");
    ap_dtc_dbf_set_add(&set, "zflash", false, 10);
    flash_only = set;

    for (int i = 0; i < AP_DTC_DB_MAX; i++)
    {
        char name[8];

        snprintf(name, sizeof(name), "c%02d", i);
        ap_dtc_dbf_set_add(&set, name, true, 10);
    }

    TEST_ASSERT_EQUAL(AP_DTC_DB_MAX, set.n);
    TEST_ASSERT_EQUAL(AP_DTC_DB_MAX + 1, set.total);

    for (int i = 0; i < set.n; i++)
    {
        TEST_ASSERT_TRUE(set.f[i].sd);          /* the flash name fell off */
    }

    TEST_ASSERT_TRUE(set.has[0]);               /* but it is still matched */
    /* the listing to go back to holds it */
    TEST_ASSERT_EQUAL(1, flash_only.n);
    TEST_ASSERT_EQUAL(1, flash_only.total);
    TEST_ASSERT_EQUAL_STRING("zflash", flash_only.f[0].name);
    TEST_ASSERT_FALSE(flash_only.f[0].sd);
}

static void test_desc_cache_holds(void)
{
    /* the same generation, inside the time */
    TEST_ASSERT_TRUE(ap_dtc_desc_cache_holds(true, 7, 7, 1000, 1000));
    TEST_ASSERT_TRUE(ap_dtc_desc_cache_holds(true, 7, 7, 1000,
                                             1000 + AP_DTC_DESC_CACHE_MS - 1));
    /* the time is up */
    TEST_ASSERT_FALSE(ap_dtc_desc_cache_holds(true, 7, 7, 1000,
                                              1000 + AP_DTC_DESC_CACHE_MS));
    /* a store or a delete moved the generation, also right away */
    TEST_ASSERT_FALSE(ap_dtc_desc_cache_holds(true, 7, 8, 1000, 1000));
    TEST_ASSERT_FALSE(ap_dtc_desc_cache_holds(true, 0xFFFFFFFFu, 0, 1000, 1001));
    /* nothing kept yet, and a clock that went back */
    TEST_ASSERT_FALSE(ap_dtc_desc_cache_holds(false, 7, 7, 1000, 1000));
    TEST_ASSERT_FALSE(ap_dtc_desc_cache_holds(true, 7, 7, 1000, 999));
}

static void decoded(const char *in, const char *want)
{
    char buf[64];

    snprintf(buf, sizeof(buf), "%s", in);
    ap_query_decode(buf);
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

static void test_query_decode(void)
{
    /* what a page sends for "catalyst system" */
    decoded("catalyst%20system", "catalyst system");
    decoded("catalyst+system", "catalyst system");
    decoded("P0420%2CP0171", "P0420,P0171");
    decoded("bank%201%2f2", "bank 1/2");        /* a small hex digit too */
    decoded("%C3%A9", "\xC3\xA9");
    decoded("plain", "plain");
    decoded("", "");
    /* what is no escape stays */
    decoded("100%", "100%");
    decoded("50%2", "50%2");
    decoded("%zz", "%zz");
    decoded("%%41", "%A");
    /* a zero byte would end the text early: left out */
    decoded("a%00b", "ab");
    ap_query_decode(NULL);                      /* nothing to do, no crash */
}

void run_dtc_db_names_tests(void)
{
    RUN_TEST(test_dbf_name);
    RUN_TEST(test_dbf_entry);
    RUN_TEST(test_dbf_base_code);
    RUN_TEST(test_dbf_set_card_names_push_a_flash_name_out);
    RUN_TEST(test_desc_cache_holds);
    RUN_TEST(test_query_decode);
}
