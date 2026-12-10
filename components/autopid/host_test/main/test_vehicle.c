/**
 * @file test_vehicle.c
 * @brief Host suite for autopid_vehicle_core.c (TASK_quick_setup.md):
 *        ATDPN shapes, VIN from 0902 / 22F190 replies as the chip prints
 *        them, the responder fingerprint, the effective-protocol +
 *        prelude selection, the first-pass vehicle.json import, the
 *        ATSP-in-a-profile-chain guard rule, and the car over a restart
 *        (which reset reasons leave the supply on, the note of the
 *        identified car and its own check; GitHub issue #1126). The store
 *        index has its own file (test_vehicle_index.c). Run from
 *        test_main.c's app_main.
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

/* the ECU simulator's VIN, 1WCAN0FW0P0000001, as 0902 / 22F190 bytes */
#define SIM_VIN_HEX "31 57 43 41 4E 30 46 57 30 50 30 30 30 30 30 30 31"
#define SIM_VIN     "1WCAN0FW0P0000001"

/* ---- ATDPN ------------------------------------------------------------------ */

void test_veh_dpn_shapes(void)
{
    char out[AP_VEH_PROTO_LEN];

    TEST_ASSERT_TRUE(ap_veh_parse_dpn("A6", out));
    TEST_ASSERT_EQUAL_STRING("6", out);
    TEST_ASSERT_TRUE(ap_veh_parse_dpn("6", out));
    TEST_ASSERT_EQUAL_STRING("6", out);
    TEST_ASSERT_TRUE(ap_veh_parse_dpn("A8\r>", out));
    TEST_ASSERT_EQUAL_STRING("8", out);
    TEST_ASSERT_TRUE(ap_veh_parse_dpn("\r\nA7\r\r", out));
    TEST_ASSERT_EQUAL_STRING("7", out);
    TEST_ASSERT_TRUE(ap_veh_parse_dpn("a9", out));          /* case */
    TEST_ASSERT_EQUAL_STRING("9", out);
    TEST_ASSERT_TRUE(ap_veh_parse_dpn("AA", out));          /* auto, A */
    TEST_ASSERT_EQUAL_STRING("A", out);
    TEST_ASSERT_TRUE(ap_veh_parse_dpn("C", out));
    TEST_ASSERT_EQUAL_STRING("C", out);
    TEST_ASSERT_TRUE(ap_veh_parse_dpn("1", out));

    /* rejected: a bare 'A' (no protocol after the auto flag), '?', 0,
       D+, garbage, trailing junk, empty, NULL */
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("A", out));
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("?", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("0", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("A0", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("D", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("SEARCHING...", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("6X", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("NO DATA", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn("", out));
    TEST_ASSERT_FALSE(ap_veh_parse_dpn(NULL, out));
}

/* ---- VIN --------------------------------------------------------------------- */

void test_veh_vin_valid(void)
{
    TEST_ASSERT_TRUE(ap_veh_vin_valid(SIM_VIN));
    TEST_ASSERT_TRUE(ap_veh_vin_valid("WVWZZZ1KZ7W000001"));
    TEST_ASSERT_FALSE(ap_veh_vin_valid("WVWZZZ1KZ7W00000"));    /* 16 */
    TEST_ASSERT_FALSE(ap_veh_vin_valid("WVWZZZ1KZ7W0000011"));  /* 18 */
    TEST_ASSERT_FALSE(ap_veh_vin_valid("WVWZZZ1KZ7W00000I"));   /* I */
    TEST_ASSERT_FALSE(ap_veh_vin_valid("WVWZZZ1KZ7W00000O"));   /* O */
    TEST_ASSERT_FALSE(ap_veh_vin_valid("WVWZZZ1KZ7W00000Q"));   /* Q */
    TEST_ASSERT_FALSE(ap_veh_vin_valid("wvwzzz1kz7w000001"));   /* case */
    TEST_ASSERT_FALSE(ap_veh_vin_valid("WVWZZZ1KZ7W00000-"));
    TEST_ASSERT_FALSE(ap_veh_vin_valid(""));
    TEST_ASSERT_FALSE(ap_veh_vin_valid(NULL));
}

void test_veh_vin_0902_single_line(void)
{
    char vin[AP_VIN_LEN];

    /* headers off, one line (a chip that joins the frames itself) */
    TEST_ASSERT_TRUE(ap_veh_parse_vin_0902("49 02 01 " SIM_VIN_HEX "\r",
                                           vin));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, vin);

    /* SEARCHING noise first */
    TEST_ASSERT_TRUE(ap_veh_parse_vin_0902(
        "SEARCHING...\r49 02 01 " SIM_VIN_HEX "\r\r", vin));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, vin);
}

void test_veh_vin_0902_isotp_shapes(void)
{
    char vin[AP_VIN_LEN];

    /* headers off, the ISO-TP rows as the chip prints them */
    const char *off =
        "014\r"
        "0: 49 02 01 31 57 43\r"
        "1: 41 4E 30 46 57 30 50\r"
        "2: 30 30 30 30 30 30 31\r";

    TEST_ASSERT_TRUE(ap_veh_parse_vin_0902(off, vin));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, vin);

    /* headers on, multi-frame from the engine ECU */
    const char *on =
        "7E8 10 14 49 02 01 31 57 43\r"
        "7E8 21 41 4E 30 46 57 30 50\r"
        "7E8 22 30 30 30 30 30 30 31\r";

    TEST_ASSERT_TRUE(ap_veh_parse_vin_0902(on, vin));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, vin);

    /* two ECUs answer: the lowest id (engine) wins */
    const char *two =
        "7E9 10 14 49 02 01 5A 5A 5A\r"
        "7E8 10 14 49 02 01 31 57 43\r"
        "7E9 21 5A 5A 5A 5A 5A 5A 5A\r"
        "7E8 21 41 4E 30 46 57 30 50\r"
        "7E9 22 5A 5A 5A 5A 5A 5A 5A\r"
        "7E8 22 30 30 30 30 30 30 31\r";

    TEST_ASSERT_TRUE(ap_veh_parse_vin_0902(two, vin));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, vin);
}

