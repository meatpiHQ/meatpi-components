/**
 * @file test_token.c
 * @brief Host tests for the app tokens' pure rules (GitHub issue #1106,
 *        2026-11-29): what a token looks like, what a name may be, the
 *        table by name and by hash, a query value's decoding, and the scan
 *        that hands every secret a request presents to a judge.
 */
#include <string.h>

#include "unity.h"

#include "http_server_manager_private.h"

#define TOKEN_A "wct_00112233445566778899aabbccddeeff"

static hsm_token_t s_table[HSM_TOKEN_MAX];

static void hash_of(uint8_t fill, uint8_t out[HSM_TOKEN_HASH_LEN])
{
    memset(out, fill, HSM_TOKEN_HASH_LEN);
    out[0] = (uint8_t)(fill ^ 0x5A);
}

void test_token_format(void)
{
    static const uint8_t RND[HSM_TOKEN_HEX / 2] =
    {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
    };
    char out[HSM_TOKEN_LEN + 1];

    hsm_token_format(RND, out);
    TEST_ASSERT_EQUAL_STRING(TOKEN_A, out);
    TEST_ASSERT_EQUAL_UINT(36, strlen(out));
    TEST_ASSERT_TRUE(hsm_token_format_ok(out));

    /* a password is not hashed: only what looks like a token is */
    TEST_ASSERT_FALSE(hsm_token_format_ok("secret99"));
    TEST_ASSERT_FALSE(hsm_token_format_ok(NULL));
    TEST_ASSERT_FALSE(hsm_token_format_ok(""));
    TEST_ASSERT_FALSE(hsm_token_format_ok("wct_00112233445566778899aabbccddeef"));
    TEST_ASSERT_FALSE(hsm_token_format_ok(TOKEN_A "0"));
    TEST_ASSERT_FALSE(hsm_token_format_ok("wcx_00112233445566778899aabbccddeeff"));
    TEST_ASSERT_FALSE(hsm_token_format_ok("wct_00112233445566778899AABBCCDDEEFF"));
    TEST_ASSERT_FALSE(hsm_token_format_ok("wct_0011223344556677 899aabbccddeeff"));
}

void test_token_name_rule(void)
{
    char name31[HSM_TOKEN_NAME_MAX];
    char name32[HSM_TOKEN_NAME_MAX + 1];

    memset(name31, 'n', sizeof(name31) - 1);
    name31[sizeof(name31) - 1] = '\0';
    memset(name32, 'n', sizeof(name32) - 1);
    name32[sizeof(name32) - 1] = '\0';

    TEST_ASSERT_TRUE(hsm_token_name_ok("Home Assistant 1a2b3c4d"));
    TEST_ASSERT_TRUE(hsm_token_name_ok(name31));
    TEST_ASSERT_FALSE(hsm_token_name_ok(name32));
    TEST_ASSERT_FALSE(hsm_token_name_ok(""));
    TEST_ASSERT_FALSE(hsm_token_name_ok(NULL));
    /* what would break the JSON the list is written into, or a console line */
    TEST_ASSERT_FALSE(hsm_token_name_ok("a\"b"));
    TEST_ASSERT_FALSE(hsm_token_name_ok("a\\b"));
    TEST_ASSERT_FALSE(hsm_token_name_ok("a\nb"));
    TEST_ASSERT_FALSE(hsm_token_name_ok("caf\xC3\xA9"));
}

void test_token_table_by_name_and_hash(void)
{
    uint8_t h1[HSM_TOKEN_HASH_LEN];
    uint8_t h2[HSM_TOKEN_HASH_LEN];
    uint8_t h3[HSM_TOKEN_HASH_LEN];

    hash_of(1, h1);
    hash_of(2, h2);
    hash_of(3, h3);
    memset(s_table, 0, sizeof(s_table));

    /* an empty table accepts nothing, not even the hash of all zeros */
    uint8_t zeros[HSM_TOKEN_HASH_LEN] = { 0 };

    TEST_ASSERT_EQUAL_INT(-1, hsm_token_find_hash(s_table, zeros));
    TEST_ASSERT_EQUAL_INT(0, hsm_token_count(s_table));

    TEST_ASSERT_EQUAL_INT(0, hsm_token_put(s_table, "Home Assistant", h1, 100));
    TEST_ASSERT_EQUAL_INT(1, hsm_token_put(s_table, "Garage tablet", h2, 200));
    TEST_ASSERT_EQUAL_INT(2, hsm_token_count(s_table));
    TEST_ASSERT_EQUAL_INT(0, hsm_token_find_hash(s_table, h1));
    TEST_ASSERT_EQUAL_INT(1, hsm_token_find_hash(s_table, h2));
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_find_hash(s_table, h3));
    TEST_ASSERT_EQUAL_INT(1, hsm_token_find_name(s_table, "Garage tablet"));
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_find_name(s_table, "garage tablet"));

    /* the same name again: its slot, and the old token is gone */
    TEST_ASSERT_EQUAL_INT(0, hsm_token_put(s_table, "Home Assistant", h3, 300));
    TEST_ASSERT_EQUAL_INT(2, hsm_token_count(s_table));
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_find_hash(s_table, h1));
    TEST_ASSERT_EQUAL_INT(0, hsm_token_find_hash(s_table, h3));
    TEST_ASSERT_EQUAL_INT64(300, s_table[0].created);

    /* a revoked token is not accepted, its slot is free for the next name */
    TEST_ASSERT_TRUE(hsm_token_remove(s_table, "Home Assistant"));
    TEST_ASSERT_FALSE(hsm_token_remove(s_table, "Home Assistant"));
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_find_hash(s_table, h3));
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_find_hash(s_table, zeros));
    TEST_ASSERT_EQUAL_INT(0, hsm_token_put(s_table, "Phone", h1, 400));
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_put(s_table, "bad\"name", h1, 400));
}

