/**
 * @file test_gate.c
 * @brief A group that polls only while the car says so (autopid_gate.h,
 *        2026-11-26, GitHub issue #1048): the `when` parse and its refusals,
 *        the tests over the cache's values (any, all, fresh_s, each op),
 *        the gate's step (open on news, shut hold_s after), and the
 *        scheduler keeping a shut group's rows off. Generic tables: a
 *        car's power-mode frame on a second bus, an engine speed PID.
 */
#include <math.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

/* ~1 MB (the 2048-parameter pool): static, never on the task stack */
static ap_config_t s_cfg;
static ap_sched_t s_st;

/* a fake cache: slot -> value, age */
#define FAKE_SLOTS 8
static double  s_val[FAKE_SLOTS];
static int64_t s_ts[FAKE_SLOTS];
static bool    s_has[FAKE_SLOTS];

static bool fake_get(uint16_t slot, double *v, int64_t *ts)
{
    if (slot >= FAKE_SLOTS || !s_has[slot])
    {
        return false;
    }

    *v = s_val[slot];
    *ts = s_ts[slot];
    return true;
}

static void fake_put(uint16_t slot, double v, int64_t ts)
{
    s_val[slot] = v;
    s_ts[slot] = ts;
    s_has[slot] = true;
}

/* rows: param 0 PWR (a filter of a second bus), 1 RPM (a PID of a slow
   group), 2 SOC (a PID of the gated group) */
#define TABLES(groups)                                                       \
    "{\"groups\":[" groups "],"                                              \
    "\"pids\":[{\"name\":\"rpm\",\"cmd\":\"010C\",\"group\":\"slow\","       \
    "\"parameters\":[{\"name\":\"RPM\",\"expression\":\"[B0:B1]/4\"}]},"     \
    "{\"name\":\"soc\",\"cmd\":\"015B\",\"group\":\"drive\","                \
    "\"parameters\":[{\"name\":\"SOC\",\"expression\":\"B0\"}]}],"           \
    "\"filters\":[{\"frame_id\":270803008,\"bus\":\"sw\","                   \
    "\"group\":\"slow\","                                                    \
    "\"parameters\":[{\"name\":\"PWR\",\"expression\":\"B0&3\"}]}]}"

#define SLOW "{\"name\":\"slow\",\"period_ms\":30000}"

static esp_err_t parse(const char *json, char *err, size_t cap)
{
    err[0] = '\0';
    return ap_config_parse(json, &s_cfg, err, cap);
}

static void load(const char *json)
{
    char err[128];

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, parse(json, err, sizeof(err)), err);
    memset(&s_st, 0, sizeof(s_st));
    ap_sched_reset(&s_st, &s_cfg, 0);
    s_st.type_enabled[AP_PID_STD] = true;
    s_st.type_enabled[AP_PID_CUSTOM] = true;
    s_st.type_enabled[AP_PID_SPECIFIC] = true;
}

static int group_of(const char *name)
{
    for (int g = 0; g < s_cfg.n_groups; g++)
    {
        if (strcmp(s_cfg.groups[g].name, name) == 0)
        {
            return g;
        }
    }

    return -1;
}

