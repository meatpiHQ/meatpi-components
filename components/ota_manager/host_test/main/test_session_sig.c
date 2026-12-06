/**
 * @file test_session_sig.c
 * @brief Host tests for the signature in the OTA session (2026-12-04): what
 *        the session hands the judge, and what each policy does with the
 *        judge's verdict. The judge is a recorder here; the real check is
 *        test_sig.c's subject. The recorder backend and the image maker are
 *        test_session.c's (test_session_support.h).
 */
#include <string.h>

#include "unity.h"

#include "ota_manager_private.h"
#include "test_session_support.h"

/* ---- the signature (2026-12-04) ------------------------------------------------------ */

/* The judge is a recorder here (the real one is test_sig.c's subject): it
 * keeps what the session handed it and answers what the test set. */
static ota_sig_verdict_t s_judge_says;
static int      s_judge_calls;
static uint8_t  s_judge_sector[OTA_SIG_SECTOR_LEN];
static uint8_t  s_judge_digest[32];
static uint8_t  s_sig_buf[OTA_SIG_SECTOR_LEN];

static void rec_hash_peek(void *io, uint8_t out[32])
{
    rec_hash_final(io, out); /* the fake digest has nothing to close */
}

static ota_sig_verdict_t rec_judge(void *io, const uint8_t *sector,
                                   const uint8_t digest[32])
{
    (void)io;
    s_judge_calls++;
    memcpy(s_judge_sector, sector, sizeof(s_judge_sector));
    memcpy(s_judge_digest, digest, sizeof(s_judge_digest));
    return s_judge_says;
}

static const ota_session_ops_t SIG_OPS =
{
    .begin = rec_begin,
    .write = rec_write,
    .end = rec_end,
    .abort = rec_abort,
    .hash_reset = rec_hash_reset,
    .hash_update = rec_hash_update,
    .hash_final = rec_hash_final,
    .hash_peek = rec_hash_peek,
    .judge = rec_judge,
};

static void fresh_signed(ota_sig_verdict_t says)
{
    memset(&s_rec, 0, sizeof(s_rec));
    s_judge_says = says;
    s_judge_calls = 0;
    memset(s_judge_sector, 0, sizeof(s_judge_sector));
    memset(s_judge_digest, 0, sizeof(s_judge_digest));
    ota_session_init(&s_s, &SIG_OPS, NULL);
    ota_session_set_product(&s_s, "WiCAN PRO", WICAN_PREFIXES, 2,
                            OTA_SESSION_CHIP_ESP32S3);
    ota_session_set_sig_buffer(&s_s, s_sig_buf);
}

/* a file of three sectors: two of image, one that stands for the signature */
#define SIG_FILE_LEN (3U * OTA_SIG_SECTOR_LEN)
static uint8_t s_file[SIG_FILE_LEN + 1U];

static void make_file(void)
{
    make_image(s_file, SIG_FILE_LEN, 0x0009, 0xABCD5432u, "wican-fw_obd_pro",
               "6.1.0");

    for (size_t i = OTA_SESSION_HEAD_LEN; i < sizeof(s_file); i++)
    {
        s_file[i] = (uint8_t)(i * 7U + (i >> 8)); /* every place differs */
    }
}

/** Send the file in pieces of @p chunk bytes. */
static void send_file(size_t total, size_t chunk)
{
    for (size_t at = 0; at < total; at += chunk)
    {
        size_t n = (total - at < chunk) ? total - at : chunk;

        TEST_ASSERT_EQUAL(ESP_OK, ota_session_write(&s_s, s_file + at, n));
    }
}

