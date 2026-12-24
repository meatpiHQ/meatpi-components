/**
 * @file test_chain.c
 * @brief What a chain of the tables sets on the chip beyond the baseline
 *        (ap_chain_sets), what the runner keeps of it from chain to chain
 *        (ap_chain_moved) and the chain that puts the baseline back
 *        (ap_chain_restore): autopid_chain.c, issue #964.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

/* the baseline prelude of an 11-bit 500 kbit/s car (ap_veh_prelude_for;
   headers on since 2026-10-24, issue #1014) */
#define PRELUDE6 "ATS1;ATH1;ATST96;ATTP6;ATSH7DF;ATCRA"

/* the odometer row of issue #964 (a 2018 BMW 640i GT, the gateway behind
   extended addressing) */
#define BMW_INIT "ATSH6F1;ATCEA60;ATCRA660;ATFCSH6F1;ATFCSD60300000;ATFCSM1"

void test_chain_the_report(void)
{
    unsigned sets = ap_chain_sets(BMW_INIT);

    TEST_ASSERT_EQUAL_HEX(AP_SETS_HEADER | AP_SETS_EXT_ADDR |
                          AP_SETS_FILTER | AP_SETS_FLOW_CTL, sets);

    char out[AP_RESTORE_LEN];
    size_t n = ap_chain_restore(sets, PRELUDE6, out, sizeof(out));

    TEST_ASSERT_EQUAL_STRING(PRELUDE6 ";ATCEA;ATFCSM0", out);
    TEST_ASSERT_EQUAL(strlen(out), n);
}

void test_chain_published_profiles(void)
{
    /* BMW i3 (vehicle_profiles.json on main): adaptive timing off, the
       extended address, a typo (ATTAF1 is nobody's command), flow control,
       the header, the filter */
    unsigned i3 = ap_chain_sets("ATAT0;ATCEA07;ATTAF1;ATFCSH6F1;ATSH6F1;"
                                "ATFCSD07300000;ATFCSM1;ATCRA607;");

    TEST_ASSERT_EQUAL_HEX(AP_SETS_TIMING | AP_SETS_EXT_ADDR |
                          AP_SETS_FLOW_CTL | AP_SETS_HEADER | AP_SETS_FILTER,
                          i3);

    char out[AP_RESTORE_LEN];

    (void)ap_chain_restore(i3, PRELUDE6, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING(PRELUDE6 ";ATCEA;ATFCSM0;ATAT1", out);

    /* Mini Cooper SE: the protocol, spaces OFF (the parser's enemy), the
       memory switch (nothing of the baseline), adaptive timing ON (the
       default: nothing) */
    unsigned mini = ap_chain_sets("ATSP6;ATS0;ATM0;ATAT1;ATCEA07;ATTAF1;"
                                  "ATFCSH6F1;ATSH6F1;ATFCSD07300000;ATFCSM1;"
                                  "ATCRA607;");

    TEST_ASSERT_EQUAL_HEX(AP_SETS_PROTOCOL | AP_SETS_PRINT | AP_SETS_EXT_ADDR |
                          AP_SETS_FLOW_CTL | AP_SETS_HEADER | AP_SETS_FILTER,
                          mini);

    /* Fiat e-Ulysse: the protocol, the timeout, the header, flow control */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PROTOCOL | AP_SETS_PRINT | AP_SETS_HEADER |
                          AP_SETS_FLOW_CTL,
                          ap_chain_sets("ATSP6;ATST96;ATSH79B;ATFCSH79B;"
                                        "ATFCSD300000;ATFCSM1;"));

    /* a uds car's standard row: the header alone */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_HEADER, ap_chain_sets("ATSH18DA58F1"));
}

