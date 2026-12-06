/**
 * @file test_util.c
 * @brief Host tests for the pure api_http utility layer: password
 *        redaction/unredaction, settings route parsing, level mapping.
 */
#include <string.h>

#include "esp_log.h"
#include "unity.h"

#include "api_http_private.h"

/* ---- redaction ----------------------------------------------------------------- */

static void test_redact_passwords(void)
{
    cJSON *obj = cJSON_Parse(
        "{\"sta_ssid\":\"Home\",\"sta_password\":\"secret\","
        "\"fallback1_password\":\"other\",\"ap_channel\":6,"
        "\"password_hint\":\"keepme\"}");

    api_util_redact(NULL, obj);

    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(obj,
                                 "sta_password")->valuestring);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(obj,
                                 "fallback1_password")->valuestring);
    /* only secret-suffixed keys are redacted */
    TEST_ASSERT_EQUAL_STRING("Home", cJSON_GetObjectItem(obj,
                                 "sta_ssid")->valuestring);
    TEST_ASSERT_EQUAL_STRING("keepme", cJSON_GetObjectItem(obj,
                                 "password_hint")->valuestring);
    TEST_ASSERT_EQUAL(6, cJSON_GetObjectItem(obj, "ap_channel")->valueint);
    cJSON_Delete(obj);
}

static void test_redact_wireguard_keys(void)
{
    /* the 2026-07-07 suffixes (vpn_manager): private/preshared keys are
       secrets, the peer's PUBLIC key is display data */
    cJSON *obj = cJSON_Parse(
        "{\"private_key\":\"wg-priv\",\"preshared_key\":\"wg-psk\","
        "\"peer_public_key\":\"wg-pub\",\"endpoint\":\"vpn.host\"}");

    api_util_redact(NULL, obj);

    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(obj,
                                 "private_key")->valuestring);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(obj,
                                 "preshared_key")->valuestring);
    TEST_ASSERT_EQUAL_STRING("wg-pub", cJSON_GetObjectItem(obj,
                                 "peer_public_key")->valuestring);
    TEST_ASSERT_EQUAL_STRING("vpn.host", cJSON_GetObjectItem(obj,
                                 "endpoint")->valuestring);
    cJSON_Delete(obj);
}

static void test_unredact_keeps_stored_on_empty(void)
{
    cJSON *stored = cJSON_Parse(
        "{\"sta_password\":\"stored-secret\",\"ap_password\":\"ap-secret\"}");
    cJSON *in = cJSON_Parse(
        "{\"sta_password\":\"\",\"ap_password\":\"new-pass\"}");

    api_util_unredact(NULL, in, stored);

    /* "" means keep the stored value; a real value passes through */
    TEST_ASSERT_EQUAL_STRING("stored-secret",
        cJSON_GetObjectItem(in, "sta_password")->valuestring);
    TEST_ASSERT_EQUAL_STRING("new-pass",
        cJSON_GetObjectItem(in, "ap_password")->valuestring);
    cJSON_Delete(in);
    cJSON_Delete(stored);
}

static void test_unredact_no_stored_value(void)
{
    cJSON *stored = cJSON_Parse("{}");
    cJSON *in = cJSON_Parse("{\"sta_password\":\"\"}");

    api_util_unredact(NULL, in, stored);

    /* nothing stored: the empty string stands (validates as empty) */
    TEST_ASSERT_EQUAL_STRING("",
        cJSON_GetObjectItem(in, "sta_password")->valuestring);
    cJSON_Delete(in);
    cJSON_Delete(stored);
}

