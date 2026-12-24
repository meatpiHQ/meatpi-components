/**
 * @file test_issue_1144.c
 * @brief GitHub issue #1144 (6.0.0-beta.19): with one 29-bit row in a
 *        10 s group on an 11-bit car, the rows at the end of a 60 s group
 *        were never reported. This drives the PURE scheduler with the
 *        reporter's own table (34 rows, all of type "specific"; the 29-bit
 *        row is index 19, the slow group is 20..33) the way the poller does
 *        (autopid_poller.c: ap_sched_next_grouped, run, ap_sched_ran) on a
 *        fake clock, and checks that the scheduler picks every slow row as
 *        often as the first ones, also when the chip is overloaded and when
 *        the tail rows fail. If these pass, the scheduler does not starve the
 *        tail: the rows were asked and their requests failed.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"
#include "autopid_bus.h"

/* ~1 MB (the 2048-parameter pool): static, never on the task stack */
static ap_config_t s_cfg;
static ap_sched_t s_st;

/* the table of the issue (backup taken before the workaround, 2026-12-20),
   one parameter per row */
static const char *const TABLE =
    "{\"groups\":[{\"name\":\"fast\",\"period_ms\":1000},{\"name\":\"medium\",\"period_m"
    "s\":10000},{\"name\":\"slow\",\"period_ms\":60000}],\"pids\":[{\"name\":\"atlas_01"
    "0C\",\"type\":\"specific\",\"cmd\":\"010C\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\""
    "group\":\"fast\",\"parameters\":[{\"name\":\"ATLAS_010C\",\"expression\":\"B4\"}]},"
    "{\"name\":\"atlas_010D\",\"type\":\"specific\",\"cmd\":\"010D\",\"init\":\"ATSH7E0\",\""
    "rxheader\":\"7E8\",\"group\":\"fast\",\"parameters\":[{\"name\":\"ATLAS_010D\",\"exp"
    "ression\":\"B4\"}]},{\"name\":\"atlas_0104\",\"type\":\"specific\",\"cmd\":\"0104\",\""
    "init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"fast\",\"parameters\":[{\"name\":"
    "\"ATLAS_0104\",\"expression\":\"B4\"}]},{\"name\":\"atlas_0111\",\"type\":\"specifi"
    "c\",\"cmd\":\"0111\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"fast\",\"para"
    "meters\":[{\"name\":\"ATLAS_0111\",\"expression\":\"B4\"}]},{\"name\":\"atlas_0149"
    "\",\"type\":\"specific\",\"cmd\":\"0149\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"gr"
    "oup\":\"fast\",\"parameters\":[{\"name\":\"ATLAS_0149\",\"expression\":\"B4\"}]},{\""
    "name\":\"atlas_tcm_210F\",\"type\":\"specific\",\"cmd\":\"22210F\",\"init\":\"ATSH7E"
    "1\",\"rxheader\":\"7E9\",\"group\":\"fast\",\"parameters\":[{\"name\":\"ATLAS_TCM_21"
    "0F\",\"expression\":\"B4\"}]},{\"name\":\"atlas_tcm_2131\",\"type\":\"specific\",\"c"
    "md\":\"222131\",\"init\":\"ATSH7E1\",\"rxheader\":\"7E9\",\"group\":\"fast\",\"paramet"
    "ers\":[{\"name\":\"ATLAS_TCM_2131\",\"expression\":\"B4\"}]},{\"name\":\"atlas_010"
    "5\",\"type\":\"specific\",\"cmd\":\"0105\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"g"
    "roup\":\"medium\",\"parameters\":[{\"name\":\"ATLAS_0105\",\"expression\":\"B4\"}]}"
    ",{\"name\":\"atlas_010F\",\"type\":\"specific\",\"cmd\":\"010F\",\"init\":\"ATSH7E0\","
    "\"rxheader\":\"7E8\",\"group\":\"medium\",\"parameters\":[{\"name\":\"ATLAS_010F\",\""
    "expression\":\"B4\"}]},{\"name\":\"atlas_0106\",\"type\":\"specific\",\"cmd\":\"0106"
    "\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"medium\",\"parameters\":[{\"n"
    "ame\":\"ATLAS_0106\",\"expression\":\"B4\"}]},{\"name\":\"atlas_0107\",\"type\":\"sp"
    "ecific\",\"cmd\":\"0107\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"medium"
    "\",\"parameters\":[{\"name\":\"ATLAS_0107\",\"expression\":\"B4\"}]},{\"name\":\"atl"
    "as_010E\",\"type\":\"specific\",\"cmd\":\"010E\",\"init\":\"ATSH7E0\",\"rxheader\":\"7"
    "E8\",\"group\":\"medium\",\"parameters\":[{\"name\":\"ATLAS_010E\",\"expression\":\""
    "B4\"}]},{\"name\":\"atlas_0123\",\"type\":\"specific\",\"cmd\":\"0123\",\"init\":\"ATS"
    "H7E0\",\"rxheader\":\"7E8\",\"group\":\"medium\",\"parameters\":[{\"name\":\"ATLAS_0"
    "123\",\"expression\":\"B4\"}]},{\"name\":\"atlas_0142\",\"type\":\"specific\",\"cmd\""
    ":\"0142\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"medium\",\"parameters"
    "\":[{\"name\":\"ATLAS_0142\",\"expression\":\"B4\"}]},{\"name\":\"atlas_0144\",\"typ"
    "e\":\"specific\",\"cmd\":\"0144\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\""
    "medium\",\"parameters\":[{\"name\":\"ATLAS_0144\",\"expression\":\"B4\"}]},{\"name"
    "\":\"atlas_013C\",\"type\":\"specific\",\"cmd\":\"013C\",\"init\":\"ATSH7E0\",\"rxhead"
    "er\":\"7E8\",\"group\":\"medium\",\"parameters\":[{\"name\":\"ATLAS_013C\",\"express"
    "ion\":\"B4\"}]},{\"name\":\"atlas_0170\",\"type\":\"specific\",\"cmd\":\"0170\",\"init"
    "\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"medium\",\"parameters\":[{\"name\":\"A"
    "TLAS_0170\",\"expression\":\"B4\"}]},{\"name\":\"atlas_tcm_2104\",\"type\":\"speci"
    "fic\",\"cmd\":\"222104\",\"init\":\"ATSH7E1\",\"rxheader\":\"7E9\",\"group\":\"medium\""
    ",\"parameters\":[{\"name\":\"ATLAS_TCM_2104\",\"expression\":\"B4\"}]},{\"name\":\""
    "atlas_gw_2AF7\",\"type\":\"specific\",\"cmd\":\"222AF7\",\"init\":\"ATSH710;ATFCSH"
    "710;ATFCSD300000;ATFCSM1\",\"rxheader\":\"77A\",\"group\":\"medium\",\"parameter"
    "s\":[{\"name\":\"ATLAS_GW_2AF7\",\"expression\":\"B4\"}]},{\"name\":\"atlas_eng29_"
    "20A1\",\"type\":\"specific\",\"cmd\":\"2220A1\",\"init\":\"ATSP7;ATCP17;ATSHFC0076"
    ";ATFCSH17FC0076;ATFCSD300000;ATFCSM1\",\"rxheader\":\"17FE0076\",\"group\":\"m"
    "edium\",\"parameters\":[{\"name\":\"ATLAS_ENG29_20A1\",\"expression\":\"B4\"}]},{"
    "\"name\":\"atlas_012F\",\"type\":\"specific\",\"cmd\":\"012F\",\"init\":\"ATSH7E0\",\"r"
    "xheader\":\"7E8\",\"group\":\"slow\",\"parameters\":[{\"name\":\"ATLAS_012F\",\"expr"
    "ession\":\"B4\"}]},{\"name\":\"atlas_0146\",\"type\":\"specific\",\"cmd\":\"0146\",\"i"
    "nit\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"slow\",\"parameters\":[{\"name\":\""
    "ATLAS_0146\",\"expression\":\"B4\"}]},{\"name\":\"atlas_01A6\",\"type\":\"specific"
    "\",\"cmd\":\"01A6\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"slow\",\"param"
    "eters\":[{\"name\":\"ATLAS_01A6\",\"expression\":\"B4\"}]},{\"name\":\"atlas_0121\""
    ",\"type\":\"specific\",\"cmd\":\"0121\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"gro"
    "up\":\"slow\",\"parameters\":[{\"name\":\"ATLAS_0121\",\"expression\":\"B4\"}]},{\"n"
    "ame\":\"atlas_0101\",\"type\":\"specific\",\"cmd\":\"0101\",\"init\":\"ATSH7E0\",\"rxh"
    "eader\":\"7E8\",\"group\":\"slow\",\"parameters\":[{\"name\":\"ATLAS_0101\",\"expres"
    "sion\":\"B4\"}]},{\"name\":\"atlas_0131\",\"type\":\"specific\",\"cmd\":\"0131\",\"ini"
    "t\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"slow\",\"parameters\":[{\"name\":\"AT"
    "LAS_0131\",\"expression\":\"B4\"}]},{\"name\":\"atlas_0133\",\"type\":\"specific\","
    "\"cmd\":\"0133\",\"init\":\"ATSH7E0\",\"rxheader\":\"7E8\",\"group\":\"slow\",\"paramet"
    "ers\":[{\"name\":\"ATLAS_0133\",\"expression\":\"B4\"}]},{\"name\":\"atlas_tcm_704"
    "F\",\"type\":\"specific\",\"cmd\":\"22704F\",\"init\":\"ATSH7E1\",\"rxheader\":\"7E9\","
    "\"group\":\"slow\",\"parameters\":[{\"name\":\"ATLAS_TCM_704F\",\"expression\":\"B4"
    "\"}]},{\"name\":\"atlas_ic_224B\",\"type\":\"specific\",\"cmd\":\"22224B\",\"init\":\""
    "ATSH714;ATFCSH714;ATFCSD300000;ATFCSM1\",\"rxheader\":\"77E\",\"group\":\"slow"
    "\",\"parameters\":[{\"name\":\"ATLAS_IC_224B\",\"expression\":\"B4\"}]},{\"name\":\""
    "atlas_hvac_2613\",\"type\":\"specific\",\"cmd\":\"222613\",\"init\":\"ATSH746;ATFC"
    "SH746;ATFCSD300000;ATFCSM1\",\"rxheader\":\"7B0\",\"group\":\"slow\",\"parameter"
    "s\":[{\"name\":\"ATLAS_HVAC_2613\",\"expression\":\"B4\"}]},{\"name\":\"atlas_tpms"
    "_A1\",\"type\":\"specific\",\"cmd\":\"2218A1\",\"init\":\"ATSH70B;ATFCSH70B;ATFCSD"
    "300000;ATFCSM1\",\"rxheader\":\"775\",\"group\":\"slow\",\"parameters\":[{\"name\":"
    "\"ATLAS_TPMS_A1\",\"expression\":\"B4\"}]},{\"name\":\"atlas_tpms_A0\",\"type\":\"s"
    "pecific\",\"cmd\":\"2218A0\",\"init\":\"ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1"
    "\",\"rxheader\":\"775\",\"group\":\"slow\",\"parameters\":[{\"name\":\"ATLAS_TPMS_A0"
    "\",\"expression\":\"B4\"}]},{\"name\":\"atlas_tpms_A2\",\"type\":\"specific\",\"cmd\""
    ":\"2218A2\",\"init\":\"ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1\",\"rxheader\":\""
    "775\",\"group\":\"slow\",\"parameters\":[{\"name\":\"ATLAS_TPMS_A2\",\"expression\""
    ":\"B4\"}]},{\"name\":\"atlas_tpms_A3\",\"type\":\"specific\",\"cmd\":\"2218A3\",\"ini"
    "t\":\"ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1\",\"rxheader\":\"775\",\"group\":\""
    "slow\",\"parameters\":[{\"name\":\"ATLAS_TPMS_A3\",\"expression\":\"B4\"}]}]}";

