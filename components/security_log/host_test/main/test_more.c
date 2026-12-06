/**
 * @file test_more.c
 * @brief Host tests for the security log's pure half, second file: the
 *        classes and the stored numbers, the names, and the time of a
 *        record that was filed before the clock was known
 *        (sl_ring_set_times()). Run from test_main.c.
 */
#include <string.h>

#include "unity.h"

#include "security_log_core.h"

void test_classes(void)
{
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(SECURITY_LOG_LOGIN));
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(SECURITY_LOG_LOGIN_FAILED));
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(SECURITY_LOG_LOGOUT));
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(SECURITY_LOG_TOKEN_REFUSED));
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(SECURITY_LOG_CROSS_SITE));
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(SECURITY_LOG_BLE_PAIRED));
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(SECURITY_LOG_BLE_PAIR_FAILED));
    TEST_ASSERT_EQUAL(SECURITY_LOG_ACCESS, sl_class_of(31));

    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(32));
    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(SECURITY_LOG_PASSWORD));
    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(SECURITY_LOG_FACTORY_RESET));
    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(SECURITY_LOG_FW_ROLLBACK));
    /* a log file that somebody removed and a format of the card are
       changes (2026-12-05): no reader of the data pushes them out */
    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(SECURITY_LOG_DATA_DELETED));
    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(SECURITY_LOG_CARD_FORMAT));
    /* Bluetooth pairing opened for a new phone (2026-12-05) */
    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(SECURITY_LOG_BLE_PAIRING));
    TEST_ASSERT_EQUAL(SECURITY_LOG_CHANGE, sl_class_of(63));

    /* who read the recorded data, and the logger's own removal
       (2026-12-05): 64 and up */
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA, sl_class_of(64));
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA, sl_class_of(SECURITY_LOG_DATA_READ));
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA, sl_class_of(SECURITY_LOG_DATA_EXPIRED));
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA, sl_class_of(255));
    TEST_ASSERT_EQUAL(3, SECURITY_LOG_CLASSES);

    /* the stored numbers: a renumbering would misread every file in the field */
    TEST_ASSERT_EQUAL(1, SECURITY_LOG_LOGIN);
    TEST_ASSERT_EQUAL(2, SECURITY_LOG_LOGIN_FAILED);
    TEST_ASSERT_EQUAL(7, SECURITY_LOG_BLE_PAIR_FAILED);
    TEST_ASSERT_EQUAL(32, SECURITY_LOG_PASSWORD);
    TEST_ASSERT_EQUAL(38, SECURITY_LOG_FACTORY_RESET);
    TEST_ASSERT_EQUAL(44, SECURITY_LOG_FW_ROLLBACK);
    TEST_ASSERT_EQUAL(45, SECURITY_LOG_DATA_DELETED);
    TEST_ASSERT_EQUAL(46, SECURITY_LOG_CARD_FORMAT);
    TEST_ASSERT_EQUAL(47, SECURITY_LOG_BLE_PAIRING);
    TEST_ASSERT_EQUAL(64, SECURITY_LOG_DATA_READ);
    TEST_ASSERT_EQUAL(65, SECURITY_LOG_DATA_EXPIRED);
    TEST_ASSERT_EQUAL(0, SECURITY_LOG_ACCESS);
    TEST_ASSERT_EQUAL(1, SECURITY_LOG_CHANGE);
    TEST_ASSERT_EQUAL(2, SECURITY_LOG_DATA);
    TEST_ASSERT_EQUAL(4, SECURITY_LOG_VIA_BUTTON);
}