static void test_redact_array_items(void)
{
    cJSON *obj = cJSON_Parse(
        "{\"enabled\":true,\"destinations\":["
        "{\"name\":\"d1\",\"url\":\"http://x\",\"auth_token\":\"tok\","
        "\"api_key\":\"key\",\"basic_password\":\"pw\"},"
        "{\"name\":\"d2\",\"auth_token\":\"\"}],\"nums\":[1,2]}");

    api_util_redact(NULL, obj);

    const cJSON *arr = cJSON_GetObjectItem(obj, "destinations");
    const cJSON *d1 = cJSON_GetArrayItem(arr, 0);

    /* every secret-suffixed key inside the rows is blanked; the rest and
       non-object arrays are untouched */
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(d1, "auth_token")->valuestring);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(d1, "api_key")->valuestring);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(d1, "basic_password")->valuestring);
    TEST_ASSERT_EQUAL_STRING("http://x", cJSON_GetObjectItem(d1, "url")->valuestring);
    TEST_ASSERT_EQUAL(2, cJSON_GetArraySize(cJSON_GetObjectItem(obj, "nums")));
    cJSON_Delete(obj);
}

static void test_unredact_array_items_by_name(void)
{
    cJSON *stored = cJSON_Parse(
        "{\"destinations\":["
        "{\"name\":\"d1\",\"auth_token\":\"tok1\",\"api_key\":\"key1\"},"
        "{\"name\":\"d2\",\"auth_token\":\"tok2\"}]}");
    /* the UI deleted d1 and added d3 in front: rows match by NAME, not
       by position, so d2 keeps ITS token and d3 stays empty */
    cJSON *in = cJSON_Parse(
        "{\"destinations\":["
        "{\"name\":\"d3\",\"auth_token\":\"\"},"
        "{\"name\":\"d2\",\"auth_token\":\"\",\"api_key\":\"new\"}]}");

    api_util_unredact(NULL, in, stored);

    const cJSON *arr = cJSON_GetObjectItem(in, "destinations");
    const cJSON *d3 = cJSON_GetArrayItem(arr, 0);
    const cJSON *d2 = cJSON_GetArrayItem(arr, 1);

    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(d3, "auth_token")->valuestring);
    TEST_ASSERT_EQUAL_STRING("tok2", cJSON_GetObjectItem(d2, "auth_token")->valuestring);
    TEST_ASSERT_EQUAL_STRING("new", cJSON_GetObjectItem(d2, "api_key")->valuestring);
    cJSON_Delete(in);
    cJSON_Delete(stored);
}

static void test_unredact_array_items_by_index(void)
{
    /* rows without a name fall back to positional matching */
    cJSON *stored = cJSON_Parse(
        "{\"peers\":[{\"preshared_key\":\"psk0\"},{\"preshared_key\":\"psk1\"}]}");
    cJSON *in = cJSON_Parse(
        "{\"peers\":[{\"preshared_key\":\"\"},{\"preshared_key\":\"\"},"
        "{\"preshared_key\":\"\"}]}");

    api_util_unredact(NULL, in, stored);

    const cJSON *arr = cJSON_GetObjectItem(in, "peers");

    TEST_ASSERT_EQUAL_STRING("psk0",
        cJSON_GetObjectItem(cJSON_GetArrayItem(arr, 0), "preshared_key")->valuestring);
    TEST_ASSERT_EQUAL_STRING("psk1",
        cJSON_GetObjectItem(cJSON_GetArrayItem(arr, 1), "preshared_key")->valuestring);
    TEST_ASSERT_EQUAL_STRING("",
        cJSON_GetObjectItem(cJSON_GetArrayItem(arr, 2), "preshared_key")->valuestring);
    cJSON_Delete(in);
    cJSON_Delete(stored);
}

/* ---- the secrets named by component and key (2026-12-03) -------------------------- */

static void test_redact_named_keys(void)
{
    /* the webhook addresses carry the webhook id; the key's name says
       nothing, so it is the component that makes them secrets */
    cJSON *hw = cJSON_Parse(
        "{\"enabled\":true,\"url\":\"http://ha:8123/api/webhook/abc\","
        "\"url2\":\"https://x.example/api/webhook/abc\",\"interval_s\":15}");

    api_util_redact("ha_webhooks", hw);

    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(hw, "url")->valuestring);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(hw, "url2")->valuestring);
    TEST_ASSERT_EQUAL(15, cJSON_GetObjectItem(hw, "interval_s")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(hw, "enabled")));
    cJSON_Delete(hw);

    cJSON *nl = cJSON_Parse(
        "{\"apn\":\"internet\",\"apn_password\":\"pw\",\"sim_pin\":\"1234\"}");

    api_util_redact("espnetlink", nl);

    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(nl, "sim_pin")->valuestring);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(nl, "apn_password")->valuestring);
    TEST_ASSERT_EQUAL_STRING("internet", cJSON_GetObjectItem(nl, "apn")->valuestring);
    cJSON_Delete(nl);
}

