/**
 * @file test_main.c
 * @brief Host tests for net_origin's pure rule: which of the unit's local
 *        links a TCP connection or a datagram belongs to.
 *        Expected output: 11 Tests 0 Failures 0 Ignored.
 */
#include <string.h>

#include "unity.h"

#include "net_origin_private.h"

#define IP(a, b, c, d)                                            \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | \
     (uint32_t)(d))

#define MASK24 0xFFFFFF00u

/* the unit as it stands on a bench: its own access point, the USB link,
   and a home network it has joined as 192.168.1.50 */
#define AP_IP   IP(192, 168, 0, 10)
#define USB_IP  IP(192, 168, 7, 1)
#define STA_IP  IP(192, 168, 1, 50)
#define LOOP    IP(127, 0, 0, 1)

static net_origin_links_t s_links;

void setUp(void)
{
    memset(&s_links, 0, sizeof(s_links));
    s_links.ap.ip = AP_IP;
    s_links.ap.mask = MASK24;
    s_links.usb.ip = USB_IP;
    s_links.usb.mask = MASK24;
}

void tearDown(void)
{
}

static void test_names_and_what_is_local(void)
{
    TEST_ASSERT_EQUAL_STRING("elsewhere", net_origin_name(NET_ORIGIN_ELSEWHERE));
    TEST_ASSERT_EQUAL_STRING("self", net_origin_name(NET_ORIGIN_SELF));
    TEST_ASSERT_EQUAL_STRING("ap", net_origin_name(NET_ORIGIN_AP));
    TEST_ASSERT_EQUAL_STRING("usb", net_origin_name(NET_ORIGIN_USB));
    TEST_ASSERT_EQUAL_STRING("elsewhere", net_origin_name((net_origin_t)99));

    TEST_ASSERT_FALSE(net_origin_is_local(NET_ORIGIN_ELSEWHERE));
    TEST_ASSERT_TRUE(net_origin_is_local(NET_ORIGIN_SELF));
    TEST_ASSERT_TRUE(net_origin_is_local(NET_ORIGIN_AP));
    TEST_ASSERT_TRUE(net_origin_is_local(NET_ORIGIN_USB));
    TEST_ASSERT_FALSE(net_origin_is_local((net_origin_t)99));

    /* a zeroed answer is the careful one */
    TEST_ASSERT_EQUAL_INT(0, NET_ORIGIN_ELSEWHERE);
}

static void test_on_link(void)
{
    net_origin_link_t down = { 0, MASK24 };
    net_origin_link_t no_mask = { AP_IP, 0 };

    TEST_ASSERT_TRUE(net_origin_on_link(&s_links.ap, IP(192, 168, 0, 11)));
    TEST_ASSERT_TRUE(net_origin_on_link(&s_links.ap, IP(192, 168, 0, 254)));
    TEST_ASSERT_TRUE(net_origin_on_link(&s_links.ap, AP_IP));
    TEST_ASSERT_FALSE(net_origin_on_link(&s_links.ap, IP(192, 168, 1, 11)));
    TEST_ASSERT_FALSE(net_origin_on_link(&s_links.ap, IP(10, 0, 0, 11)));

    /* a link that is down has no network, and a mask of 0 is no network
       either: it would take every address */
    TEST_ASSERT_FALSE(net_origin_on_link(&down, IP(0, 0, 0, 7)));
    TEST_ASSERT_FALSE(net_origin_on_link(&no_mask, IP(192, 168, 0, 11)));
    TEST_ASSERT_FALSE(net_origin_on_link(NULL, IP(192, 168, 0, 11)));
}

/* a listener for both families (the web server's) names an IPv4 client
   ::ffff:a.b.c.d: the address inside is what the rule judges (2026-12-05: a
   client of the unit's own access point read as elsewhere) */
static void test_ip4_inside_a_mapped_address(void)
{
    static const uint8_t ap_client[16] =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 0, 11 };
    static const uint8_t ap_itself[16] =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 0, 10 };
    static const uint8_t loop4[16] =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 127, 0, 0, 1 };
    /* real IPv6 addresses: link-local, the IPv6 loopback, the old
       "compatible" form without the 0xFFFF, a global one that ends like
       the access point's client */
    static const uint8_t link_local[16] =
    { 0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 0, 11 };
    static const uint8_t loop6[16] =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    static const uint8_t compatible[16] =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 192, 168, 0, 11 };
    static const uint8_t global[16] =
    { 0x20, 0x01, 0x0D, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 192, 168, 0, 11 };
    static const uint8_t half_prefix[16] =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0x00, 192, 168, 0, 11 };
    uint32_t local = 0;
    uint32_t peer = 0;
    uint32_t kept = 0x12345678u;

    TEST_ASSERT_TRUE(net_origin_ip4_of_mapped(ap_client, &peer));
    TEST_ASSERT_EQUAL_HEX32(IP(192, 168, 0, 11), peer);
    TEST_ASSERT_TRUE(net_origin_ip4_of_mapped(ap_itself, &local));
    TEST_ASSERT_EQUAL_HEX32(AP_IP, local);
    /* and the two together are the access point's */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_AP,
                          net_origin_classify(&s_links, local, peer));

    TEST_ASSERT_TRUE(net_origin_ip4_of_mapped(loop4, &local));
    TEST_ASSERT_EQUAL_HEX32(LOOP, local);

    TEST_ASSERT_FALSE(net_origin_ip4_of_mapped(link_local, &kept));
    TEST_ASSERT_FALSE(net_origin_ip4_of_mapped(loop6, &kept));
    TEST_ASSERT_FALSE(net_origin_ip4_of_mapped(compatible, &kept));
    TEST_ASSERT_FALSE(net_origin_ip4_of_mapped(global, &kept));
    TEST_ASSERT_FALSE(net_origin_ip4_of_mapped(half_prefix, &kept));
    TEST_ASSERT_FALSE(net_origin_ip4_of_mapped(NULL, &kept));
    TEST_ASSERT_FALSE(net_origin_ip4_of_mapped(ap_client, NULL));
    /* a refusal leaves the caller's value alone */
    TEST_ASSERT_EQUAL_HEX32(0x12345678u, kept);
}

