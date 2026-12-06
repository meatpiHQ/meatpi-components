/**
 * @file test_session.c
 * @brief Host tests for the login sessions and the count of wrong
 *        passwords (http_server_manager_session.c, 2026-12-04).
 */
#include <string.h>

#include "unity.h"

#include "http_server_manager_private.h"

static void id_of(uint8_t id[HSM_SESSION_ID_LEN], uint8_t n)
{
    memset(id, n, HSM_SESSION_ID_LEN);
    id[0] = 0xA0;
}

static void addr_of(uint8_t addr[HSM_ADDR_LEN], uint8_t n)
{
    memset(addr, 0, HSM_ADDR_LEN);
    addr[10] = 0xFF;
    addr[11] = 0xFF;
    addr[12] = 192;
    addr[13] = 168;
    addr[14] = 80;
    addr[15] = n;
}

void test_session_id_form(void)
{
    static const uint8_t ID[HSM_SESSION_ID_LEN] =
        { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
          0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF };
    char hex[HSM_SESSION_HEX + 1];
    uint8_t back[HSM_SESSION_ID_LEN];

    hsm_session_id_format(ID, hex);
    TEST_ASSERT_EQUAL_STRING("00112233445566778899aabbccddeeff", hex);
    TEST_ASSERT_TRUE(hsm_session_id_parse(hex, back));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(ID, back, HSM_SESSION_ID_LEN);

    TEST_ASSERT_FALSE(hsm_session_id_parse(NULL, back));
    TEST_ASSERT_FALSE(hsm_session_id_parse("", back));
    TEST_ASSERT_FALSE(hsm_session_id_parse("00112233445566778899aabbccddeef", back));
    TEST_ASSERT_FALSE(hsm_session_id_parse("00112233445566778899aabbccddeeff0", back));
    TEST_ASSERT_FALSE(hsm_session_id_parse("00112233445566778899AABBCCDDEEFF", back));
    TEST_ASSERT_FALSE(hsm_session_id_parse("0011223344556677889 aabbccddeeff", back));
}

void test_session_found_dropped_and_idle(void)
{
    hsm_session_t t[HSM_SESSION_MAX];
    uint8_t a[HSM_SESSION_ID_LEN];
    uint8_t b[HSM_SESSION_ID_LEN];
    uint8_t none[HSM_SESSION_ID_LEN];
    uint8_t addr[HSM_ADDR_LEN];

    memset(t, 0, sizeof(t));
    id_of(a, 1);
    id_of(b, 2);
    id_of(none, 3);
    addr_of(addr, 2);

    /* an empty table knows no session, not even the id of all zeros */
    memset(none, 0, sizeof(none));
    TEST_ASSERT_EQUAL_INT(-1, hsm_session_find(t, none, 10));
    id_of(none, 3);

    int sa = hsm_session_put(t, a, addr, 100);
    int sb = hsm_session_put(t, b, addr, 110);

    TEST_ASSERT_NOT_EQUAL(sa, sb);
    TEST_ASSERT_EQUAL_INT(2, hsm_session_count(t, 120));
    TEST_ASSERT_EQUAL_INT(sa, hsm_session_find(t, a, 120));
    TEST_ASSERT_EQUAL_INT(sb, hsm_session_find(t, b, 120));
    TEST_ASSERT_EQUAL_INT(-1, hsm_session_find(t, none, 120));

    /* a request keeps a session alive: a, used every half hour, lives on;
       b, left alone for an hour, is gone */
    TEST_ASSERT_EQUAL_INT(sa, hsm_session_find(t, a, 120 + 1800));
    TEST_ASSERT_EQUAL_INT(sa, hsm_session_find(t, a, 120 + 3600));
    TEST_ASSERT_EQUAL_INT(-1, hsm_session_find(t, b, 120 + 3600));
    TEST_ASSERT_EQUAL_INT(1, hsm_session_count(t, 120 + 3600));

    /* one second before the hour is still inside */
    TEST_ASSERT_EQUAL_INT(sa, hsm_session_find(t, a, 120 + 3600 + 3599));
    TEST_ASSERT_EQUAL_INT(-1, hsm_session_find(t, a, 120 + 3600 + 3599 + 3600));

    /* logout */
    sa = hsm_session_put(t, a, addr, 20000);
    TEST_ASSERT_TRUE(hsm_session_drop(t, a));
    TEST_ASSERT_FALSE(hsm_session_drop(t, a));
    TEST_ASSERT_EQUAL_INT(-1, hsm_session_find(t, a, 20001));
}