void test_names(void)
{
    static const uint8_t known[] =
    {
        SECURITY_LOG_LOGIN, SECURITY_LOG_LOGIN_FAILED, SECURITY_LOG_LOGOUT,
        SECURITY_LOG_TOKEN_REFUSED, SECURITY_LOG_CROSS_SITE, SECURITY_LOG_BLE_PAIRED,
        SECURITY_LOG_BLE_PAIR_FAILED, SECURITY_LOG_PASSWORD, SECURITY_LOG_TOKEN_CREATED,
        SECURITY_LOG_TOKEN_REVOKED, SECURITY_LOG_SETTINGS, SECURITY_LOG_FW_INSTALLED,
        SECURITY_LOG_FW_REFUSED, SECURITY_LOG_FACTORY_RESET, SECURITY_LOG_BACKUP_EXPORT,
        SECURITY_LOG_BACKUP_RESTORE, SECURITY_LOG_BLE_PASSKEY,
        SECURITY_LOG_DEVELOPER_MODE, SECURITY_LOG_SETUP, SECURITY_LOG_FW_ROLLBACK,
        SECURITY_LOG_DATA_DELETED, SECURITY_LOG_CARD_FORMAT, SECURITY_LOG_DATA_READ,
        SECURITY_LOG_DATA_EXPIRED, SECURITY_LOG_BLE_PAIRING,
    };
    const size_t n = sizeof(known) / sizeof(known[0]);

    /* every event has a word of its own (a page and a bench key on it) */
    for (size_t i = 0; i < n; i++)
    {
        const char *a = security_log_event_name(known[i]);

        TEST_ASSERT_TRUE(strcmp(a, "unknown") != 0);
        TEST_ASSERT_TRUE(strlen(a) > 0);

        for (size_t k = i + 1; k < n; k++)
        {
            TEST_ASSERT_TRUE(strcmp(a, security_log_event_name(known[k])) != 0);
        }
    }

    TEST_ASSERT_EQUAL_STRING("login_failed", security_log_event_name(SECURITY_LOG_LOGIN_FAILED));
    TEST_ASSERT_EQUAL_STRING("factory_reset", security_log_event_name(SECURITY_LOG_FACTORY_RESET));
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_event_name(SECURITY_LOG_NONE));
    TEST_ASSERT_EQUAL_STRING("data_read", security_log_event_name(SECURITY_LOG_DATA_READ));
    TEST_ASSERT_EQUAL_STRING("data_deleted", security_log_event_name(SECURITY_LOG_DATA_DELETED));
    TEST_ASSERT_EQUAL_STRING("card_format", security_log_event_name(SECURITY_LOG_CARD_FORMAT));
    TEST_ASSERT_EQUAL_STRING("data_expired", security_log_event_name(SECURITY_LOG_DATA_EXPIRED));
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_event_name(31));
    TEST_ASSERT_EQUAL_STRING("ble_pairing", security_log_event_name(SECURITY_LOG_BLE_PAIRING));
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_event_name(48));
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_event_name(63));
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_event_name(66));
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_event_name(255));

    TEST_ASSERT_EQUAL_STRING("device", security_log_via_name(SECURITY_LOG_VIA_DEVICE));
    TEST_ASSERT_EQUAL_STRING("http", security_log_via_name(SECURITY_LOG_VIA_HTTP));
    TEST_ASSERT_EQUAL_STRING("ble", security_log_via_name(SECURITY_LOG_VIA_BLE));
    TEST_ASSERT_EQUAL_STRING("console", security_log_via_name(SECURITY_LOG_VIA_CONSOLE));
    TEST_ASSERT_EQUAL_STRING("button", security_log_via_name(SECURITY_LOG_VIA_BUTTON));
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_via_name(9));

    TEST_ASSERT_EQUAL_STRING("access", security_log_class_name(SECURITY_LOG_ACCESS));
    TEST_ASSERT_EQUAL_STRING("change", security_log_class_name(SECURITY_LOG_CHANGE));
    TEST_ASSERT_EQUAL_STRING("data", security_log_class_name(SECURITY_LOG_DATA));
}

/* ---- the time of a record filed before the clock was known ----------------------- */

static sl_ring_t s_r;

/** A record of start @p boot filed @p uptime seconds into it, with the
 *  time @p time (0: the clock was not known). */
static void put(uint8_t event, const char *detail, uint32_t time,
                uint32_t uptime, uint16_t boot, uint32_t seq)
{
    security_log_entry_t e;

    sl_make(&e, event, SECURITY_LOG_VIA_DEVICE, "", detail, time, uptime, boot);
    (void)sl_ring_add(&s_r, &e, seq);
}

void test_set_times_of_this_start(void)
{
    memset(&s_r, 0, sizeof(s_r));

    /* the start's own records, 7 s in, before the clock chip was read */
    put(SECURITY_LOG_FACTORY_RESET, "full, card erased", 0, 7, 3, 1);
    put(SECURITY_LOG_FW_ROLLBACK, "after three crashes", 0, 7, 3, 2);
    /* and one from a minute later, the clock still unknown */
    put(SECURITY_LOG_SETTINGS, "wifi_manager", 0, 67, 3, 3);

    /* the clock is known 100 s into the start: it reads 1,796,336,000 */
    TEST_ASSERT_EQUAL(3, sl_ring_set_times(&s_r, 3, 1796336000U, 100));
    TEST_ASSERT_EQUAL_UINT32(1796336000U - 93U, s_r.e[0].time);
    TEST_ASSERT_EQUAL_UINT32(1796336000U - 93U, s_r.e[1].time);
    TEST_ASSERT_EQUAL_UINT32(1796336000U - 33U, s_r.e[2].time);

    /* nothing else of a record moved */
    TEST_ASSERT_EQUAL_UINT32(1, s_r.e[0].seq);
    TEST_ASSERT_EQUAL_UINT32(7, s_r.e[0].uptime_s);
    TEST_ASSERT_EQUAL_UINT16(3, s_r.e[0].boot);
    TEST_ASSERT_EQUAL_UINT16(1, s_r.e[0].count);
    TEST_ASSERT_EQUAL_STRING("full, card erased", s_r.e[0].detail);

    /* a second look changes nothing: every record has its time */
    TEST_ASSERT_EQUAL(0, sl_ring_set_times(&s_r, 3, 1796336500U, 600));
    TEST_ASSERT_EQUAL_UINT32(1796336000U - 93U, s_r.e[0].time);

    /* a record filed in the very second the clock became known */
    put(SECURITY_LOG_PASSWORD, "set", 0, 700, 3, 4);
    TEST_ASSERT_EQUAL(1, sl_ring_set_times(&s_r, 3, 1796336600U, 700));
    TEST_ASSERT_EQUAL_UINT32(1796336600U, s_r.e[3].time);
}