void test_veh_vin_0902_rejects(void)
{
    char vin[AP_VIN_LEN];

    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("NO DATA\r", vin));
    TEST_ASSERT_EQUAL_STRING("", vin);
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("SEARCHING...\rNO DATA\r", vin));
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("UNABLE TO CONNECT\r", vin));
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("?\r", vin));
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("", vin));
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902(NULL, vin));

    /* the old bench transcript: 15 chars + 00 padding, not a VIN */
    const char *padded =
        "014\r"
        "0: 49 02 01 31 34 33\r"
        "1: 31 39 32 30 33 37 38\r"
        "2: 39 33 34 35 36 00 00\r";

    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902(padded, vin));

    /* non-ASCII bytes where the VIN should be */
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902(
        "49 02 01 FF FE 43 41 4E 30 46 57 30 50 30 30 30 30 30 30 31\r",
        vin));

    /* a letter the VIN alphabet excludes (I = 0x49) */
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902(
        "49 02 01 49 57 43 41 4E 30 46 57 30 50 30 30 30 30 30 30 31\r",
        vin));

    /* a different service echo (0902 asked, 0100 answered: cross-talk) */
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("41 00 BE 7F B8 13\r", vin));

    /* too short */
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("49 02 01 31 57 43\r", vin));
}

void test_veh_vin_22f190(void)
{
    char vin[AP_VIN_LEN];

    TEST_ASSERT_TRUE(ap_veh_parse_vin_22f190("62 F1 90 " SIM_VIN_HEX "\r",
                                             vin));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, vin);

    const char *off =
        "014\r"
        "0: 62 F1 90 31 57 43\r"
        "1: 41 4E 30 46 57 30 50\r"
        "2: 30 30 30 30 30 30 31\r";

    TEST_ASSERT_TRUE(ap_veh_parse_vin_22f190(off, vin));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, vin);

    /* NRC 0x31 requestOutOfRange (the simulator some days), NO DATA */
    TEST_ASSERT_FALSE(ap_veh_parse_vin_22f190("7F 22 31\r", vin));
    TEST_ASSERT_EQUAL_STRING("", vin);
    TEST_ASSERT_FALSE(ap_veh_parse_vin_22f190("NO DATA\r", vin));

    /* a 0902 shape is not a 22F190 answer and vice versa */
    TEST_ASSERT_FALSE(ap_veh_parse_vin_22f190("49 02 01 " SIM_VIN_HEX "\r",
                                              vin));
    TEST_ASSERT_FALSE(ap_veh_parse_vin_0902("62 F1 90 " SIM_VIN_HEX "\r",
                                            vin));
}

