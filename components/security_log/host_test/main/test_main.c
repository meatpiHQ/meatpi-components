/**
 * @file test_main.c
 * @brief Host tests for the security log's pure half: the stored record
 *        against bytes made apart from this code, what a damaged record
 *        does, the texts, the two classes, the ring and its overflow, the
 *        fold of a repeat and its limits, a file image in and out, the
 *        sequence number, the merge for a reader. The classes, the
 *        names and the time of a record filed before the clock was known
 *        are in test_more.c.
 *        Expected: 19 Tests 0 Failures 0 Ignored.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "security_log_core.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* ---- fixtures ------------------------------------------------------------------- */

/* One record made with Python's struct and binascii.crc_hqx(data, 0xFFFF),
   not with the code under test:
   seq 0x01020304, time 0x6B2A1C80, uptime 3723, boot 0x0102, event 2
   (login_failed), via 1 (http), count 3, span 0x0145, who "10.42.1.77",
   detail "admin". */
static const uint8_t GOLDEN[96] =
{
    0x04, 0x03, 0x02, 0x01, 0x80, 0x1C, 0x2A, 0x6B,
    0x8B, 0x0E, 0x00, 0x00, 0x02, 0x01, 0x02, 0x01,
    0x03, 0x00, 0x45, 0x01, 0x31, 0x30, 0x2E, 0x34,
    0x32, 0x2E, 0x31, 0x2E, 0x37, 0x37, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x61, 0x64, 0x6D, 0x69,
    0x6E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7C, 0x0D,
};

/* The same record with both text fields full to their last byte (40 'w',
   32 'd'): no build writes that, a file can still hold it. */
static const uint8_t GOLDEN_FULL[96] =
{
    0x04, 0x03, 0x02, 0x01, 0x80, 0x1C, 0x2A, 0x6B,
    0x8B, 0x0E, 0x00, 0x00, 0x02, 0x01, 0x02, 0x01,
    0x03, 0x00, 0x45, 0x01, 0x77, 0x77, 0x77, 0x77,
    0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77,
    0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77,
    0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77,
    0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77,
    0x77, 0x77, 0x77, 0x77, 0x64, 0x64, 0x64, 0x64,
    0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x64,
    0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x64,
    0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x64,
    0x64, 0x64, 0x64, 0x64, 0x00, 0x00, 0xDB, 0x77,
};

static sl_ring_t s_a;
static sl_ring_t s_b;
static uint8_t s_image[(SECURITY_LOG_CAPACITY + 80) * SL_REC_LEN];

/** An event of start 7 at @p uptime. */
static security_log_entry_t ev(uint8_t event, const char *who,
                               const char *detail, uint32_t uptime)
{
    security_log_entry_t e;

    sl_make(&e, event, SECURITY_LOG_VIA_HTTP, who, detail, 0, uptime, 7);
    return e;
}

