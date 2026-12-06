/**
 * Host tests of the image signature check (ota_sig.c with its PSA
 * primitives, ota_sig_psa.c) on signature blocks the standard tool made:
 * sig_fixtures.h, written by ../make_sig_fixtures.py with espsecure. The
 * tests rest on what the tool promises, not on the fixture's bytes: make
 * the fixtures again and every test must still hold.
 */
#include <string.h>

#include "psa/crypto.h"
#include "unity.h"

#include "ota_manager_private.h"
#include "ota_sig.h"
#include "sig_fixtures.h"

#define SECTOR OTA_SIG_SECTOR_LEN
#define BLOCK  OTA_SIG_BLOCK_LEN

static uint8_t s_image[SECTOR];  /* the signed bytes: the head, then 0xFF */
static uint8_t s_sector[SECTOR];
static uint8_t s_digest[32];

static uint8_t s_trust_a[1][32];
static uint8_t s_trust_b[1][32];
static uint8_t s_trust_ab[2][32];

/** CRC-32 as the tool computes it, for a block the test changed. */
static uint32_t crc32_of(const uint8_t *p, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= p[i];

        for (int bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }

    return crc ^ 0xFFFFFFFFU;
}

static void fix_crc(uint8_t *blk)
{
    uint32_t crc = crc32_of(blk, 1196);

    blk[1196] = (uint8_t)crc;
    blk[1197] = (uint8_t)(crc >> 8);
    blk[1198] = (uint8_t)(crc >> 16);
    blk[1199] = (uint8_t)(crc >> 24);
}

/** The file as the tool wrote it: the image, then a sector with @p first
 *  (and @p second, nullable) and 0xFF behind. */
static void build(const uint8_t *first, const uint8_t *second)
{
    size_t n = 0;

    TEST_ASSERT_EQUAL(PSA_SUCCESS, psa_crypto_init());
    memset(s_image, 0xFF, sizeof(s_image));
    memcpy(s_image, FIX_HEAD, sizeof(FIX_HEAD));
    TEST_ASSERT_EQUAL(PSA_SUCCESS,
                      psa_hash_compute(PSA_ALG_SHA_256, s_image, sizeof(s_image),
                                       s_digest, sizeof(s_digest), &n));
    memset(s_sector, 0xFF, sizeof(s_sector));

    if (first != NULL)
    {
        memcpy(s_sector, first, BLOCK);
    }

    if (second != NULL)
    {
        memcpy(s_sector + BLOCK, second, BLOCK);
    }

    memcpy(s_trust_a[0], FIX_DIGEST_A, 32);
    memcpy(s_trust_b[0], FIX_DIGEST_B, 32);
    memcpy(s_trust_ab[0], FIX_DIGEST_A, 32);
    memcpy(s_trust_ab[1], FIX_DIGEST_B, 32);
}

static ota_sig_verdict_t check(const uint8_t (*trusted)[32], size_t count,
                               ota_sig_result_t *res)
{
    return ota_sig_check(s_sector, s_digest, trusted, count,
                         ota_sig_crypto_psa(), res);
}

/* ---- tests -------------------------------------------------------------------------- */

static void test_sig_signed_with_a_trusted_key(void)
{
    ota_sig_result_t res;

    build(FIX_BLOCK_A, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(0, res.block);
    TEST_ASSERT_EQUAL(0, res.key);
    /* the key's digest is the one the tool prints for that key */
    TEST_ASSERT_EQUAL_MEMORY(FIX_DIGEST_A, res.key_digest, 32);

    /* the key's place in a longer table */
    build(FIX_BLOCK_B, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_ab, 2, &res));
    TEST_ASSERT_EQUAL(1, res.key);
    TEST_ASSERT_EQUAL_MEMORY(FIX_DIGEST_B, res.key_digest, 32);

    /* nobody asks for the details */
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_ab, 2, NULL));
}

static void test_sig_signed_with_an_unknown_key(void)
{
    ota_sig_result_t res;

    build(FIX_BLOCK_B, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(0, res.block);
    TEST_ASSERT_EQUAL(-1, res.key);
    TEST_ASSERT_EQUAL_MEMORY(FIX_DIGEST_B, res.key_digest, 32);

    /* a firmware that trusts nobody knows no key */
    build(FIX_BLOCK_A, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, check(NULL, 0, &res));
}

static void test_sig_one_byte_changed_in_the_image(void)
{
    ota_sig_result_t res;

    build(FIX_BLOCK_A, NULL);
    s_digest[0] ^= 0x01; /* what a changed byte anywhere does to the digest */
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(-1, res.key);

    /* and the same when the block is made to carry the new digest: the
       signature is over the old one */
    memcpy(s_sector + 4, s_digest, 32);
    fix_crc(s_sector);
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, check(s_trust_a, 1, &res));
}

