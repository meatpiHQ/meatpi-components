/**
 * @file test_main.c
 * @brief Host tests for mqtt_manager's pure logic: MQTT-spec topic-filter
 *        matching (+/#, $-topics, malformed filters), broker-URL
 *        validation, the async-ring item codec, the link policy, the
 *        status payloads and the wait of a goodbye.
 *        Expected: 15 Tests 0 Failures 0 Ignored.
 */
#include <string.h>

#include "unity.h"

#include "mqtt_manager_private.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* connect_on (v2, 2026-10-01): "wifi" follows the station only, "any"
   follows either uplink; with nothing up the client must never run */
static void test_link_wanted_policy(void)
{
    TEST_ASSERT_FALSE(mm_link_wanted(MM_CONNECT_WIFI, false, false));
    TEST_ASSERT_FALSE(mm_link_wanted(MM_CONNECT_ANY, false, false));
    TEST_ASSERT_TRUE(mm_link_wanted(MM_CONNECT_WIFI, true, false));
    TEST_ASSERT_TRUE(mm_link_wanted(MM_CONNECT_WIFI, true, true));
    TEST_ASSERT_FALSE(mm_link_wanted(MM_CONNECT_WIFI, false, true));
    TEST_ASSERT_TRUE(mm_link_wanted(MM_CONNECT_ANY, false, true));
    TEST_ASSERT_TRUE(mm_link_wanted(MM_CONNECT_ANY, true, false));
}

/* settings v1 -> v2: an old document gains connect_on "any" (unchanged
   behaviour), a document that has the key is left alone, v2+ never
   migrates; the parser maps "any" and defaults everything else to wifi */
static void test_connect_on_migration_and_parse(void)
{
    TEST_ASSERT_EQUAL_STRING("any", mm_migrated_connect_on(1, false));
    TEST_ASSERT_NULL(mm_migrated_connect_on(1, true));
    TEST_ASSERT_NULL(mm_migrated_connect_on(2, false));
    TEST_ASSERT_NULL(mm_migrated_connect_on(3, false));
    TEST_ASSERT_EQUAL(MM_CONNECT_ANY, mm_parse_connect_on("any"));
    TEST_ASSERT_EQUAL(MM_CONNECT_WIFI, mm_parse_connect_on("wifi"));
    TEST_ASSERT_EQUAL(MM_CONNECT_WIFI, mm_parse_connect_on("garbage"));
    TEST_ASSERT_EQUAL(MM_CONNECT_WIFI, mm_parse_connect_on(NULL));
}

/* the status topic's two payloads are an on-wire contract since the 4.x
   firmware: dashboards and availability templates match on the bytes,
   the space after the colon included */
static void test_status_payloads_are_the_legacy_bytes(void)
{
    TEST_ASSERT_EQUAL_STRING("{\"status\": \"online\"}", MM_STATUS_ONLINE);
    TEST_ASSERT_EQUAL_STRING("{\"status\": \"offline\"}", MM_STATUS_OFFLINE);
}

/* GitHub issue 1111: before the client is stopped on purpose the manager
   publishes "offline" at QoS 1 and waits for ITS acknowledgement: another
   message's PUBACK keeps it waiting, its own ends the wait, and a session
   that went away (or a publish that gave no id) ends it as lost, because
   the broker then publishes the will itself */
static void test_bye_waits_for_its_own_ack(void)
{
    TEST_ASSERT_EQUAL(MM_BYE_WAIT, mm_bye_step(7, 6));
    TEST_ASSERT_EQUAL(MM_BYE_WAIT, mm_bye_step(7, 8));
    TEST_ASSERT_EQUAL(MM_BYE_ACKED, mm_bye_step(7, 7));
    TEST_ASSERT_EQUAL(MM_BYE_ACKED, mm_bye_step(65535, 65535));
    TEST_ASSERT_EQUAL(MM_BYE_LOST, mm_bye_step(7, MM_BYE_LOST_WORD));
    TEST_ASSERT_EQUAL(MM_BYE_LOST, mm_bye_step(-1, 7));
    TEST_ASSERT_EQUAL(MM_BYE_LOST, mm_bye_step(0, 0));
}