static void assert_same(const security_log_entry_t *a,
                        const security_log_entry_t *b)
{
    TEST_ASSERT_EQUAL_UINT32(a->seq, b->seq);
    TEST_ASSERT_EQUAL_UINT32(a->time, b->time);
    TEST_ASSERT_EQUAL_UINT32(a->uptime_s, b->uptime_s);
    TEST_ASSERT_EQUAL_UINT16(a->boot, b->boot);
    TEST_ASSERT_EQUAL_UINT8(a->event, b->event);
    TEST_ASSERT_EQUAL_UINT8(a->via, b->via);
    TEST_ASSERT_EQUAL_UINT16(a->count, b->count);
    TEST_ASSERT_EQUAL_UINT16(a->span_s, b->span_s);
    TEST_ASSERT_EQUAL_STRING(a->who, b->who);
    TEST_ASSERT_EQUAL_STRING(a->detail, b->detail);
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

/* ---- the record ----------------------------------------------------------------- */

static void test_record_layout(void)
{
    security_log_entry_t e;
    uint8_t out[SL_REC_LEN];

    TEST_ASSERT_EQUAL(96, SL_REC_LEN);

    /* the stored bytes to the fields */
    TEST_ASSERT_TRUE(sl_decode(GOLDEN, &e));
    TEST_ASSERT_EQUAL_HEX32(0x01020304, e.seq);
    TEST_ASSERT_EQUAL_HEX32(0x6B2A1C80, e.time);
    TEST_ASSERT_EQUAL_UINT32(3723, e.uptime_s);
    TEST_ASSERT_EQUAL_HEX16(0x0102, e.boot);
    TEST_ASSERT_EQUAL(SECURITY_LOG_LOGIN_FAILED, e.event);
    TEST_ASSERT_EQUAL(SECURITY_LOG_VIA_HTTP, e.via);
    TEST_ASSERT_EQUAL_UINT16(3, e.count);
    TEST_ASSERT_EQUAL_HEX16(0x0145, e.span_s);
    TEST_ASSERT_EQUAL_STRING("10.42.1.77", e.who);
    TEST_ASSERT_EQUAL_STRING("admin", e.detail);

    /* and the fields to the same bytes, the CRC included */
    sl_encode(&e, out);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(GOLDEN, out, SL_REC_LEN);
}

static void test_decode_refusals(void)
{
    security_log_entry_t e;
    uint8_t rec[SL_REC_LEN];

    /* one changed bit anywhere, the CRC's own bytes included */
    for (size_t i = 0; i < SL_REC_LEN; i++)
    {
        memcpy(rec, GOLDEN, SL_REC_LEN);
        rec[i] ^= 0x10;
        TEST_ASSERT_FALSE_MESSAGE(sl_decode(rec, &e), "a changed byte passed");
    }

    /* what a file can hold that was never a record */
    memset(rec, 0x00, SL_REC_LEN);
    TEST_ASSERT_FALSE(sl_decode(rec, &e));
    memset(rec, 0xFF, SL_REC_LEN);
    TEST_ASSERT_FALSE(sl_decode(rec, &e));

    /* a record that checks out and says nothing: event 0, count 0 */
    security_log_entry_t z = ev(SECURITY_LOG_NONE, "", "", 1);
    sl_encode(&z, rec);
    TEST_ASSERT_FALSE(sl_decode(rec, &e));
    z = ev(SECURITY_LOG_LOGIN, "", "", 1);
    z.count = 0;
    sl_encode(&z, rec);
    TEST_ASSERT_FALSE(sl_decode(rec, &e));

    /* an event number of a newer firmware is kept */
    z = ev((uint8_t)200, "", "later", 1);
    sl_encode(&z, rec);
    TEST_ASSERT_TRUE(sl_decode(rec, &e));
    TEST_ASSERT_EQUAL(200, e.event);
    TEST_ASSERT_EQUAL_STRING("unknown", security_log_event_name(e.event));
}

static void test_texts(void)
{
    security_log_entry_t e;
    uint8_t rec[SL_REC_LEN];

    /* an IPv6 address written out in full fits; what is longer is cut to
       the field, the NUL kept */
    sl_make(&e, SECURITY_LOG_LOGIN, SECURITY_LOG_VIA_HTTP,
            "2001:0db8:85a3:0000:0000:8a2e:0370:7334", "6.0.0-beta.18", 5, 6, 7);
    TEST_ASSERT_EQUAL_STRING("2001:0db8:85a3:0000:0000:8a2e:0370:7334", e.who);
    TEST_ASSERT_EQUAL_STRING("6.0.0-beta.18", e.detail);
    sl_make(&e, SECURITY_LOG_LOGIN, SECURITY_LOG_VIA_HTTP,
            "2001:0db8:85a3:0000:0000:8a2e:0370:7334%wlan0",
            "a detail that is longer than its field", 5, 6, 7);
    TEST_ASSERT_EQUAL(SECURITY_LOG_WHO_LEN - 1, strlen(e.who));
    TEST_ASSERT_EQUAL_STRING("2001:0db8:85a3:0000:0000:8a2e:0370:7334", e.who);
    TEST_ASSERT_EQUAL(SECURITY_LOG_DETAIL_LEN - 1, strlen(e.detail));
    TEST_ASSERT_EQUAL_STRING("a detail that is longer than it", e.detail);
    TEST_ASSERT_EQUAL_UINT16(1, e.count);
    TEST_ASSERT_EQUAL_UINT16(0, e.span_s);
    TEST_ASSERT_EQUAL_UINT32(5, e.time);
    TEST_ASSERT_EQUAL_UINT32(6, e.uptime_s);
    TEST_ASSERT_EQUAL_UINT16(7, e.boot);

    /* nothing that could break a console line or a JSON text */
    sl_make(&e, SECURITY_LOG_LOGIN, SECURITY_LOG_VIA_HTTP, "a\nb\x01" "c",
            "caf\xC3\xA9 \x7F", 0, 0, 0);
    TEST_ASSERT_EQUAL_STRING("a?b?c", e.who);
    TEST_ASSERT_EQUAL_STRING("caf?? ?", e.detail);

    /* no peer, no detail */
    sl_make(&e, SECURITY_LOG_LOGIN, SECURITY_LOG_VIA_DEVICE, NULL, NULL, 0, 0, 0);
    TEST_ASSERT_EQUAL_STRING("", e.who);
    TEST_ASSERT_EQUAL_STRING("", e.detail);

    /* a text that fills its field in the file comes back cut, never unended */
    TEST_ASSERT_TRUE(sl_decode(GOLDEN_FULL, &e));
    TEST_ASSERT_EQUAL_STRING("wwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwww", e.who);
    TEST_ASSERT_EQUAL_STRING("ddddddddddddddddddddddddddddddd", e.detail);
    TEST_ASSERT_EQUAL_UINT16(3, e.count);

    /* and a record in RAM without its NUL is written cut */
    memset(e.who, 'w', sizeof(e.who));
    memset(e.detail, 'd', sizeof(e.detail));
    sl_encode(&e, rec);
    TEST_ASSERT_EQUAL_HEX8('w', rec[20 + SECURITY_LOG_WHO_LEN - 2]);
    TEST_ASSERT_EQUAL_HEX8(0, rec[20 + SECURITY_LOG_WHO_LEN - 1]);
    TEST_ASSERT_EQUAL_HEX8('d', rec[60 + SECURITY_LOG_DETAIL_LEN - 2]);
    TEST_ASSERT_EQUAL_HEX8(0, rec[60 + SECURITY_LOG_DETAIL_LEN - 1]);
    TEST_ASSERT_TRUE(sl_decode(rec, &e));
    TEST_ASSERT_EQUAL(SECURITY_LOG_WHO_LEN - 1, strlen(e.who));
    TEST_ASSERT_EQUAL(SECURITY_LOG_DETAIL_LEN - 1, strlen(e.detail));
}

/* ---- the ring -------------------------------------------------------------------- */

static void test_ring_overflow(void)
{
    memset(&s_a, 0, sizeof(s_a));
    fill(&s_a, SECURITY_LOG_CAPACITY, 1);
    TEST_ASSERT_EQUAL(SECURITY_LOG_CAPACITY, s_a.n);
    TEST_ASSERT_EQUAL_UINT32(1, s_a.e[0].seq);

    /* two more: the two oldest leave, the order stays oldest first */
    security_log_entry_t e = ev(SECURITY_LOG_PASSWORD, "10.0.0.1", "changed", 500);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 129));
    e = ev(SECURITY_LOG_TOKEN_CREATED, "10.0.0.1", "ha", 501);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 130));

    TEST_ASSERT_EQUAL(SECURITY_LOG_CAPACITY, s_a.n);
    TEST_ASSERT_EQUAL_UINT32(3, s_a.e[0].seq);
    TEST_ASSERT_EQUAL_STRING("n3", s_a.e[0].detail);
    TEST_ASSERT_EQUAL_UINT32(130, s_a.e[SECURITY_LOG_CAPACITY - 1].seq);
    TEST_ASSERT_EQUAL_UINT32(129, s_a.e[SECURITY_LOG_CAPACITY - 2].seq);

    for (size_t i = 1; i < s_a.n; i++)
    {
        TEST_ASSERT_TRUE(s_a.e[i].seq > s_a.e[i - 1].seq);
    }
}