#define IDX_29BIT    19
#define SLOW_FIRST   20
#define SLOW_LAST    33
#define TAIL_FIRST   27  /* the rows the issue saw no value from */
#define HOUR_US      3600000000LL

static void load_table(void)
{
    char err[96] = "";

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              ap_config_parse(TABLE, &s_cfg, err, sizeof(err)),
                              err);
    TEST_ASSERT_EQUAL(34, s_cfg.n_pids);
    memset(&s_st, 0, sizeof(s_st));
    s_st.type_enabled[AP_PID_STD] = true;
    s_st.type_enabled[AP_PID_CUSTOM] = true;
    s_st.type_enabled[AP_PID_SPECIFIC] = true;
    ap_sched_reset(&s_st, &s_cfg, 0);
}

typedef struct
{
    int64_t cost_us;      /* one 11-bit row: init words + request + reply  */
    int64_t cost_29_us;   /* the 29-bit row: protocol switch and back too  */
    int64_t fail_us;      /* a failed request: the 1.5 s timeout and more  */
    bool tail_fails;      /* rows TAIL_FIRST..SLOW_LAST never answer       */
} sim_t;

/* the poller's loop on a fake clock, home bus only (no row has a `bus`) */
static void run_sim(const sim_t *sim, int64_t horizon_us, int *runs)
{
    int64_t now = 0;

    memset(runs, 0, sizeof(int) * s_cfg.n_pids);

    while (now < horizon_us)
    {
        int64_t due = 0;
        int i = ap_sched_next_grouped(&s_st, &s_cfg, AP_CLASS_ALL, 0, 0, now,
                                      &due);

        TEST_ASSERT_TRUE(i >= 0 && i < s_cfg.n_pids);

        if (due > now)
        {
            now = due; /* the poller waits for the next due row */
            continue;
        }

        bool ok = !(sim->tail_fails && i >= TAIL_FIRST && i <= SLOW_LAST);

        now += !ok ? sim->fail_us
             : (i == IDX_29BIT) ? sim->cost_29_us : sim->cost_us;
        ap_sched_ran(&s_st, &s_cfg, i, now, ok);
        runs[i]++;
    }
}

