/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/**
 * @file test_tls.c
 * @brief The parts of HTTPS that need no device (2026-12-05): when a
 *        request in clear is sent on to https, the address it is sent to,
 *        the fingerprint as text, and the names a certificate may hold.
 */
#include <string.h>

#include "unity.h"

#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

void test_tls_when_a_request_in_clear_is_sent_on(void)
{
    /* the one case: the owner wants it, the HTTPS server runs, the request
       came in clear, and from the home network or the VPN */
    TEST_ASSERT_TRUE(hsm_tls_redirects(true, true, false, false));

    /* the setting is `serve`: nothing is sent on, wherever it comes from */
    TEST_ASSERT_FALSE(hsm_tls_redirects(false, true, false, false));
    TEST_ASSERT_FALSE(hsm_tls_redirects(false, true, false, true));

    /* no HTTPS server to send the client to (off, or it did not start):
       a redirect would lock the owner out */
    TEST_ASSERT_FALSE(hsm_tls_redirects(true, false, false, false));

    /* a request that is encrypted already */
    TEST_ASSERT_FALSE(hsm_tls_redirects(true, true, true, false));

    /* the unit itself, its own access point, the USB link: served in
       clear whatever the setting says */
    TEST_ASSERT_FALSE(hsm_tls_redirects(true, true, false, true));
    TEST_ASSERT_FALSE(hsm_tls_redirects(true, true, true, true));
}

static const char *location(const char *host, const char *uri, uint16_t port)
{
    static char out[160];

    return hsm_tls_location(host, uri, port, out, sizeof(out)) ? out : NULL;
}

void test_tls_location_from_the_host_header(void)
{
    /* the same host and the same target, the scheme changed */
    TEST_ASSERT_EQUAL_STRING("https://192.168.1.50/api/status",
                             location("192.168.1.50", "/api/status", 443));
    TEST_ASSERT_EQUAL_STRING("https://wican_0123456789ab.local/",
                             location("wican_0123456789ab.local", "/", 443));
    /* the query travels with it */
    TEST_ASSERT_EQUAL_STRING(
        "https://wican.lan/api/fs/list?path=/sd&x=1",
        location("wican.lan", "/api/fs/list?path=/sd&x=1", 443));

    /* the port of the server in clear is dropped, whatever it was */
    TEST_ASSERT_EQUAL_STRING("https://192.168.1.50/x",
                             location("192.168.1.50:80", "/x", 443));
    TEST_ASSERT_EQUAL_STRING("https://192.168.1.50/x",
                             location("192.168.1.50:8080", "/x", 443));

    /* an HTTPS port that is not the scheme's own is named */
    TEST_ASSERT_EQUAL_STRING("https://192.168.1.50:8443/x",
                             location("192.168.1.50:80", "/x", 8443));

    /* an IPv6 address keeps its brackets */
    TEST_ASSERT_EQUAL_STRING("https://[fd00::1]/x",
                             location("[fd00::1]", "/x", 443));
    TEST_ASSERT_EQUAL_STRING("https://[fd00::1]/x",
                             location("[fd00::1]:80", "/x", 443));
    TEST_ASSERT_EQUAL_STRING("https://[::ffff:10.0.0.1]:8443/x",
                             location("[::ffff:10.0.0.1]", "/x", 8443));

    /* a target that is no path goes to the page */
    TEST_ASSERT_EQUAL_STRING("https://wican.lan/",
                             location("wican.lan", "*", 443));
    TEST_ASSERT_EQUAL_STRING(
        "https://wican.lan/",
        location("wican.lan", "http://other.example/x", 443));
}