/* ---- fingerprint ------------------------------------------------------------------ */

void test_veh_ecus_from_0100(void)
{
    ap_veh_ecu_t ecus[AP_RESP_ECUS_MAX];

    /* two responders, headers on (11-bit) */
    int n = ap_veh_ecus_from_0100(
        "SEARCHING...\r7E8 06 41 00 BE 7F B8 13\r7E9 06 41 00 80 00 00 01\r",
        ecus, AP_RESP_ECUS_MAX);

    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL_HEX32(0x7E8, ecus[0].id);
    TEST_ASSERT_EQUAL_HEX32(0xBE7FB813, ecus[0].bitmap);
    TEST_ASSERT_EQUAL_HEX32(0x7E9, ecus[1].id);
    TEST_ASSERT_EQUAL_HEX32(0x80000001, ecus[1].bitmap);

    /* 29-bit header */
    n = ap_veh_ecus_from_0100("18DAF110 06 41 00 BE 7F B8 13\r", ecus,
                              AP_RESP_ECUS_MAX);
    TEST_ASSERT_EQUAL(1, n);
    TEST_ASSERT_EQUAL_HEX32(0x18DAF110, ecus[0].id);

    /* headers off: one UINT32_MAX entry, rows OR-merged */
    n = ap_veh_ecus_from_0100("41 00 BE 7F B8 13\r41 00 00 00 00 01\r",
                              ecus, AP_RESP_ECUS_MAX);
    TEST_ASSERT_EQUAL(1, n);
    TEST_ASSERT_EQUAL_HEX32(UINT32_MAX, ecus[0].id);
    TEST_ASSERT_EQUAL_HEX32(0xBE7FB813, ecus[0].bitmap);

    /* noise only */
    TEST_ASSERT_EQUAL(0, ap_veh_ecus_from_0100("NO DATA\r", ecus,
                                               AP_RESP_ECUS_MAX));
    TEST_ASSERT_EQUAL(0, ap_veh_ecus_from_0100("7E8 03 41 05 5A\r", ecus,
                                               AP_RESP_ECUS_MAX));
    TEST_ASSERT_EQUAL(0, ap_veh_ecus_from_0100("", ecus, AP_RESP_ECUS_MAX));
}