static void test_redact_named_keys_are_per_component(void)
{
    /* the same key in another component is no secret: the broker address,
       the update server, a destination's address stay readable */
    cJSON *mq = cJSON_Parse(
        "{\"url\":\"mqtt://broker.local:1883\",\"passkey\":7,"
        "\"sim_pin\":\"0000\"}");

    api_util_redact("mqtt_manager", mq);

    TEST_ASSERT_EQUAL_STRING("mqtt://broker.local:1883",
        cJSON_GetObjectItem(mq, "url")->valuestring);
    TEST_ASSERT_EQUAL(7, cJSON_GetObjectItem(mq, "passkey")->valueint);
    TEST_ASSERT_EQUAL_STRING("0000", cJSON_GetObjectItem(mq, "sim_pin")->valuestring);
    cJSON_Delete(mq);

    /* no component given: the suffix rule alone */
    cJSON *any = cJSON_Parse("{\"url\":\"http://x\",\"passkey\":123456}");

    api_util_redact(NULL, any);

    TEST_ASSERT_EQUAL_STRING("http://x", cJSON_GetObjectItem(any, "url")->valuestring);
    TEST_ASSERT_EQUAL(123456, cJSON_GetObjectItem(any, "passkey")->valueint);
    cJSON_Delete(any);
}

static void test_redact_number_reads_null(void)
{
    cJSON *ble = cJSON_Parse(
        "{\"enabled\":true,\"passkey\":482917,\"tx_power_dbm\":9}");

    api_util_redact("ble_manager", ble);

    /* every value from 0 to 999999 is a passkey, so none can stand for
       "hidden": the key stays and its value is null */
    const cJSON *pk = cJSON_GetObjectItem(ble, "passkey");

    TEST_ASSERT_NOT_NULL(pk);
    TEST_ASSERT_TRUE(cJSON_IsNull(pk));
    TEST_ASSERT_EQUAL(9, cJSON_GetObjectItem(ble, "tx_power_dbm")->valueint);

    char *text = cJSON_PrintUnformatted(ble);

    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"passkey\":null"));
    TEST_ASSERT_NULL(strstr(text, "482917"));
    cJSON_free(text);
    cJSON_Delete(ble);
}

static void test_unredact_number_null_keeps_stored(void)
{
    cJSON *stored = cJSON_Parse("{\"enabled\":false,\"passkey\":482917}");
    /* the document as it was read, with one other key edited */
    cJSON *in = cJSON_Parse("{\"enabled\":true,\"passkey\":null}");

    api_util_unredact("ble_manager", in, stored);

    const cJSON *pk = cJSON_GetObjectItem(in, "passkey");

    TEST_ASSERT_TRUE(cJSON_IsNumber(pk));
    TEST_ASSERT_EQUAL(482917, pk->valueint);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(in, "enabled")));
    cJSON_Delete(in);

    /* a number is a new passkey, 0 included (000000 is a valid one) */
    in = cJSON_Parse("{\"passkey\":0}");
    api_util_unredact("ble_manager", in, stored);
    pk = cJSON_GetObjectItem(in, "passkey");
    TEST_ASSERT_TRUE(cJSON_IsNumber(pk));
    TEST_ASSERT_EQUAL(0, pk->valueint);
    cJSON_Delete(in);

    /* a key that is absent is not put in: the settings manager fills it
       with its default, as for every key */
    in = cJSON_Parse("{\"enabled\":true}");
    api_util_unredact("ble_manager", in, stored);
    TEST_ASSERT_NULL(cJSON_GetObjectItem(in, "passkey"));
    cJSON_Delete(in);

    /* null on a key that is no secret stays null (the validator refuses it) */
    in = cJSON_Parse("{\"tx_power_dbm\":null,\"passkey\":null}");
    api_util_unredact("mqtt_manager", in, stored);
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(in, "tx_power_dbm")));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(in, "passkey")));
    cJSON_Delete(in);
    cJSON_Delete(stored);
}