static void test_sig_one_byte_changed_in_the_signature(void)
{
    static const size_t AT[] = { 812, 1000, 1195 };

    for (size_t i = 0; i < sizeof(AT) / sizeof(AT[0]); i++)
    {
        build(FIX_BLOCK_A, NULL);
        s_sector[AT[i]] ^= 0x04;
        /* the CRC says so first */
        TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, check(s_trust_a, 1, NULL));
        /* and with the CRC made right, the signature itself does */
        fix_crc(s_sector);
        TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, check(s_trust_a, 1, NULL));
    }
}

static void test_sig_a_wrong_block_crc(void)
{
    build(FIX_BLOCK_A, NULL);
    s_sector[1196] ^= 0xFF;
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, check(s_trust_a, 1, NULL));

    /* the 16 bytes behind the CRC are not covered by anything: 0 or not */
    build(FIX_BLOCK_A, NULL);
    s_sector[1210] = 0x55;
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_a, 1, NULL));
}

static void test_sig_no_sector(void)
{
    ota_sig_result_t res;

    /* 0xFF: an image whose end is its padding */
    build(NULL, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_NONE, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(-1, res.block);

    /* image bytes */
    memcpy(s_sector, s_image, sizeof(s_sector));
    TEST_ASSERT_EQUAL(OTA_SIG_NONE, check(s_trust_a, 1, NULL));

    /* a block of another version is no block */
    build(FIX_BLOCK_A, NULL);
    s_sector[1] = 0x03;
    fix_crc(s_sector);
    TEST_ASSERT_EQUAL(OTA_SIG_NONE, check(s_trust_a, 1, NULL));

    build(FIX_BLOCK_A, NULL);
    s_sector[0] = 0xE9;
    TEST_ASSERT_EQUAL(OTA_SIG_NONE, check(s_trust_a, 1, NULL));
}

static void test_sig_the_second_block_is_the_trusted_one(void)
{
    ota_sig_result_t res;

    /* as the tool appends: key B's block, then key A's */
    build(FIX_BLOCK_B, FIX_BLOCK_A2);
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(1, res.block);
    TEST_ASSERT_EQUAL(0, res.key);

    /* both trusted: the first one decides */
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_ab, 2, &res));
    TEST_ASSERT_EQUAL(0, res.block);
    TEST_ASSERT_EQUAL(1, res.key);

    /* a damaged first block does not hide a good second one */
    build(FIX_BLOCK_B, FIX_BLOCK_A2);
    s_sector[900] ^= 0x01;
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_ab, 2, &res));
    TEST_ASSERT_EQUAL(1, res.block);

    /* the third place */
    build(NULL, NULL);
    memcpy(s_sector + 2U * BLOCK, FIX_BLOCK_A, BLOCK);
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(2, res.block);
}

static void test_sig_the_most_telling_block_is_the_answer(void)
{
    ota_sig_result_t res;

    /* an unknown key and a damaged block: "not ours" says more */
    build(FIX_BLOCK_B, FIX_BLOCK_A);
    s_sector[BLOCK + 900U] ^= 0x01;
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(0, res.block);

    build(FIX_BLOCK_A, FIX_BLOCK_B);
    s_sector[900] ^= 0x01;
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, check(s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(1, res.block);
}

static void test_sig_a_trusted_key_under_another_signature(void)
{
    /* key A's public half with key B's signature: the key is trusted, the
       signature is not its own */
    build(FIX_BLOCK_A, NULL);
    memcpy(s_sector + 812, FIX_BLOCK_B + 812, OTA_SIG_RSA_LEN);
    fix_crc(s_sector);
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, check(s_trust_a, 1, NULL));

    /* key B's modulus under key A's name: another key, by its digest */
    build(FIX_BLOCK_A, NULL);
    memcpy(s_sector + 36, FIX_BLOCK_B + 36, OTA_SIG_RSA_LEN);
    fix_crc(s_sector);
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, check(s_trust_a, 1, NULL));

    /* one of the two values behind the exponent changed: they are part of
       the key's digest, so the key is no longer the trusted one */
    build(FIX_BLOCK_A, NULL);
    s_sector[500] ^= 0x01;
    fix_crc(s_sector);
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, check(s_trust_a, 1, NULL));
}