void test_session_table_full_and_drop_all(void)
{
    hsm_session_t t[HSM_SESSION_MAX];
    uint8_t id[HSM_SESSION_ID_LEN];
    uint8_t addr[HSM_ADDR_LEN];

    memset(t, 0, sizeof(t));
    addr_of(addr, 2);

    for (int i = 0; i < HSM_SESSION_MAX; i++)
    {
        id_of(id, (uint8_t)(10 + i));
        (void)hsm_session_put(t, id, addr, 100 + (uint32_t)i);
    }

    TEST_ASSERT_EQUAL_INT(HSM_SESSION_MAX, hsm_session_count(t, 200));

    /* the third is used again, so the first is the one unused for longest:
       a ninth login takes its place */
    id_of(id, 12);
    TEST_ASSERT_TRUE(hsm_session_find(t, id, 300) >= 0);
    id_of(id, 99);

    int slot = hsm_session_put(t, id, addr, 310);

    TEST_ASSERT_EQUAL_INT(HSM_SESSION_MAX, hsm_session_count(t, 320));
    id_of(id, 10);
    TEST_ASSERT_EQUAL_INT(-1, hsm_session_find(t, id, 320));
    id_of(id, 11);
    TEST_ASSERT_TRUE(hsm_session_find(t, id, 320) >= 0);

    /* a new password: every login ends but the one that set it */
    TEST_ASSERT_EQUAL_INT(HSM_SESSION_MAX - 1, hsm_session_drop_all(t, slot));
    TEST_ASSERT_EQUAL_INT(1, hsm_session_count(t, 330));
    id_of(id, 99);
    TEST_ASSERT_EQUAL_INT(slot, hsm_session_find(t, id, 330));
    TEST_ASSERT_EQUAL_INT(1, hsm_session_drop_all(t, -1));
    TEST_ASSERT_EQUAL_INT(0, hsm_session_count(t, 340));
}

void test_throttle_three_free_then_a_growing_wait(void)
{
    static const uint32_t WAITS[] = { 0, 0, 1, 2, 4, 8, 16, 32, 64, 64, 64 };
    hsm_throttle_t t[HSM_THROTTLE_MAX];
    uint8_t addr[HSM_ADDR_LEN];
    uint32_t now = 1000;
    uint16_t fails = 0;

    memset(t, 0, sizeof(t));
    addr_of(addr, 2);
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, addr, now));

    for (size_t i = 0; i < sizeof(WAITS) / sizeof(WAITS[0]); i++)
    {
        /* each try is made the moment the wait before it is over */
        TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, addr, now));

        uint32_t wait = hsm_throttle_fail(t, addr, now, &fails);

        TEST_ASSERT_EQUAL_UINT32(WAITS[i], wait);
        TEST_ASSERT_EQUAL_UINT16(i + 1, fails);
        TEST_ASSERT_EQUAL_UINT32(wait, hsm_throttle_wait(t, addr, now));

        if (wait > 0)
        {
            /* one second before the end there is one second left */
            TEST_ASSERT_EQUAL_UINT32(1, hsm_throttle_wait(t, addr, now + wait - 1));
        }

        now += wait;
    }
}

