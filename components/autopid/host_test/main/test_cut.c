/**
 * @file test_cut.c
 * @brief Host suite for a reply longer than a row reads (GitHub issue #1114,
 *        2026-12-02). A body control module's record of 483 bytes (70
 *        frames) gave values for its first 32 frames and nothing for the
 *        rest, with no word about it: the frames view held 256 bytes, the
 *        line table 64 lines, the chip's text 2048 characters. They hold
 *        160 frames now, and a reply beyond that is said to be cut
 *        (autopid_cut.c). The record is the bench's: `62 01 23` and time
 *        stamps of four bytes, one hour apart, printed the way the chip
 *        printed it there (`765 11 E3 62 01 23 65 53 F1 \r765 21 00 ..`).
 *        Run from test_main.c's app_main.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"
#include "autopid_resp_private.h"
#include "expression_parser.h"

#define TEXT_MAX 16384

static char    s_text[TEXT_MAX];
static uint8_t s_rec[4096];
static uint8_t s_sent[8 * 600];
static uint8_t s_got[AP_FRAMES_MAX];
static ap_resp_end_t s_end;     /* how the last reply read ended */

/* a reply that came whole, one longer than a row reads, one that ended
   behind its second frame (the bench's: 13 of 483 bytes) */
static const ap_resp_end_t WHOLE = { false, 483, 483 };
static const ap_resp_end_t OVER = { true, 1126, 1119 };
static const ap_resp_end_t EARLY = { false, 483, 13 };

/** The record: 62 01 23 + time stamps, @p total bytes. */
static void record(size_t total)
{
    size_t n = 0;

    s_rec[n++] = 0x62;
    s_rec[n++] = 0x01;
    s_rec[n++] = 0x23;

    for (uint32_t i = 0; n < total; i++)
    {
        uint32_t stamp = 1700000000u + 3600u * i;

        for (int b = 3; b >= 0 && n < total; b--)
        {
            s_rec[n++] = (uint8_t)(stamp >> (8 * b));
        }
    }
}

/** The frames an ECU sends for the record of @p total bytes, padded with
 *  0x00, into s_sent. @return the count of frames. */
static size_t frames_of(size_t total)
{
    size_t at = 6, f = 1;

    record(total);
    memset(s_sent, 0, sizeof(s_sent));
    s_sent[0] = (uint8_t)(0x10 | (total >> 8));
    s_sent[1] = (uint8_t)(total & 0xFF);
    memcpy(&s_sent[2], s_rec, 6);

    while (at < total)
    {
        size_t take = (total - at > 7) ? 7 : total - at;

        s_sent[8 * f] = (uint8_t)(0x20 | (f & 0x0F));
        memcpy(&s_sent[8 * f + 1], &s_rec[at], take);
        at += take;
        f++;
    }

    return f;
}

/** The chip's print of @p n_frames of s_sent behind @p id (headers on). */
static size_t print_frames(const char *id, size_t n_frames)
{
    size_t w = 0;

    for (size_t f = 0; f < n_frames; f++)
    {
        w += (size_t)snprintf(s_text + w, sizeof(s_text) - w, "%s ", id);

        for (int b = 0; b < 8; b++)
        {
            w += (size_t)snprintf(s_text + w, sizeof(s_text) - w, "%02X ",
                                  s_sent[8 * f + b]);
        }

        if (f + 1 < n_frames)
        {
            w += (size_t)snprintf(s_text + w, sizeof(s_text) - w, "\r");
        }
    }

    return w;
}

static size_t read_row(size_t cap, bool *cut)
{
    size_t n = 0;
    bool answered = false;

    memset(s_got, 0xEE, sizeof(s_got));
    ap_resp_set_id29_hint(0, false);
    ap_resp_set_proto_hint('\0');
    memset(&s_end, 0xEE, sizeof(s_end));
    TEST_ASSERT_EQUAL(ESP_OK,
                      ap_resp_row_frames(s_text, "220123", AP_RESP_PICK_FIRST,
                                         AP_RESP_EA_AUTO,
                                         s_got, cap, &n, &answered,
                                         (cut != NULL) ? &s_end : NULL));
    TEST_ASSERT_TRUE(answered);

    if (cut != NULL)
    {
        *cut = s_end.over;      /* longer than a row reads */
    }

    return n;
}

static double eval(const char *expr, size_t n)
{
    double v = 0;

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              expression_parser_eval(expr, s_got, n, 0.0, &v),
                              expr);
    return v;
}

