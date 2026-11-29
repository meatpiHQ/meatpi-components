/**
 * @file test_main.c
 * @brief Unit tests for the provider's pure PDU mailbox: FIFO order, the
 *        token contract (put returns how many unread PDUs went), the limit
 *        in PDUs a consumer names and the limit in bytes, drop-oldest at
 *        either, the NO_MEM-means-consumed recv contract, refused puts,
 *        PDUs that wrap at the end of the ring.
 *
 * 2026-11-30: the mailbox is a ring of bytes (it was four slots of the
 * largest PDU). The cases that came with the slots are kept, with the
 * requester's limit of four PDUs; the others are the pass-through consumer's
 * (as many PDUs as fit).
 */
#include <string.h>

#include "unity.h"

#include "can_isotp_esp_private.h"

static uint8_t s_buf[CAN_ISOTP_ESP_MBOX_BYTES];
static isotp_mbox_t s_m;

/* a requester's session: four unread PDUs, the provider's own number */
static void fresh(void)
{
    memset(s_buf, 0xEE, sizeof(s_buf));
    isotp_mbox_init(&s_m, s_buf, sizeof(s_buf), CAN_ISOTP_ESP_MBOX_SLOTS);
}

/* a pass-through's session: as many as fit (can_isotp_cfg_t.rx_unread) */
static void fresh_deep(void)
{
    memset(s_buf, 0xEE, sizeof(s_buf));
    isotp_mbox_init(&s_m, s_buf, sizeof(s_buf), 0xFFFF);
}

static int put_byte_pdu(uint8_t tag, size_t len)
{
    static uint8_t pdu[CAN_ISOTP_ESP_MAX_PDU];

    memset(pdu, tag, len);
    return isotp_mbox_put(&s_m, pdu, len);
}

void test_empty_take_is_not_found(void)
{
    uint8_t buf[8];
    size_t n = 99;

    fresh();
    TEST_ASSERT_EQUAL(0, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, isotp_mbox_take(&s_m, buf,
                                                          sizeof(buf), &n));
    TEST_ASSERT_EQUAL(0, (int)n);
}

void test_fifo_order_and_token_contract(void)
{
    const uint8_t a[] = { 0x62, 0xF1, 0x90, 0x31 };
    const uint8_t b[] = { 0x7F, 0x22, 0x78 };
    uint8_t buf[16];
    size_t n = 0;

    fresh();
    TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, a, sizeof(a)));  /* grew: token */
    TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, b, sizeof(b)));  /* grew: token */
    TEST_ASSERT_EQUAL(2, (int)isotp_mbox_count(&s_m));

    TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
    TEST_ASSERT_EQUAL(sizeof(a), n);
    TEST_ASSERT_EQUAL_MEMORY(a, buf, sizeof(a));

    TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
    TEST_ASSERT_EQUAL(sizeof(b), n);
    TEST_ASSERT_EQUAL_MEMORY(b, buf, sizeof(b));

    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, isotp_mbox_take(&s_m, buf,
                                                          sizeof(buf), &n));
}

void test_oversize_pdu_is_consumed_with_no_mem(void)
{
    uint8_t small[16];
    size_t n = 0;

    fresh();
    put_byte_pdu(0xAA, 300);              /* a 300 B DID read              */
    put_byte_pdu(0xBB, 5);                /* then a small one behind it    */

    /* the consumer's 16 B buffer cannot hold the 300 B PDU: the contract
       says NO_MEM and CONSUMED (callers drain stale traffic on it) */
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, isotp_mbox_take(&s_m, small,
                                                       sizeof(small), &n));
    TEST_ASSERT_EQUAL(300, (int)n);       /* tells the real size           */
    TEST_ASSERT_EQUAL(1, (int)isotp_mbox_count(&s_m));

    /* the next take is the small one, not the oversize again */
    TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, small, sizeof(small), &n));
    TEST_ASSERT_EQUAL(5, (int)n);
    TEST_ASSERT_EQUAL_HEX8(0xBB, small[0]);
}

