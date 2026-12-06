/**
 * @file test_pairguard.c
 * @brief The pairing guard's pure half (2026-12-04, item A7 of the EU
 *        cybersecurity list): the passkey rule and the wait that grows
 *        with failed pairings and outlives a restart. And the pairing
 *        window (2026-12-05): how long an opening lasts, which start opens
 *        it, that it closes by its time, by a close and by a pairing.
 */
#include <string.h>

#include "unity.h"

#include "ble_manager_private.h"

#define PASSKEY 421337u

/* Bluetooth is not switched on with the factory passkey */
static void test_passkey_rule(void)
{
    const char *why = blm_ident_passkey_check(true, BLM_FACTORY_PASSKEY);

    TEST_ASSERT_NOT_NULL(why);
    /* the reason names the number and the way out */
    TEST_ASSERT_NOT_NULL(strstr(why, "123456"));
    TEST_ASSERT_NOT_NULL(strstr(why, "choose another"));

    /* off, the factory passkey is what a new device holds */
    TEST_ASSERT_NULL(blm_ident_passkey_check(false, BLM_FACTORY_PASSKEY));
    TEST_ASSERT_NULL(blm_ident_passkey_check(true, PASSKEY));
    TEST_ASSERT_NULL(blm_ident_passkey_check(true, 0));       /* 000000 */
    TEST_ASSERT_NULL(blm_ident_passkey_check(true, 123457));
    TEST_ASSERT_NULL(blm_ident_passkey_check(false, PASSKEY));
}

/* two failures cost nothing, the third a minute, then four times as long
   each, up to a day */
static void test_wait_grows_fourfold_to_a_day(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_wait_of(0));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_wait_of(1));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_wait_of(2));
    TEST_ASSERT_EQUAL_UINT32(60, blm_pg_wait_of(3));
    TEST_ASSERT_EQUAL_UINT32(240, blm_pg_wait_of(4));
    TEST_ASSERT_EQUAL_UINT32(960, blm_pg_wait_of(5));
    TEST_ASSERT_EQUAL_UINT32(3840, blm_pg_wait_of(6));
    TEST_ASSERT_EQUAL_UINT32(15360, blm_pg_wait_of(7));
    TEST_ASSERT_EQUAL_UINT32(61440, blm_pg_wait_of(8));
    TEST_ASSERT_EQUAL_UINT32(86400, blm_pg_wait_of(9));
    TEST_ASSERT_EQUAL_UINT32(86400, blm_pg_wait_of(20));
    TEST_ASSERT_EQUAL_UINT32(86400, blm_pg_wait_of(BLM_PG_FAILS_MAX));
    TEST_ASSERT_EQUAL_UINT32(86400, blm_pg_wait_of(0xFFFF)); /* no overflow */
}

/* what the guard is for: the 20 failures that find a 6-digit passkey bit by
   bit take more than eleven days, the 10 of the average case almost two */
static void test_wait_total_for_a_bitwise_search(void)
{
    uint32_t total = 0;

    for (uint16_t n = 1; n < 10; n++)
    {
        total += blm_pg_wait_of(n);     /* the waits before the 10th */
    }

    TEST_ASSERT_EQUAL_UINT32(60 + 240 + 960 + 3840 + 15360 + 61440 + 86400, total);
    TEST_ASSERT_TRUE(total > 46 * 3600u);

    for (uint16_t n = 10; n < 20; n++)
    {
        total += blm_pg_wait_of(n);     /* ... and before the 20th */
    }

    TEST_ASSERT_TRUE(total > 11 * 86400u);
}

static void test_fail_counts_and_a_success_ends_the_row(void)
{
    blm_pg_record_t rec;
    blm_pg_t pg;

    memset(&rec, 0xA5, sizeof(rec));    /* RTC memory after a power-on */
    blm_pg_init(&pg, &rec, PASSKEY, 10);
    TEST_ASSERT_TRUE(blm_pg_record_valid(&rec));
    TEST_ASSERT_EQUAL_UINT(0, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 10));

    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_fail(&pg, 20));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_fail(&pg, 21));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 21));
    TEST_ASSERT_EQUAL_UINT32(60, blm_pg_fail(&pg, 30));
    TEST_ASSERT_EQUAL_UINT(3, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(60, blm_pg_left(&pg, 30));
    TEST_ASSERT_EQUAL_UINT32(1, blm_pg_left(&pg, 89));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 90));
    /* the wait is over, the row is not */
    TEST_ASSERT_EQUAL_UINT(3, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(240, blm_pg_fail(&pg, 100));
    TEST_ASSERT_EQUAL_UINT32(240, blm_pg_left(&pg, 100));

    /* the owner pairs (after the wait), or lifts the wait on the page */
    blm_pg_ok(&pg);
    TEST_ASSERT_EQUAL_UINT(0, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 101));
    TEST_ASSERT_TRUE(blm_pg_record_valid(&rec));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_fail(&pg, 102)); /* a new row */
}

