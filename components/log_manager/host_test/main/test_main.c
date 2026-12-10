/**
 * @file test_main.c
 * @brief Host test entry point for the log_manager pure cores: the crash
 *        ring, the matcher of a named line and the flush's question.
 */
#include "unity.h"

void test_garbage_header_is_invalid(void);
void test_reset_then_valid(void);
void test_append_and_read_roundtrip(void);
void test_wrap_keeps_newest(void);
void test_oversized_append_keeps_tail(void);
void test_read_into_small_buffer_gets_newest(void);
void test_header_tamper_detected(void);
void test_size_mismatch_invalid(void);
void test_tuning_guard_clobber_is_harmless(void);
void test_mute_the_named_line(void);
void test_mute_the_tag_is_whole(void);
void test_mute_the_text_after_the_tag_only(void);
void test_mute_what_is_no_log_line(void);
void test_flush_an_empty_queue_is_written(void);
void test_flush_waits_for_the_queue_and_the_line_in_hand(void);
void test_flush_does_not_wait_for_later_lines(void);
void test_flush_a_dropped_line_is_gone_the_one_in_hand_is_not(void);
void test_flush_the_numbers_wrap(void);

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_garbage_header_is_invalid);
    RUN_TEST(test_reset_then_valid);
    RUN_TEST(test_append_and_read_roundtrip);
    RUN_TEST(test_wrap_keeps_newest);
    RUN_TEST(test_oversized_append_keeps_tail);
    RUN_TEST(test_read_into_small_buffer_gets_newest);
    RUN_TEST(test_header_tamper_detected);
    RUN_TEST(test_size_mismatch_invalid);
    RUN_TEST(test_tuning_guard_clobber_is_harmless);
    RUN_TEST(test_mute_the_named_line);
    RUN_TEST(test_mute_the_tag_is_whole);
    RUN_TEST(test_mute_the_text_after_the_tag_only);
    RUN_TEST(test_mute_what_is_no_log_line);
    RUN_TEST(test_flush_an_empty_queue_is_written);
    RUN_TEST(test_flush_waits_for_the_queue_and_the_line_in_hand);
    RUN_TEST(test_flush_does_not_wait_for_later_lines);
    RUN_TEST(test_flush_a_dropped_line_is_gone_the_one_in_hand_is_not);
    RUN_TEST(test_flush_the_numbers_wrap);
    UNITY_END();
}