static void test_fold(void)
{
    memset(&s_a, 0, sizeof(s_a));

    /* the same wrong password from the same peer: one record that counts */
    security_log_entry_t e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.9", "", 100);
    e.time = 1000;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 1));
    e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.9", "", 600);
    e.time = 1500;
    TEST_ASSERT_EQUAL(SL_FOLDED, sl_ring_add(&s_a, &e, 2));
    TEST_ASSERT_EQUAL(1, s_a.n);
    TEST_ASSERT_EQUAL_UINT16(2, s_a.e[0].count);
    TEST_ASSERT_EQUAL_UINT16(500, s_a.e[0].span_s);
    TEST_ASSERT_EQUAL_UINT32(1, s_a.e[0].seq);      /* the first one's number */
    TEST_ASSERT_EQUAL_UINT32(1000, s_a.e[0].time);  /* and its time           */
    TEST_ASSERT_EQUAL_UINT32(100, s_a.e[0].uptime_s);

    /* the window runs from the LAST occurrence: 600 s after it still folds */
    e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.9", "", 1200);
    TEST_ASSERT_EQUAL(SL_FOLDED, sl_ring_add(&s_a, &e, 2));
    TEST_ASSERT_EQUAL_UINT16(3, s_a.e[0].count);
    TEST_ASSERT_EQUAL_UINT16(1100, s_a.e[0].span_s);

    /* one second past the window: a record of its own */
    e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.9", "", 1200 + SL_FOLD_WINDOW_S + 1);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 2));
    TEST_ASSERT_EQUAL(2, s_a.n);
    TEST_ASSERT_EQUAL_UINT16(1, s_a.e[1].count);
    TEST_ASSERT_EQUAL_UINT16(0, s_a.e[1].span_s);
    TEST_ASSERT_EQUAL_UINT32(2, s_a.e[1].seq);

    /* another peer, another way, another detail, another event, another
       start: each a record of its own */
    uint32_t t = 2000;
    e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.10", "", t);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 3));
    e.via = SECURITY_LOG_VIA_BLE;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 4));
    e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.10", "x", t);
    e.via = SECURITY_LOG_VIA_BLE;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 5));
    e.event = SECURITY_LOG_TOKEN_REFUSED;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 6));
    e.boot = 8;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 7));
    TEST_ASSERT_EQUAL(7, s_a.n);

    /* only the LAST record takes a repeat: A, B, A are three records */
    memset(&s_a, 0, sizeof(s_a));
    security_log_entry_t a = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.1", "", 10);
    security_log_entry_t b = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.2", "", 11);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &a, 1));
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &b, 2));
    a.uptime_s = 12;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &a, 3));
    TEST_ASSERT_EQUAL(3, s_a.n);

    /* a clock that went backwards is not a repeat */
    a.uptime_s = 5;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &a, 4));
    TEST_ASSERT_EQUAL(4, s_a.n);
}

