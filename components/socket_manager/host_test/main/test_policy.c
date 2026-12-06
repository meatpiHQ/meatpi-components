/**
 * @file test_policy.c
 * @brief Host tests for socket_manager's pure policy layer: backoff
 *        progression, accept decisions, config parse + cross-item rules.
 */
#include <stdbool.h>
#include <string.h>

#include "unity.h"

#include "socket_manager.h"
#include "socket_manager_private.h"

/* ---- backoff ------------------------------------------------------------------ */

static void test_backoff_progression_and_cap(void)
{
    uint32_t ms = smp_backoff_next_ms(0);

    TEST_ASSERT_EQUAL(1000, ms);
    ms = smp_backoff_next_ms(ms);
    TEST_ASSERT_EQUAL(2000, ms);
    ms = smp_backoff_next_ms(ms);
    TEST_ASSERT_EQUAL(4000, ms);
    ms = smp_backoff_next_ms(ms);
    TEST_ASSERT_EQUAL(8000, ms);
    ms = smp_backoff_next_ms(ms);
    TEST_ASSERT_EQUAL(8000, ms); /* capped */
}

/* ---- accept decision ------------------------------------------------------------ */

static void test_accept_until_max_then_reject(void)
{
    TEST_ASSERT_EQUAL(SMP_ACCEPT, smp_accept_decision(0, 2));
    TEST_ASSERT_EQUAL(SMP_ACCEPT, smp_accept_decision(1, 2));
    TEST_ASSERT_EQUAL(SMP_REJECT, smp_accept_decision(2, 2));
    TEST_ASSERT_EQUAL(SMP_REJECT, smp_accept_decision(3, 2));
}

/* ---- parse -------------------------------------------------------------------- */

static void test_parse_fills_code_defaults(void)
{
    cJSON *item = cJSON_Parse(
        "{\"name\":\"obd0\",\"proto\":\"tcp\",\"port\":35000}");
    smp_server_cfg_t cfg;

    TEST_ASSERT_EQUAL(ESP_OK, smp_parse_server(item, &cfg));
    TEST_ASSERT_EQUAL_STRING("obd0", cfg.name);
    TEST_ASSERT_FALSE(cfg.is_udp);
    TEST_ASSERT_EQUAL(35000, cfg.port);
    TEST_ASSERT_EQUAL(2, cfg.max_clients);   /* code default */
    TEST_ASSERT_EQUAL(30, cfg.keepalive_s);  /* code default */
    TEST_ASSERT_FALSE(cfg.enabled);          /* code default */
    TEST_ASSERT_FALSE(cfg.allow_lan);        /* code default: the unit's
                                                own access point and USB */
    cJSON_Delete(item);
}

static void test_parse_reads_allow_lan(void)
{
    cJSON *on = cJSON_Parse(
        "{\"name\":\"obd0\",\"proto\":\"tcp\",\"port\":35000,"
         "\"allow_lan\":true}");
    cJSON *off = cJSON_Parse(
        "{\"name\":\"obd0\",\"proto\":\"tcp\",\"port\":35000,"
         "\"allow_lan\":false}");
    /* anything that is not the boolean true leaves the server closed */
    cJSON *odd = cJSON_Parse(
        "{\"name\":\"obd0\",\"proto\":\"tcp\",\"port\":35000,"
         "\"allow_lan\":\"yes\"}");
    smp_server_cfg_t cfg;

    TEST_ASSERT_EQUAL(ESP_OK, smp_parse_server(on, &cfg));
    TEST_ASSERT_TRUE(cfg.allow_lan);
    TEST_ASSERT_EQUAL(ESP_OK, smp_parse_server(off, &cfg));
    TEST_ASSERT_FALSE(cfg.allow_lan);
    TEST_ASSERT_EQUAL(ESP_OK, smp_parse_server(odd, &cfg));
    TEST_ASSERT_FALSE(cfg.allow_lan);
    cJSON_Delete(on);
    cJSON_Delete(off);
    cJSON_Delete(odd);
}

/* ---- the settings migration (version 1 -> 2, 2026-12-04) ------------------------- */

static bool lan_of(const cJSON *doc, int idx)
{
    const cJSON *servers = cJSON_GetObjectItemCaseSensitive(doc, "servers");
    const cJSON *item = cJSON_GetArrayItem(servers, idx);

    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "allow_lan"));
}

