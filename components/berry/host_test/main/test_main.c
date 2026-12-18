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
 * @file test_main.c
 * @brief Host suite for the vendored Berry VM's local changes: a script
 *        that defines or assigns a global with a builtin's name gets its
 *        own global, and the const builtin table is never written.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "berry.h"

/* ---- the port: plain malloc in place of the device's PSRAM heap ---------- */

void *berry_port_malloc(size_t size)
{
    return malloc(size);
}

void berry_port_free(void *ptr)
{
    free(ptr);
}

void *berry_port_realloc(void *ptr, size_t size)
{
    return realloc(ptr, size);
}

void berry_port_write(const char *buffer, size_t length)
{
    (void)buffer;
    (void)length;
}

/* ---- helpers --------------------------------------------------------------- */

static bvm *s_vm;

void setUp(void)
{
    s_vm = be_vm_new();
}

void tearDown(void)
{
    be_vm_delete(s_vm);
    s_vm = NULL;
}

/* runs @p src as a script; its result: 0 when it ran */
static int run(const char *src)
{
    int r = be_loadstring(s_vm, src);

    if (r == 0)
    {
        r = be_pcall(s_vm, 0);
    }

    if (r != 0)
    {
        printf("berry: %s: %s\n",
               be_top(s_vm) >= 2 ? be_tostring(s_vm, -2) : "?",
               be_top(s_vm) >= 1 ? be_tostring(s_vm, -1) : "?");
    }

    be_pop(s_vm, be_top(s_vm));
    return r;
}

static bint gint(const char *name)
{
    be_getglobal(s_vm, name);
    TEST_ASSERT_TRUE_MESSAGE(be_isint(s_vm, -1), name);
    bint v = be_toint(s_vm, -1);
    be_pop(s_vm, 1);
    return v;
}

static bool gbool(const char *name)
{
    be_getglobal(s_vm, name);
    TEST_ASSERT_TRUE_MESSAGE(be_isbool(s_vm, -1), name);
    bool v = be_tobool(s_vm, -1);
    be_pop(s_vm, 1);
    return v;
}

/* ---- tests ----------------------------------------------------------------- */

/* a top-level `def open()` and a call to it */
static void test_def_with_a_builtin_name(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("def open() return 42 end\n"
                                 "r = open()\n"));
    TEST_ASSERT_EQUAL_INT(42, gint("r"));
}

/* a closure made after the def calls the script's own function */
static void test_later_closure_sees_the_shadow(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("def open() return 7 end\n"
                                 "def later() return open() end\n"
                                 "r = later()\n"));
    TEST_ASSERT_EQUAL_INT(7, gint("r"));
}

static void test_assign_and_var_with_builtin_names(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("print = nil\n"
                                 "var map = 5\n"
                                 "size = 3\n"
                                 "a = (print == nil)\n"
                                 "b = map + size\n"));
    TEST_ASSERT_TRUE(gbool("a"));
    TEST_ASSERT_EQUAL_INT(8, gint("b"));
}

static void test_class_with_a_builtin_name(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("class list var n def init() self.n = 9 end end\n"
                                 "r = list().n\n"));
    TEST_ASSERT_EQUAL_INT(9, gint("r"));
}

/* the builtins themselves are unchanged: other names still reach them, and
   a new VM sees them as before */
static void test_builtins_untouched(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("def type() return 1 end\n"
                                 "print = nil\n"));
    be_vm_delete(s_vm);
    s_vm = be_vm_new();
    TEST_ASSERT_EQUAL_INT(0, run("a = (type(1) == 'int')\n"
                                 "b = (classname(map) == 'map')\n"
                                 "c = (size([1, 2]) == 2)\n"));
    TEST_ASSERT_TRUE(gbool("a"));
    TEST_ASSERT_TRUE(gbool("b"));
    TEST_ASSERT_TRUE(gbool("c"));
}

/* a read before the shadow gets the builtin, a read after gets the global */
static void test_read_before_and_after(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("a = type(1)\n"
                                 "type = 5\n"
                                 "b = type\n"));
    be_getglobal(s_vm, "a");
    TEST_ASSERT_TRUE(be_isstring(s_vm, -1));
    TEST_ASSERT_EQUAL_STRING("int", be_tostring(s_vm, -1));
    be_pop(s_vm, 1);
    TEST_ASSERT_EQUAL_INT(5, gint("b"));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_def_with_a_builtin_name);
    RUN_TEST(test_later_closure_sees_the_shadow);
    RUN_TEST(test_assign_and_var_with_builtin_names);
    RUN_TEST(test_class_with_a_builtin_name);
    RUN_TEST(test_builtins_untouched);
    RUN_TEST(test_read_before_and_after);
    UNITY_END();
}
