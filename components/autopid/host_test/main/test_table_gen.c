/**
 * @file test_table_gen.c
 * @brief The tables' generation (2026-12-11). The poller asks a row outside
 *        the lock; when the tables are replaced meanwhile, that row is one
 *        of the OLD tables, and the scheduler records nothing for it,
 *        whatever its index names in the new ones. The same number guards
 *        the value store (ap_cache_put(), target code): proven on the unit
 *        by `test.ps1 tablechange`.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

/* ~1 MB (the 2048-parameter pool): static, never on the task stack */
static ap_config_t s_cfg;
static ap_sched_t s_st;
static ap_sched_slot_t s_before[AP_MAX_PIDS + AP_MAX_FILTERS];

#define ROW(n) \
    "{\"name\":\"" n "\",\"cmd\":\"22F190\",\"period_ms\":1000," \
    "\"parameters\":[{\"name\":\"" n "\",\"expression\":\"B4\"}]}"

static void load(const char *json)
{
    char err[96] = "";

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              ap_config_parse(json, &s_cfg, err, sizeof(err)),
                              err);
}

/* a boot: the scheduler's memory is zero, then armed for the tables */
static void boot(const char *json)
{
    load(json);
    memset(&s_st, 0, sizeof(s_st));
    s_st.type_enabled[0] = s_st.type_enabled[1] = s_st.type_enabled[2] =
        true;
    ap_sched_reset(&s_st, &s_cfg, 0);
}

static void test_every_arming_is_another_generation(void)
{
    boot("{\"pids\":[" ROW("a") "]}");

    /* never 0 once armed: a memory wiped to zero belongs to no tables */
    uint32_t first = s_st.gen;

    TEST_ASSERT_NOT_EQUAL(0, first);

    /* the same tables stored again are other tables: their rows start
       over, and a reading asked before is not one of theirs */
    ap_sched_reset(&s_st, &s_cfg, 0);
    TEST_ASSERT_NOT_EQUAL(first, s_st.gen);
    TEST_ASSERT_NOT_EQUAL(0, s_st.gen);
}

static void test_a_run_of_these_tables_is_recorded(void)
{
    boot("{\"pids\":[" ROW("a") "," ROW("b") "]}");

    uint32_t picked = s_st.gen; /* taken with the pick, as the poller does */

    /* no answer: the failure counts against the row, its next turn is set */
    TEST_ASSERT_TRUE(ap_sched_ran_of(&s_st, &s_cfg, picked, 1, 5000000,
                                     false));
    TEST_ASSERT_EQUAL(1, s_st.slots[1].fail_streak);
    TEST_ASSERT_TRUE(s_st.slots[1].last_run_us == 5000000);
    TEST_ASSERT_TRUE(s_st.slots[1].due_us ==
                     5000000 + ap_sched_period_us(&s_st, &s_cfg, 1));

    /* an answer: the streak ends */
    TEST_ASSERT_TRUE(ap_sched_ran_of(&s_st, &s_cfg, picked, 1, 6000000,
                                     true));
    TEST_ASSERT_EQUAL(0, s_st.slots[1].fail_streak);
    TEST_ASSERT_TRUE(s_st.slots[1].last_run_us == 6000000);

    /* the other row was not touched */
    TEST_ASSERT_TRUE(s_st.slots[0].last_run_us == 0);
}

static void test_a_run_of_replaced_tables_is_not_recorded(void)
{
    /* three rows; the poller picks the last and asks it outside the lock */
    boot("{\"pids\":[" ROW("a") "," ROW("b") "," ROW("c") "]}");

    uint32_t picked = s_st.gen;

    /* meanwhile the tables are replaced: one row, another one */
    load("{\"pids\":[" ROW("z") "]}");
    ap_sched_reset(&s_st, &s_cfg, 1000000);
    memcpy(s_before, s_st.slots, sizeof(s_before));

    /* the old row's answer (here: none) comes. Index 2 lies beyond the new
       tables' end and index 0 names another row: neither is this run's */
    TEST_ASSERT_FALSE(ap_sched_ran_of(&s_st, &s_cfg, picked, 2, 2000000,
                                      false));
    TEST_ASSERT_FALSE(ap_sched_ran_of(&s_st, &s_cfg, picked, 0, 2000000,
                                      false));
    TEST_ASSERT_FALSE(ap_sched_ran_of(&s_st, &s_cfg, picked, 0, 2000000,
                                      true));
    TEST_ASSERT_EQUAL_MEMORY(s_before, s_st.slots, sizeof(s_before));

    /* row z: no failure against it, due when it was armed for */
    TEST_ASSERT_EQUAL(0, s_st.slots[0].fail_streak);
    TEST_ASSERT_TRUE(s_st.slots[0].due_us == 1000000);
    TEST_ASSERT_TRUE(s_st.slots[0].last_run_us == 0);

    /* a pick of the new tables counts as ever */
    TEST_ASSERT_TRUE(ap_sched_ran_of(&s_st, &s_cfg, s_st.gen, 0, 2000000,
                                     false));
    TEST_ASSERT_EQUAL(1, s_st.slots[0].fail_streak);
}

static void test_the_same_tables_stored_again(void)
{
    /* a PUT of the tables as they are (the page's Apply without a change):
       the rows start over, so the run that was under way is not recorded
       either. Without this the old run would push the fresh row's first
       turn a whole period out */
    boot("{\"pids\":[" ROW("a") "]}");

    uint32_t picked = s_st.gen;

    ap_sched_reset(&s_st, &s_cfg, 1000000);
    TEST_ASSERT_FALSE(ap_sched_ran_of(&s_st, &s_cfg, picked, 0, 1500000,
                                      true));
    TEST_ASSERT_TRUE(s_st.slots[0].due_us == 1000000);
    TEST_ASSERT_TRUE(s_st.slots[0].last_run_us == 0);
}

void run_table_gen_tests(void)
{
    RUN_TEST(test_every_arming_is_another_generation);
    RUN_TEST(test_a_run_of_these_tables_is_recorded);
    RUN_TEST(test_a_run_of_replaced_tables_is_not_recorded);
    RUN_TEST(test_the_same_tables_stored_again);
}