static void test_migrate_v1_keeps_the_servers_in_use_open(void)
{
    /* the factory table of version 1 as a unit in use has it stored, with
       a server its owner added */
    cJSON *doc = cJSON_Parse(
        "{\"servers\":["
         "{\"name\":\"obd0\",\"proto\":\"tcp\",\"port\":35000,"
          "\"max_clients\":2,\"keepalive_s\":30,\"enabled\":true},"
         "{\"name\":\"slcan0\",\"proto\":\"tcp\",\"port\":3333,"
          "\"enabled\":false},"
         "{\"name\":\"udp3300\",\"proto\":\"udp\",\"port\":3300,"
          "\"enabled\":true}]}");
    char err[96] = "";
    smp_server_cfg_t cfg;

    TEST_ASSERT_NOT_NULL(doc);
    TEST_ASSERT_EQUAL(ESP_OK, smp_migrate(1, doc));

    /* a server that was switched on answers every network as before; the
       one that was switched off gets what a new unit has, and says so with
       a key of its own (a later pass must not read it as "not decided") */
    TEST_ASSERT_TRUE(lan_of(doc, 0));
    TEST_ASSERT_FALSE(lan_of(doc, 1));
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(doc, "servers"), 1),
        "allow_lan")));
    TEST_ASSERT_TRUE(lan_of(doc, 2));

    /* nothing else moved, and the result is a document the validator and
       the parser take */
    const cJSON *servers = cJSON_GetObjectItemCaseSensitive(doc, "servers");

    TEST_ASSERT_EQUAL(3, cJSON_GetArraySize(servers));
    TEST_ASSERT_EQUAL(ESP_OK, smp_validate_servers(servers, err, sizeof(err)));
    TEST_ASSERT_EQUAL(ESP_OK,
                      smp_parse_server(cJSON_GetArrayItem(servers, 0), &cfg));
    TEST_ASSERT_EQUAL_STRING("obd0", cfg.name);
    TEST_ASSERT_EQUAL(35000, cfg.port);
    TEST_ASSERT_TRUE(cfg.enabled);
    TEST_ASSERT_TRUE(cfg.allow_lan);
    TEST_ASSERT_EQUAL(ESP_OK,
                      smp_parse_server(cJSON_GetArrayItem(servers, 1), &cfg));
    TEST_ASSERT_FALSE(cfg.enabled);
    TEST_ASSERT_FALSE(cfg.allow_lan);
    cJSON_Delete(doc);
}

static void test_migrate_keeps_a_value_that_is_there(void)
{
    /* a version 1 document that names the key (a backup edited by hand):
       its word stands */
    cJSON *doc = cJSON_Parse(
        "{\"servers\":["
         "{\"name\":\"a\",\"proto\":\"tcp\",\"port\":1,\"enabled\":true,"
          "\"allow_lan\":false},"
         "{\"name\":\"b\",\"proto\":\"tcp\",\"port\":2,\"enabled\":true},"
         "{\"name\":\"c\",\"proto\":\"tcp\",\"port\":3,\"enabled\":false,"
          "\"allow_lan\":true}]}");

    TEST_ASSERT_EQUAL(ESP_OK, smp_migrate(1, doc));
    TEST_ASSERT_FALSE(lan_of(doc, 0));
    TEST_ASSERT_TRUE(lan_of(doc, 1));
    TEST_ASSERT_TRUE(lan_of(doc, 2));

    /* a second pass changes nothing (a power cut between the migration
       and its save repeats it) */
    TEST_ASSERT_EQUAL(ESP_OK, smp_migrate(1, doc));
    TEST_ASSERT_FALSE(lan_of(doc, 0));
    TEST_ASSERT_TRUE(lan_of(doc, 1));
    TEST_ASSERT_TRUE(lan_of(doc, 2));
    cJSON_Delete(doc);
}

static void test_migrate_v2_and_odd_documents(void)
{
    /* the current version is left alone: its servers say what they mean */
    cJSON *v2 = cJSON_Parse(
        "{\"servers\":[{\"name\":\"a\",\"proto\":\"tcp\",\"port\":1}]}");
    cJSON *none = cJSON_Parse("{}");
    cJSON *odd = cJSON_Parse("{\"servers\":[7,\"x\",null]}");
    cJSON *not_array = cJSON_Parse("{\"servers\":\"all\"}");
    cJSON *scalar = cJSON_Parse("7");

    TEST_ASSERT_EQUAL(ESP_OK, smp_migrate(2, v2));
    TEST_ASSERT_FALSE(lan_of(v2, 0));
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(v2, "servers"), 0),
        "allow_lan"));

    /* no servers stored: the defaults fill them in afterwards */
    TEST_ASSERT_EQUAL(ESP_OK, smp_migrate(1, none));
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(none, "servers"));

    /* items that are no objects are the validator's to refuse */
    TEST_ASSERT_EQUAL(ESP_OK, smp_migrate(1, odd));
    TEST_ASSERT_EQUAL(ESP_OK, smp_migrate(1, not_array));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, smp_migrate(1, scalar));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, smp_migrate(1, NULL));
    cJSON_Delete(v2);
    cJSON_Delete(none);
    cJSON_Delete(odd);
    cJSON_Delete(not_array);
    cJSON_Delete(scalar);
}