void test_veh_fingerprint_deterministic_and_order_free(void)
{
    ap_veh_ecu_t a[] =
    {
        { 0x7E8, 0xBE7FB813 }, { 0x7E9, 0x80000001 }, { 0x7EA, 0x00000000 },
    };
    ap_veh_ecu_t b[] =
    {
        { 0x7EA, 0x00000000 }, { 0x7E8, 0xBE7FB813 }, { 0x7E9, 0x80000001 },
    };
    ap_veh_ecu_t dup[] =
    {
        { 0x7E9, 0x80000000 }, { 0x7E8, 0xBE7FB813 }, { 0x7E9, 0x00000001 },
        { 0x7EA, 0x00000000 },
    };
    char fa[AP_FP_LEN], fb[AP_FP_LEN], fd[AP_FP_LEN], f1[AP_FP_LEN];

    ap_veh_fingerprint(a, 3, fa);
    ap_veh_fingerprint(a, 3, fb);
    TEST_ASSERT_EQUAL(8, strlen(fa));
    TEST_ASSERT_EQUAL_STRING(fa, fb);           /* deterministic */

    ap_veh_fingerprint(b, 3, fb);
    TEST_ASSERT_EQUAL_STRING(fa, fb);           /* order independent */

    ap_veh_fingerprint(dup, 4, fd);
    TEST_ASSERT_EQUAL_STRING(fa, fd);           /* duplicate id merged */

    /* lowercase hex only */
    for (const char *p = fa; *p != '\0'; p++)
    {
        TEST_ASSERT_TRUE((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'));
    }

    /* a different car (one bitmap bit) = a different print */
    ap_veh_ecu_t c[] =
    {
        { 0x7E8, 0xBE7FB812 }, { 0x7E9, 0x80000001 }, { 0x7EA, 0x00000000 },
    };

    ap_veh_fingerprint(c, 3, f1);
    TEST_ASSERT_FALSE(strcmp(fa, f1) == 0);

    /* fewer ECUs = a different print too */
    ap_veh_fingerprint(a, 2, f1);
    TEST_ASSERT_FALSE(strcmp(fa, f1) == 0);

    /* nothing = "" */
    ap_veh_fingerprint(a, 0, f1);
    TEST_ASSERT_EQUAL_STRING("", f1);
    ap_veh_fingerprint(NULL, 3, f1);
    TEST_ASSERT_EQUAL_STRING("", f1);

    /* FNV-1a reference: one pair id=0, bitmap=0 hashes 8 zero bytes */
    ap_veh_ecu_t z[] = { { 0, 0 } };

    ap_veh_fingerprint(z, 1, f1);
    TEST_ASSERT_EQUAL_STRING("9be17165", f1);
}

/* ---- protocol selection + prelude --------------------------------------------------- */

void test_veh_effective_protocol_and_prelude(void)
{
    /* a pinned setting wins over the store, fallback or not */
    TEST_ASSERT_EQUAL('6', ap_veh_effective_protocol("6", "9", false));
    TEST_ASSERT_EQUAL('7', ap_veh_effective_protocol("7", "", true));
    /* the pre-CAN protocols can be pinned too (2026-11-12): ISO 9141-2 on a
       unit whose store names a CAN car, J1850 PWM with no car at all */
    TEST_ASSERT_EQUAL('3', ap_veh_effective_protocol("3", "6", false));
    TEST_ASSERT_EQUAL('1', ap_veh_effective_protocol("1", "", true));

    /* "0": the current car's protocol, unless it went silent this boot */
    TEST_ASSERT_EQUAL('9', ap_veh_effective_protocol("0", "9", false));
    TEST_ASSERT_EQUAL('A', ap_veh_effective_protocol("0", "a", false));
    TEST_ASSERT_EQUAL('0', ap_veh_effective_protocol("0", "9", true));
    TEST_ASSERT_EQUAL('0', ap_veh_effective_protocol("0", "", false));
    TEST_ASSERT_EQUAL('0', ap_veh_effective_protocol("0", NULL, false));
    TEST_ASSERT_EQUAL('0', ap_veh_effective_protocol("", "", false));
    TEST_ASSERT_EQUAL('0', ap_veh_effective_protocol(NULL, NULL, false));
    TEST_ASSERT_EQUAL('0', ap_veh_effective_protocol("0", "D", false));
    TEST_ASSERT_EQUAL('0', ap_veh_effective_protocol("0", "0", false));

    /* the legacy map for 6..9 with headers ON (2026-10-24, issue #1014:
       the replies are read as the chip prints them with the id),
       protocol-only for the rest; the search (no current car, the setting
       on "0": a Leaf running its profile) has them on since 2026-10-26
       (discussion #1018), and K-line and J1850 since 2026-11-12 (their
       three header bytes name the ECU, autopid_resp_precan.c) */
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP6;ATSH7DF;ATCRA",
                             ap_veh_prelude_for('6'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP7;ATSH18DB33F1;ATCRA",
                             ap_veh_prelude_for('7'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP8;ATSH7DF;ATCRA",
                             ap_veh_prelude_for('8'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP9;ATSH18DB33F1;ATCRA",
                             ap_veh_prelude_for('9'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP0",
                             ap_veh_prelude_for('0'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP0",
                             ap_veh_prelude_for('\0'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP3;ATSH686AF1",
                             ap_veh_prelude_for('3'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTP2;ATSH686AF1",
                             ap_veh_prelude_for('2'));
    TEST_ASSERT_EQUAL_STRING("ATS1;ATH1;ATST96;ATTPA",
                             ap_veh_prelude_for('A'));

    TEST_ASSERT_TRUE(ap_veh_proto_is_29bit('7'));
    TEST_ASSERT_TRUE(ap_veh_proto_is_29bit('9'));
    TEST_ASSERT_TRUE(ap_veh_proto_is_29bit('A'));
    TEST_ASSERT_FALSE(ap_veh_proto_is_29bit('6'));
    TEST_ASSERT_FALSE(ap_veh_proto_is_29bit('8'));
    TEST_ASSERT_FALSE(ap_veh_proto_is_29bit('0'));

    TEST_ASSERT_TRUE(ap_veh_proto_valid('1'));
    TEST_ASSERT_TRUE(ap_veh_proto_valid('9'));
    TEST_ASSERT_TRUE(ap_veh_proto_valid('C'));
    TEST_ASSERT_FALSE(ap_veh_proto_valid('0'));
    TEST_ASSERT_FALSE(ap_veh_proto_valid('D'));
    TEST_ASSERT_FALSE(ap_veh_proto_valid('a'));   /* callers upcase first */
}

/* ---- the first-pass vehicle.json (imported once into the store) ------------------ */

void test_veh_legacy_doc_import(void)
{
    ap_vehicle_doc_t back;

    /* a first-pass file as the device wrote it */
    TEST_ASSERT_TRUE(ap_veh_doc_from_json(
        "{\"version\":1,\"vin\":\"" SIM_VIN "\",\"protocol\":\"6\","
        "\"fingerprint\":\"deadbeef\",\"detected_ts\":1759300000,"
        "\"seen_vin\":\"WVWZZZ1KZ7W000001\",\"seen_fingerprint\":\"0badf00d\","
        "\"changed\":true}",
        &back));
    TEST_ASSERT_EQUAL_STRING(SIM_VIN, back.vin);
    TEST_ASSERT_EQUAL_STRING("6", back.protocol);
    TEST_ASSERT_EQUAL_STRING("deadbeef", back.fingerprint);
    TEST_ASSERT_EQUAL_INT64(1759300000, back.detected_ts);
    TEST_ASSERT_TRUE(back.changed);
    TEST_ASSERT_FALSE(ap_veh_doc_empty(&back));

    /* an empty first-pass document imports nothing */
    TEST_ASSERT_TRUE(ap_veh_doc_from_json(
        "{\"version\":1,\"vin\":\"\",\"protocol\":\"\",\"fingerprint\":\"\","
        "\"detected_ts\":0,\"seen_vin\":\"\",\"seen_fingerprint\":\"\","
        "\"changed\":false}",
        &back));
    TEST_ASSERT_TRUE(ap_veh_doc_empty(&back));
    TEST_ASSERT_TRUE(ap_veh_doc_empty(NULL));

    /* garbage / array / no version / version 2 / empty / NULL rejected */
    TEST_ASSERT_FALSE(ap_veh_doc_from_json("garbage", &back));
    TEST_ASSERT_TRUE(ap_veh_doc_empty(&back));
    TEST_ASSERT_FALSE(ap_veh_doc_from_json("[1,2]", &back));
    TEST_ASSERT_FALSE(ap_veh_doc_from_json("{\"vin\":\"" SIM_VIN "\"}",
                                           &back));
    TEST_ASSERT_FALSE(ap_veh_doc_from_json("{\"version\":2}", &back));
    TEST_ASSERT_FALSE(ap_veh_doc_from_json("", &back));
    TEST_ASSERT_FALSE(ap_veh_doc_from_json(NULL, &back));

    /* missing keys = "", a hand-edited bad VIN / protocol is dropped */
    TEST_ASSERT_TRUE(ap_veh_doc_from_json(
        "{\"version\":1,\"vin\":\"not a vin\",\"protocol\":\"X\"}", &back));
    TEST_ASSERT_EQUAL_STRING("", back.vin);
    TEST_ASSERT_EQUAL_STRING("", back.protocol);
    TEST_ASSERT_EQUAL_STRING("", back.fingerprint);
    TEST_ASSERT_EQUAL_INT64(0, back.detected_ts);
    TEST_ASSERT_FALSE(back.changed);

    /* a lowercase stored protocol survives (the prelude upcases) */
    TEST_ASSERT_TRUE(ap_veh_doc_from_json("{\"version\":1,\"protocol\":\"a\"}",
                                          &back));
    TEST_ASSERT_EQUAL_STRING("a", back.protocol);
}

/* ---- the EEPROM guard on a profile init chain (protocol policy) ------------------- */

void test_veh_init_chain_atsp_stays_ram_only(void)
{
    /* a mixed-protocol profile (VW MEB: standard PIDs on 11-bit, UDS on
       29-bit) names ATSP7 inside its per-PID init: the guard rewrites it
       to ATTP7 (RAM only) wherever it sits in the chain. The chip's base
       protocol is learned ONCE through obd_chip_protocol_save(), never
       through an init string. */
    char chain[AP_INIT_LEN];

    snprintf(chain, sizeof(chain), "ATSP7;ATSH17FC007B;ATCRA17FE007B;ATFCSM1");
    ap_init_sanitize(chain);
    TEST_ASSERT_EQUAL_STRING("ATTP7;ATSH17FC007B;ATCRA17FE007B;ATFCSM1",
                             chain);

    snprintf(chain, sizeof(chain), "ATSH7DF;ATCRA;atsp 7;ATM1");
    ap_init_sanitize(chain);
    TEST_ASSERT_EQUAL_STRING("ATSH7DF;ATCRA;ATTP 7;ATM0", chain);

    /* the std prelude's own ATTP6 and headers pass untouched */
    snprintf(chain, sizeof(chain), "%s", ap_veh_prelude_for('6'));
    ap_init_sanitize(chain);
    TEST_ASSERT_EQUAL_STRING(ap_veh_prelude_for('6'), chain);
}

void test_veh_chip_learns_only_a_standard_answer(void)
{
    /* the one deliberate write of the chip's protocol store follows a
       protocol a STANDARD request answered on, every valid one */
    TEST_ASSERT_TRUE(ap_veh_chip_learns("6", AP_VEH_BY_OBD));
    TEST_ASSERT_TRUE(ap_veh_chip_learns("7", AP_VEH_BY_OBD));
    TEST_ASSERT_TRUE(ap_veh_chip_learns("3", AP_VEH_BY_OBD));
    TEST_ASSERT_TRUE(ap_veh_chip_learns("a", AP_VEH_BY_OBD));

    /* a car confirmed by its profile's request (nothing standard answered):
       the protocol is the first ATSP the wizard found in the profile's init
       strings. Bench 2026-11-10: the MEB rows, the probe named 7, the row
       that answered was pinned on 6, and ATSP7 was written to a chip that
       held 6. The profile's protocol never reaches the store. */
    TEST_ASSERT_FALSE(ap_veh_chip_learns("7", AP_VEH_BY_PROFILE));
    TEST_ASSERT_FALSE(ap_veh_chip_learns("6", AP_VEH_BY_PROFILE));

    /* nothing to learn: no protocol (a J1939-only truck, a car that
       answered nothing), the search, junk */
    TEST_ASSERT_FALSE(ap_veh_chip_learns("", AP_VEH_BY_OBD));
    TEST_ASSERT_FALSE(ap_veh_chip_learns(NULL, AP_VEH_BY_OBD));
    TEST_ASSERT_FALSE(ap_veh_chip_learns("0", AP_VEH_BY_OBD));
    TEST_ASSERT_FALSE(ap_veh_chip_learns("67", AP_VEH_BY_OBD));
    TEST_ASSERT_FALSE(ap_veh_chip_learns("?", AP_VEH_BY_OBD));
}

void test_veh_dpn_is_the_search_only_without_a_row_pin(void)
{
    /* search mode and nothing of the tables pinned a protocol: the chip's
       current protocol is what its search found */
    TEST_ASSERT_TRUE(ap_veh_dpn_is_search('0', '\0'));
    /* ... and a row that asks for the search itself (ATSP0) pins nothing */
    TEST_ASSERT_TRUE(ap_veh_dpn_is_search('0', '0'));

    /* a row of the tables pinned one since the prelude (a profile's ATSP7
       beside a car whose standard requests live on 6): ATDPN would name
       the row's pin. Bench 2026-11-10: three identities asked on 7, none
       answered, the car was not identified that boot. */
    TEST_ASSERT_FALSE(ap_veh_dpn_is_search('0', '7'));
    TEST_ASSERT_FALSE(ap_veh_dpn_is_search('0', '6'));
    TEST_ASSERT_FALSE(ap_veh_dpn_is_search('0', 'A'));

    /* a protocol in effect (the setting's or the stored car's): there is no
       search to read, whatever the tables did */
    TEST_ASSERT_FALSE(ap_veh_dpn_is_search('6', '\0'));
    TEST_ASSERT_FALSE(ap_veh_dpn_is_search('7', '7'));
    TEST_ASSERT_FALSE(ap_veh_dpn_is_search('3', '\0'));
}

/* ---- the car over a restart (GitHub issue #1126) --------------------------- */

void test_veh_power_kept_only_for_the_chips_own_restarts(void)
{
    /* esp_reset_reason_t, the IDF 5+ numbering: UNKNOWN 0, POWERON 1, EXT 2,
       SW 3, PANIC 4, INT_WDT 5, TASK_WDT 6, WDT 7, DEEPSLEEP 8, BROWNOUT 9,
       SDIO 10, USB 11, JTAG 12, EFUSE 13, PWR_GLITCH 14, CPU_LOCKUP 15 */

    /* the unit's sleep ends in esp_restart (SW), and so does every planned
       restart and an update: the car that was identified is still there */
    TEST_ASSERT_TRUE(ap_veh_power_kept(3));
    /* a crash and the watchdogs restart the chip, not the supply */
    TEST_ASSERT_TRUE(ap_veh_power_kept(4));
    TEST_ASSERT_TRUE(ap_veh_power_kept(5));
    TEST_ASSERT_TRUE(ap_veh_power_kept(6));
    TEST_ASSERT_TRUE(ap_veh_power_kept(7));
    TEST_ASSERT_TRUE(ap_veh_power_kept(8));
    TEST_ASSERT_TRUE(ap_veh_power_kept(15));

    /* a power-on: the unit may sit in another car now */
    TEST_ASSERT_FALSE(ap_veh_power_kept(1));
    /* what may hide a power loss (a supply that dipped while the unit was
       pushed into the plug reads as a brownout or a glitch) */
    TEST_ASSERT_FALSE(ap_veh_power_kept(9));
    TEST_ASSERT_FALSE(ap_veh_power_kept(14));
    /* what somebody did at the unit: the reset pin, USB, JTAG */
    TEST_ASSERT_FALSE(ap_veh_power_kept(2));
    TEST_ASSERT_FALSE(ap_veh_power_kept(11));
    TEST_ASSERT_FALSE(ap_veh_power_kept(12));
    /* unknown, the rest of the enum, and numbers no table knows yet: the
       car is looked for */
    TEST_ASSERT_FALSE(ap_veh_power_kept(0));
    TEST_ASSERT_FALSE(ap_veh_power_kept(10));
    TEST_ASSERT_FALSE(ap_veh_power_kept(13));
    TEST_ASSERT_FALSE(ap_veh_power_kept(16));
    TEST_ASSERT_FALSE(ap_veh_power_kept(0xFFFFFFFFu));
}

void test_veh_mark_names_the_identified_car_only(void)
{
    ap_veh_mark_t m;

    /* RTC memory after a power-on: whatever was there */
    memset(&m, 0xA5, sizeof(m));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));
    memset(&m, 0x00, sizeof(m));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, ""));
    memset(&m, 0xFF, sizeof(m));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));

    /* identified: that car, and no other */
    ap_veh_mark_set(&m, SIM_VIN);
    TEST_ASSERT_TRUE(ap_veh_mark_names(&m, SIM_VIN));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, "1WCAN0FW0P0000002"));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, "fp:0a1b2c3d"));
    /* no current car */
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, NULL));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, ""));
    TEST_ASSERT_FALSE(ap_veh_mark_names(NULL, SIM_VIN));

    /* a car without a VIN is known by its fingerprint key */
    ap_veh_mark_set(&m, "fp:0a1b2c3d");
    TEST_ASSERT_TRUE(ap_veh_mark_names(&m, "fp:0a1b2c3d"));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));

    /* the same key written twice is the same note, byte for byte (the
       padding too: the note is compared nowhere, but it is cleared whole) */
    ap_veh_mark_t again;

    memset(&again, 0x5A, sizeof(again));
    ap_veh_mark_set(&again, "fp:0a1b2c3d");
    TEST_ASSERT_EQUAL_MEMORY(&m, &again, sizeof(m));
}