/* a requester's session: the fifth PDU takes the place of the first */
void test_four_unread_then_the_oldest_goes_without_new_token(void)
{
    uint8_t buf[8];
    size_t n = 0;

    fresh();

    for (uint8_t i = 1; i <= CAN_ISOTP_ESP_MBOX_SLOTS; i++)
    {
        uint8_t pdu[2] = { i, i };
        TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, pdu, sizeof(pdu)));
    }

    TEST_ASSERT_EQUAL(CAN_ISOTP_ESP_MBOX_SLOTS, (int)isotp_mbox_count(&s_m));

    /* one more: the OLDEST (tag 1) goes, count stays, no new token */
    const uint8_t extra[2] = { 0xEE, 0xEE };
    TEST_ASSERT_EQUAL(1, isotp_mbox_put(&s_m, extra, sizeof(extra)));
    TEST_ASSERT_EQUAL(CAN_ISOTP_ESP_MBOX_SLOTS, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL_UINT32(1, s_m.dropped);

    TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
    TEST_ASSERT_EQUAL_HEX8(2, buf[0]);    /* tag 1 is gone                 */

    /* drain: 3, 4, then the extra */
    for (uint8_t i = 3; i <= CAN_ISOTP_ESP_MBOX_SLOTS; i++)
    {
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
        TEST_ASSERT_EQUAL_HEX8(i, buf[0]);
    }

    TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
    TEST_ASSERT_EQUAL_HEX8(0xEE, buf[0]);
    TEST_ASSERT_EQUAL(0, (int)isotp_mbox_count(&s_m));
}

void test_refused_puts(void)
{
    static uint8_t big[CAN_ISOTP_ESP_MAX_PDU + 1];
    uint8_t one = 1;

    fresh();
    memset(big, 0, sizeof(big));
    TEST_ASSERT_EQUAL(-1, isotp_mbox_put(&s_m, big, sizeof(big)));  /* too big */
    TEST_ASSERT_EQUAL(-1, isotp_mbox_put(&s_m, &one, 0));           /* empty   */
    TEST_ASSERT_EQUAL(-1, isotp_mbox_put(&s_m, NULL, 4));
    TEST_ASSERT_EQUAL(0, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL_UINT32(3, s_m.refused);
    TEST_ASSERT_EQUAL_UINT32(0, s_m.dropped);

    /* exactly the cap is fine */
    TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, big, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL(1, (int)isotp_mbox_count(&s_m));
}

void test_wraparound_keeps_order(void)
{
    uint8_t buf[4];
    size_t n = 0;

    fresh();

    /* put/take across the ring's end many times: 5 bytes a PDU with its
       length, and the ring is not a multiple of 5 long */
    for (uint32_t round = 0; round < 2 * CAN_ISOTP_ESP_MBOX_BYTES / 5; round++)
    {
        uint8_t pdu[3] = { (uint8_t)round, 0x11, 0x22 };

        TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, pdu, sizeof(pdu)));
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
        TEST_ASSERT_EQUAL(3, (int)n);
        TEST_ASSERT_EQUAL_HEX8((uint8_t)round, buf[0]);
        TEST_ASSERT_EQUAL_HEX8(0x22, buf[2]);
    }

    TEST_ASSERT_EQUAL_UINT32(0, s_m.dropped);
}

/* the fault of 2026-11-30: five single-frame answers before the consumer
   read one. A requester's session keeps the last four; a pass-through's
   keeps them all */
void test_a_burst_of_small_pdus_is_kept_when_the_consumer_asked(void)
{
    uint8_t buf[8];
    size_t n = 0;

    fresh();

    for (uint8_t i = 0; i < 5; i++)
    {
        uint8_t pdu[2] = { 0x7E, i };

        TEST_ASSERT_EQUAL(i < 4 ? 0 : 1, isotp_mbox_put(&s_m, pdu, sizeof(pdu)));
    }

    TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
    TEST_ASSERT_EQUAL_HEX8(1, buf[1]);    /* 7E 00 went: the requester's rule */

    fresh_deep();

    for (uint32_t i = 0; i < 300; i++)
    {
        uint8_t pdu[3] = { 0x7E, (uint8_t)(i >> 8), (uint8_t)i };

        TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, pdu, sizeof(pdu)));
    }

    TEST_ASSERT_EQUAL(300, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL_UINT32(0, s_m.dropped);

    for (uint32_t i = 0; i < 300; i++)
    {
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, buf, sizeof(buf), &n));
        TEST_ASSERT_EQUAL(3, (int)n);
        TEST_ASSERT_EQUAL_HEX8((uint8_t)(i >> 8), buf[1]);
        TEST_ASSERT_EQUAL_HEX8((uint8_t)i, buf[2]);
    }

    TEST_ASSERT_EQUAL(0, (int)isotp_mbox_count(&s_m));
}

