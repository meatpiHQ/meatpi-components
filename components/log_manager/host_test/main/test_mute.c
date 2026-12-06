/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/**
 * @file test_mute.c
 * @brief The matcher behind log_manager_mute() (2026-12-05): is a formatted
 *        line the one a component named, by its tag (whole) and a part of
 *        its text?
 */
#include <string.h>

#include "unity.h"

#include "log_manager_private.h"

static bool is(const char *line, const char *tag, const char *text)
{
    return lm_line_is(line, strlen(line), tag, text);
}

void test_mute_the_named_line(void)
{
    /* the lines a handshake that a client broke off leaves, as the stacks
       write them */
    TEST_ASSERT_TRUE(is("E (725201) esp-tls-mbedtls: mbedtls_ssl_handshake "
                        "returned -0x7200\n",
                        "esp-tls-mbedtls", "mbedtls_ssl_handshake returned"));
    TEST_ASSERT_TRUE(is("E (725202) esp_https_server: "
                        "esp_tls_create_server_session failed, 0x7200\n",
                        "esp_https_server",
                        "esp_tls_create_server_session failed"));
    TEST_ASSERT_TRUE(is("E (725204) httpd: httpd_accept_conn: session "
                        "creation failed\n",
                        "httpd", "session creation failed"));
    TEST_ASSERT_TRUE(is("W (725204) httpd: httpd_server: error accepting new "
                        "connection\n",
                        "httpd", "error accepting new connection"));

    /* with the colour a console build puts around a line */
    TEST_ASSERT_TRUE(is("\033[0;31mE (725204) httpd: httpd_accept_conn: "
                        "session creation failed\033[0m\n",
                        "httpd", "session creation failed"));

    /* a time that is a clock, not a count */
    TEST_ASSERT_TRUE(is("E (12:34:56.789) httpd: session creation failed\n",
                        "httpd", "session creation failed"));

    /* the text is a part of what the line says: its start, its end */
    TEST_ASSERT_TRUE(is("E (1) httpd: session creation failed\n", "httpd",
                        "session"));
    TEST_ASSERT_TRUE(is("E (1) httpd: session creation failed", "httpd",
                        "failed"));
}

void test_mute_the_tag_is_whole(void)
{
    /* another stack whose tag starts the same way keeps its lines */
    TEST_ASSERT_FALSE(is("E (1) httpd_txrx: session creation failed\n",
                         "httpd", "session creation failed"));
    TEST_ASSERT_FALSE(is("E (1) http: session creation failed\n", "httpd",
                         "session creation failed"));
    TEST_ASSERT_FALSE(is("E (1) xhttpd: session creation failed\n", "httpd",
                         "session creation failed"));

    /* the same text under another tag */
    TEST_ASSERT_FALSE(is("E (1) mqtt_client: mbedtls_ssl_handshake returned "
                         "-0x7200\n",
                         "esp-tls-mbedtls", "mbedtls_ssl_handshake returned"));
}

void test_mute_the_text_after_the_tag_only(void)
{
    /* the tag's own letters are no text of the line */
    TEST_ASSERT_FALSE(is("E (1) httpd: something else\n", "httpd", "httpd"));
    TEST_ASSERT_FALSE(is("E (1) httpd: something else\n", "httpd", "(1)"));

    /* another line of the named tag */
    TEST_ASSERT_FALSE(is("E (1) httpd: error in setsockopt SO_KEEPALIVE "
                         "(9)\n",
                         "httpd", "session creation failed"));

    /* a text that would only fit past the end */
    TEST_ASSERT_FALSE(is("E (1) httpd: session creation fail", "httpd",
                         "session creation failed"));

    /* only as much of the line as the caller says there is */
    TEST_ASSERT_FALSE(lm_line_is("E (1) httpd: session creation failed\n", 20,
                                 "httpd", "session creation failed"));
}

void test_mute_what_is_no_log_line(void)
{
    TEST_ASSERT_FALSE(is("", "httpd", "x"));
    TEST_ASSERT_FALSE(is("session creation failed\n", "httpd",
                         "session creation failed"));
    TEST_ASSERT_FALSE(is("E (1 httpd: session creation failed\n", "httpd",
                         "session creation failed"));
    TEST_ASSERT_FALSE(is("E (1)httpd: session creation failed\n", "httpd",
                         "session creation failed"));
    TEST_ASSERT_FALSE(is("\033[0;31m", "httpd", "x"));

    /* nothing named */
    TEST_ASSERT_FALSE(is("E (1) httpd: x\n", "", "x"));
    TEST_ASSERT_FALSE(is("E (1) httpd: x\n", "httpd", ""));
    TEST_ASSERT_FALSE(lm_line_is(NULL, 5, "httpd", "x"));
    TEST_ASSERT_FALSE(lm_line_is("E (1) httpd: x\n", 15, NULL, "x"));
    TEST_ASSERT_FALSE(lm_line_is("E (1) httpd: x\n", 15, "httpd", NULL));
}