static void test_fold_limits(void)
{
    /* the count ends at its field: the next repeat is a record of its own */
    memset(&s_a, 0, sizeof(s_a));
    security_log_entry_t e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.9", "", 50);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 1));

    for (uint32_t i = 1; i < 0xFFFFU; i++)
    {
        TEST_ASSERT_EQUAL(SL_FOLDED, sl_ring_add(&s_a, &e, 2));
    }

    TEST_ASSERT_EQUAL_UINT16(0xFFFF, s_a.e[0].count);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 2));
    TEST_ASSERT_EQUAL(2, s_a.n);
    TEST_ASSERT_EQUAL_UINT16(0xFFFF, s_a.e[0].count);
    TEST_ASSERT_EQUAL_UINT16(1, s_a.e[1].count);

    /* so does the span: a repeat every ten minutes for more than 18 hours */
    memset(&s_a, 0, sizeof(s_a));
    uint32_t seq = 1;

    for (uint32_t i = 0; i < 120; i++)
    {
        e = ev(SECURITY_LOG_TOKEN_REFUSED, "10.0.0.9", "", i * SL_FOLD_WINDOW_S);

        if (sl_ring_add(&s_a, &e, seq) == SL_ADDED)
        {
            seq++;
        }
    }

    TEST_ASSERT_EQUAL(2, s_a.n);
    TEST_ASSERT_EQUAL_UINT16(110, s_a.e[0].count); /* 0 to 65400 s */
    TEST_ASSERT_EQUAL_UINT16(65400, s_a.e[0].span_s);
    TEST_ASSERT_EQUAL_UINT32(66000, s_a.e[1].uptime_s);
    TEST_ASSERT_EQUAL_UINT16(10, s_a.e[1].count);
}