static void test_cut_the_report_reads_whole(void)
{
    /* the report: 483 bytes, 70 frames, an 11-bit id. Every frame reaches
       the expressions, and nothing is said to be cut */
    size_t frames = frames_of(483);
    bool cut = true;

    TEST_ASSERT_EQUAL_size_t(70, frames);
    TEST_ASSERT_EQUAL_size_t(2029, print_frames("765", frames));

    size_t n = read_row(sizeof(s_got), &cut);

    TEST_ASSERT_EQUAL_size_t(560, n);
    TEST_ASSERT_FALSE(cut);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s_sent, s_got, 560);

    /* ... and all of the 483 bytes its first frame announced came */
    TEST_ASSERT_EQUAL_size_t(483, s_end.owed);
    TEST_ASSERT_EQUAL_size_t(483, s_end.got);
    TEST_ASSERT_FALSE(ap_cut_short(&s_end));

    /* the stamps the bench asked for: frame 31 (the last one the firmware
       read until this day), frame 32 (the first one lost), frame 68 */
    TEST_ASSERT_EQUAL_DOUBLE(1457148005.0, eval("[B249:B252]", n));
    TEST_ASSERT_EQUAL_DOUBLE(1700198000.0, eval("[B257:B260]", n));
    TEST_ASSERT_EQUAL_DOUBLE(1700424800.0, eval("[B545:B548]", n));

    /* the same record behind a 29-bit id (the chip prints four id bytes a
       line: 2589 characters, which the old 2048 cut at line 56) */
    cut = true;
    TEST_ASSERT_EQUAL_size_t(2589, print_frames("18 DA F1 40", frames));
    n = read_row(sizeof(s_got), &cut);
    TEST_ASSERT_EQUAL_size_t(560, n);
    TEST_ASSERT_FALSE(cut);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s_sent, s_got, 560);
}

static void test_cut_the_line_table_says_so(void)
{
    /* 160 frames is what a row reads: whole, to the last byte */
    size_t frames = frames_of(6 + 159 * 7);
    bool cut = true;

    TEST_ASSERT_EQUAL_size_t(AP_MAX_LINES, frames);
    print_frames("765", frames);

    size_t n = read_row(sizeof(s_got), &cut);

    TEST_ASSERT_EQUAL_size_t(AP_FRAMES_MAX, n);
    TEST_ASSERT_FALSE(cut);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s_sent, s_got, AP_FRAMES_MAX);

    /* one frame more: the front is good, and the reply is said to be cut */
    frames = frames_of(6 + 160 * 7);
    TEST_ASSERT_EQUAL_size_t(AP_MAX_LINES + 1, frames);
    print_frames("765", frames);
    cut = false;
    n = read_row(sizeof(s_got), &cut);
    TEST_ASSERT_EQUAL_size_t(AP_FRAMES_MAX, n);
    TEST_ASSERT_TRUE(cut);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s_sent, s_got, AP_FRAMES_MAX);

    /* the lines behind the table's end are counted, not stored, and the
       whole text is read: an error line behind them still fails the reply */
    static ap_line_t lines[AP_MAX_LINES];
    bool saw_error = false;
    long iso_total = -1;
    int dropped = -1;

    frames = frames_of(6 + 169 * 7);
    print_frames("765", frames);
    TEST_ASSERT_EQUAL_INT(AP_MAX_LINES,
                          ap_resp_collect_lines(s_text, lines, AP_MAX_LINES,
                                                &saw_error, &iso_total,
                                                &dropped, AP_RESP_EA_AUTO));
    TEST_ASSERT_EQUAL_INT(10, dropped);
    TEST_ASSERT_FALSE(saw_error);

    size_t w = strlen(s_text);

    snprintf(s_text + w, sizeof(s_text) - w, "\rCAN ERROR\r");
    TEST_ASSERT_EQUAL_INT(AP_MAX_LINES,
                          ap_resp_collect_lines(s_text, lines, AP_MAX_LINES,
                                                &saw_error, &iso_total,
                                                NULL, AP_RESP_EA_AUTO));
    TEST_ASSERT_TRUE(saw_error);
}

