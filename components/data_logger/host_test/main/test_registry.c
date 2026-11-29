/* Host tests for data_logger_registry.c: the name table's pure rules
   (issue #1107, 2026-11-29): a name is found through the index and not by
   a walk, the table takes DL_MAX_PARAMS names and refuses the next one,
   the envelope's check follows a new name with one value, and the sweep
   at boot keeps the names a queued record points at and frees the rest. */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "data_logger_envelope.h"

static dl_param_entry_t s_params[DL_MAX_PARAMS];
static dl_reg_index_t s_index;
static int s_cursor;

static void table_clear(void)
{
    memset(s_params, 0, sizeof(s_params));
    dl_reg_index_build(&s_index, s_params);
    s_cursor = 0;
}

static int add(const char *source, const char *name)
{
    return dl_reg_add(&s_index, s_params, &s_cursor, source, name);
}

static int find(const char *source, const char *name)
{
    return dl_reg_find(&s_index, s_params, source, name);
}

static dl_record_t rec_of(int16_t param)
{
    dl_record_t r;

    memset(&r, 0, sizeof(r));
    r.kind = DL_REC_PARAM;
    r.u.p.param = param;
    return r;
}

static void test_reg_name_rule(void)
{
    char name31[DL_NAME_MAX];
    char name32[DL_NAME_MAX + 1];
    char source16[DL_SOURCE_MAX + 1];

    memset(name31, 'n', sizeof(name31) - 1);
    name31[sizeof(name31) - 1] = '\0';
    memset(name32, 'n', sizeof(name32) - 1);
    name32[sizeof(name32) - 1] = '\0';
    memset(source16, 's', sizeof(source16) - 1);
    source16[sizeof(source16) - 1] = '\0';

    TEST_ASSERT_TRUE(dl_reg_name_ok("autopid", "EngineRPM"));
    TEST_ASSERT_TRUE(dl_reg_name_ok("autopid", name31));
    TEST_ASSERT_FALSE(dl_reg_name_ok("autopid", name32));
    TEST_ASSERT_FALSE(dl_reg_name_ok(source16, "x"));
    TEST_ASSERT_FALSE(dl_reg_name_ok("", "x"));
    TEST_ASSERT_FALSE(dl_reg_name_ok("autopid", ""));
    TEST_ASSERT_FALSE(dl_reg_name_ok(NULL, "x"));
    TEST_ASSERT_FALSE(dl_reg_name_ok("autopid", NULL));
}

static void test_reg_a_name_is_found_at_its_slot(void)
{
    table_clear();
    TEST_ASSERT_EQUAL_INT(-1, find("autopid", "EngineRPM"));
    TEST_ASSERT_EQUAL_INT(0, add("autopid", "EngineRPM"));
    TEST_ASSERT_EQUAL_INT(1, add("autopid", "Speed"));
    /* the same name of another source is another pair */
    TEST_ASSERT_EQUAL_INT(2, add("device", "Speed"));
    TEST_ASSERT_EQUAL_INT(0, find("autopid", "EngineRPM"));
    TEST_ASSERT_EQUAL_INT(1, find("autopid", "Speed"));
    TEST_ASSERT_EQUAL_INT(2, find("device", "Speed"));
    TEST_ASSERT_EQUAL_INT(-1, find("device", "EngineRPM"));
    /* "ab" + "c" and "a" + "bc" are two pairs: the hash runs over the dot */
    TEST_ASSERT_EQUAL_INT(3, add("ab", "c"));
    TEST_ASSERT_EQUAL_INT(-1, find("a", "bc"));
    TEST_ASSERT_EQUAL_STRING("autopid", s_params[1].source);
    TEST_ASSERT_EQUAL_STRING("Speed", s_params[1].name);
    TEST_ASSERT_TRUE(s_params[1].used);
}