static void test_tcp_from_the_unit_itself(void)
{
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_SELF,
                          net_origin_classify(&s_links, LOOP, LOOP));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_SELF,
                          net_origin_classify(&s_links, LOOP, IP(127, 0, 0, 9)));
    /* no links at all: the loopback still counts */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_SELF, net_origin_classify(NULL, LOOP, LOOP));

    /* one loopback address is not enough */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, LOOP, IP(192, 168, 1, 7)));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, STA_IP, LOOP));
}

static void test_tcp_from_the_access_point(void)
{
    /* a phone on the unit's own access point */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_AP,
                          net_origin_classify(&s_links, AP_IP, IP(192, 168, 0, 11)));

    /* the home network, to the address the unit has there */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, STA_IP, IP(192, 168, 1, 7)));

    /* made to the access point's address by somebody who is not on it: a
       VPN peer through the tunnel, a computer of the home network that
       routes the address through the unit */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, AP_IP, IP(100, 64, 0, 9)));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, AP_IP, IP(192, 168, 1, 7)));

    /* an access point client that asks for the unit's home network address */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, STA_IP, IP(192, 168, 0, 11)));
}

static void test_tcp_from_the_usb_link(void)
{
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_USB,
                          net_origin_classify(&s_links, USB_IP, IP(192, 168, 7, 2)));
    /* the access point's address from the USB network is neither */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, AP_IP, IP(192, 168, 7, 2)));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, USB_IP, IP(192, 168, 0, 11)));
}

static void test_tcp_a_link_that_is_down(void)
{
    s_links.ap.ip = 0;

    /* an address of 0 is no address: nothing was "made to" it */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, 0, IP(0, 0, 0, 11)));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, AP_IP, IP(192, 168, 0, 11)));
    /* the other link is not touched by it */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_USB,
                          net_origin_classify(&s_links, USB_IP, IP(192, 168, 7, 2)));

    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(NULL, AP_IP, IP(192, 168, 0, 11)));
}

static void test_tcp_home_network_with_the_access_points_numbers(void)
{
    /* the home network is 192.168.0.0/24 too and the unit is .50 there.
       What decides is the address the connection was made to: the home
       network's computers reach the unit at .50 */
    uint32_t sta = IP(192, 168, 0, 50);

    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify(&s_links, sta, IP(192, 168, 0, 7)));
    /* made to the access point's own address it reads as the access
       point: the answer leaves on the access point, so only a client of
       the access point ever gets it (net_origin.h) */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_AP,
                          net_origin_classify(&s_links, AP_IP, IP(192, 168, 0, 7)));
}

static void test_datagram_by_the_link_it_arrived_on(void)
{
    uint32_t phone = IP(192, 168, 0, 11);

    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_AP,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_AP,
                                                       AP_IP, phone));
    /* a broadcast on the access point: the address it was sent to is not
       the unit's own, the link it arrived on decides */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_AP,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_AP,
                                                       IP(192, 168, 0, 255), phone));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_AP,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_AP,
                                                       0xFFFFFFFFu, phone));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_USB,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_USB,
                                                       USB_IP, IP(192, 168, 7, 2)));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_ELSEWHERE,
                                                       STA_IP, IP(192, 168, 1, 7)));
}

static void test_datagram_with_a_false_sender(void)
{
    /* sent from the home network with an access point client's address
       as its sender, to the access point's own address: the addresses say
       "access point", the link it arrived on does not */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_ELSEWHERE,
                                                       AP_IP, IP(192, 168, 0, 11)));
    /* arrived on the access point with a sender that is not of its
       network: not a client the access point gave an address to */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_AP,
                                                       AP_IP, IP(10, 0, 0, 7)));
    /* a link that is down has no clients */
    s_links.usb.ip = 0;
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_USB,
                                                       USB_IP, IP(192, 168, 7, 2)));
    /* an answer the caller cannot give is no link */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_SELF,
                                                       AP_IP, IP(192, 168, 0, 11)));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify_datagram(NULL, NET_ORIGIN_AP,
                                                       AP_IP, IP(192, 168, 0, 11)));
}

static void test_datagram_from_the_unit_itself(void)
{
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_SELF,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_ELSEWHERE,
                                                       LOOP, LOOP));
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_SELF,
                          net_origin_classify_datagram(NULL, NET_ORIGIN_ELSEWHERE,
                                                       LOOP, LOOP));
    /* a loopback sender to a real address is anybody */
    TEST_ASSERT_EQUAL_INT(NET_ORIGIN_ELSEWHERE,
                          net_origin_classify_datagram(&s_links, NET_ORIGIN_ELSEWHERE,
                                                       STA_IP, LOOP));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_names_and_what_is_local);
    RUN_TEST(test_on_link);
    RUN_TEST(test_ip4_inside_a_mapped_address);
    RUN_TEST(test_tcp_from_the_unit_itself);
    RUN_TEST(test_tcp_from_the_access_point);
    RUN_TEST(test_tcp_from_the_usb_link);
    RUN_TEST(test_tcp_a_link_that_is_down);
    RUN_TEST(test_tcp_home_network_with_the_access_points_numbers);
    RUN_TEST(test_datagram_by_the_link_it_arrived_on);
    RUN_TEST(test_datagram_with_a_false_sender);
    RUN_TEST(test_datagram_from_the_unit_itself);
    UNITY_END();
}