static void test_start_fact(void)
{
    /* developer mode is on, said at every start: one record that counts
       the starts, whatever the start's number and the time between */
    memset(&s_a, 0, sizeof(s_a));
    TEST_ASSERT_TRUE(sl_start_fact(SECURITY_LOG_DEVELOPER_MODE));
    TEST_ASSERT_FALSE(sl_start_fact(SECURITY_LOG_SETTINGS));
    TEST_ASSERT_FALSE(sl_start_fact(SECURITY_LOG_LOGIN_FAILED));

    security_log_entry_t e;
    uint32_t seq = 1;

    for (uint16_t boot = 10; boot < 310; boot++)
    {
        sl_make(&e, SECURITY_LOG_DEVELOPER_MODE, SECURITY_LOG_VIA_DEVICE, "",
                "on at this start", 1000u + boot, 3, boot);

        if (sl_ring_add(&s_a, &e, seq) == SL_ADDED)
        {
            seq++;
        }
    }

    TEST_ASSERT_EQUAL(1, s_a.n);
    TEST_ASSERT_EQUAL_UINT16(300, s_a.e[0].count);
    TEST_ASSERT_EQUAL_UINT16(0, s_a.e[0].span_s);
    TEST_ASSERT_EQUAL_UINT16(10, s_a.e[0].boot);     /* the first start */
    TEST_ASSERT_EQUAL_UINT32(1010, s_a.e[0].time);

    /* another change in between: the next start's fact is a record again */
    e = ev(SECURITY_LOG_SETTINGS, "10.0.0.1", "fw_update", 50);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, seq++));
    sl_make(&e, SECURITY_LOG_DEVELOPER_MODE, SECURITY_LOG_VIA_DEVICE, "",
            "on at this start", 0, 3, 311);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, seq++));
    TEST_ASSERT_EQUAL(3, s_a.n);

    /* an event that happened does not fold across two starts */
    memset(&s_a, 0, sizeof(s_a));
    sl_make(&e, SECURITY_LOG_FW_ROLLBACK, SECURITY_LOG_VIA_DEVICE, "", "", 0, 3, 5);
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 1));
    e.boot = 6;
    TEST_ASSERT_EQUAL(SL_ADDED, sl_ring_add(&s_a, &e, 2));
}

/* ---- the file image --------------------------------------------------------------- */

static void test_image_round_trip(void)
{
    size_t bad = 99;

    memset(&s_a, 0, sizeof(s_a));
    memset(&s_b, 0, sizeof(s_b));
    fill(&s_a, 40, 1);
    security_log_entry_t e = ev(SECURITY_LOG_LOGIN_FAILED, "10.0.0.9", "", 900);
    sl_ring_add(&s_a, &e, 41);
    e.uptime_s = 950;
    sl_ring_add(&s_a, &e, 42); /* folded: 41 records, the last counts 2 */
    TEST_ASSERT_EQUAL(41, s_a.n);

    /* a buffer one byte short writes nothing */
    TEST_ASSERT_EQUAL(0, sl_ring_image(&s_a, s_image, 41 * SL_REC_LEN - 1));
    TEST_ASSERT_EQUAL(0, sl_ring_image(&s_a, NULL, sizeof(s_image)));

    size_t len = sl_ring_image(&s_a, s_image, sizeof(s_image));
    TEST_ASSERT_EQUAL(41 * SL_REC_LEN, len);

    TEST_ASSERT_EQUAL(41, sl_ring_load(&s_b, s_image, len, &bad));
    TEST_ASSERT_EQUAL(0, bad);
    TEST_ASSERT_EQUAL(41, s_b.n);

    for (size_t i = 0; i < s_a.n; i++)
    {
        assert_same(&s_a.e[i], &s_b.e[i]);
    }

    TEST_ASSERT_EQUAL_UINT16(2, s_b.e[40].count);
    TEST_ASSERT_EQUAL_UINT16(50, s_b.e[40].span_s);

    /* an empty ring is an empty file, and an empty file an empty ring */
    memset(&s_b, 0, sizeof(s_b));
    TEST_ASSERT_EQUAL(0, sl_ring_image(&s_b, s_image, sizeof(s_image)));
    s_b.n = 5;
    TEST_ASSERT_EQUAL(0, sl_ring_load(&s_b, s_image, 0, &bad));
    TEST_ASSERT_EQUAL(0, s_b.n);
    TEST_ASSERT_EQUAL(0, bad);
    s_b.n = 5;
    TEST_ASSERT_EQUAL(0, sl_ring_load(&s_b, NULL, 10 * SL_REC_LEN, NULL));
    TEST_ASSERT_EQUAL(0, s_b.n);
}

