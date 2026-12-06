/**
 * @file test_crypto.c
 * @brief Host tests for the two crypto calls of the component
 *        (http_server_manager_crypto.c, 2026-12-04) against published
 *        vectors: SHA-256 (FIPS 180-4, "abc") and PBKDF2-HMAC-SHA256 (the
 *        vectors of RFC 7914, section 11, and the widely used "password" /
 *        "salt" set).
 */
#include <string.h>

#include "unity.h"
#include "psa/crypto.h"

#include "http_server_manager_private.h"

static void from_hex(const char *hex, uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; i++)
    {
        unsigned v = 0;

        for (int k = 0; k < 2; k++)
        {
            char c = hex[2 * i + (size_t)k];

            v = (v << 4) | (unsigned)((c <= '9') ? c - '0' : c - 'a' + 10);
        }

        out[i] = (uint8_t)v;
    }
}

void test_crypto_sha256_vector(void)
{
    uint8_t want[HSM_SHA256_LEN];
    uint8_t got[HSM_SHA256_LEN];

    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_crypto_init());
    from_hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
             want, sizeof(want));
    TEST_ASSERT_TRUE(hsm_sha256("abc", 3, got));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, got, sizeof(want));
}

void test_crypto_pbkdf2_vectors(void)
{
    uint8_t want[HSM_SHA256_LEN];
    uint8_t got[HSM_SHA256_LEN];

    TEST_ASSERT_EQUAL_INT(PSA_SUCCESS, psa_crypto_init());

    /* "password" / "salt", 1, 2 and 4096 rounds */
    from_hex("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b",
             want, sizeof(want));
    TEST_ASSERT_TRUE(hsm_pbkdf2_sha256("password", (const uint8_t *)"salt", 4,
                                       1, got));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, got, sizeof(want));

    from_hex("ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43",
             want, sizeof(want));
    TEST_ASSERT_TRUE(hsm_pbkdf2_sha256("password", (const uint8_t *)"salt", 4,
                                       2, got));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, got, sizeof(want));

    from_hex("c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a",
             want, sizeof(want));
    TEST_ASSERT_TRUE(hsm_pbkdf2_sha256("password", (const uint8_t *)"salt", 4,
                                       4096, got));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, got, sizeof(want));

    /* RFC 7914, section 11: "passwd" / "salt", 1 round (first 32 bytes) */
    from_hex("55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc",
             want, sizeof(want));
    TEST_ASSERT_TRUE(hsm_pbkdf2_sha256("passwd", (const uint8_t *)"salt", 4, 1,
                                       got));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, got, sizeof(want));

    /* another password, another salt or another cost is another hash */
    TEST_ASSERT_TRUE(hsm_pbkdf2_sha256("Password", (const uint8_t *)"salt", 4,
                                       4096, got));
    TEST_ASSERT_FALSE(hsm_flat_equal(want, got, sizeof(want)));

    TEST_ASSERT_FALSE(hsm_pbkdf2_sha256("password", (const uint8_t *)"salt", 4,
                                        0, got));
    TEST_ASSERT_FALSE(hsm_pbkdf2_sha256(NULL, (const uint8_t *)"salt", 4, 1,
                                        got));
}