void test_veh_j1939_vin_owed_only_to_a_j1939_car_without_one(void)
{
    ap_veh_entry_t e;

    /* a truck the detection stored with the listener off: keyed by its
       controllers, no VIN. The listener can still hear it. */
    memset(&e, 0, sizeof(e));
    snprintf(e.key, sizeof(e.key), "fp:b84d5512");
    e.dialect = AP_DIALECT_J1939;
    e.j1939 = true;
    TEST_ASSERT_TRUE(ap_veh_j1939_vin_owed(&e));

    /* its VIN arrived: nothing is owed any more */
    snprintf(e.vin, sizeof(e.vin), "1WCANJ1939TRUCK01");
    TEST_ASSERT_FALSE(ap_veh_j1939_vin_owed(&e));

    /* an EU truck: the network is J1939, the identity is the chip's (its
       responders are the fingerprint). The listener's sources would be
       another car to the store. */
    memset(&e, 0, sizeof(e));
    e.dialect = AP_DIALECT_UDS;
    e.j1939 = true;
    TEST_ASSERT_FALSE(ap_veh_j1939_vin_owed(&e));

    /* a car without a VIN (the chip did not get one): not the listener's */
    memset(&e, 0, sizeof(e));
    e.dialect = AP_DIALECT_OBD2;
    TEST_ASSERT_FALSE(ap_veh_j1939_vin_owed(&e));

    /* no current car */
    TEST_ASSERT_FALSE(ap_veh_j1939_vin_owed(NULL));
}