void test_throttle_right_password_and_forgetting(void)
{
    hsm_throttle_t t[HSM_THROTTLE_MAX];
    uint8_t a[HSM_ADDR_LEN];
    uint8_t b[HSM_ADDR_LEN];
    uint16_t fails = 0;

    memset(t, 0, sizeof(t));
    addr_of(a, 2);
    addr_of(b, 3);

    for (int i = 0; i < 5; i++)
    {
        (void)hsm_throttle_fail(t, a, 100, &fails);
    }

    TEST_ASSERT_EQUAL_UINT16(5, fails);
    TEST_ASSERT_EQUAL_UINT32(4, hsm_throttle_wait(t, a, 100));
    /* another address is not held up by it */
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, b, 100));
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_fail(t, b, 100, &fails));
    TEST_ASSERT_EQUAL_UINT16(1, fails);

    /* the right password clears the count: the next mistake is the first */
    hsm_throttle_ok(t, a);
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, a, 100));
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_fail(t, a, 101, &fails));
    TEST_ASSERT_EQUAL_UINT16(1, fails);

    /* a count is forgotten 15 minutes after its last failure, not before */
    (void)hsm_throttle_fail(t, a, 200, &fails);
    (void)hsm_throttle_fail(t, a, 200, &fails);
    TEST_ASSERT_EQUAL_UINT16(3, fails);
    (void)hsm_throttle_fail(t, a, 200 + 899, &fails);
    TEST_ASSERT_EQUAL_UINT16(4, fails);
    (void)hsm_throttle_fail(t, a, 200 + 899 + 900, &fails);
    TEST_ASSERT_EQUAL_UINT16(1, fails);
}

void test_throttle_changing_the_address_buys_nothing(void)
{
    hsm_throttle_t t[HSM_THROTTLE_MAX];
    uint8_t addr[HSM_ADDR_LEN];
    uint16_t fails = 0;
    uint32_t now = 5000;

    memset(t, 0, sizeof(t));

    /* eight addresses use up their free tries (the third already costs a
       second), one second apart */
    for (int i = 0; i < HSM_THROTTLE_MAX; i++)
    {
        addr_of(addr, (uint8_t)(10 + i));

        for (int k = 0; k < HSM_THROTTLE_FREE; k++)
        {
            (void)hsm_throttle_fail(t, addr, now, &fails);
        }

        now += 1;
    }

    /* a ninth address finds every row in use: it stands in for the one
       that failed longest ago (address 10, its second long over)... */
    addr_of(addr, 99);
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, addr, now));

    /* ...and goes on with that row's count: its first failure is the
       fourth of the row and costs 2 s */
    TEST_ASSERT_EQUAL_UINT32(2, hsm_throttle_fail(t, addr, now, &fails));
    TEST_ASSERT_EQUAL_UINT16(HSM_THROTTLE_FREE + 1, fails);
    TEST_ASSERT_EQUAL_UINT32(2, hsm_throttle_wait(t, addr, now));

    /* a tenth address: the oldest row now is address 11's, free to judge;
       its failure is that row's fourth as well */
    addr_of(addr, 100);
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, addr, now));
    TEST_ASSERT_EQUAL_UINT32(2, hsm_throttle_fail(t, addr, now, &fails));

    /* address 10 lost its row: it is a new address again, and the row it
       would take over (address 12's) is free to judge */
    addr_of(addr, 10);
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, addr, now));

    /* with every row made to wait, an address the table does not know
       waits too: for the row that failed longest ago */
    for (int i = 0; i < HSM_THROTTLE_MAX; i++)
    {
        for (int k = 0; k < 4; k++)
        {
            (void)hsm_throttle_fail(t, t[i].addr, now, &fails);
        }
    }

    addr_of(addr, 200);
    TEST_ASSERT_TRUE(hsm_throttle_wait(t, addr, now) > 0);
    TEST_ASSERT_TRUE(hsm_throttle_wait(t, addr, now) <= HSM_THROTTLE_CAP_S);
    /* nobody is locked out: every wait ends within the cap */
    TEST_ASSERT_EQUAL_UINT32(0, hsm_throttle_wait(t, addr, now + HSM_THROTTLE_CAP_S));
}