/* a primitive that says yes to everything: what the rules ask BEFORE they
   compute a signature */
static int s_verify_calls;

static bool yes_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    return ota_sig_crypto_psa()->sha256(data, len, out);
}

static bool yes_verify(const uint8_t *n_le, uint32_t e, const uint8_t digest[32],
                       const uint8_t *sig_le)
{
    (void)n_le;
    (void)e;
    (void)digest;
    (void)sig_le;
    s_verify_calls++;
    return true;
}

static void test_sig_without_primitives_nothing_passes(void)
{
    static const ota_sig_crypto_t YES = { yes_sha256, yes_verify };
    static const ota_sig_crypto_t NO_VERIFY = { yes_sha256, NULL };
    static const ota_sig_crypto_t NO_SHA = { NULL, yes_verify };

    build(FIX_BLOCK_A, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED,
                      ota_sig_check(s_sector, s_digest, s_trust_a, 1, NULL, NULL));
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, ota_sig_check(s_sector, s_digest, s_trust_a,
                                                     1, &NO_VERIFY, NULL));
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED, ota_sig_check(s_sector, s_digest, s_trust_a,
                                                     1, &NO_SHA, NULL));
    TEST_ASSERT_EQUAL(OTA_SIG_NONE,
                      ota_sig_check(NULL, s_digest, s_trust_a, 1, &YES, NULL));

    /* an unknown key's signature is never computed, and neither is one
       under a wrong CRC or another digest */
    s_verify_calls = 0;
    build(FIX_BLOCK_B, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY,
                      ota_sig_check(s_sector, s_digest, s_trust_a, 1, &YES, NULL));
    build(FIX_BLOCK_A, NULL);
    s_sector[1196] ^= 1;
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED,
                      ota_sig_check(s_sector, s_digest, s_trust_a, 1, &YES, NULL));
    build(FIX_BLOCK_A, NULL);
    s_digest[3] ^= 1;
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED,
                      ota_sig_check(s_sector, s_digest, s_trust_a, 1, &YES, NULL));
    TEST_ASSERT_EQUAL(0, s_verify_calls);
}

static void test_sig_names_and_texts(void)
{
    static const ota_sig_verdict_t ALL[] =
    {
        OTA_SIG_UNCHECKED, OTA_SIG_TRUSTED, OTA_SIG_NONE, OTA_SIG_DAMAGED,
        OTA_SIG_UNKNOWN_KEY,
    };

    TEST_ASSERT_EQUAL_STRING("trusted", ota_sig_verdict_name(OTA_SIG_TRUSTED));
    TEST_ASSERT_EQUAL_STRING("unknown_key",
                             ota_sig_verdict_name(OTA_SIG_UNKNOWN_KEY));

    for (size_t i = 0; i < sizeof(ALL) / sizeof(ALL[0]); i++)
    {
        /* the name fits the status field, the text the session's error */
        TEST_ASSERT_TRUE(strlen(ota_sig_verdict_name(ALL[i])) < 12U);
        TEST_ASSERT_TRUE(strlen(ota_sig_verdict_text(ALL[i])) < 64U);
    }
}

/* ---- the window ----------------------------------------------------------------------- */

static uint8_t s_out[3U * SECTOR];
static size_t  s_out_len;
static int     s_emits;

static void collect(void *ctx, const void *data, size_t len)
{
    (void)ctx;
    TEST_ASSERT_TRUE(s_out_len + len <= sizeof(s_out));
    memcpy(s_out + s_out_len, data, len);
    s_out_len += len;
    s_emits++;
}