void test_set_times_leaves_the_rest(void)
{
    memset(&s_r, 0, sizeof(s_r));

    /* a record of an earlier start without a time: nothing says when that
       start was */
    put(SECURITY_LOG_FACTORY_RESET, "", 0, 7, 2, 1);
    /* a record of this start that has its time */
    put(SECURITY_LOG_SETTINGS, "wifi_manager", 1796330000U, 5, 3, 2);
    /* a record of this start filed "after" the moment the clock is read
       (it cannot be, and is not guessed at) */
    put(SECURITY_LOG_SETTINGS, "mqtt_client", 0, 900, 3, 3);

    TEST_ASSERT_EQUAL(0, sl_ring_set_times(&s_r, 3, 1796336000U, 100));
    TEST_ASSERT_EQUAL_UINT32(0, s_r.e[0].time);
    TEST_ASSERT_EQUAL_UINT32(1796330000U, s_r.e[1].time);
    TEST_ASSERT_EQUAL_UINT32(0, s_r.e[2].time);

    /* a clock that reads less than the start is long: no time before 1970,
       and none of 0 (0 means "not known") */
    memset(&s_r, 0, sizeof(s_r));
    put(SECURITY_LOG_SETTINGS, "wifi_manager", 0, 10, 3, 1);
    TEST_ASSERT_EQUAL(0, sl_ring_set_times(&s_r, 3, 50, 100));
    TEST_ASSERT_EQUAL(0, sl_ring_set_times(&s_r, 3, 90, 100));
    TEST_ASSERT_EQUAL(0, sl_ring_set_times(&s_r, 3, 0, 100));
    TEST_ASSERT_EQUAL_UINT32(0, s_r.e[0].time);
    TEST_ASSERT_EQUAL(1, sl_ring_set_times(&s_r, 3, 91, 100));
    TEST_ASSERT_EQUAL_UINT32(1, s_r.e[0].time);

    /* an empty ring */
    memset(&s_r, 0, sizeof(s_r));
    TEST_ASSERT_EQUAL(0, sl_ring_set_times(&s_r, 3, 1796336000U, 100));
}

void test_set_times_and_the_file(void)
{
    static uint8_t image[4 * SL_REC_LEN];
    static sl_ring_t back;

    memset(&s_r, 0, sizeof(s_r));
    put(SECURITY_LOG_FACTORY_RESET, "full, card erased", 0, 7, 3, 1);
    TEST_ASSERT_EQUAL(1, sl_ring_set_times(&s_r, 3, 1796336000U, 8));

    /* the time is in the stored record, under a CRC that holds */
    size_t len = sl_ring_image(&s_r, image, sizeof(image));

    TEST_ASSERT_EQUAL(SL_REC_LEN, len);
    memset(&back, 0, sizeof(back));

    size_t bad = 9;

    TEST_ASSERT_EQUAL(1, sl_ring_load(&back, image, len, &bad));
    TEST_ASSERT_EQUAL(0, bad);
    TEST_ASSERT_EQUAL_UINT32(1796336000U - 1U, back.e[0].time);
    TEST_ASSERT_EQUAL_UINT32(7, back.e[0].uptime_s);

    /* a repeat still folds into it: the fold goes by the start and the
       seconds into it, not by the time */
    security_log_entry_t again;

    sl_make(&again, SECURITY_LOG_FACTORY_RESET, SECURITY_LOG_VIA_DEVICE, "",
            "full, card erased", 1796336010U, 17, 3);
    TEST_ASSERT_EQUAL(SL_FOLDED, sl_ring_add(&s_r, &again, 2));
    TEST_ASSERT_EQUAL_UINT16(2, s_r.e[0].count);
    TEST_ASSERT_EQUAL_UINT32(1796336000U - 1U, s_r.e[0].time);
}