/* a restart hands out no fresh row, and never shortens a wait */
static void test_the_count_outlives_a_restart(void)
{
    blm_pg_record_t rec = { 0 };
    blm_pg_t pg;

    blm_pg_init(&pg, &rec, PASSKEY, 0);

    for (int i = 0; i < 5; i++)
    {
        (void)blm_pg_fail(&pg, 1000 + (uint32_t)i);
    }

    TEST_ASSERT_EQUAL_UINT32(960, blm_pg_left(&pg, 1004));

    /* the unit restarts 10 s into that wait: uptime starts over */
    blm_pg_t next;

    blm_pg_init(&next, &rec, PASSKEY, 3);
    TEST_ASSERT_EQUAL_UINT(5, blm_pg_fails(&next));
    TEST_ASSERT_EQUAL_UINT32(960, blm_pg_left(&next, 3));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&next, 963));
    /* the sixth failure, in the new boot, goes on where the row was */
    TEST_ASSERT_EQUAL_UINT32(3840, blm_pg_fail(&next, 970));

    /* two failures are kept too, and still cost nothing */
    blm_pg_record_t two = { 0 };

    blm_pg_init(&pg, &two, PASSKEY, 0);
    (void)blm_pg_fail(&pg, 1);
    (void)blm_pg_fail(&pg, 2);
    blm_pg_init(&next, &two, PASSKEY, 0);
    TEST_ASSERT_EQUAL_UINT(2, blm_pg_fails(&next));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&next, 0));
    TEST_ASSERT_EQUAL_UINT32(60, blm_pg_fail(&next, 5));
}

/* a record that is not the guard's, or was counted against another
   passkey, starts empty */
static void test_a_record_that_is_not_valid_or_of_another_passkey(void)
{
    blm_pg_record_t rec = { 0 };
    blm_pg_t pg;

    TEST_ASSERT_FALSE(blm_pg_record_valid(&rec));
    TEST_ASSERT_FALSE(blm_pg_record_valid(NULL));
    blm_pg_init(&pg, &rec, PASSKEY, 0);

    for (int i = 0; i < 6; i++)
    {
        (void)blm_pg_fail(&pg, 10);
    }

    TEST_ASSERT_TRUE(blm_pg_record_valid(&rec));

    /* one bit of the count flipped: the check does not fit */
    blm_pg_record_t bad = rec;

    bad.fails ^= 1;
    TEST_ASSERT_FALSE(blm_pg_record_valid(&bad));
    blm_pg_init(&pg, &bad, PASSKEY, 0);
    TEST_ASSERT_EQUAL_UINT(0, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 0));

    /* a count above the ceiling is not one the guard wrote */
    bad = rec;
    bad.fails = BLM_PG_FAILS_MAX + 1;
    TEST_ASSERT_FALSE(blm_pg_record_valid(&bad));

    /* the owner chose a new passkey: what was learned about the old one is
       worth nothing, the row is over */
    blm_pg_record_t kept = rec;

    blm_pg_init(&pg, &kept, PASSKEY + 1, 0);
    TEST_ASSERT_EQUAL_UINT(0, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 0));
    TEST_ASSERT_NOT_EQUAL(blm_pg_key_tag(PASSKEY), blm_pg_key_tag(PASSKEY + 1));
    /* the tag is not the passkey */
    TEST_ASSERT_NOT_EQUAL((uint16_t)PASSKEY, blm_pg_key_tag(PASSKEY));
}

/* the count stops at its ceiling, and a week without a failure in one boot
   ends the row */