static void test_parse_rejects_bad_name(void)
{
    cJSON *item = cJSON_Parse(
        "{\"name\":\"OBD-0!\",\"proto\":\"tcp\",\"port\":1}");
    smp_server_cfg_t cfg;

    TEST_ASSERT_NOT_EQUAL(ESP_OK, smp_parse_server(item, &cfg));
    cJSON_Delete(item);
}

/* ---- cross-item validation ------------------------------------------------------- */

static esp_err_t validate(const char *json, char *err, size_t err_len)
{
    cJSON *arr = cJSON_Parse(json);
    esp_err_t r = smp_validate_servers(arr, err, err_len);

    cJSON_Delete(arr);
    return r;
}

static void test_valid_server_set_accepted(void)
{
    char err[96] = "";

    TEST_ASSERT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"obd0\",\"proto\":\"tcp\",\"port\":35000,"
          "\"enabled\":true},"
         "{\"name\":\"udp0\",\"proto\":\"udp\",\"port\":17,"
          "\"enabled\":true}]", err, sizeof(err)));
}

static void test_duplicate_name_rejected(void)
{
    char err[96] = "";

    TEST_ASSERT_NOT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"proto\":\"tcp\",\"port\":1},"
         "{\"name\":\"a\",\"proto\":\"udp\",\"port\":2}]",
        err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "duplicate"));
}

static void test_enabled_port_clash_rejected(void)
{
    char err[96] = "";

    TEST_ASSERT_NOT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"proto\":\"tcp\",\"port\":23,\"enabled\":true},"
         "{\"name\":\"b\",\"proto\":\"tcp\",\"port\":23,\"enabled\":true}]",
        err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "port"));
}

static void test_disabled_port_park_allowed(void)
{
    char err[96] = "";

    /* a disabled server may park the same port an enabled one uses */
    TEST_ASSERT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"proto\":\"tcp\",\"port\":23,\"enabled\":true},"
         "{\"name\":\"b\",\"proto\":\"tcp\",\"port\":23,\"enabled\":false}]",
        err, sizeof(err)));
}

static void test_max_clients_bounds_enforced(void)
{
    char err[96] = "";

    TEST_ASSERT_NOT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"proto\":\"tcp\",\"port\":1,"
          "\"max_clients\":9}]", err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "max_clients"));
}

static void test_httpd_port_rejected(void)
{
    char err[96] = "";

    /* :80 = httpd; lwip SO_REUSEADDR would let both LISTEN and split
       the SYNs nondeterministically (live find, 2026-07-26) */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"proto\":\"tcp\",\"port\":80,"
          "\"enabled\":true}]", err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "web server"));

    /* disabled park + udp:80 both stay legal */
    TEST_ASSERT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"a\",\"proto\":\"tcp\",\"port\":80,"
          "\"enabled\":false},"
         "{\"name\":\"b\",\"proto\":\"udp\",\"port\":80,"
          "\"enabled\":true}]", err, sizeof(err)));
}

void run_policy_tests(void)
{
    RUN_TEST(test_backoff_progression_and_cap);
    RUN_TEST(test_accept_until_max_then_reject);
    RUN_TEST(test_parse_fills_code_defaults);
    RUN_TEST(test_parse_rejects_bad_name);
    RUN_TEST(test_parse_reads_allow_lan);
    RUN_TEST(test_migrate_v1_keeps_the_servers_in_use_open);
    RUN_TEST(test_migrate_keeps_a_value_that_is_there);
    RUN_TEST(test_migrate_v2_and_odd_documents);
    RUN_TEST(test_valid_server_set_accepted);
    RUN_TEST(test_duplicate_name_rejected);
    RUN_TEST(test_enabled_port_clash_rejected);
    RUN_TEST(test_disabled_port_park_allowed);
    RUN_TEST(test_max_clients_bounds_enforced);
    RUN_TEST(test_httpd_port_rejected);
}
