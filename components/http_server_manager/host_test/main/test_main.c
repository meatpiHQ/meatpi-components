/**
 * @file test_main.c
 * @brief Host test entry point for http_server_manager match logic.
 */
#include "unity.h"

void test_normalize_strips_query_and_fragment(void);
void test_normalize_root_maps_to_index(void);
void test_normalize_rejects_traversal(void);
void test_normalize_rejects_overlong(void);
void test_resolve_exact_embedded_first_table_wins(void);
void test_resolve_exact_fs_path(void);
void test_resolve_prefix_joins_remainder(void);
void test_resolve_prefix_requires_remainder(void);
void test_resolve_second_table_reachable(void);
void test_resolve_no_match_is_null(void);
void test_mime_inference(void);
void test_auth_open_when_no_password(void);
void test_auth_missing_credentials_rejected(void);
void test_auth_basic_any_username(void);
void test_auth_basic_garbage_rejected(void);
void test_auth_bearer(void);
void test_auth_cookie(void);
void test_audit_accounts_the_deltas_to_the_route(void);
void test_audit_index_past_the_table_is_the_catch_all(void);
void test_audit_survives_a_counter_wrap(void);
void test_audit_ignores_bad_arguments(void);
void test_token_format(void);
void test_token_name_rule(void);
void test_token_table_by_name_and_hash(void);
void test_token_table_full(void);
void test_token_query_value_is_decoded(void);
void test_auth_scan_hands_over_every_secret(void);
void test_route_path_of_an_origin_form_target(void);
void test_route_path_of_an_absolute_target(void);
void test_route_path_none(void);
void test_route_exact_path_and_method(void);
void test_route_the_length_given_is_the_path(void);
void test_route_first_registered_wins(void);
void test_route_wildcard_and_optional_character(void);
void test_route_any_method(void);
void test_route_behind_the_table(void);
void test_route_empty_table_and_bad_arguments(void);
void test_route_taken_by_an_earlier_route(void);

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_normalize_strips_query_and_fragment);
    RUN_TEST(test_normalize_root_maps_to_index);
    RUN_TEST(test_normalize_rejects_traversal);
    RUN_TEST(test_normalize_rejects_overlong);
    RUN_TEST(test_resolve_exact_embedded_first_table_wins);
    RUN_TEST(test_resolve_exact_fs_path);
    RUN_TEST(test_resolve_prefix_joins_remainder);
    RUN_TEST(test_resolve_prefix_requires_remainder);
    RUN_TEST(test_resolve_second_table_reachable);
    RUN_TEST(test_resolve_no_match_is_null);
    RUN_TEST(test_mime_inference);
    RUN_TEST(test_auth_open_when_no_password);
    RUN_TEST(test_auth_missing_credentials_rejected);
    RUN_TEST(test_auth_basic_any_username);
    RUN_TEST(test_auth_basic_garbage_rejected);
    RUN_TEST(test_auth_bearer);
    RUN_TEST(test_auth_cookie);
    RUN_TEST(test_audit_accounts_the_deltas_to_the_route);
    RUN_TEST(test_audit_index_past_the_table_is_the_catch_all);
    RUN_TEST(test_audit_survives_a_counter_wrap);
    RUN_TEST(test_audit_ignores_bad_arguments);
    RUN_TEST(test_token_format);
    RUN_TEST(test_token_name_rule);
    RUN_TEST(test_token_table_by_name_and_hash);
    RUN_TEST(test_token_table_full);
    RUN_TEST(test_token_query_value_is_decoded);
    RUN_TEST(test_auth_scan_hands_over_every_secret);
    RUN_TEST(test_route_path_of_an_origin_form_target);
    RUN_TEST(test_route_path_of_an_absolute_target);
    RUN_TEST(test_route_path_none);
    RUN_TEST(test_route_exact_path_and_method);
    RUN_TEST(test_route_the_length_given_is_the_path);
    RUN_TEST(test_route_first_registered_wins);
    RUN_TEST(test_route_wildcard_and_optional_character);
    RUN_TEST(test_route_any_method);
    RUN_TEST(test_route_behind_the_table);
    RUN_TEST(test_route_empty_table_and_bad_arguments);
    RUN_TEST(test_route_taken_by_an_earlier_route);
    UNITY_END();
}