static void test_exact_match(void)
{
    TEST_ASSERT_TRUE(mm_topic_matches("wican/abc/status",
                                      "wican/abc/status"));
    TEST_ASSERT_FALSE(mm_topic_matches("wican/abc/status",
                                       "wican/abc/other"));
    TEST_ASSERT_FALSE(mm_topic_matches("wican/abc", "wican/abc/status"));
    TEST_ASSERT_FALSE(mm_topic_matches("wican/abc/status", "wican/abc"));
}

static void test_plus_matches_one_level(void)
{
    TEST_ASSERT_TRUE(mm_topic_matches("wican/+/status",
                                      "wican/abc/status"));
    TEST_ASSERT_FALSE(mm_topic_matches("wican/+/status",
                                       "wican/a/b/status"));
    TEST_ASSERT_TRUE(mm_topic_matches("+/+/+", "a/b/c"));
    /* '+' matches an EMPTY level too (MQTT spec) */
    TEST_ASSERT_TRUE(mm_topic_matches("a/+/c", "a//c"));
}

static void test_hash_matches_rest(void)
{
    TEST_ASSERT_TRUE(mm_topic_matches("wican/#", "wican/abc/can/rx"));
    TEST_ASSERT_TRUE(mm_topic_matches("#", "anything/at/all"));
    /* "sport/#" also matches the parent "sport" */
    TEST_ASSERT_TRUE(mm_topic_matches("sport/#", "sport"));
    TEST_ASSERT_FALSE(mm_topic_matches("sport/#", "sports"));
}

static void test_dollar_topics_hidden_from_wildcards(void)
{
    TEST_ASSERT_FALSE(mm_topic_matches("#", "$SYS/broker/load"));
    TEST_ASSERT_FALSE(mm_topic_matches("+/broker/load",
                                       "$SYS/broker/load"));
    /* explicit $ filters still work */
    TEST_ASSERT_TRUE(mm_topic_matches("$SYS/broker/load",
                                      "$SYS/broker/load"));
    TEST_ASSERT_TRUE(mm_topic_matches("$SYS/#", "$SYS/broker/load"));
}

static void test_malformed_filters_match_nothing(void)
{
    TEST_ASSERT_FALSE(mm_topic_matches("a/#/b", "a/x/b"));
    TEST_ASSERT_FALSE(mm_topic_matches("a/b+", "a/b1"));
    TEST_ASSERT_FALSE(mm_topic_matches("a/b#", "a/b1"));
    TEST_ASSERT_FALSE(mm_topic_matches("", "a"));
    TEST_ASSERT_FALSE(mm_topic_matches(NULL, "a"));
    TEST_ASSERT_FALSE(mm_topic_matches("a", NULL));
}

static void test_wican_contract_filters(void)
{
    /* the filters the product will actually use */
    TEST_ASSERT_TRUE(mm_topic_matches("wican/14c19f44e349/#",
                                      "wican/14c19f44e349/can/tx"));
    TEST_ASSERT_TRUE(mm_topic_matches("wican/+/status",
                                      "wican/14c19f44e349/status"));
    TEST_ASSERT_FALSE(mm_topic_matches("wican/14c19f44e349/#",
                                       "wican/other_device/can/tx"));
}

static void test_url_valid(void)
{
    TEST_ASSERT_TRUE(mm_url_valid("mqtt://10.42.0.1"));
    TEST_ASSERT_TRUE(mm_url_valid("mqtt://broker.local:1883"));
    TEST_ASSERT_TRUE(mm_url_valid("mqtts://io.example.com:8883"));
}

