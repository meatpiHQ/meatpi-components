/**
 * @file test_group_default.c
 * @brief A group's state at boot and after a PUT (GitHub issue #1058): the
 *        word the README writes ("enabled") and the word the web UI writes
 *        ("enabled_default") both keep a group off, through the
 *        scheduler's reset and a rule's undo.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

/* ~1 MB (the 2048-parameter pool): static, never on the task stack */
static ap_config_t s_cfg;
static ap_sched_t s_st;

/* one group with the given words, one row in it */
static void parse_group(const char *words)
{
    char json[256];
    char err[96] = "";

    snprintf(json, sizeof(json),
             "{\"groups\":[{\"name\":\"body\"%s}],"
             "\"pids\":[{\"name\":\"door\",\"cmd\":\"22F190\","
             "\"group\":\"body\",\"parameters\":["
             "{\"name\":\"door\",\"expression\":\"B4\"}]}]}",
             words);
    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              ap_config_parse(json, &s_cfg, err, sizeof(err)),
                              err);
    TEST_ASSERT_EQUAL_STRING("body", s_cfg.groups[0].name);
}

static void test_group_default_words(void)
{
    /* the words the web UI and the setup page write: the issue's case */
    parse_group(",\"enabled_default\":false");
    TEST_ASSERT_FALSE(s_cfg.groups[0].enabled_default);
    parse_group(",\"enabled_default\":true");
    TEST_ASSERT_TRUE(s_cfg.groups[0].enabled_default);

    /* the README's word, as before */
    parse_group(",\"enabled\":false");
    TEST_ASSERT_FALSE(s_cfg.groups[0].enabled_default);
    parse_group(",\"enabled\":true");
    TEST_ASSERT_TRUE(s_cfg.groups[0].enabled_default);

    /* neither: on, as before */
    parse_group("");
    TEST_ASSERT_TRUE(s_cfg.groups[0].enabled_default);

    /* both, one false: off, whichever it is */
    parse_group(",\"enabled\":true,\"enabled_default\":false");
    TEST_ASSERT_FALSE(s_cfg.groups[0].enabled_default);
    parse_group(",\"enabled\":false,\"enabled_default\":true");
    TEST_ASSERT_FALSE(s_cfg.groups[0].enabled_default);

    /* a word that is not a bool is ignored, as a row's "enabled" is */
    parse_group(",\"enabled_default\":0");
    TEST_ASSERT_TRUE(s_cfg.groups[0].enabled_default);

    /* the "default" group the parser adds is on */
    TEST_ASSERT_EQUAL(2, s_cfg.n_groups);
    TEST_ASSERT_EQUAL_STRING("default", s_cfg.groups[1].name);
    TEST_ASSERT_TRUE(s_cfg.groups[1].enabled_default);
}

static void test_group_default_through_the_scheduler(void)
{
    parse_group(",\"enabled_default\":false");

    /* what a boot and every PUT do (autopid.c): the row does not poll */
    memset(&s_st, 0, sizeof(s_st));
    s_st.type_enabled[0] = s_st.type_enabled[1] = s_st.type_enabled[2] =
        true;
    ap_sched_reset(&s_st, &s_cfg, 0);
    TEST_ASSERT_FALSE(s_st.group_enabled[0]);
    TEST_ASSERT_FALSE(ap_sched_entry_enabled(&s_st, &s_cfg, 0));

    /* a rule switches it on (the car in Ready): it polls */
    ap_sched_group_set(&s_st, 0, true, -1);
    TEST_ASSERT_TRUE(ap_sched_entry_enabled(&s_st, &s_cfg, 0));

    /* the rule's undo puts back the configured state: off */
    ap_sched_group_restore(&s_st, &s_cfg, 0);
    TEST_ASSERT_FALSE(ap_sched_entry_enabled(&s_st, &s_cfg, 0));

    /* and the next reset leaves it off */
    ap_sched_group_set(&s_st, 0, true, -1);
    ap_sched_reset(&s_st, &s_cfg, 0);
    TEST_ASSERT_FALSE(ap_sched_entry_enabled(&s_st, &s_cfg, 0));
}

/* two while rules on one group (2026-12-03: either condition is enough):
   the group stays as they set it until the LAST one lets go */
static void test_group_holds(void)
{
    parse_group(",\"enabled_default\":false");
    memset(&s_st, 0, sizeof(s_st));
    ap_sched_reset(&s_st, &s_cfg, 0);

    /* rule A then rule B hold it on */
    TEST_ASSERT_EQUAL(1, ap_sched_group_hold(&s_st, 0, true));
    ap_sched_group_set(&s_st, 0, true, -1);
    TEST_ASSERT_EQUAL(2, ap_sched_group_hold(&s_st, 0, true));
    ap_sched_group_set(&s_st, 0, true, -1);

    /* A lets go: B still holds, nothing is restored */
    TEST_ASSERT_EQUAL(1, ap_sched_group_hold(&s_st, 0, false));
    TEST_ASSERT_TRUE(s_st.group_enabled[0]);

    /* B lets go: the last one, the caller restores */
    TEST_ASSERT_EQUAL(0, ap_sched_group_hold(&s_st, 0, false));

    /* a let go with none left stays at 0 (a hold the tables forgot) */
    TEST_ASSERT_EQUAL(0, ap_sched_group_hold(&s_st, 0, false));

    /* new tables forget every hold */
    (void)ap_sched_group_hold(&s_st, 0, true);
    (void)ap_sched_group_hold(&s_st, 0, true);
    ap_sched_reset(&s_st, &s_cfg, 0);
    TEST_ASSERT_EQUAL(0, s_st.group_holds[0]);
    TEST_ASSERT_FALSE(s_st.group_enabled[0]);
}

