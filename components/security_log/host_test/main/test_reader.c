/**
 * @file test_reader.c
 * @brief Host tests for the security log's pure half, third file: what
 *        works on all rings at once. The next sequence number, the number
 *        of this start, the merge for a reader, the reason for a ring per
 *        class (a flood in one leaves the others alone) and how soon an
 *        event's file is due. Run from test_main.c.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "security_log_core.h"

/* the device's layout: access, change, data */
static sl_ring_t s_r[SECURITY_LOG_CLASSES];

#define ACC (&s_r[SECURITY_LOG_ACCESS])
#define CHG (&s_r[SECURITY_LOG_CHANGE])
#define DAT (&s_r[SECURITY_LOG_DATA])

/** An event of start 7 at @p uptime. */
static security_log_entry_t ev(uint8_t event, const char *who,
                               const char *detail, uint32_t uptime)
{
    security_log_entry_t e;

    sl_make(&e, event, SECURITY_LOG_VIA_HTTP, who, detail, 0, uptime, 7);
    return e;
}

/** @p n records that never fold (each has a detail of its own), seq from
 *  @p first_seq. */
static void fill(sl_ring_t *r, size_t n, uint32_t first_seq)
{
    for (size_t i = 0; i < n; i++)
    {
        char detail[SECURITY_LOG_DETAIL_LEN];

        snprintf(detail, sizeof(detail), "n%u", (unsigned)(first_seq + i));
        security_log_entry_t e = ev(SECURITY_LOG_SETTINGS, "10.0.0.1", detail,
                                    (uint32_t)i);
        TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(r, &e, first_seq + (uint32_t)i));
    }
}

void test_next_seq(void)
{
    memset(s_r, 0, sizeof(s_r));

    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(s_r, SECURITY_LOG_CLASSES));
    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(NULL, 0));
    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(NULL, SECURITY_LOG_CLASSES));
    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(s_r, 0));

    fill(ACC, 3, 10);  /* 10, 11, 12 */
    fill(CHG, 2, 40);  /* 40, 41     */
    TEST_ASSERT_EQUAL_UINT32(42, sl_next_seq(s_r, SECURITY_LOG_CLASSES));
    TEST_ASSERT_EQUAL_UINT32(13, sl_next_seq(s_r, 1));  /* the first ring alone */
    TEST_ASSERT_EQUAL_UINT32(42, sl_next_seq(CHG, 1));  /* the second alone     */

    /* the third ring counts like the others */
    fill(DAT, 2, 70);  /* 70, 71 */
    TEST_ASSERT_EQUAL_UINT32(72, sl_next_seq(s_r, SECURITY_LOG_CLASSES));
    TEST_ASSERT_EQUAL_UINT32(42, sl_next_seq(s_r, 2));

    /* the highest counts, wherever it sits (a file that was put together) */
    ACC->e[0].seq = 900;
    TEST_ASSERT_EQUAL_UINT32(901, sl_next_seq(s_r, SECURITY_LOG_CLASSES));

    /* the counter's end */
    DAT->e[1].seq = 0xFFFFFFFFU;
    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(s_r, SECURITY_LOG_CLASSES));
}

void test_next_boot(void)
{
    memset(s_r, 0, sizeof(s_r));

    /* an empty log: the first start */
    TEST_ASSERT_EQUAL_UINT16(1, sl_next_boot(s_r, SECURITY_LOG_CLASSES));
    TEST_ASSERT_EQUAL_UINT16(1, sl_next_boot(NULL, 0));

    fill(ACC, 3, 10);  /* 10, 11, 12: start 7 (ev()) */
    TEST_ASSERT_EQUAL_UINT16(8, sl_next_boot(s_r, SECURITY_LOG_CLASSES));
    TEST_ASSERT_EQUAL_UINT16(8, sl_next_boot(ACC, 1));

    /* the NEWEST record's start counts, not the highest one: another
       class holds older records of a later number (a log that started over
       at the counter's end) */
    fill(CHG, 2, 4);   /* 4, 5 */
    CHG->e[0].boot = 900;
    CHG->e[1].boot = 901;
    TEST_ASSERT_EQUAL_UINT16(8, sl_next_boot(s_r, SECURITY_LOG_CLASSES));

    CHG->e[1].seq = 13;  /* now the newest of all */
    TEST_ASSERT_EQUAL_UINT16(902, sl_next_boot(s_r, SECURITY_LOG_CLASSES));

    /* a record of the data class is the newest: its start counts */
    fill(DAT, 1, 20);
    DAT->e[0].boot = 40;
    TEST_ASSERT_EQUAL_UINT16(41, sl_next_boot(s_r, SECURITY_LOG_CLASSES));
    TEST_ASSERT_EQUAL_UINT16(902, sl_next_boot(s_r, 2));

    /* the counter's end: 1 again, never 0 */
    DAT->e[0].boot = 0xFFFF;
    TEST_ASSERT_EQUAL_UINT16(1, sl_next_boot(s_r, SECURITY_LOG_CLASSES));
}