static void test_unredact_named_keys(void)
{
    cJSON *stored = cJSON_Parse(
        "{\"url\":\"http://ha:8123/api/webhook/abc\","
        "\"url2\":\"https://x.example/api/webhook/abc\",\"interval_s\":15}");
    /* the page saves the card untouched but for the interval: both
       addresses come back as they were served */
    cJSON *in = cJSON_Parse("{\"url\":\"\",\"url2\":\"\",\"interval_s\":30}");

    api_util_unredact("ha_webhooks", in, stored);

    TEST_ASSERT_EQUAL_STRING("http://ha:8123/api/webhook/abc",
        cJSON_GetObjectItem(in, "url")->valuestring);
    TEST_ASSERT_EQUAL_STRING("https://x.example/api/webhook/abc",
        cJSON_GetObjectItem(in, "url2")->valuestring);
    TEST_ASSERT_EQUAL(30, cJSON_GetObjectItem(in, "interval_s")->valueint);
    cJSON_Delete(in);

    /* a typed address replaces the stored one; an absent one is not put
       back (that is how a stored address is removed) */
    in = cJSON_Parse("{\"url\":\"http://other:8123/api/webhook/new\"}");
    api_util_unredact("ha_webhooks", in, stored);
    TEST_ASSERT_EQUAL_STRING("http://other:8123/api/webhook/new",
        cJSON_GetObjectItem(in, "url")->valuestring);
    TEST_ASSERT_NULL(cJSON_GetObjectItem(in, "url2"));
    cJSON_Delete(in);

    /* the same body for another component: "" is an empty address there */
    in = cJSON_Parse("{\"url\":\"\"}");
    api_util_unredact("mqtt_manager", in, stored);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(in, "url")->valuestring);
    cJSON_Delete(in);
    cJSON_Delete(stored);
}

static void test_redact_then_unredact_is_the_stored_document(void)
{
    /* the round trip a page makes: read, save untouched */
    static const char STORED[] =
        "{\"enabled\":true,\"passkey\":271828,\"tx_power_dbm\":9}";
    cJSON *stored = cJSON_Parse(STORED);
    cJSON *doc = cJSON_Parse(STORED);

    api_util_redact("ble_manager", doc);
    TEST_ASSERT_FALSE(cJSON_Compare(doc, stored, true));
    api_util_unredact("ble_manager", doc, stored);
    TEST_ASSERT_TRUE(cJSON_Compare(doc, stored, true));
    cJSON_Delete(doc);
    cJSON_Delete(stored);
}

/* ---- settings route parsing ------------------------------------------------------ */

static void test_path_plain_name(void)
{
    char name[40];
    bool is_schema = true;

    TEST_ASSERT_EQUAL(ESP_OK, api_util_settings_path(
        "/api/settings/wifi_manager", name, sizeof(name), &is_schema));
    TEST_ASSERT_EQUAL_STRING("wifi_manager", name);
    TEST_ASSERT_FALSE(is_schema);
}

static void test_path_schema(void)
{
    char name[40];
    bool is_schema = false;

    TEST_ASSERT_EQUAL(ESP_OK, api_util_settings_path(
        "/api/settings/log_manager/schema", name, sizeof(name), &is_schema));
    TEST_ASSERT_EQUAL_STRING("log_manager", name);
    TEST_ASSERT_TRUE(is_schema);
}

static void test_path_rejects_bad(void)
{
    char name[40];
    bool is_schema;

    /* empty name */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, api_util_settings_path(
        "/api/settings/", name, sizeof(name), &is_schema));
    /* extra segment */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, api_util_settings_path(
        "/api/settings/a/b", name, sizeof(name), &is_schema));
    /* bare "/schema" (empty name + suffix) */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, api_util_settings_path(
        "/api/settings//schema", name, sizeof(name), &is_schema));
    /* wrong prefix */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, api_util_settings_path(
        "/api/wifi/status", name, sizeof(name), &is_schema));
    /* name overflow */
    char tiny[4];

    TEST_ASSERT_NOT_EQUAL(ESP_OK, api_util_settings_path(
        "/api/settings/wifi_manager", tiny, sizeof(tiny), &is_schema));
}