static void test_tail_keeps_the_last_sector_whatever_the_chunks(void)
{
    static const size_t CHUNKS[] = { 1, 3, 100, 4095, 4096, 4097, 9000,
                                     3U * SECTOR };
    static uint8_t stream[3U * SECTOR];
    static uint8_t buf[SECTOR];

    for (size_t i = 0; i < sizeof(stream); i++)
    {
        stream[i] = (uint8_t)(i * 13U + (i >> 7));
    }

    for (size_t c = 0; c < sizeof(CHUNKS) / sizeof(CHUNKS[0]); c++)
    {
        ota_sig_tail_t tail;

        s_out_len = 0;
        ota_sig_tail_reset(&tail, buf);

        for (size_t at = 0; at < sizeof(stream); at += CHUNKS[c])
        {
            size_t n = sizeof(stream) - at;

            if (n > CHUNKS[c])
            {
                n = CHUNKS[c];
            }

            s_emits = 0;
            ota_sig_tail_feed(&tail, stream + at, n, collect, NULL);
            TEST_ASSERT_TRUE(s_emits <= 2);
        }

        TEST_ASSERT_EQUAL(SECTOR, tail.len);
        TEST_ASSERT_EQUAL(2U * SECTOR, s_out_len);
        TEST_ASSERT_EQUAL_MEMORY(stream, s_out, 2U * SECTOR);
        TEST_ASSERT_EQUAL_MEMORY(stream + 2U * SECTOR, buf, SECTOR);
    }
}

static void test_tail_a_short_stream_stays_in_the_window(void)
{
    static uint8_t buf[SECTOR];
    ota_sig_tail_t tail;

    s_out_len = 0;
    ota_sig_tail_reset(&tail, buf);
    ota_sig_tail_feed(&tail, (const uint8_t *)"abc", 3, collect, NULL);
    ota_sig_tail_feed(&tail, (const uint8_t *)"defg", 4, collect, NULL);
    TEST_ASSERT_EQUAL(7, tail.len);
    TEST_ASSERT_EQUAL(0, s_out_len);
    TEST_ASSERT_EQUAL_MEMORY("abcdefg", buf, 7);

    /* nothing to take, and a window without a buffer, change nothing */
    ota_sig_tail_feed(&tail, NULL, 5, collect, NULL);
    ota_sig_tail_feed(&tail, (const uint8_t *)"x", 0, collect, NULL);
    TEST_ASSERT_EQUAL(7, tail.len);
    ota_sig_tail_reset(&tail, NULL);
    ota_sig_tail_feed(&tail, (const uint8_t *)"abc", 3, collect, NULL);
    TEST_ASSERT_EQUAL(0, tail.len);
    TEST_ASSERT_EQUAL(0, s_out_len);
}

/* ---- the session with the real judge: a whole signed file ------------------------------ */

static const uint8_t (*s_real_trusted)[32];
static size_t s_real_count;
static psa_hash_operation_t s_real_hash;
static size_t s_real_written;
static int s_real_ends;

static esp_err_t real_begin(void *io, size_t total)
{
    (void)io;
    (void)total;
    return ESP_OK;
}

static esp_err_t real_write(void *io, const void *d, size_t l)
{
    (void)io;
    (void)d;
    s_real_written += l;
    return ESP_OK;
}

static esp_err_t real_end(void *io)
{
    (void)io;
    s_real_ends++;
    return ESP_OK;
}

static void real_abort(void *io)
{
    (void)io;
}

static void real_hash_reset(void *io)
{
    (void)io;
    (void)psa_hash_abort(&s_real_hash);
    s_real_hash = psa_hash_operation_init();
    TEST_ASSERT_EQUAL(PSA_SUCCESS, psa_hash_setup(&s_real_hash, PSA_ALG_SHA_256));
}

static void real_hash_update(void *io, const void *d, size_t l)
{
    (void)io;
    TEST_ASSERT_EQUAL(PSA_SUCCESS, psa_hash_update(&s_real_hash, d, l));
}

static void real_hash_final(void *io, uint8_t out[32])
{
    size_t n = 0;

    (void)io;
    TEST_ASSERT_EQUAL(PSA_SUCCESS, psa_hash_finish(&s_real_hash, out, 32, &n));
}

static void real_hash_peek(void *io, uint8_t out[32])
{
    psa_hash_operation_t copy = psa_hash_operation_init();
    size_t n = 0;

    (void)io;
    TEST_ASSERT_EQUAL(PSA_SUCCESS, psa_hash_clone(&s_real_hash, &copy));
    TEST_ASSERT_EQUAL(PSA_SUCCESS, psa_hash_finish(&copy, out, 32, &n));
}

static ota_sig_verdict_t real_judge(void *io, const uint8_t *sector,
                                    const uint8_t digest[32])
{
    (void)io;
    return ota_sig_check(sector, digest, s_real_trusted, s_real_count,
                         ota_sig_crypto_psa(), NULL);
}

