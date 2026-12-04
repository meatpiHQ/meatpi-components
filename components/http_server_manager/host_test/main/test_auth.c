/**
 * @file test_auth.c
 * @brief Host tests for what a request presents and where it comes from
 *        (http_server_manager_auth.c): the secret of an Authorization
 *        header, the cookies of a name, the rule for a new password, a
 *        client address as text, and the cross-site rule (2026-12-04; until
 *        then this file tested the comparison with a password in clear).
 */
#include <string.h>

#include "unity.h"

#include "http_server_manager_private.h"

/* base64("user:secret99") = dXNlcjpzZWNyZXQ5OQ== */
#define BASIC_GOOD "Basic dXNlcjpzZWNyZXQ5OQ=="
/* base64(":secret99") = OnNlY3JldDk5 (empty username) */
#define BASIC_NOUSER "Basic OnNlY3JldDk5"

void test_auth_header_bearer_and_basic(void)
{
    char out[80];

    TEST_ASSERT_TRUE(hsm_auth_header_secret("Bearer secret99", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("secret99", out);

    /* any user name, the password part is the secret */
    TEST_ASSERT_TRUE(hsm_auth_header_secret(BASIC_GOOD, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("secret99", out);
    TEST_ASSERT_TRUE(hsm_auth_header_secret(BASIC_NOUSER, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("secret99", out);

    /* a colon inside the password belongs to it: base64("u:a:b") */
    TEST_ASSERT_TRUE(hsm_auth_header_secret("Basic dTphOmI=", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("a:b", out);
}

void test_auth_header_nothing_presented(void)
{
    char out[16];

    TEST_ASSERT_FALSE(hsm_auth_header_secret(NULL, out, sizeof(out)));
    TEST_ASSERT_FALSE(hsm_auth_header_secret("", out, sizeof(out)));
    TEST_ASSERT_FALSE(hsm_auth_header_secret("Bearer ", out, sizeof(out)));
    TEST_ASSERT_FALSE(hsm_auth_header_secret("Digest abc", out, sizeof(out)));
    TEST_ASSERT_FALSE(hsm_auth_header_secret("bearer secret99", out, sizeof(out)));
    TEST_ASSERT_FALSE(hsm_auth_header_secret("Basic !!!not-base64!!!", out,
                                             sizeof(out)));
    /* no colon in the decoded credentials: base64("secret99") */
    TEST_ASSERT_FALSE(hsm_auth_header_secret("Basic c2VjcmV0OTk=", out,
                                             sizeof(out)));
    /* an empty password part: base64("user:") */
    TEST_ASSERT_FALSE(hsm_auth_header_secret("Basic dXNlcjo=", out, sizeof(out)));
    /* a secret that does not fit is no secret, and nothing is cut short */
    TEST_ASSERT_FALSE(hsm_auth_header_secret("Bearer 0123456789abcdef", out,
                                             sizeof(out)));
    TEST_ASSERT_TRUE(hsm_auth_header_secret("Bearer 0123456789abcde", out,
                                            sizeof(out)));
    TEST_ASSERT_FALSE(hsm_auth_header_secret("Bearer x", NULL, 0));
}

void test_auth_cookies_by_name(void)
{
    char out[40];
    const char *hdr = "theme=dark; wican_session=aa11; x=1; wican_session=bb22";
    const char *cur = hdr;

    TEST_ASSERT_TRUE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("aa11", out);
    TEST_ASSERT_TRUE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("bb22", out);
    TEST_ASSERT_FALSE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));

    /* alone in the header, and without the blank a browser puts */
    cur = "wican_session=cc33";
    TEST_ASSERT_TRUE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("cc33", out);
    cur = "a=b;wican_session=dd44;c=d";
    TEST_ASSERT_TRUE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("dd44", out);

    /* a name that only ends like it, or only starts like it, is another */
    cur = "xwican_session=ee55; wican_session2=ff66; wican_sessio=0";
    TEST_ASSERT_FALSE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));

    /* an empty value is a value; one that does not fit is skipped */
    cur = "wican_session=";
    TEST_ASSERT_TRUE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("", out);
    cur = "wican_session=0123456789012345678901234567890123456789; "
          "wican_session=short";
    TEST_ASSERT_TRUE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("short", out);

    cur = NULL;
    TEST_ASSERT_FALSE(hsm_cookie_next(&cur, "wican_session", out, sizeof(out)));
    TEST_ASSERT_FALSE(hsm_cookie_next(NULL, "wican_session", out, sizeof(out)));
}

void test_auth_flat_compare(void)
{
    static const uint8_t A[4] = { 1, 2, 3, 4 };
    static const uint8_t B[4] = { 1, 2, 3, 4 };
    static const uint8_t C[4] = { 9, 2, 3, 4 };
    static const uint8_t D[4] = { 1, 2, 3, 5 };

    TEST_ASSERT_TRUE(hsm_flat_equal(A, B, 4));
    TEST_ASSERT_FALSE(hsm_flat_equal(A, C, 4));
    TEST_ASSERT_FALSE(hsm_flat_equal(A, D, 4));
    TEST_ASSERT_TRUE(hsm_flat_equal(A, D, 3));
    TEST_ASSERT_TRUE(hsm_flat_equal(A, C, 0));
}

void test_auth_what_the_device_asks(void)
{
    /* the owner's choice: open until the switch is on AND a password is
       stored (a switch without a password must not lock anybody out) */
    TEST_ASSERT_EQUAL(HSM_ASK_NOTHING, hsm_ask(false, false, false));
    TEST_ASSERT_EQUAL(HSM_ASK_NOTHING, hsm_ask(false, true, false));
    TEST_ASSERT_EQUAL(HSM_ASK_NOTHING, hsm_ask(false, false, true));
    TEST_ASSERT_EQUAL(HSM_ASK_CREDENTIAL, hsm_ask(false, true, true));

    /* mandatory: the switch has no say. A stored password is asked for,
       and without one the device waits for the first */
    TEST_ASSERT_EQUAL(HSM_ASK_CREDENTIAL, hsm_ask(true, false, true));
    TEST_ASSERT_EQUAL(HSM_ASK_CREDENTIAL, hsm_ask(true, true, true));
    TEST_ASSERT_EQUAL(HSM_ASK_FIRST, hsm_ask(true, false, false));
    TEST_ASSERT_EQUAL(HSM_ASK_FIRST, hsm_ask(true, true, false));
}

void test_auth_the_setup_window(void)
{
    /* only the routes under the prefix; the prefix ends with its slash */
    TEST_ASSERT_TRUE(hsm_only_passes("/api/setup/", "/api/setup/state"));
    TEST_ASSERT_TRUE(hsm_only_passes("/api/setup/", "/api/setup/passwords"));
    TEST_ASSERT_TRUE(hsm_only_passes("/api/setup/", "/api/setup/"));
    TEST_ASSERT_FALSE(hsm_only_passes("/api/setup/", "/api/setup"));
    TEST_ASSERT_FALSE(hsm_only_passes("/api/setup/", "/api/setups/state"));
    TEST_ASSERT_FALSE(hsm_only_passes("/api/setup/", "/api/settings"));
    TEST_ASSERT_FALSE(hsm_only_passes("/api/setup/", "/api/auth/password"));
    TEST_ASSERT_FALSE(hsm_only_passes("/api/setup/", "/ws/cli"));
    TEST_ASSERT_FALSE(hsm_only_passes("/api/setup/", ""));

    /* no prefix, no route: nothing passes by this rule */
    TEST_ASSERT_FALSE(hsm_only_passes(NULL, "/api/setup/state"));
    TEST_ASSERT_FALSE(hsm_only_passes("", "/api/setup/state"));
    TEST_ASSERT_FALSE(hsm_only_passes("/api/setup/", NULL));
}

void test_auth_new_password_rule(void)
{
    char longest[HSM_PW_MAX + 2];

    TEST_ASSERT_NULL(hsm_password_rule("12345678"));
    TEST_ASSERT_NULL(hsm_password_rule("correct horse battery staple"));
    TEST_ASSERT_NULL(hsm_password_rule("p\xC3\xA4ssw\xC3\xB6rt")); /* UTF-8 */
    TEST_ASSERT_NOT_NULL(hsm_password_rule(NULL));
    TEST_ASSERT_NOT_NULL(hsm_password_rule(""));
    TEST_ASSERT_NOT_NULL(hsm_password_rule("1234567"));
    TEST_ASSERT_NOT_NULL(hsm_password_rule("1234567\n"));
    TEST_ASSERT_NOT_NULL(hsm_password_rule("tab\tinside1"));
    TEST_ASSERT_NOT_NULL(hsm_password_rule("del\x7Finside1"));

    memset(longest, 'a', sizeof(longest));
    longest[HSM_PW_MAX] = '\0';
    TEST_ASSERT_NULL(hsm_password_rule(longest));
    longest[HSM_PW_MAX] = 'a';
    longest[HSM_PW_MAX + 1] = '\0';
    TEST_ASSERT_NOT_NULL(hsm_password_rule(longest));
}

void test_auth_address_as_text(void)
{
    static const uint8_t V4[HSM_ADDR_LEN] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 80, 2 };
    static const uint8_t V6[HSM_ADDR_LEN] =
        { 0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1A, 0, 0, 0, 0, 0xAB, 0xCD };
    char out[HSM_ADDR_TEXT];

    hsm_addr_text(V4, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("192.168.80.2", out);
    hsm_addr_text(V6, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("fe80:0:0:0:21a:0:0:abcd", out);
}

/* the link credential is taken only from the unit itself (item A7) */
void test_auth_the_unit_itself(void)
{
    static const uint8_t LOOP4[HSM_ADDR_LEN] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 127, 0, 0, 1 };
    static const uint8_t LOOP4_NET[HSM_ADDR_LEN] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 127, 200, 3, 9 };
    static const uint8_t LOOP6[HSM_ADDR_LEN] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    static const uint8_t AP_CLIENT[HSM_ADDR_LEN] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 0, 11 };
    static const uint8_t ALMOST4[HSM_ADDR_LEN] =
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 128, 0, 0, 1 };
    /* 127 in the last group of an IPv6 address is no loopback */
    static const uint8_t V6_127[HSM_ADDR_LEN] =
        { 0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 127, 0, 0, 1 };
    static const uint8_t UNSET[HSM_ADDR_LEN] = { 0 };

    TEST_ASSERT_TRUE(hsm_addr_is_loopback(LOOP4));
    TEST_ASSERT_TRUE(hsm_addr_is_loopback(LOOP4_NET));
    TEST_ASSERT_TRUE(hsm_addr_is_loopback(LOOP6));
    TEST_ASSERT_FALSE(hsm_addr_is_loopback(AP_CLIENT));
    TEST_ASSERT_FALSE(hsm_addr_is_loopback(ALMOST4));
    TEST_ASSERT_FALSE(hsm_addr_is_loopback(V6_127));
    /* an address that could not be read (all zero) is not the unit */
    TEST_ASSERT_FALSE(hsm_addr_is_loopback(UNSET));
    TEST_ASSERT_FALSE(hsm_addr_is_loopback(NULL));
}

void test_site_origin_names_this_host(void)
{
    TEST_ASSERT_TRUE(hsm_site_same("http://192.168.80.1", "192.168.80.1", NULL));
    TEST_ASSERT_TRUE(hsm_site_same("http://wican.local", "WiCAN.local", NULL));
    /* the scheme's own port, said or not */
    TEST_ASSERT_TRUE(hsm_site_same("http://192.168.80.1", "192.168.80.1:80", NULL));
    TEST_ASSERT_TRUE(hsm_site_same("http://192.168.80.1:80", "192.168.80.1", NULL));
    TEST_ASSERT_TRUE(hsm_site_same("https://wican.example", "wican.example:443", NULL));
    TEST_ASSERT_TRUE(hsm_site_same("http://10.0.0.5:8080", "10.0.0.5:8080", NULL));
    TEST_ASSERT_TRUE(hsm_site_same("http://[fd00::1]", "[fd00::1]", NULL));
    TEST_ASSERT_TRUE(hsm_site_same("http://[fd00::1]:8080", "[fd00::1]:8080", NULL));

    /* another host, another port, a name that only starts the same */
    TEST_ASSERT_FALSE(hsm_site_same("http://evil.example", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.1:8080", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.1", "192.168.80.1:8080", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.1.evil.example", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.10", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("https://192.168.80.1", "192.168.80.1:80", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://[fd00::1]", "[fd00::2]", NULL));

    /* no origin at all: a sandboxed frame, a file, a missing header */
    TEST_ASSERT_FALSE(hsm_site_same("null", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("192.168.80.1", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("ftp://192.168.80.1", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.1:", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.1:x", "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same(NULL, "192.168.80.1", NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.1", NULL, NULL));
    TEST_ASSERT_FALSE(hsm_site_same("http://192.168.80.1", "", NULL));
}

void test_site_behind_a_reverse_proxy(void)
{
    /* the proxy asks its upstream by another name and says which name the
       browser used */
    TEST_ASSERT_TRUE(hsm_site_same("https://car.example", "10.0.0.5",
                                   "car.example"));
    TEST_ASSERT_TRUE(hsm_site_same("https://car.example", "10.0.0.5",
                                   " car.example, inner.lan"));
    TEST_ASSERT_TRUE(hsm_site_same("https://car.example:8443", "10.0.0.5",
                                   "car.example:8443"));
    TEST_ASSERT_FALSE(hsm_site_same("https://evil.example", "10.0.0.5",
                                    "car.example"));
    /* only the first name counts */
    TEST_ASSERT_FALSE(hsm_site_same("https://inner.lan", "10.0.0.5",
                                    "car.example, inner.lan"));
}

void test_site_rule(void)
{
    hsm_site_req_t r;

    /* a client that is no browser sends neither header: everything passes */
    memset(&r, 0, sizeof(r));
    r.changes = true;
    r.route = true;
    r.host = "192.168.80.1";
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));

    /* the page's own request */
    r.origin = "http://192.168.80.1";
    r.fetch_site = "same-origin";
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));

    /* another site's form or script: refused by its Origin, and by what
       the browser says about it, each alone */
    r.origin = "http://evil.example";
    r.fetch_site = NULL;
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));
    r.origin = NULL;
    r.fetch_site = "cross-site";
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));
    r.fetch_site = "same-site";
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));
    r.origin = "null";
    r.fetch_site = NULL;
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));

    /* a read of a route from another site's page (an image tag) */
    memset(&r, 0, sizeof(r));
    r.route = true;
    r.host = "192.168.80.1";
    r.fetch_site = "cross-site";
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));
    /* typed into the address bar, or a bookmark */
    r.fetch_site = "none";
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));
    /* a read with a foreign Origin and no word of the browser: a read
       changes nothing, it is left to the password */
    r.fetch_site = NULL;
    r.origin = "http://evil.example";
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));

    /* the page itself may be opened from a link on another site */
    memset(&r, 0, sizeof(r));
    r.host = "192.168.80.1";
    r.fetch_site = "cross-site";
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));

    /* behind a reverse proxy that speaks https and hands on neither the
       browser's Host nor an X-Forwarded-Host, the names never match: the
       browser's own word decides, for a change and for a WebSocket */
    memset(&r, 0, sizeof(r));
    r.changes = true;
    r.route = true;
    r.host = "10.0.0.7";
    r.origin = "https://wican.example.org";
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));
    r.fetch_site = "same-origin";
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));
    r.changes = false;
    r.websocket = true;
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));
    r.fetch_site = "cross-site";
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));
    /* a word the rule does not know vouches for nothing */
    r.fetch_site = "same-origin-ish";
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));

    /* a WebSocket handshake is a GET: its Origin decides */
    memset(&r, 0, sizeof(r));
    r.route = true;
    r.websocket = true;
    r.host = "192.168.80.1";
    r.origin = "http://evil.example";
    TEST_ASSERT_FALSE(hsm_site_allowed(&r));
    r.origin = "http://192.168.80.1";
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));
    r.origin = NULL; /* a tool, not a browser */
    TEST_ASSERT_TRUE(hsm_site_allowed(&r));

    TEST_ASSERT_FALSE(hsm_site_allowed(NULL));
}