/* ---- level mapping ---------------------------------------------------------------- */

static void test_level_mapping(void)
{
    int lvl = -1;

    TEST_ASSERT_EQUAL(ESP_OK, api_util_level_from_str("debug", &lvl));
    TEST_ASSERT_EQUAL(ESP_LOG_DEBUG, lvl);
    TEST_ASSERT_EQUAL(ESP_OK, api_util_level_from_str("none", &lvl));
    TEST_ASSERT_EQUAL(ESP_LOG_NONE, lvl);
    TEST_ASSERT_EQUAL(ESP_OK, api_util_level_from_str("verbose", &lvl));
    TEST_ASSERT_EQUAL(ESP_LOG_VERBOSE, lvl);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, api_util_level_from_str("loud", &lvl));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, api_util_level_from_str(NULL, &lvl));
}

/* ---- bridge lookup for the data-path routes --------------------------------------- */

static void test_bridge_for_jack(void)
{
    /* the factory bridges plus a parked one and one with no "enabled" */
    cJSON *bridges = cJSON_Parse(
        "[{\"name\":\"br_obd\",\"a\":\"obd\",\"b\":\"ws_obd\","
        "\"translator\":\"raw\",\"enabled\":true},"
        "{\"name\":\"br_tcp_obd\",\"a\":\"obd0\",\"b\":\"obd\","
        "\"translator\":\"raw\",\"enabled\":true},"
        "{\"name\":\"br_echo\",\"a\":\"ws_can\",\"b\":\"obd0\","
        "\"translator\":\"raw\",\"enabled\":false},"
        "{\"name\":\"br_old\",\"a\":\"gvret0\",\"b\":\"can\"}]");

    /* either side matches; the first enabled bridge wins for a shared jack */
    TEST_ASSERT_EQUAL_STRING("br_tcp_obd", api_util_bridge_for(bridges, "obd0"));
    TEST_ASSERT_EQUAL_STRING("br_obd", api_util_bridge_for(bridges, "obd"));
    TEST_ASSERT_EQUAL_STRING("br_obd", api_util_bridge_for(bridges, "ws_obd"));
    /* a parked bridge does not count: the channel is unused */
    TEST_ASSERT_NULL(api_util_bridge_for(bridges, "ws_can"));
    /* no "enabled" at all = disabled (bm_parse_bridge's default) */
    TEST_ASSERT_NULL(api_util_bridge_for(bridges, "gvret0"));
    /* the trap itself: a server nothing uses */
    TEST_ASSERT_NULL(api_util_bridge_for(bridges, "slcan0"));
    TEST_ASSERT_NULL(api_util_bridge_for(bridges, NULL));
    TEST_ASSERT_NULL(api_util_bridge_for(NULL, "obd0"));
    cJSON_Delete(bridges);
}

void run_util_tests(void)
{
    RUN_TEST(test_redact_passwords);
    RUN_TEST(test_redact_wireguard_keys);
    RUN_TEST(test_unredact_keeps_stored_on_empty);
    RUN_TEST(test_unredact_no_stored_value);
    RUN_TEST(test_redact_array_items);
    RUN_TEST(test_unredact_array_items_by_name);
    RUN_TEST(test_unredact_array_items_by_index);
    RUN_TEST(test_redact_named_keys);
    RUN_TEST(test_redact_named_keys_are_per_component);
    RUN_TEST(test_redact_number_reads_null);
    RUN_TEST(test_unredact_number_null_keeps_stored);
    RUN_TEST(test_unredact_named_keys);
    RUN_TEST(test_redact_then_unredact_is_the_stored_document);
    RUN_TEST(test_path_plain_name);
    RUN_TEST(test_path_schema);
    RUN_TEST(test_path_rejects_bad);
    RUN_TEST(test_level_mapping);
    RUN_TEST(test_bridge_for_jack);
}