void test_veh_mark_checks_itself(void)
{
    ap_veh_mark_t m;

    /* every single flipped bit of a note is seen: the key's, the magic's,
       the check's (the bytes of padding are not part of the note) */
    for (size_t byte = 0; byte < sizeof(m); byte++)
    {
        bool in_note = byte < offsetof(ap_veh_mark_t, key) + sizeof(m.key) ||
                       byte >= offsetof(ap_veh_mark_t, check);

        for (int bit = 0; bit < 8; bit++)
        {
            ap_veh_mark_set(&m, SIM_VIN);
            ((uint8_t *)&m)[byte] ^= (uint8_t)(1u << bit);
            TEST_ASSERT_EQUAL_MESSAGE(!in_note,
                                      ap_veh_mark_names(&m, SIM_VIN),
                                      "a flipped bit");
        }
    }

    /* another layout's magic over a right check: not this note */
    ap_veh_mark_set(&m, SIM_VIN);
    m.magic = AP_VEH_MARK_MAGIC + 1;
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));
}

void test_veh_mark_cleared_and_refused(void)
{
    ap_veh_mark_t m;
    ap_veh_mark_t zero;

    memset(&zero, 0, sizeof(zero));

    /* a start that may have lost the supply clears it: all zero, no note */
    ap_veh_mark_set(&m, SIM_VIN);
    ap_veh_mark_set(&m, NULL);
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));
    TEST_ASSERT_EQUAL_MEMORY(&zero, &m, sizeof(m));

    ap_veh_mark_set(&m, SIM_VIN);
    ap_veh_mark_set(&m, "");
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, ""));

    /* a key that does not fit (17 characters is the longest the store
       makes) leaves no note, and above all not the note of its first part */
    ap_veh_mark_set(&m, SIM_VIN);
    ap_veh_mark_set(&m, SIM_VIN "X");
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN));
    TEST_ASSERT_FALSE(ap_veh_mark_names(&m, SIM_VIN "X"));
    TEST_ASSERT_EQUAL_MEMORY(&zero, &m, sizeof(m));

    ap_veh_mark_set(NULL, SIM_VIN); /* nothing to write to */
}

