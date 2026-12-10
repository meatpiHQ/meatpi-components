/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/**
 * @file test_flush.c
 * @brief The question behind log_manager_flush() (2026-12-10): has every
 *        line up to a number left the queue and been written?
 */
#include <stdint.h>

#include "unity.h"

#include "log_manager_private.h"

void test_flush_an_empty_queue_is_written(void)
{
    /* nothing was ever queued: the caller's number is 0 */
    TEST_ASSERT_TRUE(lm_flushed(0, 0, 0, false, 0));
    /* 40 lines went through, none is left */
    TEST_ASSERT_TRUE(lm_flushed(40, 40, 0, false, 0));
}

void test_flush_waits_for_the_queue_and_the_line_in_hand(void)
{
    /* the caller's line (number 40) is the newest of three in the queue */
    TEST_ASSERT_FALSE(lm_flushed(40, 40, 3, false, 0));
    /* two of them are written, the log task holds the third: the caller's */
    TEST_ASSERT_FALSE(lm_flushed(40, 40, 0, true, 40));
    /* written */
    TEST_ASSERT_TRUE(lm_flushed(40, 40, 0, false, 40));
    /* the task holds a line in front of the caller's, the queue the rest */
    TEST_ASSERT_FALSE(lm_flushed(40, 40, 1, true, 39));
}

void test_flush_does_not_wait_for_later_lines(void)
{
    /* five lines came after the caller's; the queue holds only those */
    TEST_ASSERT_TRUE(lm_flushed(40, 45, 5, false, 0));
    /* and the task holds the first of them */
    TEST_ASSERT_TRUE(lm_flushed(40, 45, 4, true, 41));
    /* the queue still holds the caller's line in front of them */
    TEST_ASSERT_FALSE(lm_flushed(40, 45, 6, false, 0));
}

void test_flush_a_dropped_line_is_gone_the_one_in_hand_is_not(void)
{
    /* a full queue of 64 dropped the lines 40 to 50 while the task was
       still writing number 39: the queue's count alone would say that
       everything up to 50 is out */
    TEST_ASSERT_FALSE(lm_flushed(39, 114, 64, true, 39));
    TEST_ASSERT_TRUE(lm_flushed(39, 114, 64, false, 39));
    /* the caller's own line was among the dropped ones: nobody writes it */
    TEST_ASSERT_TRUE(lm_flushed(45, 114, 64, false, 39));
    TEST_ASSERT_TRUE(lm_flushed(45, 114, 63, true, 51));
}

void test_flush_the_numbers_wrap(void)
{
    /* the caller's line is the last number before the wrap */
    TEST_ASSERT_FALSE(lm_flushed(UINT32_MAX, UINT32_MAX, 1, false, 0));
    TEST_ASSERT_FALSE(lm_flushed(UINT32_MAX, 2, 3, true, UINT32_MAX));
    TEST_ASSERT_TRUE(lm_flushed(UINT32_MAX, 2, 3, false, 0));
    TEST_ASSERT_TRUE(lm_flushed(UINT32_MAX, 2, 2, true, 0));
    /* and the first one behind it */
    TEST_ASSERT_FALSE(lm_flushed(1, 3, 3, true, 0));
    TEST_ASSERT_TRUE(lm_flushed(1, 3, 2, false, 0));
}