static void test_signature_the_judge_gets_the_last_sector_and_the_rest(void)
{
    static const size_t CHUNKS[] = { 1, 7, 288, 4095, 4096, 4097, 5000,
                                     SIG_FILE_LEN };
    uint8_t before[32];
    uint8_t whole[32];

    make_file();
    expected_of(s_file, SIG_FILE_LEN - OTA_SIG_SECTOR_LEN, before);
    expected_of(s_file, SIG_FILE_LEN, whole);

    for (size_t c = 0; c < sizeof(CHUNKS) / sizeof(CHUNKS[0]); c++)
    {
        fresh_signed(OTA_SIG_TRUSTED);
        /* the whole file's digest is still what an expected SHA-256 means */
        TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, whole,
                                                       OTA_SIG_POLICY_REQUIRED));
        send_file(SIG_FILE_LEN, CHUNKS[c]);
        TEST_ASSERT_EQUAL(ESP_OK, ota_session_end(&s_s));
        TEST_ASSERT_EQUAL(OTA_MANAGER_READY, s_s.state);
        TEST_ASSERT_EQUAL(OTA_SIG_TRUSTED, s_s.verdict);
        TEST_ASSERT_EQUAL(1, s_judge_calls);
        TEST_ASSERT_EQUAL_MEMORY(s_file + SIG_FILE_LEN - OTA_SIG_SECTOR_LEN,
                                 s_judge_sector, OTA_SIG_SECTOR_LEN);
        TEST_ASSERT_EQUAL_MEMORY(before, s_judge_digest, 32);
        /* every byte reached the flash, the sector too */
        TEST_ASSERT_EQUAL(SIG_FILE_LEN, s_rec.bytes);
        TEST_ASSERT_EQUAL(1, s_rec.ends);
    }
}

static void test_signature_required_refuses_what_is_not_trusted(void)
{
    static const ota_sig_verdict_t SAYS[] = { OTA_SIG_NONE, OTA_SIG_DAMAGED,
                                              OTA_SIG_UNKNOWN_KEY };
    static const char *const WHY[] =
    {
        "this firmware is not signed",
        "this firmware's signature is not valid",
        "this firmware is not signed by MeatPi",
    };

    make_file();

    for (size_t i = 0; i < 3; i++)
    {
        fresh_signed(SAYS[i]);
        TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, SIG_FILE_LEN, NULL,
                                                       OTA_SIG_POLICY_REQUIRED));
        send_file(SIG_FILE_LEN, 4096);
        TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED, ota_session_end(&s_s));
        TEST_ASSERT_EQUAL(OTA_MANAGER_FAILED, s_s.state);
        TEST_ASSERT_EQUAL_STRING(WHY[i], s_s.error);
        TEST_ASSERT_EQUAL(SAYS[i], s_s.verdict);
        TEST_ASSERT_EQUAL(0, s_rec.ends);   /* nothing is activated */
        TEST_ASSERT_EQUAL(1, s_rec.aborts); /* the slot is scratch again */
    }
}

static void test_signature_a_file_that_is_not_whole_sectors_has_none(void)
{
    static const size_t LENS[] = { SIG_FILE_LEN - 1U, SIG_FILE_LEN + 1U,
                                   OTA_SIG_SECTOR_LEN, 400 };

    make_file();

    for (size_t i = 0; i < sizeof(LENS) / sizeof(LENS[0]); i++)
    {
        /* the judge would say yes: it must not be asked */
        fresh_signed(OTA_SIG_TRUSTED);
        TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, NULL,
                                                       OTA_SIG_POLICY_REQUIRED));
        send_file(LENS[i], 1000);
        TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED, ota_session_end(&s_s));
        TEST_ASSERT_EQUAL_STRING("this firmware is not signed", s_s.error);
        TEST_ASSERT_EQUAL(OTA_SIG_NONE, s_s.verdict);
        TEST_ASSERT_EQUAL(0, s_judge_calls);
        TEST_ASSERT_EQUAL(0, s_rec.ends);
    }
}

static void test_signature_report_takes_the_image_and_says_what_it_found(void)
{
    uint8_t whole[32];

    make_file();
    expected_of(s_file, SIG_FILE_LEN, whole);

    /* developer mode: an own build, signed with a key of the owner's */
    fresh_signed(OTA_SIG_UNKNOWN_KEY);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, whole,
                                                   OTA_SIG_POLICY_REPORT));
    send_file(SIG_FILE_LEN, 1500);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_end(&s_s));
    TEST_ASSERT_EQUAL(OTA_MANAGER_READY, s_s.state);
    TEST_ASSERT_EQUAL(OTA_SIG_UNKNOWN_KEY, s_s.verdict);
    TEST_ASSERT_EQUAL(1, s_rec.ends);

    /* an unsigned one of any length */
    fresh_signed(OTA_SIG_TRUSTED);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, NULL,
                                                   OTA_SIG_POLICY_REPORT));
    send_file(5000, 5000);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_end(&s_s));
    TEST_ASSERT_EQUAL(OTA_SIG_NONE, s_s.verdict);
    TEST_ASSERT_EQUAL(0, s_judge_calls);
    TEST_ASSERT_EQUAL(1, s_rec.ends);
}

