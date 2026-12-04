/**
 * @file test_migrate.c
 * @brief Host tests for the settings migration of log_sinks (version 1 to
 *        2, 2026-12-04): `tcp_allow_lan`, who the tail server answers.
 */
#include <stdbool.h>
#include <stddef.h>

#include "unity.h"

#include "cJSON.h"

#include "log_sinks_private.h"

/* the migrated document's tcp_allow_lan: 1 true, 0 false, -1 not there */
static int lan_after(const char *json, uint32_t from)
{
    cJSON *doc = cJSON_Parse(json);
    const cJSON *lan = NULL;
    int out = -1;

    TEST_ASSERT_NOT_NULL(doc);
    TEST_ASSERT_EQUAL(ESP_OK, ls_settings_migrate(from, doc));
    lan = cJSON_GetObjectItemCaseSensitive(doc, "tcp_allow_lan");

    if (lan != NULL)
    {
        out = cJSON_IsTrue(lan) ? 1 : 0;
    }

    cJSON_Delete(doc);
    return out;
}

static void test_migrate_v1_a_tail_in_use_stays_open(void)
{
    /* the unit has the tail on: it answered every network, and it goes on
       doing so */
    TEST_ASSERT_EQUAL_INT(1, lan_after(
        "{\"tcp_enabled\":true,\"tcp_port\":5515,\"udp_enabled\":false,"
         "\"udp_host\":\"\",\"udp_port\":5514,\"ws_enabled\":true,"
         "\"file_enabled\":false,\"file_max_kb\":512,\"file_keep\":4,"
         "\"file_flush_s\":60,\"cli\":true}", 1));
}

static void test_migrate_v1_a_tail_that_is_off_gets_the_new_default(void)
{
    /* the factory document of version 1: nobody used the tail, and when
       it is switched on later it answers what a new unit's does */
    TEST_ASSERT_EQUAL_INT(0, lan_after(
        "{\"tcp_enabled\":false,\"tcp_port\":5515,\"udp_enabled\":false,"
         "\"udp_host\":\"\",\"udp_port\":5514,\"ws_enabled\":false,"
         "\"file_enabled\":false,\"file_max_kb\":512,\"file_keep\":4,"
         "\"file_flush_s\":60,\"cli\":true}", 1));
    /* a document without the switch at all reads as off */
    TEST_ASSERT_EQUAL_INT(0, lan_after("{}", 1));
}

static void test_migrate_keeps_a_value_that_is_there(void)
{
    /* a version 1 document that names the key (a backup edited by hand,
       a second pass after a power cut): its word stands */
    TEST_ASSERT_EQUAL_INT(0, lan_after(
        "{\"tcp_enabled\":true,\"tcp_allow_lan\":false}", 1));
    TEST_ASSERT_EQUAL_INT(1, lan_after(
        "{\"tcp_enabled\":false,\"tcp_allow_lan\":true}", 1));
}

static void test_migrate_v2_and_bad_arguments(void)
{
    cJSON *scalar = cJSON_Parse("7");

    /* the current version is left alone: a missing key is the schema's to
       fill with its default */
    TEST_ASSERT_EQUAL_INT(-1, lan_after("{\"tcp_enabled\":true}", 2));
    TEST_ASSERT_EQUAL_INT(1, lan_after(
        "{\"tcp_enabled\":false,\"tcp_allow_lan\":true}", 2));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, ls_settings_migrate(1, scalar));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, ls_settings_migrate(1, NULL));
    cJSON_Delete(scalar);
}

void run_migrate_tests(void)
{
    RUN_TEST(test_migrate_v1_a_tail_in_use_stays_open);
    RUN_TEST(test_migrate_v1_a_tail_that_is_off_gets_the_new_default);
    RUN_TEST(test_migrate_keeps_a_value_that_is_there);
    RUN_TEST(test_migrate_v2_and_bad_arguments);
}