static void load(const char *json)
{
    char err[96] = "";

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              ap_config_parse(json, &s_cfg, err, sizeof(err)),
                              err);
    memset(&s_st, 0, sizeof(s_st));
    ap_sched_reset(&s_st, &s_cfg, 0);
    s_st.type_enabled[AP_PID_STD] = true;
    s_st.type_enabled[AP_PID_CUSTOM] = true;
    s_st.type_enabled[AP_PID_SPECIFIC] = true;
}

static bool fed_all(const ap_filter_t *f)
{
    (void)f;
    return true;
}

#define ROW(name, more) \
    "{\"name\":\"" name "\",\"cmd\":\"22F190\"" more ",\"parameters\":[" \
    "{\"name\":\"" name "\",\"expression\":\"B4\"}]}"
#define FLT(id, name, more) \
    "{\"frame_id\":" id more ",\"parameters\":[" \
    "{\"name\":\"" name "\",\"expression\":\"B0\"}]}"

/* 2026-12-11 (GitHub issue #1048): the chip has nothing to ask, and whether
   that is because a group is switched off. Then nothing is asked of the car
   at all (the poller: no periodic scan, no first contact) */
static void test_chip_quiet(void)
{
    bool off = true;

    /* a row in a group that is on: the chip has work */
    load("{\"groups\":[{\"name\":\"drive\"}],"
         "\"pids\":[" ROW("soc", ",\"group\":\"drive\"") "]}");
    TEST_ASSERT_FALSE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_FALSE(off);

    /* the group switched off (a rule's action): quiet, and for its group */
    ap_sched_group_set(&s_st, 0, false, -1);
    TEST_ASSERT_TRUE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_TRUE(off);

    /* ... and on again */
    ap_sched_group_set(&s_st, 0, true, -1);
    TEST_ASSERT_FALSE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));

    /* off in the tables, no rule at all: the same */
    load("{\"groups\":[{\"name\":\"drive\",\"enabled\":false}],"
         "\"pids\":[" ROW("soc", ",\"group\":\"drive\"") "]}");
    TEST_ASSERT_TRUE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_TRUE(off);

    /* a row switched off by its own flag waits for no group: quiet, but
       the periodic scan and first contact go on as for an empty table */
    load("{\"groups\":[{\"name\":\"drive\",\"enabled\":false}],"
         "\"pids\":[" ROW("soc", ",\"group\":\"drive\",\"enabled\":false")
         "]}");
    TEST_ASSERT_TRUE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_FALSE(off);

    /* empty tables */
    load("{}");
    TEST_ASSERT_TRUE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_FALSE(off);

    /* one group off, a row of another group on: not quiet */
    load("{\"groups\":[{\"name\":\"drive\",\"enabled\":false},"
         "{\"name\":\"always\"}],"
         "\"pids\":[" ROW("soc", ",\"group\":\"drive\"") ","
         ROW("volt", ",\"group\":\"always\"") "]}");
    TEST_ASSERT_FALSE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_FALSE(off);

    /* a filter of the car's bus keeps the chip busy with its windows,
       unless the CAN interface reads it; one of another bus only listens */
    load("{\"groups\":[{\"name\":\"drive\",\"enabled\":false},"
         "{\"name\":\"always\"}],"
         "\"pids\":[" ROW("soc", ",\"group\":\"drive\"") "],"
         "\"filters\":[" FLT("288", "wake", ",\"group\":\"always\"") "]}");
    TEST_ASSERT_FALSE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_TRUE(ap_sched_chip_quiet(&s_st, &s_cfg, fed_all, &off));
    TEST_ASSERT_TRUE(off);

    load("{\"groups\":[{\"name\":\"drive\",\"enabled\":false},"
         "{\"name\":\"always\"}],"
         "\"pids\":[" ROW("soc", ",\"group\":\"drive\"") "],"
         "\"filters\":[" FLT("275873856", "lock",
                              ",\"bus\":\"sw\",\"ext\":true,"
                              "\"group\":\"always\"") "]}");
    TEST_ASSERT_TRUE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
    TEST_ASSERT_TRUE(off);

    /* a request the chip sends on another bus is work for the chip */
    load("{\"pids\":[" ROW("door", ",\"bus\":\"ms\"") "]}");
    TEST_ASSERT_FALSE(ap_sched_chip_quiet(&s_st, &s_cfg, NULL, &off));
}

void run_group_default_tests(void)
{
    RUN_TEST(test_group_default_words);
    RUN_TEST(test_group_default_through_the_scheduler);
    RUN_TEST(test_group_holds);
    RUN_TEST(test_chip_quiet);
}