void test_tls_location_refuses_what_is_no_host(void)
{
    char small[16];

    /* nothing a header is built from */
    TEST_ASSERT_NULL(location("", "/x", 443));
    TEST_ASSERT_NULL(location("a b", "/x", 443));
    TEST_ASSERT_NULL(location("host/evil", "/x", 443));
    TEST_ASSERT_NULL(location("host\r\nSet-Cookie: x=1", "/x", 443));
    TEST_ASSERT_NULL(location("user@host", "/x", 443));
    TEST_ASSERT_NULL(location("host:", "/x", 443));
    TEST_ASSERT_NULL(location("host:80a", "/x", 443));
    TEST_ASSERT_NULL(location("host:80:81", "/x", 443));
    TEST_ASSERT_NULL(location("[fd00::1", "/x", 443));
    TEST_ASSERT_NULL(location("[]", "/x", 443));
    TEST_ASSERT_NULL(location("[fd00::1]x", "/x", 443));
    TEST_ASSERT_NULL(location("[fe80::1%wlan0]", "/x", 443));

    /* a target with a blank or a control character */
    TEST_ASSERT_NULL(location("wican.lan", "/a b", 443));
    TEST_ASSERT_NULL(location("wican.lan", "/a\r\nX: y", 443));
    TEST_ASSERT_NULL(location("wican.lan", "/a\x7f", 443));

    /* no room for the whole address: nothing, never a part of it */
    TEST_ASSERT_FALSE(hsm_tls_location("wican.lan", "/a/long/path", 443,
                                       small, sizeof(small)));
    TEST_ASSERT_TRUE(hsm_tls_location("a.b", "/x", 443, small,
                                      sizeof(small)));
    TEST_ASSERT_EQUAL_STRING("https://a.b/x", small);

    TEST_ASSERT_FALSE(hsm_tls_location(NULL, "/x", 443, small, sizeof(small)));
    TEST_ASSERT_FALSE(hsm_tls_location("a.b", NULL, 443, small, sizeof(small)));
    TEST_ASSERT_FALSE(hsm_tls_location("a.b", "/x", 443, NULL, 16));
    TEST_ASSERT_FALSE(hsm_tls_location("a.b", "/x", 443, small, 0));
}

void test_tls_fingerprint_as_people_compare_it(void)
{
    uint8_t sha[HSM_SHA256_LEN];
    char text[HSM_TLS_FP_TEXT];

    for (size_t i = 0; i < sizeof(sha); i++)
    {
        sha[i] = (uint8_t)(i * 9 + 1);
    }

    memset(text, 'x', sizeof(text));
    hsm_tls_fingerprint_text(sha, text);

    /* 32 pairs with 31 colons, and the end */
    TEST_ASSERT_EQUAL(95, strlen(text));
    TEST_ASSERT_EQUAL_STRING_LEN("01:0A:13:1C:25:", text, 15);
    TEST_ASSERT_EQUAL_STRING(":18", text + 92); /* 31 * 9 + 1 = 280 = 0x118 */

    for (size_t i = 2; i < 95; i += 3)
    {
        TEST_ASSERT_EQUAL(':', text[i]);
    }

    memset(sha, 0xFF, sizeof(sha));
    hsm_tls_fingerprint_text(sha, text);
    TEST_ASSERT_EQUAL_STRING_LEN("FF:FF:FF", text, 8);
}

void test_tls_an_address_among_the_names(void)
{
    uint8_t ip[4];

    TEST_ASSERT_TRUE(hsm_tls_ip4("192.168.80.1", ip));
    TEST_ASSERT_EQUAL_UINT8(192, ip[0]);
    TEST_ASSERT_EQUAL_UINT8(168, ip[1]);
    TEST_ASSERT_EQUAL_UINT8(80, ip[2]);
    TEST_ASSERT_EQUAL_UINT8(1, ip[3]);
    TEST_ASSERT_TRUE(hsm_tls_ip4("0.0.0.0", ip));
    TEST_ASSERT_TRUE(hsm_tls_ip4("255.255.255.255", ip));

    /* everything else is a name */
    TEST_ASSERT_FALSE(hsm_tls_ip4("wican.local", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4("192.168.80", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4("192.168.80.1.2", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4("192.168.80.256", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4("192.168..1", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4("192.168.80.1 ", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4("1921.168.80.1", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4("", ip));
    TEST_ASSERT_FALSE(hsm_tls_ip4(NULL, ip));
}

void test_tls_names_a_certificate_may_hold(void)
{
    char longest[HSM_TLS_NAME_MAX + 2];

    TEST_ASSERT_TRUE(hsm_tls_name_ok("wican_0123456789ab"));
    TEST_ASSERT_TRUE(hsm_tls_name_ok("wican_0123456789ab.local"));
    TEST_ASSERT_TRUE(hsm_tls_name_ok("192.168.80.1"));
    TEST_ASSERT_TRUE(hsm_tls_name_ok("my-car.lan"));

    /* what would end a name in the certificate's subject, or is no name */
    TEST_ASSERT_FALSE(hsm_tls_name_ok(""));
    TEST_ASSERT_FALSE(hsm_tls_name_ok(NULL));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("a,O=Somebody"));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("a=b"));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("a b"));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("*.local"));
    TEST_ASSERT_FALSE(hsm_tls_name_ok(".local"));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("local."));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("-a"));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("a-"));
    TEST_ASSERT_FALSE(hsm_tls_name_ok("fd00::1"));

    memset(longest, 'a', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = '\0';
    TEST_ASSERT_FALSE(hsm_tls_name_ok(longest));  /* one over */
    longest[HSM_TLS_NAME_MAX] = '\0';
    TEST_ASSERT_TRUE(hsm_tls_name_ok(longest));   /* the most */
}