static const ota_session_ops_t REAL_OPS =
{
    .begin = real_begin,
    .write = real_write,
    .end = real_end,
    .abort = real_abort,
    .hash_reset = real_hash_reset,
    .hash_update = real_hash_update,
    .hash_final = real_hash_final,
    .hash_peek = real_hash_peek,
    .judge = real_judge,
};

static const char *const PREFIXES[] = { "wican-fw_obd_pro" };

/** Send the file (the image and the sector as build() left them) through a
 *  session in pieces of @p chunk bytes. */
static esp_err_t through_a_session(ota_session_t *s, ota_sig_policy_t policy,
                                   const uint8_t *expected, size_t chunk)
{
    static uint8_t file[2U * SECTOR];
    static uint8_t window[SECTOR];

    memcpy(file, s_image, SECTOR);
    memcpy(file + SECTOR, s_sector, SECTOR);
    s_real_written = 0;
    s_real_ends = 0;
    ota_session_init(s, &REAL_OPS, NULL);
    ota_session_set_product(s, "WiCAN PRO", PREFIXES, 1,
                            OTA_SESSION_CHIP_ESP32S3);
    ota_session_set_sig_buffer(s, window);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(s, 0, expected, policy));

    for (size_t at = 0; at < sizeof(file); at += chunk)
    {
        size_t n = (sizeof(file) - at < chunk) ? sizeof(file) - at : chunk;

        TEST_ASSERT_EQUAL(ESP_OK, ota_session_write(s, file + at, n));
    }

    return ota_session_end(s);
}

static void test_session_takes_a_file_the_tool_signed(void)
{
    static const size_t CHUNKS[] = { 1, 1000, 4096, 8192 };
    ota_session_t s;
    uint8_t whole[32];
    uint8_t file[2U * SECTOR];
    size_t n = 0;

    build(FIX_BLOCK_A, NULL);
    s_real_trusted = s_trust_a;
    s_real_count = 1;
    memcpy(file, s_image, SECTOR);
    memcpy(file + SECTOR, s_sector, SECTOR);
    TEST_ASSERT_EQUAL(PSA_SUCCESS, psa_hash_compute(PSA_ALG_SHA_256, file,
                                                    sizeof(file), whole,
                                                    sizeof(whole), &n));

    for (size_t c = 0; c < sizeof(CHUNKS) / sizeof(CHUNKS[0]); c++)
    {
        /* the manifest's digest is the signed file's, and both hold */
        TEST_ASSERT_EQUAL(ESP_OK, through_a_session(&s, OTA_SIG_POLICY_REQUIRED,
                                                    whole, CHUNKS[c]));
        TEST_ASSERT_EQUAL(OTA_MANAGER_READY, s.state);
        TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, s.verdict);
        TEST_ASSERT_EQUAL(2U * SECTOR, s_real_written);
        TEST_ASSERT_EQUAL(1, s_real_ends);
        TEST_ASSERT_EQUAL_STRING("wican-fw_obd_pro", s.project_name);
    }
}

static void test_session_refuses_what_the_tool_did_not_sign_for_us(void)
{
    ota_session_t s;

    s_real_trusted = s_trust_a;
    s_real_count = 1;

    /* signed with another key */
    build(FIX_BLOCK_B, NULL);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      through_a_session(&s, OTA_SIG_POLICY_REQUIRED, NULL, 4096));
    TEST_ASSERT_EQUAL_STRING("this firmware is not signed by MeatPi", s.error);
    TEST_ASSERT_EQUAL(0, s_real_ends);

    /* one byte of the image changed after the signing */
    build(FIX_BLOCK_A, NULL);
    s_image[2000] ^= 0x01;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      through_a_session(&s, OTA_SIG_POLICY_REQUIRED, NULL, 4096));
    TEST_ASSERT_EQUAL_STRING("this firmware's signature is not valid", s.error);
    TEST_ASSERT_EQUAL(0, s_real_ends);

    /* no sector at all */
    build(NULL, NULL);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED,
                      through_a_session(&s, OTA_SIG_POLICY_REQUIRED, NULL, 4096));
    TEST_ASSERT_EQUAL_STRING("this firmware is not signed", s.error);

    /* and the same three with the owner's word: taken, and named */
    build(FIX_BLOCK_B, NULL);
    TEST_ASSERT_EQUAL(ESP_OK,
                      through_a_session(&s, OTA_SIG_POLICY_REPORT, NULL, 4096));
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, s.verdict);
    TEST_ASSERT_EQUAL(1, s_real_ends);
}