static void test_image_damage(void)
{
    size_t bad = 0;

    memset(&s_a, 0, sizeof(s_a));
    fill(&s_a, 10, 1);
    size_t len = sl_ring_image(&s_a, s_image, sizeof(s_image));
    TEST_ASSERT_EQUAL(10 * SL_REC_LEN, len);

    /* one record scribbled on: the nine others are read */
    s_image[4 * SL_REC_LEN + 30] ^= 0xFF;
    TEST_ASSERT_EQUAL(9, sl_ring_load(&s_b, s_image, len, &bad));
    TEST_ASSERT_EQUAL(1, bad);
    TEST_ASSERT_EQUAL_UINT32(4, s_b.e[3].seq);
    TEST_ASSERT_EQUAL_UINT32(6, s_b.e[4].seq);
    TEST_ASSERT_EQUAL_UINT32(10, s_b.e[8].seq);

    /* a file cut in the middle of its last record */
    TEST_ASSERT_EQUAL(8, sl_ring_load(&s_b, s_image, len - 20, &bad));
    TEST_ASSERT_EQUAL(2, bad); /* the scribbled one and the cut tail */
    TEST_ASSERT_EQUAL_UINT32(9, s_b.e[7].seq);

    /* a file shorter than one record */
    TEST_ASSERT_EQUAL(0, sl_ring_load(&s_b, s_image, SL_REC_LEN - 1, &bad));
    TEST_ASSERT_EQUAL(1, bad);

    /* a file of something else */
    memset(s_image, 0xA5, sizeof(s_image));
    TEST_ASSERT_EQUAL(0, sl_ring_load(&s_b, s_image, 5 * SL_REC_LEN, &bad));
    TEST_ASSERT_EQUAL(5, bad);
}

static void test_image_longer_than_the_ring(void)
{
    size_t bad = 0;
    uint8_t rec[SL_REC_LEN];
    size_t total = SECURITY_LOG_CAPACITY + 72; /* 200 records */

    /* a file of a build with a larger ring: the newest stay */
    for (size_t i = 0; i < total; i++)
    {
        security_log_entry_t e = ev(SECURITY_LOG_SETTINGS, "", "x", (uint32_t)i);

        e.seq = (uint32_t)(i + 1);
        sl_encode(&e, rec);
        memcpy(&s_image[i * SL_REC_LEN], rec, SL_REC_LEN);
    }

    TEST_ASSERT_EQUAL(SECURITY_LOG_CAPACITY,
                      sl_ring_load(&s_b, s_image, total * SL_REC_LEN, &bad));
    TEST_ASSERT_EQUAL(0, bad);
    TEST_ASSERT_EQUAL_UINT32(73, s_b.e[0].seq);
    TEST_ASSERT_EQUAL_UINT32(200, s_b.e[SECURITY_LOG_CAPACITY - 1].seq);
}

/* ---- the reader's side ------------------------------------------------------------- */

static void test_next_seq(void)
{
    memset(&s_a, 0, sizeof(s_a));
    memset(&s_b, 0, sizeof(s_b));

    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(&s_a, &s_b));
    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(NULL, NULL));

    fill(&s_a, 3, 10);  /* 10, 11, 12 */
    fill(&s_b, 2, 40);  /* 40, 41     */
    TEST_ASSERT_EQUAL_UINT32(42, sl_next_seq(&s_a, &s_b));
    TEST_ASSERT_EQUAL_UINT32(42, sl_next_seq(&s_b, &s_a));
    TEST_ASSERT_EQUAL_UINT32(13, sl_next_seq(&s_a, NULL));

    /* the highest counts, wherever it sits (a file that was put together) */
    s_a.e[0].seq = 900;
    TEST_ASSERT_EQUAL_UINT32(901, sl_next_seq(&s_a, &s_b));

    /* the counter's end */
    s_b.e[1].seq = 0xFFFFFFFFU;
    TEST_ASSERT_EQUAL_UINT32(1, sl_next_seq(&s_a, &s_b));
}

