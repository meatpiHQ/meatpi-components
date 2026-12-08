/**
 * @file test_main.c
 * @brief Host tests for cert_manager's pure policy: set-name validation
 *        (traversal safety), part/legacy-field mapping, PEM plausibility,
 *        and the date rule of a unit whose clock is not set (day numbers,
 *        the firmware's build day, when a clock counts, what becomes of a
 *        certificate's date flags).
 *        Expected: 10 Tests 0 Failures 0 Ignored.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cert_manager_private.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_set_names(void)
{
    TEST_ASSERT_TRUE(cm_set_name_valid("home-broker"));
    TEST_ASSERT_TRUE(cm_set_name_valid("aws_iot_1"));
    TEST_ASSERT_FALSE(cm_set_name_valid(""));
    TEST_ASSERT_FALSE(cm_set_name_valid(NULL));
    TEST_ASSERT_FALSE(cm_set_name_valid("../../../data/settings"));
    TEST_ASSERT_FALSE(cm_set_name_valid("has space"));
    TEST_ASSERT_FALSE(cm_set_name_valid("UPPER"));
    TEST_ASSERT_FALSE(cm_set_name_valid("a-name-way-too-long-for-a-set"));
}

static void test_part_mapping(void)
{
    cert_manager_part_t part;

    TEST_ASSERT_EQUAL_STRING("ca.pem", cm_part_filename(CERT_MANAGER_CA));
    TEST_ASSERT_EQUAL_STRING("client.crt",
                             cm_part_filename(CERT_MANAGER_CLIENT_CERT));
    TEST_ASSERT_EQUAL_STRING("client.key",
                             cm_part_filename(CERT_MANAGER_CLIENT_KEY));
    TEST_ASSERT_TRUE(cm_part_from_type("ca", &part));
    TEST_ASSERT_EQUAL_INT(CERT_MANAGER_CA, part);
    TEST_ASSERT_TRUE(cm_part_from_type("key", &part));
    TEST_ASSERT_EQUAL_INT(CERT_MANAGER_CLIENT_KEY, part);
    TEST_ASSERT_FALSE(cm_part_from_type("pem", &part));
    TEST_ASSERT_FALSE(cm_part_from_type(NULL, &part));
}

static void test_legacy_field_mapping(void)
{
    /* the legacy multipart form's field names must keep working */
    cert_manager_part_t part;

    TEST_ASSERT_TRUE(cm_part_from_field("ca", &part));
    TEST_ASSERT_EQUAL_INT(CERT_MANAGER_CA, part);
    TEST_ASSERT_TRUE(cm_part_from_field("client_cert", &part));
    TEST_ASSERT_EQUAL_INT(CERT_MANAGER_CLIENT_CERT, part);
    TEST_ASSERT_TRUE(cm_part_from_field("client_key", &part));
    TEST_ASSERT_EQUAL_INT(CERT_MANAGER_CLIENT_KEY, part);
    TEST_ASSERT_FALSE(cm_part_from_field("cert", &part)); /* type != field */
    TEST_ASSERT_FALSE(cm_part_from_field("firmware", &part));
}

