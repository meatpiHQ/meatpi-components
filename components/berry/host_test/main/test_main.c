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
 *        own global, and the const builtin table is never written; bytes,
 *        maps and lists do not read or write freed or out-of-bounds memory
 *        (built with AddressSanitizer, so such an access ends the suite).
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

/* ---- memory errors in bytes, maps and lists ---------------------------------- */

/* a bytes method that raises after it grew the buffer: the object must not
   be left on the freed one */
static void test_bytes_raise_after_resize(void)
{
    TEST_ASSERT_EQUAL_INT(0, run(
        "def try_it(f) try f() except .. end end\n"
        "var fs = [/b -> b.add('x'), /b -> b.addfloat('x'),\n"
        "          /b -> b.fromhex(1), /b -> b.fromb64(1)]\n"
        "ok = true\n"
        "for f: fs\n"
        "for n: 1 .. 80\n"            /* some size makes the method grow the buffer */
        "  var b = bytes()\n"
        "  b.resize(n)\n"
        "  try_it(/-> f(b))\n"
        "  for i: 0 .. size(b) - 1 b[i] = 0x55 end\n"
        "  b.resize(64)\n"
        "  for i: 0 .. size(b) - 1 b[i] = 0xAA end\n"
        "  ok = ok && size(b) == 64 && b[63] == 0xAA\n"
        "end\n"
        "end\n"));
    TEST_ASSERT_TRUE(gbool("ok"));
}

/* appendb64 past the 32 KB cap raises instead of writing past the buffer,
   and a huge length is clamped to the source */
static void test_bytes_appendb64_bounds(void)
{
    TEST_ASSERT_EQUAL_INT(0, run(
        "var a = bytes()\n"
        "a.resize(32000)\n"
        "var c = bytes()\n"
        "c.resize(3000)\n"
        "capped = false\n"
        "try a.appendb64(c) except 'memory_error' capped = true end\n"
        "var d = bytes('00')\n"
        "d.appendb64(bytes('0011'), 1, 2147483647)\n"
        "clamped = (d == bytes('00') + bytes().fromstring('EQ=='))\n"));
    TEST_ASSERT_TRUE(gbool("capped"));
    TEST_ASSERT_TRUE(gbool("clamped"));
}

/* a bytes appended to itself copies its own data, not the freed copy */
static void test_bytes_self_append(void)
{
    TEST_ASSERT_EQUAL_INT(0, run(
        "var b = bytes('01020304')\n"
        "for i: 1 .. 6 b.append(b) end\n"
        "a = (size(b) == 256 && b[255] == 4)\n"
        "var c = bytes('0A0B')\n"
        "for i: 1 .. 6 c = c .. c end\n"
        "b2 = (size(c) == 128 && c[127] == 0x0B)\n"
        "var h = bytes('0F')\n"
        "h.appendhex(h)\n"
        "c2 = (h == bytes('0F') + bytes().fromstring('0F'))\n"
        "var g = bytes('41')\n"
        "g.appendb64(g)\n"
        "d = (g == bytes('41') + bytes().fromstring('QQ=='))\n"));
    TEST_ASSERT_TRUE(gbool("a"));
    TEST_ASSERT_TRUE(gbool("b2"));
    TEST_ASSERT_TRUE(gbool("c2"));
    TEST_ASSERT_TRUE(gbool("d"));
}

/* setbytes copies at most what is left after from_byte; offsets and lengths
   near 2^31 cannot wrap round past the bounds checks */
static void test_bytes_offsets(void)
{
    TEST_ASSERT_EQUAL_INT(0, run(
        "var M = 2147483647\n"
        "var src = bytes('AABBCC')\n"
        "var dst = bytes('000000000000')\n"
        "dst.setbytes(0, src, 2, 6)\n"
        "a = (dst == bytes('CC0000000000'))\n"
        "var b = bytes('0102030405060708')\n"
        "b.set(M, 1, 4)\n"
        "b.set(M - 2, 1, 4)\n"
        "b.setfloat(M - 1, 1.0)\n"
        "b2 = (b.get(M - 2, 4) == 0 && b.getfloat(M - 1) == 0)\n"
        "b.reverse(1, M)\n"
        "c = (b == bytes('0108070605040302'))\n"));
    TEST_ASSERT_TRUE(gbool("a"));
    TEST_ASSERT_TRUE(gbool("b2"));
    TEST_ASSERT_TRUE(gbool("c"));
}

/* a map that grows while it is walked: by a loop body, and by an element's
   tostring() while the map is printed or dumped */
static void test_map_grows_while_walked(void)
{
    TEST_ASSERT_EQUAL_INT(0, run(
        "import json\n"
        "var m = {'a': 1, 'b': 2}\n"
        "var n = 0\n"
        "for k: m.keys()\n"
        "  if n < 200 m[str(k) + 'x'] = 1 end\n"
        "  n += 1\n"
        "end\n"
        "var v = {'a': 1}\n"
        "var n2 = 0\n"
        "for x: v\n"
        "  if n2 < 200 v['k' + str(n2)] = n2 end\n"
        "  n2 += 1\n"
        "end\n"
        "var target\n"
        "class Grower\n"
        "  def tostring()\n"
        "    for i: 0 .. 63 target['g' + str(i)] = i end\n"
        "    return 'g'\n"
        "  end\n"
        "end\n"
        "var t = {'a': 1, 'z': Grower()}\n"
        "target = t\n"
        "str(t)\n"
        "var u = {'a': 1, 'z': Grower()}\n"
        "target = u\n"
        "json.dump(u)\n"
        "ok = (size(m) > 2 && size(v) > 1 && size(t) > 2)\n"));
    TEST_ASSERT_TRUE(gbool("ok"));
}

/* list.concat on a list that an element's tostring() grows */
static void test_list_concat_grows(void)
{
    TEST_ASSERT_EQUAL_INT(0, run(
        "var l\n"
        "class Pusher\n"
        "  def tostring()\n"
        "    for i: 0 .. 255 l.push(i) end\n"
        "    return 'p'\n"
        "  end\n"
        "end\n"
        "l = ['a', Pusher(), 'b']\n"
        "var s = l.concat(',')\n"
        "ok = (s[0 .. 4] == 'a,p,b')\n"));
    TEST_ASSERT_TRUE(gbool("ok"));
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
    RUN_TEST(test_bytes_raise_after_resize);
    RUN_TEST(test_bytes_appendb64_bounds);
    RUN_TEST(test_bytes_self_append);
    RUN_TEST(test_bytes_offsets);
    RUN_TEST(test_map_grows_while_walked);
    RUN_TEST(test_list_concat_grows);
    UNITY_END();
}