static void test_next_boot(void)
{
    memset(&s_a, 0, sizeof(s_a));
    memset(&s_b, 0, sizeof(s_b));

    /* an empty log: the first start */
    TEST_ASSERT_EQUAL_UINT16(1, sl_next_boot(&s_a, &s_b));
    TEST_ASSERT_EQUAL_UINT16(1, sl_next_boot(NULL, NULL));

    fill(&s_a, 3, 10);  /* 10, 11, 12: start 7 (ev()) */
    TEST_ASSERT_EQUAL_UINT16(8, sl_next_boot(&s_a, &s_b));
    TEST_ASSERT_EQUAL_UINT16(8, sl_next_boot(NULL, &s_a));

    /* the NEWEST record's start counts, not the highest one: the other
       class holds older records of a later number (a log that started over
       at the counter's end) */
    fill(&s_b, 2, 4);   /* 4, 5 */
    s_b.e[0].boot = 900;
    s_b.e[1].boot = 901;
    TEST_ASSERT_EQUAL_UINT16(8, sl_next_boot(&s_a, &s_b));
    TEST_ASSERT_EQUAL_UINT16(8, sl_next_boot(&s_b, &s_a));

    s_b.e[1].seq = 13;  /* now the newest of both */
    TEST_ASSERT_EQUAL_UINT16(902, sl_next_boot(&s_a, &s_b));

    /* the counter's end: 1 again, never 0 */
    s_b.e[1].boot = 0xFFFF;
    TEST_ASSERT_EQUAL_UINT16(1, sl_next_boot(&s_a, &s_b));
}

static void test_merge(void)
{
    static security_log_entry_t out[2 * SECURITY_LOG_CAPACITY];
    security_log_entry_t e;

    memset(&s_a, 0, sizeof(s_a));
    memset(&s_b, 0, sizeof(s_b));

    /* access 1 3 4 7, change 2 5 6 */
    const uint32_t acc[] = { 1, 3, 4, 7 };
    const uint32_t chg[] = { 2, 5, 6 };

    for (size_t i = 0; i < 4; i++)
    {
        char who[40];

        snprintf(who, sizeof(who), "10.0.0.%u", (unsigned)acc[i]);
        e = ev(SECURITY_LOG_LOGIN, who, "", acc[i]);
        sl_ring_add(&s_a, &e, acc[i]);
    }

    for (size_t i = 0; i < 3; i++)
    {
        char detail[SECURITY_LOG_DETAIL_LEN];

        snprintf(detail, sizeof(detail), "doc%u", (unsigned)chg[i]);
        e = ev(SECURITY_LOG_SETTINGS, "", detail, chg[i]);
        sl_ring_add(&s_b, &e, chg[i]);
    }

    TEST_ASSERT_EQUAL(7, sl_merge(&s_a, &s_b, out, 2 * SECURITY_LOG_CAPACITY));

    for (size_t i = 0; i < 7; i++)
    {
        TEST_ASSERT_EQUAL_UINT32(7 - i, out[i].seq); /* newest first */
    }

    TEST_ASSERT_EQUAL(SECURITY_LOG_LOGIN, out[0].event);
    TEST_ASSERT_EQUAL(SECURITY_LOG_SETTINGS, out[1].event);
    TEST_ASSERT_EQUAL_STRING("doc6", out[1].detail);

    /* a reader with room for three gets the three newest */
    memset(out, 0, sizeof(out));
    TEST_ASSERT_EQUAL(3, sl_merge(&s_a, &s_b, out, 3));
    TEST_ASSERT_EQUAL_UINT32(7, out[0].seq);
    TEST_ASSERT_EQUAL_UINT32(5, out[2].seq);
    TEST_ASSERT_EQUAL_UINT32(0, out[3].seq);

    /* one ring, none */
    TEST_ASSERT_EQUAL(4, sl_merge(&s_a, NULL, out, 10));
    TEST_ASSERT_EQUAL_UINT32(7, out[0].seq);
    TEST_ASSERT_EQUAL(3, sl_merge(NULL, &s_b, out, 10));
    TEST_ASSERT_EQUAL_UINT32(6, out[0].seq);
    TEST_ASSERT_EQUAL(0, sl_merge(NULL, NULL, out, 10));
    TEST_ASSERT_EQUAL(0, sl_merge(&s_a, &s_b, out, 0));

    /* both rings full: 256 records, in order */
    memset(&s_a, 0, sizeof(s_a));
    memset(&s_b, 0, sizeof(s_b));

    for (uint32_t i = 0; i < 2 * SECURITY_LOG_CAPACITY; i++)
    {
        char detail[SECURITY_LOG_DETAIL_LEN];

        snprintf(detail, sizeof(detail), "n%u", (unsigned)i);
        e = ev((i % 2) ? SECURITY_LOG_SETTINGS : SECURITY_LOG_LOGIN, "", detail, i);
        sl_ring_add((i % 2) ? &s_b : &s_a, &e, i + 1);
    }

    TEST_ASSERT_EQUAL(2 * SECURITY_LOG_CAPACITY,
                      sl_merge(&s_a, &s_b, out, 2 * SECURITY_LOG_CAPACITY));

    for (size_t i = 0; i < 2 * SECURITY_LOG_CAPACITY; i++)
    {
        TEST_ASSERT_EQUAL_UINT32(2 * SECURITY_LOG_CAPACITY - i, out[i].seq);
    }
}

