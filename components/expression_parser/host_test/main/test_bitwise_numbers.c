/**
 * @file test_bitwise_numbers.c
 * @brief Bitwise operators and shifts on values at or above 2^31, and
 *        malformed numbers.
 *
 * Bitwise operators and shifts used to cast both operands to (int). A
 * 4-byte range at or above 2^31, such as a 32-bit odometer or counter, or
 * (B0<<24)+.. with B0 >= 0x80, was then undefined behaviour in C: the
 * result was 0, INT_MIN or INT_MAX depending on the CPU. The cases below
 * are wrong under each of those.
 *
 * The number tokenizer skipped every digit and '.' after strtod() had read
 * one number, so "1.2.3" evaluated as 1.2 instead of failing.
 */
#include <math.h>
#include <stdio.h>

#include "unity.h"

#include "expression_parser.h"

/* 0xFF00F00F in B0..B3: 4278251535, above 2^31 */
static const uint8_t BIG[] = { 0xFF, 0x00, 0xF0, 0x0F };

static void expect(const char *expr, double expected)
{
    double result = 0;
    esp_err_t err = expression_parser_eval(expr, BIG, sizeof(BIG), 0,
                                           &result);

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, err, expr);

    if (fabs(result - expected) > 1e-6)
    {
        printf("%s: expected %.0f got %.0f\n", expr, expected, result);
        TEST_FAIL_MESSAGE(expr);
    }
}

static void expect_invalid(const char *expr)
{
    double result = 0;

    TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG,
                              expression_parser_eval(expr, BIG, sizeof(BIG),
                                                     0, &result),
                              expr);
}

/* ---- bitwise operators on a 32-bit range -------------------------------- */

static void test_range_reads_whole(void)
{
    expect("[B0:B3]", 4278251535.0);
}

static void test_mask_of_a_32_bit_range(void)
{
    expect("[B0:B3] & 255", 15.0);          /* low byte 0x0F */
}

static void test_shift_of_a_32_bit_range(void)
{
    expect("[B0:B3] >> 24", 255.0);         /* high byte 0xFF */
}

static void test_or_into_a_32_bit_range(void)
{
    expect("[B0:B3] | 0", 4278251535.0);
}

static void test_top_byte_shift_is_unsigned(void)
{
    /* the (Bn<<24)+.. counters in published profiles: B0 = 0xFF went
       negative */
    expect("(B0<<24)+(B1<<16)+(B2<<8)+B3", 4278251535.0);
    expect("1 << 31", 2147483648.0);
}

static void test_small_values_unchanged(void)
{
    expect("B3 & 15", 15.0);
    expect("B0 >> 4", 15.0);
    expect("(B0 >> 7) & 1", 1.0);
    expect("7.9 & 3", 3.0);                 /* fraction truncated */
    expect("-5 & 255", 251.0);              /* two's complement */
    expect("-16 >> 2", -4.0);               /* arithmetic shift */
}

static void test_out_of_range_shift_counts(void)
{
    expect("B0 << 64", 0.0);
    expect("B0 >> 70", 0.0);
    expect("-8 >> 64", -1.0);
    expect("B0 << (0-1)", 0.0);  /* "<< -1" is a syntax error, as 3*-2 is */
}

/* ---- numbers ------------------------------------------------------------ */

static void test_number_with_two_dots_is_rejected(void)
{
    expect_invalid("1.2.3");
    expect_invalid(".");
}

static void test_check_rejects_it_too(void)
{
    size_t max_byte = 0;

    /* expression_parser_check is what a profile upload validates with */
    TEST_ASSERT_NOT_EQUAL_MESSAGE(ESP_OK,
                                  expression_parser_check("B0 * 0.0.1",
                                                          &max_byte, NULL, 0),
                                  "\"B0 * 0.0.1\" passes the check");
}

static void test_good_numbers_still_parse(void)
{
    expect(".5 + 1.", 1.5);
    expect("0.25 * 4", 1.0);
    expect_invalid("1e3");                  /* no exponent, as legacy */
    expect_invalid("0x10");                 /* no hex literals, as legacy */
}

void run_bitwise_numbers_tests(void)
{
    RUN_TEST(test_range_reads_whole);
    RUN_TEST(test_mask_of_a_32_bit_range);
    RUN_TEST(test_shift_of_a_32_bit_range);
    RUN_TEST(test_or_into_a_32_bit_range);
    RUN_TEST(test_top_byte_shift_is_unsigned);
    RUN_TEST(test_small_values_unchanged);
    RUN_TEST(test_out_of_range_shift_counts);
    RUN_TEST(test_number_with_two_dots_is_rejected);
    RUN_TEST(test_check_rejects_it_too);
    RUN_TEST(test_good_numbers_still_parse);
}