static void print_slow(const char *what, const int *runs)
{
    printf("#1144 %s: slow rows", what);

    for (int i = SLOW_FIRST; i <= SLOW_LAST; i++)
    {
        printf(" %d", runs[i]);
    }

    printf(" | 29-bit row %d\n", runs[IDX_29BIT]);
}

/* the 29-bit row is a row of the car's own bus for the scheduler: its
   ATSP7 is in its init, not a `bus` (autopid_sched.c ap_sched_entry_bus) */
static void test_1144_29bit_row_is_home_bus(void)
{
    load_table();
    TEST_ASSERT_EQUAL_STRING("atlas_eng29_20A1", s_cfg.pids[IDX_29BIT].name);
    TEST_ASSERT_EQUAL_UINT16(0, ap_sched_entry_bus(&s_cfg, IDX_29BIT));
    TEST_ASSERT_EQUAL(AP_CLASS_CHIP, ap_sched_entry_class(&s_cfg, IDX_29BIT));

    for (int i = 0; i < s_cfg.n_pids; i++)
    {
        TEST_ASSERT_EQUAL(AP_PID_SPECIFIC, s_cfg.pids[i].type);
    }
}

/* a chip with time to spare: every slow row about once a minute */
static void test_1144_every_slow_row_polled(void)
{
    static int runs[AP_MAX_PIDS];
    const sim_t sim = { 80000, 400000, 1600000, false };

    load_table();
    run_sim(&sim, HOUR_US, runs);
    print_slow("normal load, 1 h", runs);

    for (int i = SLOW_FIRST; i <= SLOW_LAST; i++)
    {
        TEST_ASSERT_INT_WITHIN_MESSAGE(2, 60, runs[i], s_cfg.pids[i].name);
    }

    /* a row is due a period after its run ENDS (ap_sched_ran), so the
       10 s row comes every 10 s plus its own run and any wait: ~346 */
    TEST_ASSERT_TRUE(runs[IDX_29BIT] >= 330 && runs[IDX_29BIT] <= 360);
}