/* the bytes are the other limit: four of the largest PDUs, whoever asked */
void test_the_bytes_hold_four_of_the_largest(void)
{
    static uint8_t big[CAN_ISOTP_ESP_MAX_PDU];
    size_t n = 0;

    fresh_deep();

    for (uint8_t i = 1; i <= 4; i++)
    {
        TEST_ASSERT_EQUAL(0, put_byte_pdu(i, CAN_ISOTP_ESP_MAX_PDU));
    }

    TEST_ASSERT_EQUAL(4, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL(sizeof(s_buf), s_m.used);

    /* a fifth: the oldest goes, and it is counted */
    TEST_ASSERT_EQUAL(1, put_byte_pdu(5, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL(4, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL_UINT32(1, s_m.dropped);

    for (uint8_t i = 2; i <= 5; i++)
    {
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, big, sizeof(big), &n));
        TEST_ASSERT_EQUAL(CAN_ISOTP_ESP_MAX_PDU, (int)n);
        TEST_ASSERT_EQUAL_HEX8(i, big[0]);
        TEST_ASSERT_EQUAL_HEX8(i, big[CAN_ISOTP_ESP_MAX_PDU - 1]);
    }

    TEST_ASSERT_EQUAL(0, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL(0, (int)s_m.used);
}

/* a large PDU that needs the room of several small ones: all of them go,
   put says how many (the RTOS side takes their tokens back), order holds */
void test_a_large_pdu_takes_the_room_of_several(void)
{
    static uint8_t big[CAN_ISOTP_ESP_MAX_PDU];
    uint8_t small[8];
    size_t n = 0;

    fresh_deep();

    /* three of the largest, then small ones until no byte is left for a
       fourth large one */
    for (uint8_t i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL(0, put_byte_pdu(i, CAN_ISOTP_ESP_MAX_PDU));
    }

    for (uint8_t i = 0; i < 10; i++)
    {
        uint8_t pdu[4] = { 0xA0, i, i, i };

        TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, pdu, sizeof(pdu)));
    }

    TEST_ASSERT_EQUAL(13, (int)isotp_mbox_count(&s_m));

    /* 60 bytes are taken by the ten small ones: a large one needs the
       first large one's place, and that is enough */
    TEST_ASSERT_EQUAL(1, put_byte_pdu(4, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL(13, (int)isotp_mbox_count(&s_m));

    /* and one more large one: the second large one goes for it */
    TEST_ASSERT_EQUAL(1, put_byte_pdu(5, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL_UINT32(2, s_m.dropped);

    /* now a PDU that needs more than the oldest gives: fill what is free
       with small ones first, so that one large needs two to go */
    TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, big, sizeof(big), &n));
    TEST_ASSERT_EQUAL_HEX8(3, big[0]);                 /* the third large one */

    for (uint8_t i = 0; i < 10; i++)                   /* the ten small ones  */
    {
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, small, sizeof(small), &n));
        TEST_ASSERT_EQUAL(4, (int)n);
        TEST_ASSERT_EQUAL_HEX8(i, small[1]);
    }

    /* left: the large ones 4 and 5. Now two half-size PDUs in front of a
       large one that needs both places: 4130 + 2 x 2064 + 2 x 4130 bytes
       are in the ring, 2 are free */
    fresh_deep();
    TEST_ASSERT_EQUAL(0, put_byte_pdu(0x11, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL(0, put_byte_pdu(0x12, 2062));
    TEST_ASSERT_EQUAL(0, put_byte_pdu(0x13, 2062));
    TEST_ASSERT_EQUAL(0, put_byte_pdu(0x14, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL(0, put_byte_pdu(0x15, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL(5, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL(sizeof(s_buf) - 2, s_m.used);
    /* a large one: 0x11 gives its 4130 bytes, and that is enough */
    TEST_ASSERT_EQUAL(1, put_byte_pdu(0x17, CAN_ISOTP_ESP_MAX_PDU));
    /* another: 0x12 gives 2064, not enough with the 2 that are free; 0x13
       goes too, and together they are exactly the room it needs */
    TEST_ASSERT_EQUAL(2, put_byte_pdu(0x18, CAN_ISOTP_ESP_MAX_PDU));
    TEST_ASSERT_EQUAL(4, (int)isotp_mbox_count(&s_m));
    TEST_ASSERT_EQUAL_UINT32(3, s_m.dropped);
    TEST_ASSERT_EQUAL(sizeof(s_buf), s_m.used);

    const uint8_t want[] = { 0x14, 0x15, 0x17, 0x18 };

    for (size_t i = 0; i < sizeof(want); i++)
    {
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, big, sizeof(big), &n));
        TEST_ASSERT_EQUAL_HEX8(want[i], big[0]);
        TEST_ASSERT_EQUAL_HEX8(want[i], big[n - 1]);
    }

    TEST_ASSERT_EQUAL(0, (int)isotp_mbox_count(&s_m));
}

/* a PDU that starts near the end of the ring continues at its start, and so
   may its two length bytes */
void test_a_pdu_wraps_at_the_end_of_the_ring(void)
{
    static uint8_t pdu[CAN_ISOTP_ESP_MAX_PDU];
    static uint8_t out[CAN_ISOTP_ESP_MAX_PDU];
    size_t n = 0;

    for (size_t lead = sizeof(s_buf) - 4; lead < sizeof(s_buf); lead++)
    {
        fresh_deep();

        /* move the head to `lead` bytes into the ring: three of the largest
           PDUs through it, then one that ends exactly there */
        const size_t large = CAN_ISOTP_ESP_MAX_PDU + CAN_ISOTP_ESP_MBOX_HDR;
        const size_t last = lead - 3 * large - CAN_ISOTP_ESP_MBOX_HDR;

        for (int i = 0; i < 4; i++)
        {
            TEST_ASSERT_EQUAL(0, put_byte_pdu(0x00, i < 3 ? CAN_ISOTP_ESP_MAX_PDU
                                                          : last));
            TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, out, sizeof(out), &n));
        }

        TEST_ASSERT_EQUAL(lead, s_m.head);
        TEST_ASSERT_EQUAL(0, (int)s_m.used);

        for (size_t i = 0; i < 600; i++)
        {
            pdu[i] = (uint8_t)(i * 7 + lead);
        }

        TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, pdu, 600));
        TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, pdu + 1, 599));
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, out, sizeof(out), &n));
        TEST_ASSERT_EQUAL(600, (int)n);
        TEST_ASSERT_EQUAL_MEMORY(pdu, out, 600);
        TEST_ASSERT_EQUAL(ESP_OK, isotp_mbox_take(&s_m, out, sizeof(out), &n));
        TEST_ASSERT_EQUAL(599, (int)n);
        TEST_ASSERT_EQUAL_MEMORY(pdu + 1, out, 599);
        TEST_ASSERT_EQUAL(0, (int)s_m.used);
    }
}