/* the issue's case: 351 parameters, and every one of AutoPID's 2048 */
static void test_reg_takes_every_name_up_to_the_cap_and_refuses_the_next(void)
{
    char name[DL_NAME_MAX];

    table_clear();
    for (int i = 0; i < DL_MAX_PARAMS; i++)
    {
        snprintf(name, sizeof(name), "Cell_%04d_Voltage", i);
        TEST_ASSERT_EQUAL_INT(i, add("autopid", name));
    }
    TEST_ASSERT_TRUE(DL_MAX_PARAMS >= 2048 + 64);
    TEST_ASSERT_EQUAL_INT(-1, add("autopid", "OneTooMany"));
    TEST_ASSERT_EQUAL_INT(-1, find("autopid", "OneTooMany"));
    for (int i = 0; i < DL_MAX_PARAMS; i++)
    {
        snprintf(name, sizeof(name), "Cell_%04d_Voltage", i);
        TEST_ASSERT_EQUAL_INT(i, find("autopid", name));
    }
    /* the index built from the table finds the same slots */
    dl_reg_index_build(&s_index, s_params);
    TEST_ASSERT_EQUAL_INT(350, find("autopid", "Cell_0350_Voltage"));
    TEST_ASSERT_EQUAL_INT(DL_MAX_PARAMS - 1, find("autopid", "Cell_2303_Voltage"));
}

static void test_reg_check_follows_a_new_name_with_one_value(void)
{
    uint32_t used = 99;
    uint32_t fold = 0;

    table_clear();
    TEST_ASSERT_EQUAL_HEX32(0, dl_reg_crc(s_params, &used));
    TEST_ASSERT_EQUAL_UINT32(0, used);

    static const char *const NAMES[] = { "EngineRPM", "Speed", "SoC", "Odometer" };

    for (int i = 0; i < 4; i++)
    {
        int slot = add("autopid", NAMES[i]);

        fold ^= dl_reg_entry_crc(&s_params[slot], slot);
        TEST_ASSERT_EQUAL_HEX32(fold, dl_reg_crc(s_params, &used));
        TEST_ASSERT_EQUAL_UINT32((uint32_t)i + 1, used);
    }

    /* one bit of a name, a name gone, two names in each other's slots:
       none of them fits the check */
    s_params[2].name[0] ^= 0x01;
    TEST_ASSERT_NOT_EQUAL(fold, dl_reg_crc(s_params, NULL));
    s_params[2].name[0] ^= 0x01;
    TEST_ASSERT_EQUAL_HEX32(fold, dl_reg_crc(s_params, NULL));

    s_params[3].used = false;
    TEST_ASSERT_NOT_EQUAL(fold, dl_reg_crc(s_params, &used));
    TEST_ASSERT_EQUAL_UINT32(3, used);
    s_params[3].used = true;

    dl_param_entry_t tmp = s_params[0];

    s_params[0] = s_params[1];
    s_params[1] = tmp;
    TEST_ASSERT_NOT_EQUAL(fold, dl_reg_crc(s_params, NULL));
}

static void test_reg_a_table_from_psram_is_judged_before_it_is_walked(void)
{
    table_clear();
    (void)add("autopid", "EngineRPM");
    TEST_ASSERT_TRUE(dl_reg_entries_sane(s_params));

    /* a name without its end, an empty name, an empty source */
    memset(s_params[7].name, 'x', sizeof(s_params[7].name));
    memcpy(s_params[7].source, "autopid", 8);
    s_params[7].used = true;
    TEST_ASSERT_FALSE(dl_reg_entries_sane(s_params));
    s_params[7].name[0] = '\0';
    TEST_ASSERT_FALSE(dl_reg_entries_sane(s_params));
    memcpy(s_params[7].name, "Speed", 6);
    s_params[7].source[0] = '\0';
    TEST_ASSERT_FALSE(dl_reg_entries_sane(s_params));
    /* a slot not in use may hold anything */
    s_params[7].used = false;
    TEST_ASSERT_TRUE(dl_reg_entries_sane(s_params));
}