void test_token_table_full(void)
{
    uint8_t h[HSM_TOKEN_HASH_LEN];
    char name[HSM_TOKEN_NAME_MAX];

    memset(s_table, 0, sizeof(s_table));
    for (int i = 0; i < HSM_TOKEN_MAX; i++)
    {
        hash_of((uint8_t)(10 + i), h);
        name[0] = 'a';
        name[1] = (char)('0' + i);
        name[2] = '\0';
        TEST_ASSERT_EQUAL_INT(i, hsm_token_put(s_table, name, h, i));
    }
    TEST_ASSERT_EQUAL_INT(HSM_TOKEN_MAX, hsm_token_count(s_table));

    /* a ninth name is refused, a name of the eight still gets a new token */
    hash_of(99, h);
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_put(s_table, "one too many", h, 9));
    TEST_ASSERT_EQUAL_INT(-1, hsm_token_find_hash(s_table, h));
    TEST_ASSERT_EQUAL_INT(3, hsm_token_put(s_table, "a3", h, 9));
    TEST_ASSERT_EQUAL_INT(3, hsm_token_find_hash(s_table, h));
}

void test_token_query_value_is_decoded(void)
{
    char a[] = "Home%20Assistant%201a2b3c4d";
    char b[] = "Home+Assistant";
    char c[] = "100%";
    char d[] = "a%zzb";

    hsm_token_unescape(a);
    hsm_token_unescape(b);
    hsm_token_unescape(c);
    hsm_token_unescape(d);
    TEST_ASSERT_EQUAL_STRING("Home Assistant 1a2b3c4d", a);
    TEST_ASSERT_EQUAL_STRING("Home Assistant", b);
    TEST_ASSERT_EQUAL_STRING("100%", c);
    TEST_ASSERT_EQUAL_STRING("a%zzb", d);
}

/* a judge that accepts the password as 1 and one token as 2, and counts
   what it was shown */
static int s_seen;

static int judge(const char *secret, void *ctx)
{
    (void)ctx;
    s_seen++;

    if (strcmp(secret, "secret99") == 0)
    {
        return 1;
    }

    return (strcmp(secret, TOKEN_A) == 0) ? 2 : 0;
}

void test_auth_scan_hands_over_every_secret(void)
{
    /* base64("ha:" TOKEN_A) */
    static const char BASIC_TOKEN[] =
        "Basic aGE6d2N0XzAwMTEyMjMzNDQ1NTY2Nzc4ODk5YWFiYmNjZGRlZWZm";

    s_seen = 0;
    TEST_ASSERT_EQUAL_INT(0, hsm_auth_scan(NULL, NULL, judge, NULL));
    TEST_ASSERT_EQUAL_INT(0, s_seen);

    TEST_ASSERT_EQUAL_INT(1, hsm_auth_scan("Bearer secret99", NULL, judge, NULL));
    TEST_ASSERT_EQUAL_INT(2, hsm_auth_scan("Bearer " TOKEN_A, NULL, judge, NULL));
    TEST_ASSERT_EQUAL_INT(2, hsm_auth_scan(BASIC_TOKEN, NULL, judge, NULL));
    TEST_ASSERT_EQUAL_INT(2, hsm_auth_scan(NULL, "wican_auth=" TOKEN_A, judge,
                                           NULL));
    TEST_ASSERT_EQUAL_INT(0, hsm_auth_scan("Bearer nope", NULL, judge, NULL));

    /* a refused header does not hide a good cookie, and the second of two
       cookies is looked at when the first is refused */
    s_seen = 0;
    TEST_ASSERT_EQUAL_INT(2, hsm_auth_scan("Bearer nope",
                                           "wican_auth=old; wican_auth=" TOKEN_A,
                                           judge, NULL));
    TEST_ASSERT_EQUAL_INT(3, s_seen);

    /* the first accepted secret ends the scan */
    s_seen = 0;
    TEST_ASSERT_EQUAL_INT(1, hsm_auth_scan("Bearer secret99",
                                           "wican_auth=" TOKEN_A, judge, NULL));
    TEST_ASSERT_EQUAL_INT(1, s_seen);
}