static void test_cut_the_frames_buffer_says_so(void)
{
    /* a caller with a buffer of 256 bytes (the size until this day): 32
       frames fit, the 33rd makes the reply a cut one, what fits is good
       and nothing is written behind the buffer's end */
    size_t frames = frames_of(223);
    bool cut = true;

    TEST_ASSERT_EQUAL_size_t(32, frames);
    print_frames("765", frames);
    TEST_ASSERT_EQUAL_size_t(256, read_row(256, &cut));
    TEST_ASSERT_FALSE(cut);

    frames = frames_of(224);
    TEST_ASSERT_EQUAL_size_t(33, frames);
    print_frames("765", frames);
    TEST_ASSERT_EQUAL_size_t(256, read_row(256, &cut));
    TEST_ASSERT_TRUE(cut);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s_sent, s_got, 256);
    TEST_ASSERT_EQUAL_HEX8(0xEE, s_got[256]);

    /* nobody asked: the same bytes, no flag to set */
    TEST_ASSERT_EQUAL_size_t(256, read_row(256, NULL));
}

static void test_cut_headers_off_reads_whole(void)
{
    /* the same record with headers off (a chip left so by a reset): the
       length line, then rows `0:` to `F:` and round again. The frames the
       chip would have printed are rebuilt from all of it (128 payload
       bytes until this day) */
    size_t frames = frames_of(483);
    size_t w = (size_t)snprintf(s_text, sizeof(s_text), "1E3\r");
    size_t at = 0, row = 0;

    while (at < 483)
    {
        size_t take = (row == 0) ? 6 : 7;

        if (take > 483 - at)
        {
            take = 483 - at;
        }

        w += (size_t)snprintf(s_text + w, sizeof(s_text) - w, "%X: ",
                              (unsigned)(row & 0x0F));

        for (size_t i = 0; i < take; i++)
        {
            w += (size_t)snprintf(s_text + w, sizeof(s_text) - w, "%02X ",
                                  s_rec[at + i]);
        }

        w += (size_t)snprintf(s_text + w, sizeof(s_text) - w, "\r");
        at += take;
        row++;
    }

    bool cut = true;
    size_t n = read_row(sizeof(s_got), &cut);

    TEST_ASSERT_EQUAL_size_t(70, frames);
    TEST_ASSERT_EQUAL_size_t(560, n);
    TEST_ASSERT_FALSE(cut);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s_sent, s_got, 560);
}