static void test_flood_leaves_the_changes(void)
{
    /* the reason for two rings: 10,000 wrong passwords from changing peers
       fill the access ring and push nothing out of the change ring */
    memset(&s_a, 0, sizeof(s_a));
    memset(&s_b, 0, sizeof(s_b));

    security_log_entry_t e = ev(SECURITY_LOG_PASSWORD, "10.0.0.1", "changed", 1);
    uint32_t seq = 1;
    sl_ring_add(&s_b, &e, seq++);

    for (uint32_t i = 0; i < 10000; i++)
    {
        char who[40];

        snprintf(who, sizeof(who), "10.0.%u.%u", (unsigned)(i / 250), (unsigned)(i % 250));
        e = ev(SECURITY_LOG_LOGIN_FAILED, who, "", 2 + i);
        sl_ring_t *r = (sl_class_of(e.event) == SECURITY_LOG_CHANGE) ? &s_b : &s_a;

        if (sl_ring_add(r, &e, seq) == SL_ADDED)
        {
            seq++;
        }
    }

    TEST_ASSERT_EQUAL(SECURITY_LOG_CAPACITY, s_a.n);
    TEST_ASSERT_EQUAL(1, s_b.n);
    TEST_ASSERT_EQUAL(SECURITY_LOG_PASSWORD, s_b.e[0].event);
    TEST_ASSERT_EQUAL_UINT32(1, s_b.e[0].seq);
    TEST_ASSERT_EQUAL_UINT32(10002, sl_next_seq(&s_a, &s_b));
}

/* test_more.c */
void test_classes(void);
void test_names(void);
void test_set_times_of_this_start(void);
void test_set_times_leaves_the_rest(void);
void test_set_times_and_the_file(void);

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_record_layout);
    RUN_TEST(test_decode_refusals);
    RUN_TEST(test_texts);
    RUN_TEST(test_classes);
    RUN_TEST(test_ring_overflow);
    RUN_TEST(test_fold);
    RUN_TEST(test_fold_limits);
    RUN_TEST(test_start_fact);
    RUN_TEST(test_image_round_trip);
    RUN_TEST(test_image_damage);
    RUN_TEST(test_image_longer_than_the_ring);
    RUN_TEST(test_next_seq);
    RUN_TEST(test_next_boot);
    RUN_TEST(test_merge);
    RUN_TEST(test_flood_leaves_the_changes);
    RUN_TEST(test_names);
    RUN_TEST(test_set_times_of_this_start);
    RUN_TEST(test_set_times_leaves_the_rest);
    RUN_TEST(test_set_times_and_the_file);
    UNITY_END();
}