void test_merge(void)
{
    static security_log_entry_t out[SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY];
    security_log_entry_t e;

    memset(s_r, 0, sizeof(s_r));

    /* access 1 3 4 7, change 2 5 6 */
    const uint32_t acc[] = { 1, 3, 4, 7 };
    const uint32_t chg[] = { 2, 5, 6 };

    for (size_t i = 0; i < 4; i++)
    {
        char who[40];

        snprintf(who, sizeof(who), "10.0.0.%u", (unsigned)acc[i]);
        e = ev(SECURITY_LOG_LOGIN, who, "", acc[i]);
        sl_ring_add(ACC, &e, acc[i]);
    }

    for (size_t i = 0; i < 3; i++)
    {
        char detail[SECURITY_LOG_DETAIL_LEN];

        snprintf(detail, sizeof(detail), "doc%u", (unsigned)chg[i]);
        e = ev(SECURITY_LOG_SETTINGS, "", detail, chg[i]);
        sl_ring_add(CHG, &e, chg[i]);
    }

    TEST_ASSERT_EQUAL(7, sl_merge(s_r, SECURITY_LOG_CLASSES, out,
                                  SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY));

    for (size_t i = 0; i < 7; i++)
    {
        TEST_ASSERT_EQUAL_UINT32(7 - i, out[i].seq); /* newest first */
    }

    TEST_ASSERT_EQUAL(SECURITY_LOG_LOGIN, out[0].event);
    TEST_ASSERT_EQUAL(SECURITY_LOG_SETTINGS, out[1].event);
    TEST_ASSERT_EQUAL_STRING("doc6", out[1].detail);

    /* a reader with room for three gets the three newest */
    memset(out, 0, sizeof(out));
    TEST_ASSERT_EQUAL(3, sl_merge(s_r, SECURITY_LOG_CLASSES, out, 3));
    TEST_ASSERT_EQUAL_UINT32(7, out[0].seq);
    TEST_ASSERT_EQUAL_UINT32(5, out[2].seq);
    TEST_ASSERT_EQUAL_UINT32(0, out[3].seq);

    /* one ring, none, no room, more rings than the log has */
    TEST_ASSERT_EQUAL(4, sl_merge(ACC, 1, out, 10));
    TEST_ASSERT_EQUAL_UINT32(7, out[0].seq);
    TEST_ASSERT_EQUAL(3, sl_merge(CHG, 1, out, 10));
    TEST_ASSERT_EQUAL_UINT32(6, out[0].seq);
    TEST_ASSERT_EQUAL(0, sl_merge(NULL, 0, out, 10));
    TEST_ASSERT_EQUAL(0, sl_merge(NULL, SECURITY_LOG_CLASSES, out, 10));
    TEST_ASSERT_EQUAL(0, sl_merge(s_r, SECURITY_LOG_CLASSES, out, 0));
    TEST_ASSERT_EQUAL(0, sl_merge(s_r, SECURITY_LOG_CLASSES + 1, out, 10));

    /* the data ring's records take their place by their numbers */
    e = ev(SECURITY_LOG_DATA_READ, "10.0.0.9", "export", 8);
    sl_ring_add(DAT, &e, 8);
    e = ev(SECURITY_LOG_DATA_READ, "10.0.0.9", "dl_1764892800.db", 9);
    sl_ring_add(DAT, &e, 9);
    TEST_ASSERT_EQUAL(9, sl_merge(s_r, SECURITY_LOG_CLASSES, out, 20));
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA_READ, out[0].event);
    TEST_ASSERT_EQUAL_STRING("dl_1764892800.db", out[0].detail);
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA_READ, out[1].event);
    TEST_ASSERT_EQUAL_STRING("export", out[1].detail);
    TEST_ASSERT_EQUAL(SECURITY_LOG_LOGIN, out[2].event);
    TEST_ASSERT_EQUAL(7, sl_merge(s_r, 2, out, 20)); /* without the third ring */

    /* all rings full: 384 records, in order */
    memset(s_r, 0, sizeof(s_r));

    for (uint32_t i = 0; i < SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY; i++)
    {
        static const uint8_t KIND[SECURITY_LOG_CLASSES] =
        {
            SECURITY_LOG_LOGIN, SECURITY_LOG_SETTINGS, SECURITY_LOG_DATA_READ,
        };
        char detail[SECURITY_LOG_DETAIL_LEN];

        snprintf(detail, sizeof(detail), "n%u", (unsigned)i);
        e = ev(KIND[i % SECURITY_LOG_CLASSES], "", detail, i);
        sl_ring_add(&s_r[sl_class_of(e.event)], &e, i + 1);
    }

    TEST_ASSERT_EQUAL(SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY,
                      sl_merge(s_r, SECURITY_LOG_CLASSES, out,
                               SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY));

    for (size_t i = 0; i < SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY; i++)
    {
        TEST_ASSERT_EQUAL_UINT32(SECURITY_LOG_CLASSES * SECURITY_LOG_CAPACITY - i,
                                 out[i].seq);
    }
}