static void test_cut_text_drops_the_half_line(void)
{
    /* the chip driver copied what fits: the text fills the buffer and ends
       in a line (the bench's 1024-byte reply ended `765 26 96 90 65 5`) */
    char buf[64];

    snprintf(buf, sizeof(buf), "%s",
             "765 10 0A 62 01 23 65 53 F1 \r765 21 00 65 53 FF 10 65 54 \r"
             "765 2");
    TEST_ASSERT_EQUAL_size_t(63, strlen(buf));
    TEST_ASSERT_TRUE(ap_cut_text(buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("765 10 0A 62 01 23 65 53 F1 \r"
                             "765 21 00 65 53 FF 10 65 54 \r", buf);

    /* room was left: the text is whole and stays as it is */
    snprintf(buf, sizeof(buf), "%s", "765 06 41 00 BE 7F B8 13 \r");
    TEST_ASSERT_FALSE(ap_cut_text(buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("765 06 41 00 BE 7F B8 13 \r", buf);

    /* one line that fills the buffer: cut, and nothing to take off */
    memset(buf, 'A', sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    TEST_ASSERT_TRUE(ap_cut_text(buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_size_t(63, strlen(buf));

    TEST_ASSERT_FALSE(ap_cut_text(NULL, 64));
    TEST_ASSERT_FALSE(ap_cut_text(buf, 1));

    /* why the half line goes: a lone digit at a line's end reads as a byte,
       so `765 22 0D 2` would be a frame whose last byte is 0x02 */
    size_t frames = frames_of(20);
    bool cut = false;

    TEST_ASSERT_EQUAL_size_t(3, frames);
    print_frames("765", frames);
    s_text[29 + 29 + 11] = '\0';        /* `765 22 0D 2`, as a full copy ends */
    TEST_ASSERT_EQUAL_size_t(19, read_row(sizeof(s_got), &cut));
    TEST_ASSERT_EQUAL_HEX8(0x02, s_got[18]);
    TEST_ASSERT_TRUE(ap_cut_text(s_text, 29 + 29 + 11 + 1));
    TEST_ASSERT_EQUAL_size_t(16, read_row(sizeof(s_got), &cut));
}

static void test_cut_a_row_is_named_once(void)
{
    char row[AP_NAME_LEN] = "x";
    char why[128];
    uint32_t before = ap_cut_stats(NULL, 0, NULL);

    /* whole replies: nothing counted, nothing due */
    TEST_ASSERT_FALSE(ap_cut_note("DOOR_LOG", 7, &WHOLE));
    TEST_ASSERT_EQUAL_UINT32(before, ap_cut_stats(row, sizeof(row), NULL));

    /* the first cut reply of a row is due in the log, the next ones are
       counted only */
    TEST_ASSERT_TRUE(ap_cut_note("DOOR_LOG", 7, &OVER));
    TEST_ASSERT_FALSE(ap_cut_note("DOOR_LOG", 7, &OVER));
    TEST_ASSERT_FALSE(ap_cut_note("DOOR_LOG", 7, &OVER));
    TEST_ASSERT_EQUAL_UINT32(before + 3, ap_cut_stats(row, sizeof(row), NULL));
    TEST_ASSERT_EQUAL_STRING("DOOR_LOG", row);

    /* another row has its own turn, and is the last one named */
    TEST_ASSERT_TRUE(ap_cut_note("CHARGE_LOG", 8, &OVER));
    TEST_ASSERT_FALSE(ap_cut_note("DOOR_LOG", 7, &OVER));
    TEST_ASSERT_EQUAL_UINT32(before + 5, ap_cut_stats(row, sizeof(row), NULL));
    TEST_ASSERT_EQUAL_STRING("DOOR_LOG", row);

    /* a reply that came whole, then a cut one: due again */
    TEST_ASSERT_FALSE(ap_cut_note("DOOR_LOG", 7, &WHOLE));
    TEST_ASSERT_TRUE(ap_cut_note("DOOR_LOG", 7, &OVER));

    /* the table's last row and no row at all */
    TEST_ASSERT_TRUE(ap_cut_note("LAST", AP_MAX_PIDS - 1, &OVER));
    TEST_ASSERT_FALSE(ap_cut_note("LAST", AP_MAX_PIDS - 1, &OVER));
    TEST_ASSERT_TRUE(ap_cut_note(NULL, -1, &OVER));
    TEST_ASSERT_TRUE(ap_cut_note("BEYOND", AP_MAX_PIDS, &OVER));
    TEST_ASSERT_FALSE(ap_cut_note("BEYOND", AP_MAX_PIDS, &WHOLE));
    TEST_ASSERT_EQUAL_UINT32(before + 10, ap_cut_stats(NULL, 0, NULL));

    /* the tables are loaded again: an index names another row, or the same
       row put in again (the bench's second run on one boot was counted and
       not named). Due again; the count and the last name are since boot */
    TEST_ASSERT_FALSE(ap_cut_note("DOOR_LOG", 7, &OVER));
    ap_cut_reset();
    TEST_ASSERT_TRUE(ap_cut_note("OTHER_ROW", 7, &OVER));
    TEST_ASSERT_FALSE(ap_cut_note("OTHER_ROW", 7, &OVER));
    TEST_ASSERT_TRUE(ap_cut_note("CHARGE_LOG", 8, &OVER));
    TEST_ASSERT_EQUAL_UINT32(before + 14, ap_cut_stats(row, sizeof(row), NULL));
    TEST_ASSERT_EQUAL_STRING("CHARGE_LOG", row);

    /* the sentence names what a row reads to */
    TEST_ASSERT_EQUAL_STRING("the reply is longer than a row reads (1280 "
                             "bytes, 160 frames of 8): what is behind B1279 "
                             "is not read",
                             ap_cut_sentence(&OVER, why, sizeof(why)));

    /* a reply that ended early is counted and named the same way, and the
       last one's own sentence is kept for the status and the console */
    ap_resp_end_t last = WHOLE;

    ap_cut_reset();
    TEST_ASSERT_TRUE(ap_cut_note("DOOR_LOG", 7, &EARLY));
    TEST_ASSERT_FALSE(ap_cut_note("DOOR_LOG", 7, &EARLY));
    TEST_ASSERT_EQUAL_UINT32(before + 16, ap_cut_stats(row, sizeof(row), &last));
    TEST_ASSERT_EQUAL_STRING("DOOR_LOG", row);
    TEST_ASSERT_FALSE(last.over);
    TEST_ASSERT_EQUAL_size_t(483, last.owed);
    TEST_ASSERT_EQUAL_size_t(13, last.got);
}

static void test_cut_a_reply_that_ended_early(void)
{
    char why[192];

    /* the chip's own print, bench 2026-12-02: the ECU paused longer than the
       chip waits for the next frame, and the chip ended the reply behind
       the second frame. The row holds 16 good bytes of a reply whose first
       frame announced 483 */
    snprintf(s_text, sizeof(s_text), "%s",
             "765 11 E3 62 01 23 65 53 F1 \r765 21 00 65 53 FF 10 65 54 ");

    bool over = true;
    size_t n = read_row(sizeof(s_got), &over);

    TEST_ASSERT_EQUAL_size_t(16, n);
    TEST_ASSERT_FALSE(over);
    TEST_ASSERT_EQUAL_size_t(483, s_end.owed);
    TEST_ASSERT_EQUAL_size_t(13, s_end.got);
    TEST_ASSERT_TRUE(ap_cut_short(&s_end));
    TEST_ASSERT_EQUAL_STRING("the reply ended early: 13 of 483 bytes came "
                             "(the next frame did not come within the OBD "
                             "chip's wait: ATST in the row's init sets it, "
                             "ATAT0 keeps it from shrinking)",
                             ap_cut_sentence(&s_end, why, sizeof(why)));
    TEST_ASSERT_EQUAL_DOUBLE(6422819.0, eval("[B2:B4]", n));

    /* the same behind a 29-bit id, and with headers off (the length line,
       then two rows) */
    snprintf(s_text, sizeof(s_text), "%s",
             "18 DA F1 40 11 E3 62 01 23 65 53 F1 \r"
             "18 DA F1 40 21 00 65 53 FF 10 65 54 ");
    TEST_ASSERT_EQUAL_size_t(16, read_row(sizeof(s_got), &over));
    TEST_ASSERT_EQUAL_size_t(483, s_end.owed);
    TEST_ASSERT_EQUAL_size_t(13, s_end.got);

    snprintf(s_text, sizeof(s_text), "%s",
             "1E3\r0: 62 01 23 65 53 F1 \r1: 00 65 53 FF 10 65 54 \r");
    TEST_ASSERT_EQUAL_size_t(16, read_row(sizeof(s_got), &over));
    TEST_ASSERT_EQUAL_size_t(483, s_end.owed);
    TEST_ASSERT_EQUAL_size_t(13, s_end.got);
    TEST_ASSERT_TRUE(ap_cut_short(&s_end));

    /* behind an extended address byte (the BMW scheme): nine bytes
       announced, five in the first frame, the rest in the second */
    snprintf(s_text, sizeof(s_text), "%s", "765 F1 10 09 62 01 23 20 6E ");
    TEST_ASSERT_EQUAL_size_t(8, read_row(sizeof(s_got), &over));
    TEST_ASSERT_EQUAL_size_t(9, s_end.owed);
    TEST_ASSERT_EQUAL_size_t(5, s_end.got);
    TEST_ASSERT_TRUE(ap_cut_short(&s_end));

    snprintf(s_text, sizeof(s_text), "%s",
             "765 F1 10 09 62 01 23 20 6E \r765 F1 21 00 3B 00 00 FF FF ");
    TEST_ASSERT_EQUAL_size_t(16, read_row(sizeof(s_got), &over));
    TEST_ASSERT_EQUAL_size_t(9, s_end.owed);
    TEST_ASSERT_EQUAL_size_t(9, s_end.got);
    TEST_ASSERT_FALSE(ap_cut_short(&s_end));

    /* a reply of one frame announces nothing and is whole */
    snprintf(s_text, sizeof(s_text), "%s", "765 06 62 01 23 01 E2 40 ");
    TEST_ASSERT_EQUAL_size_t(7, read_row(sizeof(s_got), &over));
    TEST_ASSERT_EQUAL_size_t(0, s_end.owed);
    TEST_ASSERT_FALSE(ap_cut_short(&s_end));

    /* longer than a row reads comes first: that is what is said then */
    TEST_ASSERT_TRUE(ap_cut_short(&OVER));
    TEST_ASSERT_NOT_NULL(strstr(ap_cut_sentence(&OVER, why, sizeof(why)),
                                "longer than a row reads"));

    /* nothing announced (a raw row, whose caller clears it), and nobody
       asked: whole */
    ap_resp_end_t raw = EARLY;

    raw.owed = 0;
    TEST_ASSERT_FALSE(ap_cut_short(&raw));
    TEST_ASSERT_FALSE(ap_cut_short(&WHOLE));
    TEST_ASSERT_FALSE(ap_cut_short(NULL));
}

void run_cut_tests(void)
{
    RUN_TEST(test_cut_the_report_reads_whole);
    RUN_TEST(test_cut_the_line_table_says_so);
    RUN_TEST(test_cut_the_frames_buffer_says_so);
    RUN_TEST(test_cut_headers_off_reads_whole);
    RUN_TEST(test_cut_text_drops_the_half_line);
    RUN_TEST(test_cut_a_row_is_named_once);
    RUN_TEST(test_cut_a_reply_that_ended_early);
}