static const char CERT_PEM[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIBszCCAVmgAwIBAgIUfake0000000000000000000000000000000000000\n"
    "-----END CERTIFICATE-----\n";
static const char KEY_PEM[] =
    "-----BEGIN EC PRIVATE KEY-----\n"
    "MHcCAQEEIFake000000000000000000000000000000000000000000000000\n"
    "-----END EC PRIVATE KEY-----\n";

static void test_pem_accepts_right_kinds(void)
{
    TEST_ASSERT_TRUE(cm_pem_plausible(CERT_MANAGER_CA, CERT_PEM,
                                      sizeof(CERT_PEM) - 1));
    TEST_ASSERT_TRUE(cm_pem_plausible(CERT_MANAGER_CLIENT_CERT, CERT_PEM,
                                      sizeof(CERT_PEM) - 1));
    TEST_ASSERT_TRUE(cm_pem_plausible(CERT_MANAGER_CLIENT_KEY, KEY_PEM,
                                      sizeof(KEY_PEM) - 1));
}

static void test_pem_rejects_wrong_kind(void)
{
    /* a certificate uploaded as the KEY (and vice versa) is the classic
     * wrong-file mistake */
    TEST_ASSERT_FALSE(cm_pem_plausible(CERT_MANAGER_CLIENT_KEY, CERT_PEM,
                                       sizeof(CERT_PEM) - 1));
    TEST_ASSERT_FALSE(cm_pem_plausible(CERT_MANAGER_CA, KEY_PEM,
                                       sizeof(KEY_PEM) - 1));
}

static void test_pem_rejects_binary_and_bounds(void)
{
    char der[64];

    memset(der, 0x30, sizeof(der));
    der[1] = (char)0x82; /* DER SEQUENCE: binary upload */
    TEST_ASSERT_FALSE(cm_pem_plausible(CERT_MANAGER_CA, der, sizeof(der)));
    TEST_ASSERT_FALSE(cm_pem_plausible(CERT_MANAGER_CA, CERT_PEM, 8));
    TEST_ASSERT_FALSE(cm_pem_plausible(CERT_MANAGER_CA, NULL, 100));
}

/* ---- certificate dates on a unit without a clock (2026-12-08) ---------------- */

#define FLAG_EXPIRED 0x0001u /* MBEDTLS_X509_BADCERT_EXPIRED     */
#define FLAG_NAME    0x0004u /* MBEDTLS_X509_BADCERT_CN_MISMATCH */
#define FLAG_UNTRUST 0x0008u /* MBEDTLS_X509_BADCERT_NOT_TRUSTED */
#define FLAG_FUTURE  0x0200u /* MBEDTLS_X509_BADCERT_FUTURE      */

static void test_day_numbers(void)
{
    char text[12];

    /* known days: the epoch, a leap day, the day this was written */
    TEST_ASSERT_EQUAL_INT32(0, cm_day_number(1970, 1, 1));
    TEST_ASSERT_EQUAL_INT32(11016, cm_day_number(2000, 2, 29));
    TEST_ASSERT_EQUAL_INT32(11017, cm_day_number(2000, 3, 1));
    TEST_ASSERT_EQUAL_INT32(20795, cm_day_number(2026, 12, 8));
    /* the day a "no expiry" certificate carries, and a year before 1970 */
    TEST_ASSERT_EQUAL_INT32(2932896, cm_day_number(9999, 12, 31));
    TEST_ASSERT_TRUE(cm_day_number(1969, 12, 31) == -1);

    /* and back, every day of four years around a leap day */
    for (int32_t d = cm_day_number(2023, 1, 1);
         d <= cm_day_number(2026, 12, 31); d++)
    {
        int y;
        int m;
        int dd;

        cm_day_text(d, text, sizeof(text));
        TEST_ASSERT_EQUAL_INT(3, sscanf(text, "%d-%d-%d", &y, &m, &dd));
        TEST_ASSERT_EQUAL_INT32(d, cm_day_number(y, m, dd));
    }

    cm_day_text(20795, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("2026-12-08", text);
    cm_day_text(0, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("1970-01-01", text);
    cm_day_text(20795, NULL, 0); /* nothing to write to: no crash */
}

static void test_build_day(void)
{
    /* the compiler's __DATE__, the day padded with a space; the floor is
       the day BEFORE (the build PC's date can be a day ahead of UTC) */
    TEST_ASSERT_EQUAL_INT32(cm_day_number(2026, 12, 7),
                            cm_build_day("Dec  8 2026"));
    TEST_ASSERT_EQUAL_INT32(cm_day_number(2026, 12, 30),
                            cm_build_day("Dec 31 2026"));
    TEST_ASSERT_EQUAL_INT32(cm_day_number(2026, 12, 31),
                            cm_build_day("Jan  1 2027"));
    TEST_ASSERT_EQUAL_INT32(cm_day_number(2028, 2, 29),
                            cm_build_day("Mar  1 2028"));

    /* no date: no floor */
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day(NULL));
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day(""));
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day("redacted"));
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day("Xyz  8 2026"));
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day("anF  8 2026")); /* across two names */
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day("Dec 32 2026"));
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day("Dec  0 2026"));
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day("Dec  8 1999"));
    TEST_ASSERT_EQUAL_INT32(0, cm_build_day("Dec  8"));
}

static void test_clock_usable(void)
{
    const int32_t built = cm_day_number(2026, 12, 7);

    /* not set this boot: no, whatever it reads */
    TEST_ASSERT_FALSE(cm_clock_usable(false, 0, built));
    TEST_ASSERT_FALSE(cm_clock_usable(false, built + 100, built));
    /* set, and on or after the day the firmware was built */
    TEST_ASSERT_TRUE(cm_clock_usable(true, built, built));
    TEST_ASSERT_TRUE(cm_clock_usable(true, built + 4000, built));
    /* set to a day before the firmware existed: set wrong */
    TEST_ASSERT_FALSE(cm_clock_usable(true, built - 1, built));
    TEST_ASSERT_FALSE(cm_clock_usable(true, cm_day_number(2020, 1, 1), built));
    /* a build without a date has no floor: a set clock counts */
    TEST_ASSERT_TRUE(cm_clock_usable(true, cm_day_number(2020, 1, 1), 0));
}