/* an overloaded chip (the fast group alone wants 1.4 s a second): rows
   come late, but the tail as often as the head, never zero */
static void test_1144_overload_starves_nobody(void)
{
    static int runs[AP_MAX_PIDS];
    const sim_t sim = { 200000, 800000, 1600000, false };

    load_table();
    run_sim(&sim, HOUR_US, runs);
    print_slow("overloaded, 1 h", runs);

    for (int i = SLOW_FIRST + 1; i <= SLOW_LAST; i++)
    {
        TEST_ASSERT_TRUE_MESSAGE(runs[i] > 0, s_cfg.pids[i].name);
        TEST_ASSERT_INT_WITHIN_MESSAGE(1, runs[SLOW_FIRST], runs[i],
                                       s_cfg.pids[i].name);
    }
}

/* the tail's requests fail (what the issue's symptom would be if the rows
   were asked on a chip the 29-bit row left behind): they are still asked,
   every fourth minute once the fail backoff stands */
static void test_1144_failing_tail_still_asked(void)
{
    static int runs[AP_MAX_PIDS];
    const sim_t sim = { 80000, 400000, 1600000, true };

    load_table();
    run_sim(&sim, HOUR_US, runs);
    print_slow("tail failing, 1 h", runs);

    for (int i = SLOW_FIRST; i < TAIL_FIRST; i++)
    {
        TEST_ASSERT_INT_WITHIN_MESSAGE(2, 60, runs[i], s_cfg.pids[i].name);
    }

    for (int i = TAIL_FIRST; i <= SLOW_LAST; i++)
    {
        TEST_ASSERT_INT_WITHIN_MESSAGE(3, 17, runs[i], s_cfg.pids[i].name);
    }
}

void run_issue_1144_tests(void)
{
    RUN_TEST(test_1144_29bit_row_is_home_bus);
    RUN_TEST(test_1144_every_slow_row_polled);
    RUN_TEST(test_1144_overload_starves_nobody);
    RUN_TEST(test_1144_failing_tail_still_asked);
}
