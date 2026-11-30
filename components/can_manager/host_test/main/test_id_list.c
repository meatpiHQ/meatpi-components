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
 * @file test_id_list.c
 * @brief Host tests of can_id_list.c: the text of a connection row's
 *        `can_ids` read into a list, what the list lets pass, and every
 *        text it refuses with the sentence the user gets.
 */
#include <string.h>

#include "unity.h"

#include "can_id_list.h"

static can_id_list_t s_list;
static char s_err[96];

static bool parse(const char *text)
{
    s_err[0] = '\0';
    return can_id_list_parse(text, &s_list, s_err, sizeof(s_err));
}

static void test_empty_text_is_no_list(void)
{
    TEST_ASSERT_TRUE(parse(""));
    TEST_ASSERT_EQUAL_UINT8(0, s_list.count);
    TEST_ASSERT_TRUE(parse(NULL));
    TEST_ASSERT_EQUAL_UINT8(0, s_list.count);
    TEST_ASSERT_TRUE(parse(" , ,\t\r\n"));
    TEST_ASSERT_EQUAL_UINT8(0, s_list.count);

    /* no list: every frame passes, both kinds */
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x123, false));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x18DAF110, true));
    TEST_ASSERT_TRUE(can_id_list_match(NULL, 0x123, false));
}

static void test_single_ids_both_kinds(void)
{
    TEST_ASSERT_TRUE(parse("0C0, 1F9,280 18DAF110"));
    TEST_ASSERT_EQUAL_UINT8(4, s_list.count);
    TEST_ASSERT_EQUAL_HEX32(0x0C0, s_list.span[0].lo);
    TEST_ASSERT_EQUAL_HEX32(0x0C0, s_list.span[0].hi);
    TEST_ASSERT_FALSE(s_list.span[0].ext);
    TEST_ASSERT_EQUAL_HEX32(0x18DAF110, s_list.span[3].lo);
    TEST_ASSERT_TRUE(s_list.span[3].ext);

    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x0C0, false));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x1F9, false));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x280, false));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x18DAF110, true));
    TEST_ASSERT_FALSE(can_id_list_match(&s_list, 0x281, false));
    TEST_ASSERT_FALSE(can_id_list_match(&s_list, 0x18DAF111, true));
}

static void test_kind_follows_value_and_digits(void)
{
    /* up to 7FF with fewer than eight digits: 11-bit, leading zeros or not */
    TEST_ASSERT_TRUE(parse("7 07E8 0x7FF"));
    TEST_ASSERT_EQUAL_UINT8(3, s_list.count);
    TEST_ASSERT_FALSE(s_list.span[0].ext);
    TEST_ASSERT_FALSE(s_list.span[1].ext);
    TEST_ASSERT_EQUAL_HEX32(0x7E8, s_list.span[1].lo);
    TEST_ASSERT_FALSE(s_list.span[2].ext);

    /* above 7FF, or all eight digits: 29-bit */
    TEST_ASSERT_TRUE(parse("800 000007E8 0X1FFFFFFF"));
    TEST_ASSERT_TRUE(s_list.span[0].ext);
    TEST_ASSERT_TRUE(s_list.span[1].ext);
    TEST_ASSERT_EQUAL_HEX32(0x7E8, s_list.span[1].lo);
    TEST_ASSERT_TRUE(s_list.span[2].ext);
}

static void test_the_kinds_do_not_mix(void)
{
    /* the 11-bit 7E8 and the 29-bit 000007E8 are two different IDs */
    TEST_ASSERT_TRUE(parse("7E8"));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x7E8, false));
    TEST_ASSERT_FALSE(can_id_list_match(&s_list, 0x7E8, true));

    TEST_ASSERT_TRUE(parse("000007E8"));
    TEST_ASSERT_FALSE(can_id_list_match(&s_list, 0x7E8, false));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x7E8, true));
}

static void test_ranges(void)
{
    TEST_ASSERT_TRUE(parse("7E8-7EF, 18DAF100-18DAF1FF,300-300"));
    TEST_ASSERT_EQUAL_UINT8(3, s_list.count);

    TEST_ASSERT_FALSE(can_id_list_match(&s_list, 0x7E7, false));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x7E8, false));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x7EF, false));
    TEST_ASSERT_FALSE(can_id_list_match(&s_list, 0x7F0, false));

    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x18DAF100, true));
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x18DAF1FF, true));
    TEST_ASSERT_FALSE(can_id_list_match(&s_list, 0x18DAF200, true));

    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x300, false));
}

static void refused(const char *text, const char *err_part)
{
    TEST_ASSERT_FALSE_MESSAGE(parse(text), text);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, s_list.count, text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(s_err, err_part), s_err);
}

static void test_refused_texts_say_why(void)
{
    refused("280, XYZ", "'XYZ' is not a CAN ID");
    refused("12G", "is not a CAN ID");
    refused("123456789", "is not a CAN ID");      /* nine digits         */
    refused("20000000", "is not a CAN ID");       /* above 29 bits       */
    refused("0x", "is not a CAN ID");
    refused("-", "is not a CAN ID");
    refused("100-", "is not a range");
    refused("100-1G0", "is not a range");
    refused("100-200-300", "is not a range");
    refused("7F0-900", "mixes an 11-bit and a 29-bit ID");
    refused("000007E0-7EF", "mixes an 11-bit and a 29-bit ID");
    refused("300-100", "has its larger ID first");
}

static void test_entry_and_text_limits(void)
{
    char text[CAN_ID_LIST_TEXT_MAX + 8];
    size_t n = 0;

    /* exactly CAN_ID_LIST_MAX entries pass */
    for (int i = 0; i < CAN_ID_LIST_MAX; i++)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%03X,", 0x100 + i);
    }

    TEST_ASSERT_TRUE(parse(text));
    TEST_ASSERT_EQUAL_UINT8(CAN_ID_LIST_MAX, s_list.count);
    TEST_ASSERT_TRUE(can_id_list_match(&s_list, 0x100 + CAN_ID_LIST_MAX - 1,
                                       false));

    /* one more is refused */
    snprintf(text + n, sizeof(text) - n, "7FF");
    refused(text, "more than 32 entries");

    /* a text above the limit is refused before it is read */
    memset(text, ' ', sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    refused(text, "the list is too long");
}

static void test_check_only_and_no_err_buffer(void)
{
    /* out == NULL: a check; err == NULL: no sentence wanted */
    TEST_ASSERT_TRUE(can_id_list_parse("280, 7E8-7EF", NULL, NULL, 0));
    TEST_ASSERT_FALSE(can_id_list_parse("nope", NULL, NULL, 0));
}

void run_id_list_tests(void)
{
    RUN_TEST(test_empty_text_is_no_list);
    RUN_TEST(test_single_ids_both_kinds);
    RUN_TEST(test_kind_follows_value_and_digits);
    RUN_TEST(test_the_kinds_do_not_mix);
    RUN_TEST(test_ranges);
    RUN_TEST(test_refused_texts_say_why);
    RUN_TEST(test_entry_and_text_limits);
    RUN_TEST(test_check_only_and_no_err_buffer);
}
