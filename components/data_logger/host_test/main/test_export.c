/* Host tests for the `since` parse of the export routes
   (dl_export_parse_since in data_logger_cursor.c, 2026-11-21): the
   cursor's colon percent-encoded, the plain epoch, the refusals, and the
   resume an encoded cursor used to lose; and, since 2026-12-15, for the
   files a request lists (dl_export_files_*: the 64 from its `since` on,
   in the order of the names, on a card with any number of them) and for
   the record of an answered request. Kept apart from test_main.c, which
   sits near the 700-line rule. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "data_logger_export.h"
#include "data_logger_private.h"

/* `since` as the query string carries it (2026-11-21): the cursor's colon
 * may arrive percent-encoded ("%3A", "%3a": Python's urlencode,
 * encodeURIComponent) and must read as the cursor; anything that is not
 * an epoch or a cursor is refused, not guessed at */
void test_export_since_parse(void)
{
    int64_t e = -1;
    long off = -1;
    bool exact = true;

    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813:30721", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT64(1795220813LL, e);
    TEST_ASSERT_EQUAL_INT(30721, off);
    TEST_ASSERT_TRUE(exact);

    e = -1;
    off = -1;
    exact = false;
    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813%3A30721", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT64(1795220813LL, e);
    TEST_ASSERT_EQUAL_INT(30721, off);
    TEST_ASSERT_TRUE(exact);

    exact = false;
    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813%3a30721", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT(30721, off);
    TEST_ASSERT_TRUE(exact);

    /* an encoded digit is still a digit ("%31" = '1') */
    TEST_ASSERT_TRUE(dl_export_parse_since("%31795220813", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT64(1795220813LL, e);

    /* plain: seconds, and milliseconds read as seconds */
    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813", &e, &off, &exact));
    TEST_ASSERT_EQUAL_INT64(1795220813LL, e);
    TEST_ASSERT_EQUAL_INT(0, off);
    TEST_ASSERT_FALSE(exact);
    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813123", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT64(1795220813LL, e);
    TEST_ASSERT_FALSE(exact);

    /* a cursor's epoch is a file name: never divided */
    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813123:5", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT64(1795220813123LL, e);

    /* empty and 0: the oldest file */
    TEST_ASSERT_TRUE(dl_export_parse_since("", &e, &off, &exact));
    TEST_ASSERT_EQUAL_INT64(0, e);
    TEST_ASSERT_FALSE(exact);
    TEST_ASSERT_TRUE(dl_export_parse_since("0", &e, &off, &exact));
    TEST_ASSERT_EQUAL_INT64(0, e);

    /* refused, outputs cleared */
    static const char *const BAD[] =
    {
        "abc", "12:", ":5", "12:5:7", "-5", "+5", " 5", "5 ", "12x",
        "1795220813%3", "1795220813%3G30721", "%", "12%2C5", "12:-5",
        "1795220813:2147483648", "1234567890123456789",
        "123%00", "123%005", "%00123",
    };

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        e = -1;
        off = -1;
        exact = true;
        TEST_ASSERT_FALSE_MESSAGE(dl_export_parse_since(BAD[i], &e, &off,
                                                        &exact), BAD[i]);
        TEST_ASSERT_EQUAL_INT64(0, e);
        TEST_ASSERT_EQUAL_INT(0, off);
        TEST_ASSERT_FALSE(exact);
    }

    /* the largest offset a 32-bit long holds is still a cursor */
    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813:2147483647", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT(2147483647L, off);
}

/* the loop itself (2026-11-21): a client that sent the _cursor it was
 * given, encoded, got the start of that file again (plain epoch, offset
 * 0) and the same _cursor back. Through the parse it resumes where the
 * cursor points, as the unencoded spelling does. */
void test_export_since_encoded_cursor_resumes(void)
{
    const int64_t epochs[] = { 1795100000, 1795220813, 1795300000 };
    int64_t e = 0;
    long off = 0;
    bool exact = false;

    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813%3A30721", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT(1, dl_export_start(epochs, 3, e, exact, &off));
    TEST_ASSERT_EQUAL_INT(30721, off);

    TEST_ASSERT_TRUE(dl_export_parse_since("1795220813:30721", &e, &off,
                                           &exact));
    TEST_ASSERT_EQUAL_INT(1, dl_export_start(epochs, 3, e, exact, &off));
    TEST_ASSERT_EQUAL_INT(30721, off);
}

/* ---- the files one request walks (2026-12-15) ---------------------------------- */

#define CARD_FILES 100          /* `max_files` as shipped                  */
#define LISTED     64           /* DL_EXPORT_MAX_FILES                     */

/* file k (1 = the oldest) of a card whose files were made 10 s apart */
static int64_t card_epoch(int k)
{
    return 1797300000LL + 10 * k;
}

/* the card's folder read in the order `order` gives (0-based file
   numbers), for a request (`since`, `exact`); returns the count */
static int list_card(dl_export_files_t *f, int64_t *out, const int *order,
                     int files, int64_t since, bool exact)
{
    dl_export_files_init(f, out, LISTED, since, exact);

    for (int i = 0; i < files; i++)
    {
        dl_export_files_add(f, card_epoch(order[i] + 1));
    }

    return dl_export_files_done(f);
}

/* The report (2026-12-15): a card with more than 64 files of the parameter
 * log. Until then a request took the first 64 entries of the folder, the
 * 64 oldest files, whatever it asked for: the file being written was never
 * listed, and the route answered "no rows, nothing more" at the end of the
 * 64th file for ever. The list is now the 64 files from the request's
 * `since` on, and it says when the card holds newer ones. */
static void test_export_files_list_from_the_request_on(void)
{
    int made[CARD_FILES];       /* the folder in the order the files were made */
    int64_t out[LISTED];
    dl_export_files_t f;
    long off = 0;

    for (int i = 0; i < CARD_FILES; i++)
    {
        made[i] = i;
    }

    /* from the start: the 64 oldest, and the word that there are more */
    TEST_ASSERT_EQUAL_INT(LISTED, list_card(&f, out, made, CARD_FILES, 0,
                                            false));
    TEST_ASSERT_EQUAL_INT64(card_epoch(1), out[0]);
    TEST_ASSERT_EQUAL_INT64(card_epoch(LISTED), out[LISTED - 1]);
    TEST_ASSERT_TRUE(f.more);
    TEST_ASSERT_EQUAL_INT(CARD_FILES, f.seen);

    /* the field's request: the cursor at the end of the 64th file. Its
       list goes on from there to the newest file, with nothing beyond */
    off = 295;
    TEST_ASSERT_EQUAL_INT(CARD_FILES - LISTED + 1,
                          list_card(&f, out, made, CARD_FILES,
                                    card_epoch(LISTED), true));
    TEST_ASSERT_EQUAL_INT64(card_epoch(LISTED), out[0]);
    TEST_ASSERT_EQUAL_INT64(card_epoch(CARD_FILES), out[f.n - 1]);
    TEST_ASSERT_FALSE(f.more);
    TEST_ASSERT_EQUAL_INT(0, dl_export_start(out, f.n, card_epoch(LISTED),
                                             true, &off));
    TEST_ASSERT_EQUAL_INT(295, off); /* the cursor's own file keeps its offset */

    /* a cursor at a file that is gone: the next newer one, from its start */
    off = 295;
    TEST_ASSERT_EQUAL_INT(CARD_FILES - 70,
                          list_card(&f, out, made, CARD_FILES,
                                    card_epoch(70) + 1, true));
    TEST_ASSERT_EQUAL_INT64(card_epoch(71), out[0]);
    TEST_ASSERT_EQUAL_INT(0, dl_export_start(out, f.n, card_epoch(70) + 1,
                                             true, &off));
    TEST_ASSERT_EQUAL_INT(0, off);

    /* a cursor newer than every file: nothing to read, nothing more */
    TEST_ASSERT_EQUAL_INT(0, list_card(&f, out, made, CARD_FILES,
                                       card_epoch(CARD_FILES) + 5, true));
    TEST_ASSERT_FALSE(f.more);
    TEST_ASSERT_EQUAL_INT(CARD_FILES, f.seen);

    /* a moment in time inside a late file: that file first, then the newer */
    TEST_ASSERT_EQUAL_INT(CARD_FILES - 80 + 1,
                          list_card(&f, out, made, CARD_FILES,
                                    card_epoch(80) + 3, false));
    TEST_ASSERT_EQUAL_INT64(card_epoch(80), out[0]);
    TEST_ASSERT_EQUAL_INT64(card_epoch(81), out[1]);
    TEST_ASSERT_FALSE(f.more);
    TEST_ASSERT_EQUAL_INT(0, dl_export_start(out, f.n, card_epoch(80) + 3,
                                             false, &off));

    /* a moment inside an early file: that file and the 63 behind it */
    TEST_ASSERT_EQUAL_INT(LISTED, list_card(&f, out, made, CARD_FILES,
                                            card_epoch(5) + 3, false));
    TEST_ASSERT_EQUAL_INT64(card_epoch(5), out[0]);
    TEST_ASSERT_EQUAL_INT64(card_epoch(5 + LISTED - 1), out[LISTED - 1]);
    TEST_ASSERT_TRUE(f.more);

    /* a moment before every file: the oldest ones */
    TEST_ASSERT_EQUAL_INT(LISTED, list_card(&f, out, made, CARD_FILES, 500,
                                            false));
    TEST_ASSERT_EQUAL_INT64(card_epoch(1), out[0]);
    TEST_ASSERT_TRUE(f.more);
    TEST_ASSERT_EQUAL_INT(0, dl_export_start(out, f.n, 500, false, &off));
}

/* The folder hands the files over in the order of its entries, and a new
 * file takes the place of a removed one: once the logger has begun to
 * remove its oldest files, the newest ones sit at the folder's start. The
 * list must not depend on that. */
static void test_export_files_list_is_the_same_in_any_folder_order(void)
{
    int order[CARD_FILES];
    int64_t want[LISTED];
    int64_t out[LISTED];
    dl_export_files_t f;

    for (int i = 0; i < CARD_FILES; i++)
    {
        order[i] = i;
    }

    int n = list_card(&f, want, order, CARD_FILES, card_epoch(30), true);
    bool more = f.more;

    TEST_ASSERT_EQUAL_INT(LISTED, n);
    TEST_ASSERT_TRUE(more);

    /* the newest first */
    for (int i = 0; i < CARD_FILES; i++)
    {
        order[i] = CARD_FILES - 1 - i;
    }

    TEST_ASSERT_EQUAL_INT(n, list_card(&f, out, order, CARD_FILES,
                                       card_epoch(30), true));
    TEST_ASSERT_EQUAL_INT64_ARRAY(want, out, n);
    TEST_ASSERT_EQUAL(more, f.more);

    /* the newest 20 in the places of the oldest 20 that were removed: the
       folder of a card past its `max_files` */
    for (int i = 0; i < CARD_FILES; i++)
    {
        order[i] = (i < 20) ? CARD_FILES - 20 + i : i - 20;
    }

    TEST_ASSERT_EQUAL_INT(n, list_card(&f, out, order, CARD_FILES,
                                       card_epoch(30), true));
    TEST_ASSERT_EQUAL_INT64_ARRAY(want, out, n);

    /* scattered (37 has no divisor in common with 100) */
    for (int i = 0; i < CARD_FILES; i++)
    {
        order[i] = (i * 37) % CARD_FILES;
    }

    TEST_ASSERT_EQUAL_INT(n, list_card(&f, out, order, CARD_FILES,
                                       card_epoch(30), true));
    TEST_ASSERT_EQUAL_INT64_ARRAY(want, out, n);
    TEST_ASSERT_EQUAL(more, f.more);
}

/* A reader that follows the cursor gets every file of the card once, in
 * the order of the names, on a card as full as the setting allows (500
 * files) and with the folder in a scattered order: each request lists 64
 * from its cursor's file on, and the last file of a list is the first of
 * the next one (read on from its end). */
static void test_export_files_walk_reaches_every_file(void)
{
    enum { FILES = 500 };
    static int order[FILES];
    int64_t out[LISTED];
    dl_export_files_t f;
    int64_t since = 0;
    int served = 0;
    int requests = 0;
    bool more = true;

    for (int i = 0; i < FILES; i++)
    {
        order[i] = (i * 37) % FILES;
    }

    while (more && requests < 20)
    {
        int n = list_card(&f, out, order, FILES, since, since > 0);

        requests++;
        TEST_ASSERT_GREATER_THAN(0, n);
        TEST_ASSERT_EQUAL_INT(FILES, f.seen);

        /* the first file of a later request is the one the cursor is in */
        for (int i = (since > 0) ? 1 : 0; i < n; i++)
        {
            served++;
            TEST_ASSERT_EQUAL_INT64(card_epoch(served), out[i]);
        }

        since = out[n - 1];
        more = f.more;
    }

    TEST_ASSERT_EQUAL_INT(FILES, served);
    TEST_ASSERT_FALSE(more);
    TEST_ASSERT_EQUAL_INT(8, requests); /* 64, then 63 new ones a request */
}

/* the edges: exactly as many files as the list holds, one more, none */
static void test_export_files_list_edges(void)
{
    int order[LISTED + 1];
    int64_t out[LISTED];
    dl_export_files_t f;

    for (int i = 0; i <= LISTED; i++)
    {
        order[i] = i;
    }

    TEST_ASSERT_EQUAL_INT(LISTED, list_card(&f, out, order, LISTED, 0, false));
    TEST_ASSERT_FALSE(f.more);
    TEST_ASSERT_EQUAL_INT(LISTED, list_card(&f, out, order, LISTED + 1, 0,
                                            false));
    TEST_ASSERT_TRUE(f.more);
    TEST_ASSERT_EQUAL_INT64(card_epoch(LISTED), out[LISTED - 1]);

    TEST_ASSERT_EQUAL_INT(0, list_card(&f, out, order, 0, 0, false));
    TEST_ASSERT_FALSE(f.more);
    TEST_ASSERT_EQUAL_INT(0, f.seen);
    TEST_ASSERT_EQUAL_INT(0, list_card(&f, out, order, 0, card_epoch(3),
                                       true));

    /* a moment in time with a full list behind its file: the file of the
       moment is in, the newest of the others is not */
    TEST_ASSERT_EQUAL_INT(LISTED, list_card(&f, out, order, LISTED + 1,
                                            card_epoch(1), false));
    TEST_ASSERT_EQUAL_INT64(card_epoch(1), out[0]);
    TEST_ASSERT_EQUAL_INT64(card_epoch(LISTED), out[LISTED - 1]);
    TEST_ASSERT_TRUE(f.more);

    /* a list without room holds nothing and says so */
    dl_export_files_init(&f, out, 0, 0, false);
    dl_export_files_add(&f, card_epoch(1));
    TEST_ASSERT_EQUAL_INT(0, dl_export_files_done(&f));
    TEST_ASSERT_TRUE(f.more);
}

/* one answered request as `GET /api/logger` export.recent[] shows it */
static void test_export_read_json(void)
{
    char out[DL_EXPORT_READ_JSON_MAX];
    dl_export_read_t r =
    {
        .mono_ms = 5001,
        .since_epoch = 1797301174,
        .since_off = 295,
        .since_exact = true,
        .end_epoch = 1797301344,
        .end_off = 120,
        .rows = 87,
        .bytes = 5120,
        .files = 81,
        .more = false,
        .gone = false,
        .peer = "10.42.1.1",
    };

    TEST_ASSERT_GREATER_THAN(0, dl_export_read_json(&r, 17001, out,
                                                    sizeof(out)));
    TEST_ASSERT_EQUAL_STRING(
        "{\"age_s\":12,\"route\":\"export\",\"since\":\"1797301174:295\","
        "\"rows\":87,\"bytes\":5120,\"files\":81,"
        "\"cursor\":\"1797301344:120\",\"more\":false,\"gone\":false,"
        "\"peer\":\"10.42.1.1\"}", out);

    /* a moment in time, a track, a reader that went away, more to come */
    r.since_exact = false;
    r.since_off = 0;
    r.track = true;
    r.more = true;
    r.gone = true;
    TEST_ASSERT_GREATER_THAN(0, dl_export_read_json(&r, 5001, out,
                                                    sizeof(out)));
    TEST_ASSERT_EQUAL_STRING(
        "{\"age_s\":0,\"route\":\"gpx\",\"since\":\"1797301174\","
        "\"rows\":87,\"bytes\":5120,\"files\":81,"
        "\"cursor\":\"1797301344:120\",\"more\":true,\"gone\":true,"
        "\"peer\":\"10.42.1.1\"}", out);

    /* nothing asked: from the oldest file */
    r.since_epoch = 0;
    TEST_ASSERT_GREATER_THAN(0, dl_export_read_json(&r, 5001, out,
                                                    sizeof(out)));
    TEST_ASSERT_NOT_NULL(strstr(out, "\"since\":\"\","));

    /* the longest entry there is fits what its callers give it */
    r.since_epoch = 999999999999999999LL;
    r.since_off = 2147483647L;
    r.since_exact = true;
    r.end_epoch = 999999999999999999LL;
    r.end_off = 2147483647L;
    r.rows = 4294967295u;
    r.bytes = 4294967295u;
    r.files = 65535;
    r.mono_ms = 1;
    snprintf(r.peer, sizeof(r.peer), "%s",
             "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff");
    TEST_ASSERT_GREATER_THAN(0, dl_export_read_json(&r, 4294967295u, out,
                                                    sizeof(out)));
    /* and one that does not fit is refused, not cut */
    TEST_ASSERT_EQUAL_INT(-1, dl_export_read_json(&r, 5001, out, 40));
}

void run_export_files_tests(void)
{
    RUN_TEST(test_export_files_list_from_the_request_on);
    RUN_TEST(test_export_files_list_is_the_same_in_any_folder_order);
    RUN_TEST(test_export_files_walk_reaches_every_file);
    RUN_TEST(test_export_files_list_edges);
    RUN_TEST(test_export_read_json);
}
