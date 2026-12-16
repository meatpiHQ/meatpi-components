/**
 * @file test_main.c
 * @brief Host tests for websocket_manager's pure policy layer: channel
 *        parse defaults, the /ws/ namespace rule, cross-item uniqueness.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "websocket_manager.h"
#include "websocket_manager_private.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static esp_err_t validate(const char *json, char *err, size_t err_len)
{
    cJSON *arr = cJSON_Parse(json);
    esp_err_t r = wsm_validate_channels(arr, err, err_len);

    cJSON_Delete(arr);
    return r;
}

static void test_parse_defaults(void)
{
    cJSON *item = cJSON_Parse(
        "{\"name\":\"ws_obd\",\"path\":\"/ws/obd\"}");
    wsm_channel_cfg_t cfg;

    TEST_ASSERT_EQUAL(ESP_OK, wsm_parse_channel(item, &cfg));
    TEST_ASSERT_EQUAL(2, cfg.max_clients);  /* code default */
    TEST_ASSERT_FALSE(cfg.text_mode);       /* binary default */
    TEST_ASSERT_FALSE(cfg.enabled);
    cJSON_Delete(item);
}

static void test_text_mode_parsed(void)
{
    cJSON *item = cJSON_Parse(
        "{\"name\":\"ws_cli\",\"path\":\"/ws/cli\",\"mode\":\"text\"}");
    wsm_channel_cfg_t cfg;

    TEST_ASSERT_EQUAL(ESP_OK, wsm_parse_channel(item, &cfg));
    TEST_ASSERT_TRUE(cfg.text_mode);
    cJSON_Delete(item);
}

static void test_namespace_rule(void)
{
    wsm_channel_cfg_t cfg;

    /* /api and bare paths are other owners' namespaces */
    cJSON *bad1 = cJSON_Parse(
        "{\"name\":\"x\",\"path\":\"/api/ws\"}");
    cJSON *bad2 = cJSON_Parse(
        "{\"name\":\"x\",\"path\":\"/obd\"}");

    TEST_ASSERT_NOT_EQUAL(ESP_OK, wsm_parse_channel(bad1, &cfg));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, wsm_parse_channel(bad2, &cfg));
    cJSON_Delete(bad1);
    cJSON_Delete(bad2);
}

static void test_valid_set_and_duplicates(void)
{
    char err[96] = "";

    TEST_ASSERT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"ws_obd\",\"path\":\"/ws/obd\",\"enabled\":true},"
         "{\"name\":\"ws_can\",\"path\":\"/ws/can\"}]", err, sizeof(err)));

    TEST_ASSERT_NOT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"path\":\"/ws/x\"},"
         "{\"name\":\"a\",\"path\":\"/ws/y\"}]", err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "duplicate channel name"));

    TEST_ASSERT_NOT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"path\":\"/ws/x\"},"
         "{\"name\":\"b\",\"path\":\"/ws/x\"}]", err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "duplicate path"));
}

static void test_max_clients_bounds(void)
{
    char err[96] = "";

    TEST_ASSERT_NOT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"path\":\"/ws/x\",\"max_clients\":9}]",
        err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "max_clients"));
}

/* ---- v1 -> v2 migration (the ws_log default channel) ------------------- */

static cJSON *settings_with(const char *channels_json)
{
    cJSON *settings = cJSON_CreateObject();

    cJSON_AddItemToObject(settings, "channels",
                          cJSON_Parse(channels_json));
    return settings;
}

static void test_migrate_v1_appends_ws_log(void)
{
    cJSON *settings = settings_with(
        "[{\"name\":\"ws_obd\",\"path\":\"/ws/obd\",\"enabled\":true}]");

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(1, settings));

    cJSON *channels = cJSON_GetObjectItem(settings, "channels");

    /* ws_log (v2), and ws_imu behind it (v3) */
    TEST_ASSERT_EQUAL(3, cJSON_GetArraySize(channels));

    cJSON *added = cJSON_GetArrayItem(channels, 1);

    TEST_ASSERT_EQUAL_STRING("ws_log",
        cJSON_GetObjectItem(added, "name")->valuestring);
    TEST_ASSERT_EQUAL_STRING("/ws/log",
        cJSON_GetObjectItem(added, "path")->valuestring);
    TEST_ASSERT_EQUAL_STRING("text",
        cJSON_GetObjectItem(added, "mode")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(added, "enabled")));

    /* the migrated array still validates */
    char err[96] = "";

    TEST_ASSERT_EQUAL(ESP_OK,
                      wsm_validate_channels(channels, err, sizeof(err)));
    cJSON_Delete(settings);
}