static void test_ceiling_and_forgetting(void)
{
    blm_pg_record_t rec = { 0 };
    blm_pg_t pg;

    blm_pg_init(&pg, &rec, PASSKEY, 0);

    for (unsigned i = 0; i < BLM_PG_FAILS_MAX + 50; i++)
    {
        (void)blm_pg_fail(&pg, 5);
    }

    TEST_ASSERT_EQUAL_UINT(BLM_PG_FAILS_MAX, blm_pg_fails(&pg));
    TEST_ASSERT_TRUE(blm_pg_record_valid(&rec));
    TEST_ASSERT_EQUAL_UINT32(BLM_PG_CAP_S, blm_pg_left(&pg, 5));

    /* the day's wait is over: the row stays, the next failure costs a day */
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 5 + BLM_PG_CAP_S));
    TEST_ASSERT_EQUAL_UINT(BLM_PG_FAILS_MAX, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 5 + BLM_PG_FORGET_S - 1));
    TEST_ASSERT_EQUAL_UINT(BLM_PG_FAILS_MAX, blm_pg_fails(&pg));

    /* a week of quiet */
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_left(&pg, 5 + BLM_PG_FORGET_S));
    TEST_ASSERT_EQUAL_UINT(0, blm_pg_fails(&pg));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pg_fail(&pg, 6 + BLM_PG_FORGET_S));
}

/* a new passkey ends the stored pairings; a unit that holds no tag yet (the
   first start with the rule) keeps what it has */
static void test_a_new_passkey_ends_the_stored_pairings(void)
{
    uint32_t tag = blm_bond_key_tag(PASSKEY);

    /* the same passkey as at the pairing: kept */
    TEST_ASSERT_FALSE(blm_bonds_stale(true, tag, PASSKEY));
    /* another one, the neighbour and the factory one included: forgotten */
    TEST_ASSERT_TRUE(blm_bonds_stale(true, tag, PASSKEY + 1));
    TEST_ASSERT_TRUE(blm_bonds_stale(true, tag, BLM_FACTORY_PASSKEY));
    /* paired under the factory passkey, the owner chose a passkey since */
    TEST_ASSERT_TRUE(blm_bonds_stale(true, blm_bond_key_tag(BLM_FACTORY_PASSKEY),
                                     PASSKEY));
    /* no tag: nothing is forgotten on a guess, whatever the word reads */
    TEST_ASSERT_FALSE(blm_bonds_stale(false, 0, PASSKEY));
    TEST_ASSERT_FALSE(blm_bonds_stale(false, tag ^ 1u, PASSKEY));

    /* every passkey has a tag of its own: no two of the first 20000 and of
       the last 20000 six-digit numbers share one with their neighbour, and
       the tag 0 (an erased word) belongs to no six-digit passkey */
    for (uint32_t key = 0; key < 1000000u; key++)
    {
        if (key == 20000u)
        {
            key = 980000u;
        }

        TEST_ASSERT_NOT_EQUAL(blm_bond_key_tag(key), blm_bond_key_tag(key + 1));
        TEST_ASSERT_NOT_EQUAL(0u, blm_bond_key_tag(key));
    }
}

/* ---- the pairing window (2026-12-05) ---------------------------------------- */

/* how long an opening lasts: the setting's minutes, no end for 0 and for a
   device that keeps no pairings */
static void test_window_length(void)
{
    TEST_ASSERT_EQUAL_UINT32(300, blm_pw_window_s(BLM_PW_MIN_DEFAULT, true));
    TEST_ASSERT_EQUAL_UINT32(60, blm_pw_window_s(1, true));
    TEST_ASSERT_EQUAL_UINT32(3600, blm_pw_window_s(60, true));
    TEST_ASSERT_EQUAL_UINT32(3600, blm_pw_window_s(61, true));     /* the ceiling */
    TEST_ASSERT_EQUAL_UINT32(3600, blm_pw_window_s(0xFFFFu, true));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_window_s(0, true));
    /* bonding off: every connection pairs anew, a window would end Bluetooth */
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_window_s(5, false));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_window_s(0, false));
}

/* which start opens pairing by itself */
static void test_which_start_opens_the_window(void)
{
    /* with a window: the start behind "switched on" and the one with a new
       passkey, no other */
    TEST_ASSERT_TRUE(blm_pw_opens_at_start(true, 300, true, false));
    TEST_ASSERT_TRUE(blm_pw_opens_at_start(true, 300, false, true));
    TEST_ASSERT_TRUE(blm_pw_opens_at_start(true, 300, true, true));
    TEST_ASSERT_FALSE(blm_pw_opens_at_start(true, 300, false, false));
    /* without a window: every start, as before the window */
    TEST_ASSERT_TRUE(blm_pw_opens_at_start(true, 0, false, false));
    /* pairing_at_boot off: never by itself */
    TEST_ASSERT_FALSE(blm_pw_opens_at_start(false, 300, true, true));
    TEST_ASSERT_FALSE(blm_pw_opens_at_start(false, 0, true, true));
    TEST_ASSERT_FALSE(blm_pw_opens_at_start(false, 0, false, false));
}