/* ---- the stream judge (safe mode's) ---------------------------------------------------- */

/** The file as build() left it, through the stream judge in pieces. */
static ota_sig_verdict_t through_a_stream(size_t total, size_t chunk,
                                          const uint8_t (*trusted)[32],
                                          size_t count, ota_sig_result_t *res)
{
    static uint8_t file[2U * SECTOR];
    ota_sig_stream_t *st = ota_sig_stream_begin();

    TEST_ASSERT_NOT_NULL(st);
    memcpy(file, s_image, SECTOR);
    memcpy(file + SECTOR, s_sector, SECTOR);

    for (size_t at = 0; at < total; at += chunk)
    {
        size_t n = (total - at < chunk) ? total - at : chunk;

        ota_sig_stream_feed(st, file + at, n);
    }

    return ota_sig_stream_end(st, trusted, count, res);
}

static void test_stream_judges_a_file_the_tool_signed(void)
{
    static const size_t CHUNKS[] = { 1, 999, 4096, 8192 };
    ota_sig_result_t res;

    for (size_t c = 0; c < sizeof(CHUNKS) / sizeof(CHUNKS[0]); c++)
    {
        build(FIX_BLOCK_A, NULL);
        TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED,
                          through_a_stream(2U * SECTOR, CHUNKS[c], s_trust_a, 1,
                                           &res));
        TEST_ASSERT_EQUAL(0, res.block);
        TEST_ASSERT_EQUAL(0, res.key);
    }

    build(FIX_BLOCK_B, FIX_BLOCK_A2);
    TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED,
                      through_a_stream(2U * SECTOR, 1500, s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(1, res.block);
}

static void test_stream_refuses_the_rest(void)
{
    ota_sig_result_t res;

    /* another key */
    build(FIX_BLOCK_B, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY,
                      through_a_stream(2U * SECTOR, 4096, s_trust_a, 1, NULL));

    /* a byte of the image changed */
    build(FIX_BLOCK_A, NULL);
    s_image[300] ^= 0x80;
    TEST_ASSERT_EQUAL(OTA_SIG_DAMAGED,
                      through_a_stream(2U * SECTOR, 4096, s_trust_a, 1, NULL));

    /* no sector, a cut file, a file that is one sector, one byte too many */
    build(NULL, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_NONE,
                      through_a_stream(2U * SECTOR, 4096, s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(OTA_SIG_NONE, res.verdict);
    TEST_ASSERT_EQUAL(-1, res.block);
    build(FIX_BLOCK_A, NULL);
    TEST_ASSERT_EQUAL(OTA_SIG_NONE,
                      through_a_stream(2U * SECTOR - 1U, 4096, s_trust_a, 1, NULL));
    TEST_ASSERT_EQUAL(OTA_SIG_NONE,
                      through_a_stream(SECTOR, 4096, s_trust_a, 1, NULL));

    /* nothing was ever begun */
    TEST_ASSERT_EQUAL(OTA_SIG_UNCHECKED,
                      ota_sig_stream_end(NULL, s_trust_a, 1, &res));
    TEST_ASSERT_EQUAL(-1, res.key);
    ota_sig_stream_feed(NULL, "x", 1);
}

void run_sig_tests(void)
{
    RUN_TEST(test_sig_signed_with_a_trusted_key);
    RUN_TEST(test_sig_signed_with_an_unknown_key);
    RUN_TEST(test_sig_one_byte_changed_in_the_image);
    RUN_TEST(test_sig_one_byte_changed_in_the_signature);
    RUN_TEST(test_sig_a_wrong_block_crc);
    RUN_TEST(test_sig_no_sector);
    RUN_TEST(test_sig_the_second_block_is_the_trusted_one);
    RUN_TEST(test_sig_the_most_telling_block_is_the_answer);
    RUN_TEST(test_sig_a_trusted_key_under_another_signature);
    RUN_TEST(test_sig_without_primitives_nothing_passes);
    RUN_TEST(test_sig_names_and_texts);
    RUN_TEST(test_tail_keeps_the_last_sector_whatever_the_chunks);
    RUN_TEST(test_tail_a_short_stream_stays_in_the_window);
    RUN_TEST(test_session_takes_a_file_the_tool_signed);
    RUN_TEST(test_session_refuses_what_the_tool_did_not_sign_for_us);
    RUN_TEST(test_stream_judges_a_file_the_tool_signed);
    RUN_TEST(test_stream_refuses_the_rest);
}