static void test_gate_parse(void)
{
    load(TABLES(SLOW ",{\"name\":\"drive\",\"when\":{"
                "\"any\":[{\"param\":\"PWR\",\"op\":\">=\",\"val\":1},"
                "{\"param\":\"RPM\",\"op\":\">\",\"val\":400}],"
                "\"all\":[{\"param\":\"RPM\",\"op\":\"!=\",\"val\":0}],"
                "\"hold_s\":60,\"fresh_s\":120}}"));

    int slow = group_of("slow");
    int drive = group_of("drive");

    TEST_ASSERT_EQUAL_UINT8(0, s_cfg.groups[slow].gate); /* as before */
    TEST_ASSERT_EQUAL_UINT8(1, s_cfg.groups[drive].gate);

    const ap_gate_t *w = &s_cfg.gates[0];

    TEST_ASSERT_EQUAL_UINT8(2, w->n_any);
    TEST_ASSERT_EQUAL_UINT8(1, w->n_all);
    TEST_ASSERT_EQUAL_UINT8(AP_GATE_GE, w->any[0].op);
    TEST_ASSERT_EQUAL_UINT8(AP_GATE_GT, w->any[1].op);
    TEST_ASSERT_EQUAL_UINT8(AP_GATE_NE, w->all[0].op);
    TEST_ASSERT_EQUAL_STRING("PWR", s_cfg.params[w->any[0].param].name);
    TEST_ASSERT_EQUAL_STRING("RPM", s_cfg.params[w->any[1].param].name);
    TEST_ASSERT_EQUAL_STRING("RPM", s_cfg.params[w->all[0].param].name);
    TEST_ASSERT_TRUE(w->any[1].val == 400.0);
    TEST_ASSERT_EQUAL_UINT32(60000, w->hold_ms);
    TEST_ASSERT_EQUAL_UINT32(120000, w->fresh_ms);

    /* "when": null is no when */
    load(TABLES(SLOW ",{\"name\":\"drive\",\"when\":null}"));
    TEST_ASSERT_EQUAL_UINT8(0, s_cfg.groups[group_of("drive")].gate);
}

static void test_gate_refused(void)
{
    static const char *const bad[] = {
        /* a parameter the tables do not have */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"NOPE\",\"op\":\"==\",\"val\":1}]}}"),
        /* an op that is not one */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"PWR\",\"op\":\"=>\",\"val\":1}]}}"),
        /* val not a number */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"PWR\",\"op\":\"==\",\"val\":\"1\"}]}}"),
        /* no test at all: the group could never poll */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"hold_s\":5}}"),
        /* five tests in a list */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":["
               "{\"param\":\"PWR\",\"op\":\"==\",\"val\":1},"
               "{\"param\":\"PWR\",\"op\":\"==\",\"val\":2},"
               "{\"param\":\"PWR\",\"op\":\"==\",\"val\":3},"
               "{\"param\":\"RPM\",\"op\":\">\",\"val\":0},"
               "{\"param\":\"SOC\",\"op\":\">\",\"val\":0}]}}"),
        /* hold_s past a day, below zero; fresh_s a string */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"PWR\",\"op\":\"==\",\"val\":1}],"
               "\"hold_s\":86401}}"),
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"PWR\",\"op\":\"==\",\"val\":1}],"
               "\"hold_s\":-1}}"),
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"PWR\",\"op\":\"==\",\"val\":1}],"
               "\"fresh_s\":\"60\"}}"),
        /* a parameter of its own group: read only while the gate is open,
           so it would never open (2026-12-02) */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"SOC\",\"op\":\">\",\"val\":0}]}}"),
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "[{\"param\":\"PWR\",\"op\":\"==\",\"val\":1}],"
               "\"all\":[{\"param\":\"SOC\",\"op\":\"!=\",\"val\":0}]}}"),
        /* not an object; any not an array */
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":true}"),
        TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
               "{\"param\":\"PWR\",\"op\":\"==\",\"val\":1}}}"),
    };
    char err[128];

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG,
                                  parse(bad[i], err, sizeof(err)), bad[i]);
        /* the group is named, and the tables are left empty */
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(err, "group drive: when"), err);
        TEST_ASSERT_EQUAL_UINT16(0, s_cfg.n_groups);
    }

    /* the unknown name is in the sentence */
    (void)parse(bad[0], err, sizeof(err));
    TEST_ASSERT_NOT_NULL(strstr(err, "NOPE"));

    /* and so is the own group's parameter, with why */
    (void)parse(bad[8], err, sizeof(err));
    TEST_ASSERT_EQUAL_STRING("group drive: when: SOC is read by this group, so "
                             "the gate would never open", err);

    /* nine groups with a when: one more than the tables hold */
    char json[2048] = "{\"groups\":[";

    for (int g = 0; g <= AP_MAX_GATES; g++)
    {
        char one[160];

        snprintf(one, sizeof(one), "%s{\"name\":\"g%d\",\"when\":{\"any\":"
                 "[{\"param\":\"P\",\"op\":\"==\",\"val\":1}]}}",
                 g ? "," : "", g);
        strcat(json, one);
    }

    strcat(json, "],\"filters\":[{\"frame_id\":256,\"parameters\":"
                 "[{\"name\":\"P\",\"expression\":\"B0\"}]}]}");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, parse(json, err, sizeof(err)));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(err, "groups with a when"), err);
}