static void test_signature_off_is_the_old_session(void)
{
    uint8_t whole[32];

    make_file();
    expected_of(s_file, SIG_FILE_LEN, whole);
    fresh_signed(OTA_SIG_NONE);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, whole,
                                                   OTA_SIG_POLICY_OFF));
    send_file(SIG_FILE_LEN, 4096);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_end(&s_s));
    TEST_ASSERT_EQUAL(OTA_MANAGER_READY, s_s.state);
    TEST_ASSERT_EQUAL(0, s_judge_calls);
    TEST_ASSERT_EQUAL(OTA_SIG_UNCHECKED, s_s.verdict);
}

static void test_signature_and_the_expected_digest_both_decide(void)
{
    uint8_t whole[32];

    make_file();
    expected_of(s_file, SIG_FILE_LEN, whole);
    whole[5] ^= 0x10;

    /* signed by us, and not the file the manifest named */
    fresh_signed(OTA_SIG_TRUSTED);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, SIG_FILE_LEN, whole,
                                                   OTA_SIG_POLICY_REQUIRED));
    send_file(SIG_FILE_LEN, 4096);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC, ota_session_end(&s_s));
    TEST_ASSERT_EQUAL_STRING("sha256 mismatch", s_s.error);
    TEST_ASSERT_EQUAL(0, s_rec.ends);
}

static void test_signature_required_without_a_judge_refuses(void)
{
    make_file();

    /* no sector buffer: nothing can be judged, so nothing passes */
    fresh_signed(OTA_SIG_TRUSTED);
    ota_session_set_sig_buffer(&s_s, NULL);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, NULL,
                                                   OTA_SIG_POLICY_REQUIRED));
    send_file(SIG_FILE_LEN, 4096);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED, ota_session_end(&s_s));
    TEST_ASSERT_EQUAL_STRING("the signature was not checked", s_s.error);
    TEST_ASSERT_EQUAL(0, s_judge_calls);

    /* a backend without the two ops (HASH_OPS) */
    memset(&s_rec, 0, sizeof(s_rec));
    ota_session_init(&s_s, &HASH_OPS, NULL);
    ota_session_set_sig_buffer(&s_s, s_sig_buf);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, NULL,
                                                   OTA_SIG_POLICY_REQUIRED));
    send_file(SIG_FILE_LEN, 4096);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED, ota_session_end(&s_s));
    TEST_ASSERT_EQUAL(0, s_rec.ends);
}

static void test_signature_a_new_session_starts_with_an_empty_window(void)
{
    uint8_t before[32];

    make_file();
    expected_of(s_file, SIG_FILE_LEN - OTA_SIG_SECTOR_LEN, before);

    /* a session that is dropped half way leaves bytes in the window */
    fresh_signed(OTA_SIG_TRUSTED);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, NULL,
                                                   OTA_SIG_POLICY_REQUIRED));
    send_file(6000, 6000);
    ota_session_abort(&s_s);
    TEST_ASSERT_EQUAL(OTA_SIG_POLICY_OFF, s_s.policy);

    TEST_ASSERT_EQUAL(ESP_OK, ota_session_begin_ex(&s_s, 0, NULL,
                                                   OTA_SIG_POLICY_REQUIRED));
    send_file(SIG_FILE_LEN, 4096);
    TEST_ASSERT_EQUAL(ESP_OK, ota_session_end(&s_s));
    TEST_ASSERT_EQUAL_MEMORY(before, s_judge_digest, 32);
    TEST_ASSERT_EQUAL_MEMORY(s_file + SIG_FILE_LEN - OTA_SIG_SECTOR_LEN,
                             s_judge_sector, OTA_SIG_SECTOR_LEN);
}

void run_session_sig_tests(void)
{
    RUN_TEST(test_signature_the_judge_gets_the_last_sector_and_the_rest);
    RUN_TEST(test_signature_required_refuses_what_is_not_trusted);
    RUN_TEST(test_signature_a_file_that_is_not_whole_sectors_has_none);
    RUN_TEST(test_signature_report_takes_the_image_and_says_what_it_found);
    RUN_TEST(test_signature_off_is_the_old_session);
    RUN_TEST(test_signature_and_the_expected_digest_both_decide);
    RUN_TEST(test_signature_required_without_a_judge_refuses);
    RUN_TEST(test_signature_a_new_session_starts_with_an_empty_window);
}