/* v2 -> v3 (2026-12-16): the live data of the motion sensor joins a stored
 * table */
static void test_migrate_v2_appends_ws_imu(void)
{
    cJSON *settings = settings_with(
        "[{\"name\":\"ws_obd\",\"path\":\"/ws/obd\",\"enabled\":true},"
        "{\"name\":\"ws_log\",\"path\":\"/ws/log\",\"mode\":\"text\"}]");

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(2, settings));

    cJSON *channels = cJSON_GetObjectItem(settings, "channels");

    TEST_ASSERT_EQUAL_MESSAGE(3, cJSON_GetArraySize(channels),
                              "ws_imu and nothing else: ws_log was there");

    cJSON *added = cJSON_GetArrayItem(channels, 2);
    char err[96] = "";
    wsm_channel_cfg_t cfg;

    TEST_ASSERT_EQUAL_STRING("ws_imu",
        cJSON_GetObjectItem(added, "name")->valuestring);
    TEST_ASSERT_EQUAL_STRING("/ws/imu",
        cJSON_GetObjectItem(added, "path")->valuestring);
    TEST_ASSERT_EQUAL(ESP_OK,
                      wsm_validate_channels(channels, err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK, wsm_parse_channel(added, &cfg));
    TEST_ASSERT_FALSE(cfg.text_mode);
    TEST_ASSERT_TRUE(cfg.enabled);
    TEST_ASSERT_EQUAL(2, cfg.max_clients);

    /* what the owner stored is as it was */
    TEST_ASSERT_EQUAL_STRING("ws_obd", cJSON_GetObjectItem(
        cJSON_GetArrayItem(channels, 0), "name")->valuestring);
    cJSON_Delete(settings);

    /* a table that was full while the limit was 6 has room for it now */
    cJSON *six = settings_with(
        "[{\"name\":\"a\",\"path\":\"/ws/a\"},{\"name\":\"b\",\"path\":\"/ws/b\"},"
        "{\"name\":\"c\",\"path\":\"/ws/c\"},{\"name\":\"d\",\"path\":\"/ws/d\"},"
        "{\"name\":\"e\",\"path\":\"/ws/e\"},{\"name\":\"f\",\"path\":\"/ws/f\"}]");

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(2, six));
    TEST_ASSERT_EQUAL(7, cJSON_GetArraySize(
        cJSON_GetObjectItem(six, "channels")));
    cJSON_Delete(six);
}

static void test_migrate_skips_when_name_or_path_taken(void)
{
    cJSON *a = settings_with(
        "[{\"name\":\"ws_log\",\"path\":\"/ws/mylog\"},"
        "{\"name\":\"ws_imu\",\"path\":\"/ws/mine\"}]");
    cJSON *b = settings_with(
        "[{\"name\":\"mine\",\"path\":\"/ws/log\"},"
        "{\"name\":\"other\",\"path\":\"/ws/imu\"}]");

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(1, a));
    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(1, b));
    TEST_ASSERT_EQUAL(2, cJSON_GetArraySize(
        cJSON_GetObjectItem(a, "channels")));
    TEST_ASSERT_EQUAL(2, cJSON_GetArraySize(
        cJSON_GetObjectItem(b, "channels")));
    cJSON_Delete(a);
    cJSON_Delete(b);

    /* each of the two is judged by itself: ws_log taken, ws_imu is not */
    cJSON *c = settings_with("[{\"name\":\"ws_log\",\"path\":\"/ws/mylog\"}]");

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(1, c));
    TEST_ASSERT_EQUAL(2, cJSON_GetArraySize(cJSON_GetObjectItem(c, "channels")));
    TEST_ASSERT_EQUAL_STRING("ws_imu", cJSON_GetObjectItem(cJSON_GetArrayItem(
        cJSON_GetObjectItem(c, "channels"), 1), "name")->valuestring);
    cJSON_Delete(c);
}

/* the header of a frame the server sends (2026-11-18: the send side builds
   it itself): FIN set, never masked, the three length forms of RFC 6455 */
