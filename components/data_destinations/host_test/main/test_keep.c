/**
 * @file test_keep.c
 * @brief Host tests for the rows whose connection stays open between two
 *        sends (data_destinations_keep.c, 2026-12-16): the setting, which
 *        rows get one, where a period counts from and the poster's wait.
 */
#include <string.h>

#include "unity.h"

#include "data_destinations_private.h"

#define US(ms) ((int64_t)(ms) * 1000)

static dd_config_t s_cfg;

static void table(const char *json)
{
    char err[DD_ERR_LEN] = "";
    cJSON *o = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL(o);
    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              dd_config_parse(o, &s_cfg, err, sizeof(err)),
                              err);
    cJSON_Delete(o);
}

/* off unless the row says so: a table from before that day connects for
   each send as it did */
void test_keep_off_by_default(void)
{
    table("{\"enabled\":true,\"destinations\":["
          "{\"name\":\"a\",\"type\":\"https\",\"url\":\"h/x\"},"
          "{\"name\":\"b\",\"type\":\"http\",\"url\":\"h/x\","
          "\"keep_open\":1}]}");
    TEST_ASSERT_FALSE(s_cfg.dest[0].keep_open);
    TEST_ASSERT_FALSE(s_cfg.dest[1].keep_open); /* no boolean: ignored */
    TEST_ASSERT_EQUAL_INT(-1, dd_keep_slot(&s_cfg, 0));
    TEST_ASSERT_EQUAL_INT(-1, dd_keep_slot(&s_cfg, 1));
}

#define KEEP ",\"keep_open\":true}"

/* the first two that can have one: not a row that is off, not MQTT, not
   ABRP, not a period over a minute */
void test_keep_first_two_rows(void)
{
    table("{\"enabled\":true,\"destinations\":["
          "{\"name\":\"m\",\"type\":\"mqtt\"" KEEP ","
          "{\"name\":\"p\",\"type\":\"abrp\",\"auth_token\":\"t\"" KEEP ","
          "{\"name\":\"o\",\"type\":\"http\",\"url\":\"h/x\","
          "\"enabled\":false" KEEP ","
          "{\"name\":\"l\",\"type\":\"http\",\"url\":\"h/x\","
          "\"period_s\":61" KEEP ","
          "{\"name\":\"a\",\"type\":\"http\",\"url\":\"h/x\","
          "\"period_s\":60" KEEP ","
          "{\"name\":\"n\",\"type\":\"https\",\"url\":\"h/x\"},"
          "{\"name\":\"b\",\"type\":\"https\",\"url\":\"h/x\","
          "\"period_s\":1" KEEP ","
          "{\"name\":\"c\",\"type\":\"https\",\"url\":\"h/x\","
          "\"period_s\":1" KEEP "]}");

    static const int WANT[] = { -1, -1, -1, -1, 0, -1, 1, -1 };

    for (size_t i = 0; i < 8; i++)
    {
        TEST_ASSERT_EQUAL_INT_MESSAGE(WANT[i], dd_keep_slot(&s_cfg, i),
                                      s_cfg.dest[i].name);
    }

    TEST_ASSERT_EQUAL_INT(-1, dd_keep_slot(&s_cfg, 8));
    TEST_ASSERT_EQUAL_INT(-1, dd_keep_slot(NULL, 0));
}

/* a lap a few ms late does not push the next one back; a row that was not
   due yet (never sent, a Test) or is half a period late starts over */
void test_keep_period_does_not_drift(void)
{
    dd_state_t st = { 0 };

    TEST_ASSERT_EQUAL_INT64(US(500), dd_keep_from(&st, 1, US(500)));
    st.next_due_us = US(5000);
    TEST_ASSERT_EQUAL_INT64(US(5000), dd_keep_from(&st, 1, US(5000)));
    TEST_ASSERT_EQUAL_INT64(US(5000), dd_keep_from(&st, 1, US(5020)));
    TEST_ASSERT_EQUAL_INT64(US(5000), dd_keep_from(&st, 1, US(5499)));
    TEST_ASSERT_EQUAL_INT64(US(5500), dd_keep_from(&st, 1, US(5500)));
    TEST_ASSERT_EQUAL_INT64(US(6000), dd_keep_from(&st, 1, US(6000)));
    TEST_ASSERT_EQUAL_INT64(US(4000), dd_keep_from(&st, 1, US(4000)));

    /* an hour of a row every second, each lap 20 ms late */
    int64_t now = US(5000);

    for (int i = 0; i < 3600; i++)
    {
        dd_sched_after(&st, 1, true, dd_keep_from(&st, 1, now));
        now = st.next_due_us + US(20);
    }

    TEST_ASSERT_EQUAL_INT64(US(5000 + 3600 * 1000), st.next_due_us);
}

void test_keep_lap(void)
{
    TEST_ASSERT_EQUAL_UINT32(DD_LAP_MS, dd_keep_lap_ms(US(9000), US(1000)));
    TEST_ASSERT_EQUAL_UINT32(940, dd_keep_lap_ms(US(1940), US(1000)));
    TEST_ASSERT_EQUAL_UINT32(DD_LAP_MIN_MS,
                             dd_keep_lap_ms(US(1000), US(1000)));
    TEST_ASSERT_EQUAL_UINT32(DD_LAP_MIN_MS, dd_keep_lap_ms(0, US(1000)));
}