static ap_gate_t one_test(uint8_t op, double val)
{
    ap_gate_t g;

    memset(&g, 0, sizeof(g));
    g.n_any = 1;
    g.any[0].param = 0;
    g.any[0].op = op;
    g.any[0].val = val;
    return g;
}

static void test_gate_holds(void)
{
    memset(s_has, 0, sizeof(s_has));

    /* never read: no news, nothing holds, whatever the op */
    ap_gate_t g = one_test(AP_GATE_NE, 5);

    TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));

    /* each op against 2 */
    fake_put(0, 2, 0);
    g = one_test(AP_GATE_EQ, 2); TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_EQ, 1); TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_NE, 1); TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_NE, 2); TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_GT, 1); TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_GT, 2); TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_GE, 2); TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_GE, 3); TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_LT, 3); TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_LT, 2); TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_LE, 2); TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    g = one_test(AP_GATE_LE, 1); TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));

    /* fresh_s: a value older than it is no news; 0 = any age */
    g = one_test(AP_GATE_EQ, 2);
    g.fresh_ms = 120000;
    TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 120000000));
    TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 120000001));
    g.fresh_ms = 0;
    TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, INT64_C(86400000000)));

    /* any: one is enough; all: every one; both lists: both */
    memset(&g, 0, sizeof(g));
    fake_put(1, 0, 0);    /* power mode off */
    fake_put(2, 900, 0);  /* engine running */
    fake_put(3, 1, 0);    /* plugged in     */
    g.n_any = 2;
    g.any[0] = (ap_gate_cond_t){ .param = 1, .op = AP_GATE_GE, .val = 1 };
    g.any[1] = (ap_gate_cond_t){ .param = 2, .op = AP_GATE_GT, .val = 400 };
    TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    fake_put(2, 0, 0);
    TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));

    memset(&g, 0, sizeof(g));
    g.n_all = 2;
    g.all[0] = (ap_gate_cond_t){ .param = 3, .op = AP_GATE_EQ, .val = 1 };
    g.all[1] = (ap_gate_cond_t){ .param = 1, .op = AP_GATE_EQ, .val = 0 };
    TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
    fake_put(3, 0, 0);
    TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0));

    g.n_any = 1;
    g.any[0] = (ap_gate_cond_t){ .param = 2, .op = AP_GATE_GT, .val = 400 };
    fake_put(3, 1, 0);
    TEST_ASSERT_FALSE(ap_gate_holds(&g, fake_get, 0)); /* any fails */
    fake_put(2, 800, 0);
    TEST_ASSERT_TRUE(ap_gate_holds(&g, fake_get, 0));
}