static void test_frame_header_lengths(void)
{
    uint8_t h[WSM_FRAME_HEAD_MAX];

    memset(h, 0xEE, sizeof(h));
    TEST_ASSERT_EQUAL(2, wsm_frame_header(false, 0, h));
    TEST_ASSERT_EQUAL_HEX8(0x82, h[0]);            /* FIN + binary */
    TEST_ASSERT_EQUAL_HEX8(0x00, h[1]);
    TEST_ASSERT_EQUAL_HEX8(0xEE, h[2]);            /* nothing written past it */

    TEST_ASSERT_EQUAL(2, wsm_frame_header(true, 5, h));
    TEST_ASSERT_EQUAL_HEX8(0x81, h[0]);            /* FIN + text */
    TEST_ASSERT_EQUAL_HEX8(0x05, h[1]);

    TEST_ASSERT_EQUAL(2, wsm_frame_header(false, 125, h));
    TEST_ASSERT_EQUAL_HEX8(125, h[1]);

    /* 126 to 65535: the marker 126 and two bytes, big end first */
    TEST_ASSERT_EQUAL(4, wsm_frame_header(false, 126, h));
    TEST_ASSERT_EQUAL_HEX8(126, h[1]);
    TEST_ASSERT_EQUAL_HEX8(0x00, h[2]);
    TEST_ASSERT_EQUAL_HEX8(0x7E, h[3]);

    TEST_ASSERT_EQUAL(4, wsm_frame_header(false, 1024, h));
    TEST_ASSERT_EQUAL_HEX8(0x04, h[2]);
    TEST_ASSERT_EQUAL_HEX8(0x00, h[3]);

    TEST_ASSERT_EQUAL(4, wsm_frame_header(true, 65535, h));
    TEST_ASSERT_EQUAL_HEX8(0xFF, h[2]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, h[3]);

    /* above: the marker 127 and eight bytes; no mask bit in any form */
    static const uint8_t WANT[10] = { 0x82, 127, 0, 0, 0, 0, 0, 0x01, 0x00, 0x00 };

    TEST_ASSERT_EQUAL(10, wsm_frame_header(false, 65536, h));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(WANT, h, 10);
    TEST_ASSERT_EQUAL_HEX8(0, h[1] & 0x80);
}

static void test_migrate_skips_full_table_and_v3(void)
{
    /* full table: MAX_CHANNELS entries already */
    char json[512] = "[";

    for (int i = 0; i < WEBSOCKET_MANAGER_MAX_CHANNELS; i++)
    {
        char item[80];

        snprintf(item, sizeof(item),
                 "%s{\"name\":\"c%d\",\"path\":\"/ws/c%d\"}",
                 i ? "," : "", i, i);
        strcat(json, item);
    }

    strcat(json, "]");

    cJSON *full = settings_with(json);

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(1, full));
    TEST_ASSERT_EQUAL(WEBSOCKET_MANAGER_MAX_CHANNELS, cJSON_GetArraySize(
        cJSON_GetObjectItem(full, "channels")));
    cJSON_Delete(full);

    /* ... and from v2 the same: no room is no room */
    full = settings_with(json);
    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(2, full));
    TEST_ASSERT_EQUAL(WEBSOCKET_MANAGER_MAX_CHANNELS, cJSON_GetArraySize(
        cJSON_GetObjectItem(full, "channels")));
    cJSON_Delete(full);

    /* already v3: untouched (an owner who took ws_imu out keeps it out) */
    cJSON *v3 = settings_with(
        "[{\"name\":\"ws_obd\",\"path\":\"/ws/obd\"}]");

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(3, v3));
    TEST_ASSERT_EQUAL(1, cJSON_GetArraySize(
        cJSON_GetObjectItem(v3, "channels")));
    cJSON_Delete(v3);

    /* no array at all: nothing to append to, and no fault */
    cJSON *none = cJSON_CreateObject();

    TEST_ASSERT_EQUAL(ESP_OK, wsm_migrate_channels(1, none));
    TEST_ASSERT_NULL(cJSON_GetObjectItem(none, "channels"));
    cJSON_Delete(none);
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_parse_defaults);
    RUN_TEST(test_text_mode_parsed);
    RUN_TEST(test_namespace_rule);
    RUN_TEST(test_valid_set_and_duplicates);
    RUN_TEST(test_max_clients_bounds);
    RUN_TEST(test_migrate_v1_appends_ws_log);
    RUN_TEST(test_migrate_v2_appends_ws_imu);
    RUN_TEST(test_migrate_skips_when_name_or_path_taken);
    RUN_TEST(test_migrate_skips_full_table_and_v3);
    RUN_TEST(test_frame_header_lengths);
    UNITY_END();
}