static void test_time_seconds(void)
{
    /* the epoch, a known moment, and the last second of a leap day */
    TEST_ASSERT_TRUE(cm_time_seconds(1970, 1, 1, 0, 0, 0) == 0);
    TEST_ASSERT_TRUE(cm_time_seconds(1970, 1, 2, 0, 0, 1) == 86401);
    TEST_ASSERT_TRUE(cm_time_seconds(2026, 12, 8, 12, 0, 0) == 1796731200LL);
    TEST_ASSERT_TRUE(cm_time_seconds(2028, 2, 29, 23, 59, 59) + 1 ==
                     cm_time_seconds(2028, 3, 1, 0, 0, 0));
    /* 2100 is no leap year: February has 28 days */
    TEST_ASSERT_TRUE(cm_time_seconds(2100, 2, 28, 23, 59, 59) + 1 ==
                     cm_time_seconds(2100, 3, 1, 0, 0, 0));
    /* past 2038: no 32 bit wrap */
    TEST_ASSERT_TRUE(cm_time_seconds(2049, 12, 31, 23, 59, 59) > 2147483647LL);
}

static void test_dates_with_clock(void)
{
    const int64_t from = cm_time_seconds(2026, 11, 1, 0, 0, 0);
    const int64_t to = cm_time_seconds(2027, 2, 1, 23, 59, 59);
    const int64_t now = cm_time_seconds(2026, 12, 8, 12, 0, 0);

    /* valid now */
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_with_clock(0, now, from, to));
    /* both ends are valid moments; one second outside is not */
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_with_clock(0, from, from, to));
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_with_clock(0, to, from, to));
    TEST_ASSERT_EQUAL_HEX32(FLAG_FUTURE,
                            cm_dates_with_clock(0, from - 1, from, to));
    TEST_ASSERT_EQUAL_HEX32(FLAG_EXPIRED,
                            cm_dates_with_clock(0, to + 1, from, to));
    /* the library read the clock before the boot's first time sync (1970:
       "not valid yet") and the clock is right by now: its word is
       replaced, the certificate passes */
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_with_clock(FLAG_FUTURE, now, from,
                                                   to));
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_with_clock(FLAG_EXPIRED, now, from,
                                                   to));
    /* and the other way: the library said nothing, the clock says no */
    TEST_ASSERT_EQUAL_HEX32(FLAG_EXPIRED,
                            cm_dates_with_clock(FLAG_FUTURE, to + 86400, from,
                                                to));
    /* every other finding passes through untouched */
    TEST_ASSERT_EQUAL_HEX32(FLAG_NAME | FLAG_UNTRUST,
                            cm_dates_with_clock(
                                FLAG_NAME | FLAG_UNTRUST | FLAG_FUTURE, now,
                                from, to));
    TEST_ASSERT_EQUAL_HEX32(FLAG_NAME | FLAG_EXPIRED,
                            cm_dates_with_clock(FLAG_NAME, to + 1, from, to));
}

static void test_dates_without_clock(void)
{
    const int32_t built = cm_day_number(2026, 12, 7);
    const int32_t later = built + 60;
    const int32_t before = built - 1;

    /* the library measured against 1970: every certificate reads "not
       valid yet". That does not count. */
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_without_clock(FLAG_FUTURE, later,
                                                      built));
    /* nor does an "expired" it worked out (a clock that reads a wrong
       year): only the floor decides */
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_without_clock(FLAG_EXPIRED, later,
                                                      built));
    /* a certificate that ran out before the firmware was built is
       refused, whatever the library said about its dates */
    TEST_ASSERT_EQUAL_HEX32(FLAG_EXPIRED,
                            cm_dates_without_clock(0, before, built));
    TEST_ASSERT_EQUAL_HEX32(FLAG_EXPIRED,
                            cm_dates_without_clock(FLAG_FUTURE, before,
                                                   built));
    /* its last day is the build day itself: still good */
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_without_clock(FLAG_FUTURE, built,
                                                      built));
    /* no floor: no date is judged at all */
    TEST_ASSERT_EQUAL_HEX32(0, cm_dates_without_clock(
                                   FLAG_FUTURE | FLAG_EXPIRED, before, 0));
    /* every other finding passes through untouched */
    TEST_ASSERT_EQUAL_HEX32(FLAG_NAME | FLAG_UNTRUST,
                            cm_dates_without_clock(
                                FLAG_NAME | FLAG_UNTRUST | FLAG_FUTURE,
                                later, built));
    TEST_ASSERT_EQUAL_HEX32(FLAG_NAME | FLAG_EXPIRED,
                            cm_dates_without_clock(FLAG_NAME | FLAG_FUTURE,
                                                   before, built));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_day_numbers);
    RUN_TEST(test_build_day);
    RUN_TEST(test_clock_usable);
    RUN_TEST(test_time_seconds);
    RUN_TEST(test_dates_with_clock);
    RUN_TEST(test_dates_without_clock);
    RUN_TEST(test_set_names);
    RUN_TEST(test_part_mapping);
    RUN_TEST(test_legacy_field_mapping);
    RUN_TEST(test_pem_accepts_right_kinds);
    RUN_TEST(test_pem_rejects_wrong_kind);
    RUN_TEST(test_pem_rejects_binary_and_bounds);
    UNITY_END();
}