void test_chain_reads_like_the_chip(void)
{
    /* spaces and case do not matter, nor the separators around */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_HEADER | AP_SETS_EXT_ADDR,
                          ap_chain_sets(" at sh 6f1 ; ; AT cea 60;"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_HEADER, ap_chain_sets("atsh7e0"));

    /* the off / reset forms set nothing: they ARE the baseline (headers ON
       since 2026-10-24, issue #1014: ATH1 is the baseline's) */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("ATCEA"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("ATCRA"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("ATFCSM0"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("ATCFC1;ATCAF1;ATAT1;ATE0;ATL0;"
                                           "ATR1;ATV0;ATD0;ATH1;ATS1"));

    /* the on forms do */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_FC_OFF, ap_chain_sets("ATCFC0"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW, ap_chain_sets("ATCAF0"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_TIMING, ap_chain_sets("ATAT2"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PRIORITY, ap_chain_sets("ATCP1C"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_ECHO | AP_SETS_LINEFEED,
                          ap_chain_sets("ATE1;ATL1"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_QUIET | AP_SETS_DLC,
                          ap_chain_sets("ATR0;ATV1"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_DLC, ap_chain_sets("ATD1"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PRINT, ap_chain_sets("ATH0"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PRINT, ap_chain_sets("ATST32"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_FILTER, ap_chain_sets("ATCM7FF;ATCF7E8"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_EXT_ADDR, ap_chain_sets("ATCERF1"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PROTOCOL, ap_chain_sets("ATTP7"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PROTOCOL, ap_chain_sets("ATSPA6"));

    /* the resets, the displays, the reads: not the baseline's business
       (the bus guard and the chip driver's guard rule on those) */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("ATZ;ATD;ATWS;ATDP;ATDPN;ATRV;"
                                           "ATI;ATM1;ATPB0000;ATCSM0"));

    /* no AT command at all, a request, nothing, NULL */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("22D107"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("010C"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("XATSH7E0"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets(""));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets(NULL));

    /* a command longer than any of the chip's is none of the table's */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_sets("ATSH0123456789012345678901234567"
                                           "89ABCDEF"));
}

void test_chain_restore_builds(void)
{
    char out[AP_RESTORE_LEN];

    /* nothing beyond what the prelude covers: the prelude alone */
    size_t n = ap_chain_restore(AP_SETS_HEADER | AP_SETS_FILTER |
                                AP_SETS_PROTOCOL | AP_SETS_PRINT,
                                PRELUDE6, out, sizeof(out));

    TEST_ASSERT_EQUAL_STRING(PRELUDE6, out);
    TEST_ASSERT_EQUAL(strlen(PRELUDE6), n);

    /* every bit: the longest restore fits AP_RESTORE_LEN with room */
    unsigned all = AP_SETS_HEADER | AP_SETS_FILTER | AP_SETS_PROTOCOL |
                   AP_SETS_PRINT | AP_SETS_EXT_ADDR | AP_SETS_FLOW_CTL |
                   AP_SETS_FC_OFF | AP_SETS_TIMING | AP_SETS_RAW |
                   AP_SETS_PRIORITY | AP_SETS_ECHO | AP_SETS_LINEFEED |
                   AP_SETS_QUIET | AP_SETS_DLC;
    const char *prelude9 = "ATS1;ATH1;ATST96;ATTP9;ATSH18DB33F1;ATCRA";

    n = ap_chain_restore(all, prelude9, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP9;ATSH18DB33F1;ATCRA;"
                             "ATCEA;ATFCSM0;ATCFC1;ATAT1;ATCAF1;ATCP18;"
                             "ATE0;ATL0;ATR1;ATV0;ATD0", out);
    TEST_ASSERT_EQUAL(strlen(out), n);
    TEST_ASSERT_TRUE(n + 1 < AP_RESTORE_LEN);

    /* no prelude (a protocol without one): the undo commands alone */
    n = ap_chain_restore(AP_SETS_EXT_ADDR | AP_SETS_TIMING, "", out,
                         sizeof(out));
    TEST_ASSERT_EQUAL_STRING("ATCEA;ATAT1", out);
    TEST_ASSERT_EQUAL(strlen(out), n);

    /* a buffer too small: cut short, terminated, the length says so */
    char small[12];

    n = ap_chain_restore(all, PRELUDE6, small, sizeof(small));
    TEST_ASSERT_EQUAL(sizeof(small) - 1, n);
    TEST_ASSERT_EQUAL(sizeof(small) - 1, strlen(small));

    /* no room at all */
    TEST_ASSERT_EQUAL(0, ap_chain_restore(all, PRELUDE6, NULL, 0));
}

void test_chain_reply_hint_carries_like_the_chip(void)
{
    /* the Quick Setup's probe sends a profile's chains one after the other
       and reads each reply: which 29-bit id is the answer's own, and is the
       protocol in effect a 29-bit one (bench 2026-11-10: the probe told the
       parser neither, and a reply from 17FE007B was read as data) */
    uint32_t rx = 0;
    char pin = '6';     /* the probe's prelude */

    /* a published MEB row: the protocol and the battery ECU's reply id */
    ap_chain_reply_hint("ATSP7;ATCP17;ATSHFC007B;ATFCSH17FC007B;"
                        "ATCRA17FE007B;", &rx, &pin);
    TEST_ASSERT_EQUAL_HEX32(0x17FE007B, rx);
    TEST_ASSERT_EQUAL_CHAR('7', pin);

    /* a chain that says nothing about either: both stay (the chip keeps
       them too) */
    ap_chain_reply_hint("ATAT1;ATST96;ATSH710", &rx, &pin);
    TEST_ASSERT_EQUAL_HEX32(0x17FE007B, rx);
    TEST_ASSERT_EQUAL_CHAR('7', pin);

    /* the next row goes to the gateway: an 11-bit filter is printed as a
       header, there is no 29-bit id to look for any more */
    ap_chain_reply_hint(" at sp 6 ;ATSH710;ATFCSH710;ATFCSD300000;ATFCSM1;"
                        "atcra 77a;", &rx, &pin);
    TEST_ASSERT_EQUAL_HEX32(0, rx);
    TEST_ASSERT_EQUAL_CHAR('6', pin);

    /* a temporary switch counts like a stored one (the driver sends every
       ATSP of the tables as ATTP); the last word of a chain wins */
    ap_chain_reply_hint("ATTP9;ATCRA18DAF110;ATCRA1EC6AE80", &rx, &pin);
    TEST_ASSERT_EQUAL_HEX32(0x1EC6AE80, rx);
    TEST_ASSERT_EQUAL_CHAR('9', pin);

    /* a bare ATCRA takes the filter away, the protocol stays */
    ap_chain_reply_hint("ATSH18DB33F1;ATCRA", &rx, &pin);
    TEST_ASSERT_EQUAL_HEX32(0, rx);
    TEST_ASSERT_EQUAL_CHAR('9', pin);

    /* nothing, NULL: untouched, no crash */
    rx = 0x17FE007B;
    ap_chain_reply_hint("", &rx, &pin);
    ap_chain_reply_hint(NULL, &rx, &pin);
    ap_chain_reply_hint("ATSP6", NULL, &pin);
    ap_chain_reply_hint("ATSP6", &rx, NULL);
    TEST_ASSERT_EQUAL_HEX32(0x17FE007B, rx);
    TEST_ASSERT_EQUAL_CHAR('9', pin);
}

void test_chain_moved_follows_the_formatting(void)
{
    /* what the runner keeps from chain to chain (mem->moved): a chain's
       bits are added to what the chains before it moved */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_HEADER | AP_SETS_RAW,
                          ap_chain_moved(AP_SETS_HEADER, "ATCAF0;"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW | AP_SETS_HEADER | AP_SETS_FILTER,
                          ap_chain_moved(AP_SETS_RAW,
                                         "STFAP 54C,7FF;ATSH24C;ATCRA54C"));

    /* the formatting bit follows the chip: a row's ATCAF1 behind a raw row
       of its type takes it back, whatever else that row sets stays */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_HEADER,
                          ap_chain_moved(AP_SETS_RAW, "ATCAF1;ATSH7E0;"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_moved(AP_SETS_RAW, " at caf1 "));

    /* in one chain the LAST word about it counts, as on the chip */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_HEADER,
                          ap_chain_moved(0, "ATCAF0;ATSH7E0;ATCAF1"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW, ap_chain_moved(0, "ATCAF1;atcaf0"));

    /* ATCAF1 takes back that bit alone */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_FC_OFF | AP_SETS_TIMING,
                          ap_chain_moved(AP_SETS_FC_OFF | AP_SETS_RAW |
                                         AP_SETS_TIMING, "ATCAF1"));

    /* a chain that says nothing about it, a request, nothing at all: the
       bit stays as it was */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW | AP_SETS_HEADER,
                          ap_chain_moved(AP_SETS_RAW, "ATSH7E0"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW, ap_chain_moved(AP_SETS_RAW, "010C"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW, ap_chain_moved(AP_SETS_RAW, ""));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW, ap_chain_moved(AP_SETS_RAW, NULL));
    /* words that only look like it */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW, ap_chain_moved(AP_SETS_RAW, "ATCAF"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_RAW,
                          ap_chain_moved(AP_SETS_RAW, "ATCAF12;ATCAF2"));

    /* why it matters (pull request 7's reply guard reads the bit): a table
       of three rows of one type on the car's bus, nothing between them
       that puts the baseline back. The raw row, then `010C` with ATCAF1 in
       its init */
    static const uint8_t rpm[] = { 0x41, 0x0C, 0x0C, 0x80 };
    unsigned moved = ap_chain_moved(0, "ATCAF0");

    TEST_ASSERT_TRUE((moved & AP_SETS_RAW) != 0);
    TEST_ASSERT_TRUE(ap_payload_matches_cmd(ap_raw_cmd_request("02010C1"),
                                            rpm, sizeof(rpm)));
    moved = ap_chain_moved(moved, "ATCAF1");
    /* read as written: the answer is the row's. Read as a raw frame it
       would be "length 1, service 0C" and `41 0C` refused */
    TEST_ASSERT_TRUE((moved & AP_SETS_RAW) == 0);
    TEST_ASSERT_TRUE(ap_payload_matches_cmd("010C1", rpm, sizeof(rpm)));
    TEST_ASSERT_FALSE(ap_payload_matches_cmd(ap_raw_cmd_request("010C1"),
                                             rpm, sizeof(rpm)));
    /* and the raw row is a raw row again in the next round */
    moved = ap_chain_moved(moved, "ATCAF0");
    TEST_ASSERT_TRUE((moved & AP_SETS_RAW) != 0);
}

/* the 2026 VW Atlas table of 2026-12-23: one type ("specific"), the engine
   and the gearbox on 11-bit ids, modules behind the gateway with their own
   flow control, and one 29-bit row (the engine's UDS address) */
#define ATLAS_29 "ATSP7;ATCP17;ATSHFC0076;ATFCSH17FC0076;ATFCSD300000;ATFCSM1"
#define ATLAS_GW "ATSH710;ATFCSH710;ATFCSD300000;ATFCSM1"

void test_chain_left_over_mixed_ids(void)
{
    unsigned r29 = ap_chain_sets(ATLAS_29);

    /* the report: an 11-bit row that sets only its header, behind the
       29-bit row, finds protocol 7, priority 17 and the 29-bit flow
       control */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PROTOCOL | AP_SETS_PRIORITY |
                          AP_SETS_FLOW_CTL,
                          ap_chain_left_over(r29, "ATSH7E1", "22210F"));
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PROTOCOL | AP_SETS_PRIORITY |
                          AP_SETS_FLOW_CTL,
                          ap_chain_left_over(r29, "ATSH7E0", "010C"));

    /* the table-side workaround covers what it names and no more */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PRIORITY | AP_SETS_FLOW_CTL,
                          ap_chain_left_over(r29, "ATSP6;ATSH7E1", "22210F"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(r29,
                                                "ATSP6;ATCP18;ATFCSM0;ATSH7E1",
                                                "22210F"));
    /* the off forms count as the row's own word on it */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_PROTOCOL | AP_SETS_PRIORITY,
                          ap_chain_left_over(r29, "ATFCSM0;ATSH7E1", "22210F"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(AP_SETS_EXT_ADDR |
                                                AP_SETS_FC_OFF,
                                                "ATCEA;ATCFC1", "010C"));

    /* a row that sets all of it itself finds nothing left over: the 29-bit
       row again, a protocol as the row's cmd */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(r29, ATLAS_29, "2220A1"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(AP_SETS_PROTOCOL, "",
                                                "ATSP6"));

    /* nothing left over is nothing to do */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(0, "ATSH7E0", "010C"));
}

void test_chain_left_over_flow_control(void)
{
    unsigned gw = ap_chain_sets(ATLAS_GW);

    /* the gateway's flow control behind it, on a row that sets none */
    TEST_ASSERT_EQUAL_HEX(AP_SETS_FLOW_CTL,
                          ap_chain_left_over(gw, "ATSH7E0", "0105"));

    /* a row with its own flow control sets it over */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(gw,
        "ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1", "2218A1"));

    /* issue #964's gateway: the extended address too, and the restore it
       leads to undoes both */
    unsigned bmw = ap_chain_left_over(ap_chain_sets(BMW_INIT), "ATSH7E0",
                                      "010C");

    TEST_ASSERT_EQUAL_HEX(AP_SETS_EXT_ADDR | AP_SETS_FLOW_CTL, bmw);

    char out[AP_RESTORE_LEN];

    (void)ap_chain_restore(ap_chain_sets(ATLAS_29), PRELUDE6, out,
                           sizeof(out));
    TEST_ASSERT_NOT_NULL(strstr(out, "ATFCSM0"));
    TEST_ASSERT_NOT_NULL(strstr(out, "ATCP18"));
}

void test_chain_left_over_each_route_bit(void)
{
    /* each route setting alone, left by an earlier row: found when the
       next row says nothing of it, not when it sets it again or undoes it */
    static const struct { const char *earlier, *again, *undo; unsigned bit; }
    t[] = {
        { "ATSP7",          "ATSP6",          NULL,      AP_SETS_PROTOCOL },
        { "ATTP7",          "ATTP6",          NULL,      AP_SETS_PROTOCOL },
        { "ATCP17",         "ATCP10",         "ATCP18",  AP_SETS_PRIORITY },
        { "ATFCSH710",      "ATFCSH70B",      "ATFCSM0", AP_SETS_FLOW_CTL },
        { "ATFCSM1",        "ATFCSM1",        "ATFCSM0", AP_SETS_FLOW_CTL },
        { "ATCFC0",         "ATCFC0",         "ATCFC1",  AP_SETS_FC_OFF   },
        { "ATCEA12",        "ATCEA34",        "ATCEA",   AP_SETS_EXT_ADDR },
    };

    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    {
        unsigned rows = ap_chain_sets(t[i].earlier);
        char again[48];

        snprintf(again, sizeof(again), "%s;ATSH7E0", t[i].again);
        TEST_ASSERT_EQUAL_HEX_MESSAGE(t[i].bit,
            ap_chain_left_over(rows, "ATSH7E0", "010C"), t[i].earlier);
        TEST_ASSERT_EQUAL_HEX_MESSAGE(0,
            ap_chain_left_over(rows, again, "010C"), t[i].again);

        if (t[i].undo != NULL)
        {
            TEST_ASSERT_EQUAL_HEX_MESSAGE(0,
                ap_chain_left_over(rows, t[i].undo, "010C"), t[i].undo);
        }
    }

    /* the 29-bit row behind 11-bit rows: it sets every route bit itself */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(
        ap_chain_sets(ATLAS_GW) | ap_chain_sets("ATSH7E1"), ATLAS_29,
        "2220A1"));
}

void test_chain_left_over_keeps_the_type_rule(void)
{
    /* within a type, a header or a filter an earlier row set is still the
       next row's to find (README, "The baseline back"): no restore */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(ap_chain_sets(
                                                    "ATSH7E0;ATCRA7E8"),
                                                "", "010C"));
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(ap_chain_sets("ATSH7E1"),
                                                "ATSH7E0", "010C"));
    /* and so are the bits outside the route: timing, formatting */
    TEST_ASSERT_EQUAL_HEX(0, ap_chain_left_over(ap_chain_sets(
                                                    "ATAT2;ATCAF0"),
                                                "", "0100"));
}

void test_chain_left_over_atlas_rounds(void)
{
    /* the runner's bookkeeping over the table's order, two rounds: which
       rows get the baseline back before them. What the rows set since the
       last restore adds up; a restore clears it */
    static const struct { const char *init, *cmd; bool restore; } t[] = {
        { "ATSH7E0", "010C", false },  /* round 1: nothing moved yet */
        { "ATSH7E1", "22210F", false },
        { ATLAS_GW, "222AF7", false },
        { "ATSH7E0", "012F", true },   /* the gateway's flow control */
        { "ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1", "2218A1", false },
        { "ATSH746;ATFCSH746;ATFCSD300000;ATFCSM1", "222613", false },
        { ATLAS_29, "2220A1", false },
        { "ATSH7E0", "010C", true },   /* round 2: the 29-bit row's */
        { "ATSH7E1", "22210F", false }, /* was failing: now on 6 again */
        { ATLAS_GW, "222AF7", false },
        { "ATSH7E0", "012F", true },
    };
    unsigned rows = 0;

    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
    {
        bool restore = ap_chain_left_over(rows, t[i].init, t[i].cmd) != 0;

        TEST_ASSERT_EQUAL_MESSAGE(t[i].restore, restore, t[i].cmd);
        rows = (restore ? 0 : rows) | ap_chain_sets(t[i].init) |
               ap_chain_sets(t[i].cmd);
    }
}

void run_chain_tests(void)
{
    RUN_TEST(test_chain_the_report);
    RUN_TEST(test_chain_published_profiles);
    RUN_TEST(test_chain_reads_like_the_chip);
    RUN_TEST(test_chain_restore_builds);
    RUN_TEST(test_chain_reply_hint_carries_like_the_chip);
    RUN_TEST(test_chain_moved_follows_the_formatting);
    RUN_TEST(test_chain_left_over_mixed_ids);
    RUN_TEST(test_chain_left_over_flow_control);
    RUN_TEST(test_chain_left_over_each_route_bit);
    RUN_TEST(test_chain_left_over_keeps_the_type_rule);
    RUN_TEST(test_chain_left_over_atlas_rounds);
}