static void test_url_invalid(void)
{
    TEST_ASSERT_FALSE(mm_url_valid(""));
    TEST_ASSERT_FALSE(mm_url_valid(NULL));
    TEST_ASSERT_FALSE(mm_url_valid("http://broker"));
    TEST_ASSERT_FALSE(mm_url_valid("mqtt://"));
    TEST_ASSERT_FALSE(mm_url_valid("mqtt://:1883"));
    TEST_ASSERT_FALSE(mm_url_valid("broker.local:1883"));
}

static void test_item_roundtrip(void)
{
    uint8_t buf[256];
    const char payload[] = "{\"event\":\"bump\"}";
    size_t need = mm_item_size(strlen("wican/x/events"),
                               sizeof(payload) - 1);

    TEST_ASSERT_GREATER_THAN(0, (int)need);
    TEST_ASSERT_TRUE(mm_item_pack(buf, sizeof(buf), "wican/x/events",
                                  payload, sizeof(payload) - 1, 1, true));

    mm_item_hdr_t hdr;
    const char *topic;
    const uint8_t *data;

    TEST_ASSERT_TRUE(mm_item_unpack(buf, need, &hdr, &topic, &data));
    TEST_ASSERT_EQUAL_STRING("wican/x/events", topic);
    TEST_ASSERT_EQUAL_UINT16(sizeof(payload) - 1, hdr.data_len);
    TEST_ASSERT_EQUAL_MEMORY(payload, data, hdr.data_len);
    TEST_ASSERT_EQUAL_UINT8(1, hdr.qos);
    TEST_ASSERT_EQUAL_UINT8(1, hdr.retain);
}

static void test_item_bounds(void)
{
    uint8_t buf[64];
    char long_topic[MM_ITEM_TOPIC_MAX + 8];

    memset(long_topic, 'a', sizeof(long_topic) - 1);
    long_topic[sizeof(long_topic) - 1] = '\0';
    TEST_ASSERT_EQUAL_size_t(0, mm_item_size(strlen(long_topic), 4));
    TEST_ASSERT_EQUAL_size_t(0, mm_item_size(0, 4));
    TEST_ASSERT_EQUAL_size_t(0, mm_item_size(4, MM_ITEM_DATA_MAX + 1));
    TEST_ASSERT_FALSE(mm_item_pack(buf, 4, "topic", "data", 4, 0, false));
    TEST_ASSERT_FALSE(mm_item_pack(buf, sizeof(buf), "t", "d", 1, 3,
                                   false));
}

static void test_item_unpack_rejects_corrupt(void)
{
    uint8_t buf[128];
    mm_item_hdr_t hdr;
    const char *topic;
    const uint8_t *data;

    TEST_ASSERT_TRUE(mm_item_pack(buf, sizeof(buf), "a/b", "xy", 2, 0,
                                  false));
    /* truncated */
    TEST_ASSERT_FALSE(mm_item_unpack(buf, 5, &hdr, &topic, &data));
    /* topic loses its NUL */
    buf[sizeof(mm_item_hdr_t) + 3] = 'Z';
    TEST_ASSERT_FALSE(mm_item_unpack(buf, mm_item_size(3, 2), &hdr,
                                     &topic, &data));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_exact_match);
    RUN_TEST(test_plus_matches_one_level);
    RUN_TEST(test_hash_matches_rest);
    RUN_TEST(test_dollar_topics_hidden_from_wildcards);
    RUN_TEST(test_malformed_filters_match_nothing);
    RUN_TEST(test_wican_contract_filters);
    RUN_TEST(test_url_valid);
    RUN_TEST(test_url_invalid);
    RUN_TEST(test_item_roundtrip);
    RUN_TEST(test_item_bounds);
    RUN_TEST(test_item_unpack_rejects_corrupt);
    RUN_TEST(test_link_wanted_policy);
    RUN_TEST(test_connect_on_migration_and_parse);
    RUN_TEST(test_status_payloads_are_the_legacy_bytes);
    RUN_TEST(test_bye_waits_for_its_own_ack);
    UNITY_END();
}