static void test_gate_step(void)
{
    ap_gate_t g = one_test(AP_GATE_EQ, 1);
    ap_gate_run_t run;

    memset(&run, 0, sizeof(run));
    g.hold_ms = 60000;

    /* shut until the tests first hold */
    TEST_ASSERT_FALSE(ap_gate_step(&g, &run, false, 1000));
    TEST_ASSERT_FALSE(run.open);

    /* opens at once, stays open while they hold */
    TEST_ASSERT_TRUE(ap_gate_step(&g, &run, true, 2000000));
    TEST_ASSERT_TRUE(run.open);
    TEST_ASSERT_EQUAL_INT64(2000000, run.since_us);
    TEST_ASSERT_FALSE(ap_gate_step(&g, &run, true, 3000000));

    /* hold_s after they last held, not after they first stopped */
    TEST_ASSERT_FALSE(ap_gate_step(&g, &run, false, 4000000));
    TEST_ASSERT_FALSE(ap_gate_step(&g, &run, false, 62999999));
    TEST_ASSERT_TRUE(run.open);
    TEST_ASSERT_TRUE(ap_gate_step(&g, &run, false, 63000000));
    TEST_ASSERT_FALSE(run.open);
    TEST_ASSERT_EQUAL_INT64(63000000, run.since_us);

    /* a blip inside the hold keeps it open longer */
    (void)ap_gate_step(&g, &run, true, 70000000);
    (void)ap_gate_step(&g, &run, false, 80000000);
    TEST_ASSERT_FALSE(ap_gate_step(&g, &run, true, 100000000));
    TEST_ASSERT_FALSE(ap_gate_step(&g, &run, false, 159999999));
    TEST_ASSERT_TRUE(run.open);

    /* hold_s 0: shut on the first look that does not hold */
    g.hold_ms = 0;
    TEST_ASSERT_TRUE(ap_gate_step(&g, &run, false, 160000000));
    TEST_ASSERT_FALSE(run.open);
}

static void test_gate_sched(void)
{
    load(TABLES(SLOW ",{\"name\":\"drive\",\"when\":{\"any\":"
                "[{\"param\":\"PWR\",\"op\":\">=\",\"val\":1}]}}"));

    /* rows: pid 0 rpm (slow), pid 1 soc (drive), filter 0 PWR (slow) */
    TEST_ASSERT_TRUE(ap_sched_entry_enabled(&s_st, &s_cfg, 0));
    TEST_ASSERT_FALSE(ap_sched_entry_enabled(&s_st, &s_cfg, 1)); /* shut */
    TEST_ASSERT_TRUE(ap_sched_entry_enabled(&s_st, &s_cfg, 2));

    /* the chip's next row is the slow group's, never the shut one */
    int64_t due = 0;

    for (int k = 0; k < 4; k++)
    {
        int i = ap_sched_next_of(&s_st, &s_cfg, AP_CLASS_BIT(AP_CLASS_CHIP),
                                 &due);

        TEST_ASSERT_EQUAL(0, i);
        ap_sched_ran(&s_st, &s_cfg, i, due, true);
    }

    /* open: its row runs; a rule's switch still wins over an open gate */
    s_st.gate[0].open = true;
    TEST_ASSERT_TRUE(ap_sched_entry_enabled(&s_st, &s_cfg, 1));
    ap_sched_group_set(&s_st, group_of("drive"), false, -1);
    TEST_ASSERT_FALSE(ap_sched_entry_enabled(&s_st, &s_cfg, 1));
    ap_sched_group_restore(&s_st, &s_cfg, group_of("drive"));
    TEST_ASSERT_TRUE(ap_sched_entry_enabled(&s_st, &s_cfg, 1));

    /* new tables: every gate shut again */
    ap_sched_reset(&s_st, &s_cfg, 0);
    TEST_ASSERT_FALSE(s_st.gate[0].open);
    TEST_ASSERT_FALSE(ap_sched_entry_enabled(&s_st, &s_cfg, 1));

    /* tables without a when: nothing shut (every existing config) */
    load(TABLES(SLOW ",{\"name\":\"drive\"}"));
    TEST_ASSERT_TRUE(ap_sched_entry_enabled(&s_st, &s_cfg, 1));
}

void run_gate_tests(void)
{
    RUN_TEST(test_gate_parse);
    RUN_TEST(test_gate_refused);
    RUN_TEST(test_gate_holds);
    RUN_TEST(test_gate_step);
    RUN_TEST(test_gate_sched);
}