/* closed until it is opened, open for its time, closed after it */
static void test_window_opens_for_its_time(void)
{
    blm_pw_t pw;

    blm_pw_init(&pw, 300);
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 0));
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 1000));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_left(&pw, 1000));

    TEST_ASSERT_EQUAL_UINT32(300, blm_pw_open(&pw, 1000));
    TEST_ASSERT_TRUE(blm_pw_is_open(&pw, 1000));
    TEST_ASSERT_EQUAL_UINT32(300, blm_pw_left(&pw, 1000));
    TEST_ASSERT_EQUAL_UINT32(1, blm_pw_left(&pw, 1299));
    TEST_ASSERT_TRUE(blm_pw_is_open(&pw, 1299));
    /* the last second is over */
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 1300));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_left(&pw, 1300));
    /* ... and it stays closed, however the clock is read after that */
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 1100));
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 99999));
}

/* an opening that is on starts its time again; closing ends it at once */
static void test_window_reopen_and_close(void)
{
    blm_pw_t pw;

    blm_pw_init(&pw, 60);
    blm_pw_open(&pw, 10);
    TEST_ASSERT_EQUAL_UINT32(20, blm_pw_left(&pw, 50));
    TEST_ASSERT_EQUAL_UINT32(60, blm_pw_open(&pw, 50));
    TEST_ASSERT_EQUAL_UINT32(60, blm_pw_left(&pw, 50));
    TEST_ASSERT_TRUE(blm_pw_is_open(&pw, 109));
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 110));

    blm_pw_open(&pw, 200);
    blm_pw_close(&pw);
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 200));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_left(&pw, 200));
    /* closing what is closed is nothing */
    blm_pw_close(&pw);
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 201));
}

/* one phone an opening: a pairing that succeeds closes the window; a
   pairing while it is closed (none can happen) changes nothing */
static void test_a_pairing_uses_the_opening_up(void)
{
    blm_pw_t pw;

    blm_pw_init(&pw, 300);
    TEST_ASSERT_FALSE(blm_pw_on_paired(&pw));
    blm_pw_open(&pw, 5);
    TEST_ASSERT_TRUE(blm_pw_on_paired(&pw));
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 6));
    TEST_ASSERT_FALSE(blm_pw_on_paired(&pw));
    /* the next phone needs the next opening */
    blm_pw_open(&pw, 7);
    TEST_ASSERT_TRUE(blm_pw_is_open(&pw, 8));
}

/* without a window an opening has no end: no time closes it, no pairing
   uses it up, only a close does */
static void test_no_window_has_no_end(void)
{
    blm_pw_t pw;

    blm_pw_init(&pw, 0);
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 0));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_open(&pw, 3));
    TEST_ASSERT_TRUE(blm_pw_is_open(&pw, 3));
    TEST_ASSERT_TRUE(blm_pw_is_open(&pw, 0xFFFFFFF0u));
    TEST_ASSERT_EQUAL_UINT32(0, blm_pw_left(&pw, 4)); /* 0 = no end here */
    TEST_ASSERT_FALSE(blm_pw_on_paired(&pw));
    TEST_ASSERT_TRUE(blm_pw_is_open(&pw, 5));
    blm_pw_close(&pw);
    TEST_ASSERT_FALSE(blm_pw_is_open(&pw, 6));
}

void run_pairguard_tests(void)
{
    RUN_TEST(test_window_length);
    RUN_TEST(test_which_start_opens_the_window);
    RUN_TEST(test_window_opens_for_its_time);
    RUN_TEST(test_window_reopen_and_close);
    RUN_TEST(test_a_pairing_uses_the_opening_up);
    RUN_TEST(test_no_window_has_no_end);
    RUN_TEST(test_a_new_passkey_ends_the_stored_pairings);
    RUN_TEST(test_passkey_rule);
    RUN_TEST(test_wait_grows_fourfold_to_a_day);
    RUN_TEST(test_wait_total_for_a_bitwise_search);
    RUN_TEST(test_fail_counts_and_a_success_ends_the_row);
    RUN_TEST(test_the_count_outlives_a_restart);
    RUN_TEST(test_a_record_that_is_not_valid_or_of_another_passkey);
    RUN_TEST(test_ceiling_and_forgetting);
}