void test_flood_leaves_the_changes(void)
{
    /* the reason for a ring per class: 10,000 wrong passwords from changing
       peers fill the access ring and push nothing out of the change ring */
    memset(s_r, 0, sizeof(s_r));

    security_log_entry_t e = ev(SECURITY_LOG_PASSWORD, "10.0.0.1", "changed", 1);
    uint32_t seq = 1;
    sl_ring_add(CHG, &e, seq++);

    for (uint32_t i = 0; i < 10000; i++)
    {
        char who[40];

        snprintf(who, sizeof(who), "10.0.%u.%u", (unsigned)(i / 250), (unsigned)(i % 250));
        e = ev(SECURITY_LOG_LOGIN_FAILED, who, "", 2 + i);

        if (sl_ring_add(&s_r[sl_class_of(e.event)], &e, seq) == SL_ADDED)
        {
            seq++;
        }
    }

    TEST_ASSERT_EQUAL(SECURITY_LOG_CAPACITY, ACC->n);
    TEST_ASSERT_EQUAL(1, CHG->n);
    TEST_ASSERT_EQUAL(0, DAT->n);
    TEST_ASSERT_EQUAL(SECURITY_LOG_PASSWORD, CHG->e[0].event);
    TEST_ASSERT_EQUAL_UINT32(1, CHG->e[0].seq);
    TEST_ASSERT_EQUAL_UINT32(10002, sl_next_seq(s_r, SECURITY_LOG_CLASSES));
}

void test_data_flood_leaves_the_rest(void)
{
    /* the reason for the third ring: an app that reads the export after
       every drive (a read every 20 minutes for 10,000 drives, so none
       folds) and a logger that makes room between them fill the data
       ring, and leave the sign-ins and the changes as they were: the
       record of a log file that somebody removed is a change, and it is
       still there */
    memset(s_r, 0, sizeof(s_r));

    uint32_t seq = 1;
    security_log_entry_t e = ev(SECURITY_LOG_LOGIN, "10.0.0.1", "", 1);

    sl_ring_add(ACC, &e, seq++);
    e = ev(SECURITY_LOG_PASSWORD, "10.0.0.1", "changed", 2);
    sl_ring_add(CHG, &e, seq++);
    e = ev(SECURITY_LOG_DATA_DELETED, "10.0.0.66", "dl_1764000000.db", 3);
    sl_ring_add(&s_r[sl_class_of(e.event)], &e, seq++);
    e = ev(SECURITY_LOG_CARD_FORMAT, "10.0.0.66", "exfat", 4);
    sl_ring_add(&s_r[sl_class_of(e.event)], &e, seq++);

    for (uint32_t i = 0; i < 10000; i++)
    {
        e = ev((i % 50U == 49U) ? SECURITY_LOG_DATA_EXPIRED : SECURITY_LOG_DATA_READ,
               "10.0.0.20", "export", 10 + i * 1200U);

        if (sl_ring_add(&s_r[sl_class_of(e.event)], &e, seq) == SL_ADDED)
        {
            seq++;
        }
    }

    TEST_ASSERT_EQUAL(1, ACC->n);
    TEST_ASSERT_EQUAL(SECURITY_LOG_LOGIN, ACC->e[0].event);
    TEST_ASSERT_EQUAL(3, CHG->n);
    TEST_ASSERT_EQUAL(SECURITY_LOG_PASSWORD, CHG->e[0].event);
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA_DELETED, CHG->e[1].event);
    TEST_ASSERT_EQUAL_STRING("10.0.0.66", CHG->e[1].who);
    TEST_ASSERT_EQUAL_STRING("dl_1764000000.db", CHG->e[1].detail);
    TEST_ASSERT_EQUAL(SECURITY_LOG_CARD_FORMAT, CHG->e[2].event);
    TEST_ASSERT_EQUAL_STRING("exfat", CHG->e[2].detail);
    TEST_ASSERT_EQUAL(SECURITY_LOG_CAPACITY, DAT->n);
    /* the newest 128 of the data class: the last one is the 10,000th */
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA_EXPIRED, DAT->e[SECURITY_LOG_CAPACITY - 1].event);
    TEST_ASSERT_EQUAL(SECURITY_LOG_DATA_READ, DAT->e[SECURITY_LOG_CAPACITY - 2].event);
    TEST_ASSERT_EQUAL_UINT32(10004, DAT->e[SECURITY_LOG_CAPACITY - 1].seq);
    TEST_ASSERT_EQUAL_UINT32(10005, sl_next_seq(s_r, SECURITY_LOG_CLASSES));

    /* the same reads inside the window are one record: a backfill of 300
       pages, one every two seconds, is a count */
    memset(s_r, 0, sizeof(s_r));
    seq = 1;

    for (uint32_t i = 0; i < 300; i++)
    {
        e = ev(SECURITY_LOG_DATA_READ, "10.0.0.20", "export", 100 + i * 2U);

        if (sl_ring_add(DAT, &e, seq) == SL_ADDED)
        {
            seq++;
        }
    }

    TEST_ASSERT_EQUAL(1, DAT->n);
    TEST_ASSERT_EQUAL_UINT16(300, DAT->e[0].count);
    TEST_ASSERT_EQUAL_UINT16(598, DAT->e[0].span_s);
}