/* ---- runner ------------------------------------------------------------------------ */

void run_vehicle_tests(void)
{
    RUN_TEST(test_veh_dpn_shapes);
    RUN_TEST(test_veh_vin_valid);
    RUN_TEST(test_veh_vin_0902_single_line);
    RUN_TEST(test_veh_vin_0902_isotp_shapes);
    RUN_TEST(test_veh_vin_0902_rejects);
    RUN_TEST(test_veh_vin_22f190);
    RUN_TEST(test_veh_ecus_from_0100);
    RUN_TEST(test_veh_fingerprint_deterministic_and_order_free);
    RUN_TEST(test_veh_effective_protocol_and_prelude);
    RUN_TEST(test_veh_legacy_doc_import);
    RUN_TEST(test_veh_init_chain_atsp_stays_ram_only);
    RUN_TEST(test_veh_chip_learns_only_a_standard_answer);
    RUN_TEST(test_veh_dpn_is_the_search_only_without_a_row_pin);
    RUN_TEST(test_veh_power_kept_only_for_the_chips_own_restarts);
    RUN_TEST(test_veh_mark_names_the_identified_car_only);
    RUN_TEST(test_veh_j1939_vin_owed_only_to_a_j1939_car_without_one);
    RUN_TEST(test_veh_mark_checks_itself);
    RUN_TEST(test_veh_mark_cleared_and_refused);
}