static void test_reg_sweep_keeps_what_a_queued_record_points_at(void)
{
    static const char *const NAMES[] = { "A", "B", "C", "D", "E" };
    dl_record_t ring[8];

    table_clear();
    for (int i = 0; i < 5; i++)
    {
        TEST_ASSERT_EQUAL_INT(i, add("autopid", NAMES[i]));
        s_params[i].db_id = 40 + i; /* interned in the last run's file */
    }

    /* three records queued over the ring's end (tail 6): B, D, B again */
    memset(ring, 0xEE, sizeof(ring));
    ring[6] = rec_of(1);
    ring[7] = rec_of(3);
    ring[0] = rec_of(1);
    TEST_ASSERT_EQUAL_UINT32(3, dl_reg_sweep(s_params, ring, 8, 6, 3));

    TEST_ASSERT_FALSE(s_params[0].used);
    TEST_ASSERT_TRUE(s_params[1].used);
    TEST_ASSERT_FALSE(s_params[2].used);
    TEST_ASSERT_TRUE(s_params[3].used);
    TEST_ASSERT_FALSE(s_params[4].used);
    TEST_ASSERT_EQUAL_STRING("B", s_params[1].name);
    TEST_ASSERT_EQUAL_STRING("D", s_params[3].name);
    /* a freed slot is blank, and no name is interned any more */
    TEST_ASSERT_EQUAL_UINT8(0, (uint8_t)s_params[0].name[0]);
    TEST_ASSERT_EQUAL_INT(0, s_params[1].db_id);
    TEST_ASSERT_EQUAL_INT(0, s_params[3].db_id);

    /* the caller's part: the index and the cursor anew. The kept names
       keep their slots (the records point at them), a name of this run
       takes the first free one, a name of the last run comes back as new */
    dl_reg_index_build(&s_index, s_params);
    s_cursor = 0;
    TEST_ASSERT_EQUAL_INT(1, find("autopid", "B"));
    TEST_ASSERT_EQUAL_INT(3, find("autopid", "D"));
    TEST_ASSERT_EQUAL_INT(-1, find("autopid", "A"));
    TEST_ASSERT_EQUAL_INT(0, add("autopid", "New"));
    TEST_ASSERT_EQUAL_INT(2, add("autopid", "A"));
    TEST_ASSERT_EQUAL_INT(4, add("autopid", "Next"));
    TEST_ASSERT_EQUAL_INT(5, add("autopid", "Last"));
}

static void test_reg_sweep_frees_everything_when_nothing_is_queued(void)
{
    dl_record_t ring[4];

    table_clear();
    for (int i = 0; i < 300; i++)
    {
        char name[DL_NAME_MAX];

        snprintf(name, sizeof(name), "Stale_%03d", i);
        (void)add("autopid", name);
    }

    /* a frame record and a number out of range in the queue point at no
       name; records beyond `fill` are not looked at */
    memset(ring, 0, sizeof(ring));
    ring[0].kind = DL_REC_FRAME;
    ring[0].u.p.param = 5;
    ring[1] = rec_of(-1);
    ring[2] = rec_of(7);
    TEST_ASSERT_EQUAL_UINT32(300, dl_reg_sweep(s_params, ring, 4, 0, 2));
    TEST_ASSERT_EQUAL_HEX32(0, dl_reg_crc(s_params, NULL));
    TEST_ASSERT_EQUAL_UINT32(0, dl_reg_sweep(s_params, NULL, 0, 0, 0));
}

void run_registry_tests(void)
{
    RUN_TEST(test_reg_name_rule);
    RUN_TEST(test_reg_a_name_is_found_at_its_slot);
    RUN_TEST(test_reg_takes_every_name_up_to_the_cap_and_refuses_the_next);
    RUN_TEST(test_reg_check_follows_a_new_name_with_one_value);
    RUN_TEST(test_reg_a_table_from_psram_is_judged_before_it_is_walked);
    RUN_TEST(test_reg_sweep_keeps_what_a_queued_record_points_at);
    RUN_TEST(test_reg_sweep_frees_everything_when_nothing_is_queued);
}
