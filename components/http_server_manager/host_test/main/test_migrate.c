/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/**
 * @file test_migrate.c
 * @brief The settings document from version 1 (the admin password in
 *        clear, `auth_password`) to version 2 (the switch alone), and the
 *        rule that a document brings no password any more.
 */
#include <string.h>

#include "cJSON.h"
#include "unity.h"

#include "http_server_manager_private.h"

static bool has(const cJSON *doc, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(doc, key) != NULL;
}

void test_migrate_v1_password_leaves_the_document(void)
{
    /* what a version 1 file holds: the switch and the password in clear */
    cJSON *doc = cJSON_Parse("{\"auth_enabled\":true,"
                             "\"auth_password\":\"hunter2 hunter2\"}");
    char clear[HSM_PW_MAX + 1] = "stale";

    TEST_ASSERT_NOT_NULL(doc);
    TEST_ASSERT_EQUAL(ESP_OK,
                      hsm_settings_migrate(1, doc, clear, sizeof(clear)));

    /* the caller gets the password to store it as a hash */
    TEST_ASSERT_EQUAL_STRING("hunter2 hunter2", clear);

    /* the document is version 2: the switch as it was, no password */
    TEST_ASSERT_FALSE(has(doc, "auth_password"));
    TEST_ASSERT_TRUE(cJSON_IsTrue(
        cJSON_GetObjectItemCaseSensitive(doc, "auth_enabled")));
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(doc));

    /* and it meets the rule of version 2 */
    TEST_ASSERT_EQUAL(ESP_OK, hsm_settings_check(doc, NULL, 0));

    /* a second pass (the power went before the file was written, the step
       runs again on a document that is already clean) changes nothing */
    TEST_ASSERT_EQUAL(ESP_OK,
                      hsm_settings_migrate(1, doc, clear, sizeof(clear)));
    TEST_ASSERT_EQUAL_STRING("", clear);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(doc));
    cJSON_Delete(doc);

    /* a dry run has no use for the password: it leaves the document all
       the same */
    doc = cJSON_Parse("{\"auth_enabled\":false,"
                      "\"auth_password\":\"pass\"}");
    TEST_ASSERT_EQUAL(ESP_OK, hsm_settings_migrate(1, doc, NULL, 0));
    TEST_ASSERT_FALSE(has(doc, "auth_password"));
    TEST_ASSERT_TRUE(cJSON_IsFalse(
        cJSON_GetObjectItemCaseSensitive(doc, "auth_enabled")));
    cJSON_Delete(doc);
}

void test_migrate_v1_without_a_password(void)
{
    static const char *const DOCS[] =
    {
        "{\"auth_enabled\":false,\"auth_password\":\"\"}",   /* the default */
        "{\"auth_enabled\":false}",
        "{}",
        "{\"auth_enabled\":true,\"auth_password\":7}",       /* not a string */
        "{\"auth_enabled\":true,\"auth_password\":null}",
    };

    for (size_t i = 0; i < sizeof(DOCS) / sizeof(DOCS[0]); i++)
    {
        cJSON *doc = cJSON_Parse(DOCS[i]);
        char clear[HSM_PW_MAX + 1] = "stale";

        TEST_ASSERT_NOT_NULL_MESSAGE(doc, DOCS[i]);
        TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
            hsm_settings_migrate(1, doc, clear, sizeof(clear)), DOCS[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("", clear, DOCS[i]);
        TEST_ASSERT_FALSE_MESSAGE(has(doc, "auth_password"), DOCS[i]);
        cJSON_Delete(doc);
    }
}

void test_migrate_v2_and_bad_arguments(void)
{
    char clear[8] = "stale";
    cJSON *doc = cJSON_Parse("{\"auth_enabled\":true}");

    /* a document of this version, or of a later one, is not touched */
    TEST_ASSERT_EQUAL(ESP_OK,
                      hsm_settings_migrate(2, doc, clear, sizeof(clear)));
    TEST_ASSERT_EQUAL_STRING("", clear);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(doc));
    TEST_ASSERT_EQUAL(ESP_OK,
                      hsm_settings_migrate(3, doc, clear, sizeof(clear)));
    cJSON_Delete(doc);

    /* a key a version 2 file must not have is left to the validation,
       not taken out by a step that has nothing to do */
    doc = cJSON_Parse("{\"auth_enabled\":true,\"auth_password\":\"x\"}");
    TEST_ASSERT_EQUAL(ESP_OK,
                      hsm_settings_migrate(2, doc, clear, sizeof(clear)));
    TEST_ASSERT_TRUE(has(doc, "auth_password"));
    cJSON_Delete(doc);

    /* no document */
    strcpy(clear, "stale");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      hsm_settings_migrate(1, NULL, clear, sizeof(clear)));
    TEST_ASSERT_EQUAL_STRING("", clear);

    /* a password that does not fit the caller's buffer: told, nothing of
       it is handed out, and it left the document all the same */
    doc = cJSON_Parse("{\"auth_enabled\":true,"
                      "\"auth_password\":\"12345678\"}");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE,
                      hsm_settings_migrate(1, doc, clear, sizeof(clear)));
    TEST_ASSERT_EQUAL_STRING("", clear);
    TEST_ASSERT_FALSE(has(doc, "auth_password"));
    cJSON_Delete(doc);

    /* one byte shorter fits */
    doc = cJSON_Parse("{\"auth_password\":\"1234567\"}");
    TEST_ASSERT_EQUAL(ESP_OK,
                      hsm_settings_migrate(1, doc, clear, sizeof(clear)));
    TEST_ASSERT_EQUAL_STRING("1234567", clear);
    cJSON_Delete(doc);
}

void test_settings_check_refuses_a_password(void)
{
    char err[96] = "";
    cJSON *doc = cJSON_Parse("{\"auth_enabled\":true}");

    TEST_ASSERT_EQUAL(ESP_OK, hsm_settings_check(doc, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("", err);
    cJSON_Delete(doc);

    /* a page of the old firmware, still in a browser's cache, sends the
       key empty with every save */
    doc = cJSON_Parse("{\"auth_enabled\":true,\"auth_password\":\"\"}");
    TEST_ASSERT_EQUAL(ESP_OK, hsm_settings_check(doc, err, sizeof(err)));
    cJSON_Delete(doc);

    /* a password in the document: refused, and the reason names the route
       that sets one today */
    doc = cJSON_Parse("{\"auth_enabled\":true,"
                      "\"auth_password\":\"hunter2 hunter2\"}");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      hsm_settings_check(doc, err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "/api/auth/password"));
    TEST_ASSERT_NULL(strstr(err, "hunter2"));

    /* no room for the reason: the verdict stands */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, hsm_settings_check(doc, NULL, 0));
    cJSON_Delete(doc);
}