void test_write_within(void)
{
    /* a change: at once, new or not; a log file removed by somebody and a
       format of the card are changes */
    TEST_ASSERT_EQUAL_UINT32(0, sl_write_within_ms(SECURITY_LOG_PASSWORD, SL_ADDED));
    TEST_ASSERT_EQUAL_UINT32(0, sl_write_within_ms(SECURITY_LOG_SETTINGS, SL_FOLDED));
    TEST_ASSERT_EQUAL_UINT32(0, sl_write_within_ms(SECURITY_LOG_FW_ROLLBACK, SL_ADDED));
    TEST_ASSERT_EQUAL_UINT32(0, sl_write_within_ms(SECURITY_LOG_DATA_DELETED, SL_ADDED));
    TEST_ASSERT_EQUAL_UINT32(0, sl_write_within_ms(SECURITY_LOG_DATA_DELETED, SL_FOLDED));
    TEST_ASSERT_EQUAL_UINT32(0, sl_write_within_ms(SECURITY_LOG_CARD_FORMAT, SL_ADDED));

    /* an access: 5 s for a new record, 60 s for a count */
    TEST_ASSERT_EQUAL_UINT32(5000, sl_write_within_ms(SECURITY_LOG_LOGIN, SL_ADDED));
    TEST_ASSERT_EQUAL_UINT32(60000, sl_write_within_ms(SECURITY_LOG_LOGIN_FAILED, SL_FOLDED));

    /* the data class: 5 s for a new record, ten minutes for a count. A
       page that reads the logged values while the car drives raises one
       count for hours: a write a minute for that would be ten writes in
       ten minutes, which the firmware's flash watch reports as churn */
    TEST_ASSERT_EQUAL_UINT32(5000, sl_write_within_ms(SECURITY_LOG_DATA_READ, SL_ADDED));
    TEST_ASSERT_EQUAL_UINT32(600000, sl_write_within_ms(SECURITY_LOG_DATA_READ, SL_FOLDED));
    TEST_ASSERT_EQUAL_UINT32(5000, sl_write_within_ms(SECURITY_LOG_DATA_EXPIRED, SL_ADDED));
    TEST_ASSERT_EQUAL_UINT32(600000, sl_write_within_ms(SECURITY_LOG_DATA_EXPIRED, SL_FOLDED));
    TEST_ASSERT_TRUE(SL_DATA_FOLD_MS >= 2U * 60000U); /* never a write in each of ten minutes */

    /* a number of the data class that this build does not know: as the
       class goes */
    TEST_ASSERT_EQUAL_UINT32(5000, sl_write_within_ms(200, SL_ADDED));
    TEST_ASSERT_EQUAL_UINT32(600000, sl_write_within_ms(200, SL_FOLDED));
}