/* a limit of zero or beyond what the bytes hold means "as many as fit" */
void test_the_limit_in_pdus(void)
{
    uint8_t one = 0x55;

    isotp_mbox_init(&s_m, s_buf, sizeof(s_buf), 0);
    TEST_ASSERT_EQUAL_UINT32(CAN_ISOTP_ESP_MBOX_MAX_PDUS, s_m.max_count);
    isotp_mbox_init(&s_m, s_buf, sizeof(s_buf), 0xFFFF);
    TEST_ASSERT_EQUAL_UINT32(CAN_ISOTP_ESP_MBOX_MAX_PDUS, s_m.max_count);
    isotp_mbox_init(&s_m, s_buf, sizeof(s_buf), 7);
    TEST_ASSERT_EQUAL_UINT32(7, s_m.max_count);

    /* the most the bytes hold: PDUs of one byte, and not one more */
    fresh_deep();

    for (uint32_t i = 0; i < CAN_ISOTP_ESP_MBOX_MAX_PDUS; i++)
    {
        TEST_ASSERT_EQUAL(0, isotp_mbox_put(&s_m, &one, 1));
    }

    TEST_ASSERT_EQUAL(1, isotp_mbox_put(&s_m, &one, 1));
    TEST_ASSERT_EQUAL(CAN_ISOTP_ESP_MBOX_MAX_PDUS, (int)isotp_mbox_count(&s_m));

    /* no ring at all: refused, never a write */
    isotp_mbox_init(&s_m, NULL, 0, 4);
    TEST_ASSERT_EQUAL(-1, isotp_mbox_put(&s_m, &one, 1));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_empty_take_is_not_found);
    RUN_TEST(test_fifo_order_and_token_contract);
    RUN_TEST(test_oversize_pdu_is_consumed_with_no_mem);
    RUN_TEST(test_four_unread_then_the_oldest_goes_without_new_token);
    RUN_TEST(test_refused_puts);
    RUN_TEST(test_wraparound_keeps_order);
    RUN_TEST(test_a_burst_of_small_pdus_is_kept_when_the_consumer_asked);
    RUN_TEST(test_the_bytes_hold_four_of_the_largest);
    RUN_TEST(test_a_large_pdu_takes_the_room_of_several);
    RUN_TEST(test_a_pdu_wraps_at_the_end_of_the_ring);
    RUN_TEST(test_the_limit_in_pdus);
    UNITY_END();
}
