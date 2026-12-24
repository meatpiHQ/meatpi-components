/**
 * @file test_runner_chip.c
 * @brief The runner (autopid_runner.c) and its chip memory
 *        (autopid_baseline.c), as on the target, against a fake OBD chip
 *        and fake ECUs behind ap_be(). What the pure tests cannot see: the
 *        ORDER of what goes out, the state the chip is in when a row's
 *        request leaves, and whether the ECU that row reads ever hears it.
 *
 * The chip keeps the protocol (ATSP / ATTP), the CAN priority of a 29-bit
 * id (ATCP, default 18), the header (ATSH), flow control (ATFCSH /
 * ATFCSM), the receive filter (ATCRA) and the extended address (ATCEA), as
 * the WiCAN Pro's OBD chip (MIC3624) was seen to on a 2026 VW Atlas
 * (test-a-PID probes, 2026-12-23):
 * - an 11-bit header (3 digits) and a 29-bit one (6 or 8) are kept apart:
 *   on protocol 7 a request goes out on the last 29-bit header behind the
 *   priority, whatever 3-digit ATSH came after it (`ATTP7;ATCP17;ATSH7E1`
 *   behind the 29-bit row reached the engine at 17FC0076, not the gearbox);
 * - a 3-digit ATCRA does not filter 29-bit answers (that answer, from
 *   17FE0076, was printed under `ATCRA7E9`), nor an 8-digit one 11-bit
 *   answers (assumed: not probed);
 * - a flow control header of the other width is not used: the chip's own
 *   flow control goes out, to the id the request went to (the gateway at
 *   710, answering from 77A, gave its four-frame answer whole under
 *   `ATFCSH17FC0076;ATFCSM1`). One of the same width is used (the ELM327
 *   rule; not probed with a leftover 11-bit one).
 * An ECU answers when the frame carries its id in its width; every answer
 * is recorded with the id it came from, so a test sees which ECU answered
 * a row, not only that one did.
 *
 * 2026-12-23, a 2026 VW Atlas: one row type, 11-bit rows that set only
 * `ATSH<id>`, and a 29-bit row (`ATSP7;ATCP17;ATSHFC0076;...`). Before the
 * fix (ap_chain_left_over) every 11-bit row behind the 29-bit one went out
 * on 29 bits and nobody answered, from the second round on.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"
#include "autopid_runner_private.h"
#include "autopid_transport.h"

/* ---- the fake chip ------------------------------------------------------ */

typedef struct
{
    char     proto;       /* '6' or '7' (others: nobody answers)        */
    uint8_t  cp;          /* ATCP, the top bits of a 29-bit id          */
    char     sh[4];       /* the 11-bit header, "" = 7DF                */
    char     sh29[7];     /* the 29-bit header's low 24 bits, "" = DB33F1 */
    bool     fc_user;     /* ATFCSM1                                    */
    char     fcsh[9];     /* ATFCSH                                     */
    char     cra[9];      /* ATCRA, "" = everything                     */
    bool     cea;         /* ATCEA<xx>: extended addressing on          */
    char     sent[96][48];/* every line that went out, in order         */
    int      n_sent;
    int      fc_wrong;    /* long answers whose flow control went astray */
} chip_t;

static chip_t s_chip;

typedef struct
{
    uint32_t    rx;       /* the id it listens on                       */
    bool        ext;      /* 29-bit                                     */
    uint32_t    tx;       /* the id it answers on                       */
    const char *svc;      /* the services it answers ("01", "22", "0122") */
    bool        multi;    /* its answer needs a flow control            */
} ecu_t;

static const ecu_t ECUS[] = {
    { 0x7E0,      false, 0x7E8,      "01", false }, /* engine, OBD     */
    { 0x7E1,      false, 0x7E9,      "22", false }, /* gearbox         */
    { 0x710,      false, 0x77A,      "22", true  }, /* gateway         */
    { 0x70B,      false, 0x775,      "22", true  }, /* TPMS            */
    { 0x7E2,      false, 0x7EA,      "22", true  }, /* a module, long  */
    { 0x714,      false, 0x77E,      "22", true  }, /* cluster         */
    { 0x746,      false, 0x7B0,      "22", true  }, /* climate         */
    { 0x7DF,      false, 0x7E8,      "01", false }, /* OBD functional  */
    { 0x17FC0076, true,  0x17FE0076, "0122", false }, /* engine, 29-bit */
    { 0x18DA10F1, true,  0x18DAF110, "22", false }, /* a 29-bit module */
};

static void chip_reset(void)
{
    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.proto = '6';
    s_chip.cp = 0x18;
}

static void upper_nospace(const char *in, char *out, size_t cap)
{
    size_t n = 0;

    for (; *in != '\0' && n + 1 < cap; in++)
    {
        if (!isspace((unsigned char)*in))
        {
            out[n++] = (char)toupper((unsigned char)*in);
        }
    }

    out[n] = '\0';
}

static void at(const char *c)
{
    if (strncmp(c, "SP", 2) == 0 || strncmp(c, "TP", 2) == 0)
    {
        s_chip.proto = c[2] == 'A' ? c[3] : c[2];
    }
    else if (strncmp(c, "CP", 2) == 0)
    {
        s_chip.cp = (uint8_t)strtoul(c + 2, NULL, 16);
    }
    else if (strncmp(c, "SH", 2) == 0)
    {
        size_t n = strlen(c + 2);

        if (n == 3)
        {
            snprintf(s_chip.sh, sizeof(s_chip.sh), "%s", c + 2);
        }
        else if (n == 6 || n == 8)
        {
            if (n == 8)
            {
                char cp[3] = { c[2], c[3], 0 };

                s_chip.cp = (uint8_t)strtoul(cp, NULL, 16);
            }

            snprintf(s_chip.sh29, sizeof(s_chip.sh29), "%s", c + 2 + n - 6);
        }
    }
    else if (strncmp(c, "FCSH", 4) == 0)
    {
        snprintf(s_chip.fcsh, sizeof(s_chip.fcsh), "%s", c + 4);
    }
    else if (strncmp(c, "FCSM", 4) == 0)
    {
        s_chip.fc_user = (c[4] == '1');
    }
    else if (strncmp(c, "CRA", 3) == 0)
    {
        snprintf(s_chip.cra, sizeof(s_chip.cra), "%s", c + 3);
    }
    else if (strncmp(c, "CEA", 3) == 0)
    {
        s_chip.cea = (c[3] != '\0');
    }
    else if (strcmp(c, "Z") == 0 || strcmp(c, "D") == 0 ||
             strcmp(c, "WS") == 0)
    {
        char proto = s_chip.proto;

        chip_reset();
        s_chip.proto = proto;
    }
}

/** The id a request goes out on, and whether it is 29-bit. */
static uint32_t tx_id(bool *ext)
{
    *ext = (s_chip.proto == '7' || s_chip.proto == '9');

    if (!*ext)
    {
        return s_chip.sh[0] != '\0' ? (uint32_t)strtoul(s_chip.sh, NULL, 16)
                                    : 0x7DF;
    }

    /* the last 29-bit header behind the priority; a 3-digit ATSH does not
       touch it */
    return ((uint32_t)s_chip.cp << 24) |
           (s_chip.sh29[0] != '\0' ? (uint32_t)strtoul(s_chip.sh29, NULL, 16)
                                   : 0xDB33F1);
}

static void answer(const ecu_t *e, const char *req, char *resp, size_t cap)
{
    char id[12];

    /* a filter of the answer's width only */
    size_t cra_n = strlen(s_chip.cra);

    if (cra_n == (e->ext ? 8u : 3u) &&
        strtoul(s_chip.cra, NULL, 16) != e->tx)
    {
        snprintf(resp, cap, "NO DATA\r");
        return;
    }

    if (e->ext)
    {
        snprintf(id, sizeof(id), "%02X %02X %02X %02X", (e->tx >> 24) & 0xFF,
                 (e->tx >> 16) & 0xFF, (e->tx >> 8) & 0xFF, e->tx & 0xFF);
    }
    else
    {
        snprintf(id, sizeof(id), "%03X", (unsigned)e->tx);
    }

    if (e->multi)
    {
        /* the flow control goes to the ECU's own id, or it never hears it */
        /* a flow control header of the other width is not used */
        bool own = s_chip.fc_user &&
                   strlen(s_chip.fcsh) == (e->ext ? 8u : 3u);
        bool ext;
        uint32_t fc = own ? (uint32_t)strtoul(s_chip.fcsh, NULL, 16)
                          : tx_id(&ext); /* the chip's own: to the id it
                                            sent the request to */

        if (fc != e->rx)
        {
            s_chip.fc_wrong++;
        }
    }

    /* positive answer: the request's service + 0x40, its PID / DID, two
       data bytes */
    unsigned svc = (unsigned)strtoul((char[3]){ req[0], req[1], 0 }, NULL, 16);
    size_t pidlen = strlen(req) - 2;

    if (pidlen == 2)
    {
        snprintf(resp, cap, "%s 04 %02X %.2s 12 34\r", id, svc + 0x40,
                 req + 2);
    }
    else
    {
        snprintf(resp, cap, "%s 05 %02X %.2s %.2s 12 34\r", id, svc + 0x40,
                 req + 2, req + 4);
    }
}

static uint32_t s_last_tx; /* the id of the last answer, 0 = none */

static bool serves(const ecu_t *e, const char *c)
{
    return strncmp(c, e->svc, 2) == 0 ||
           (e->svc[2] != '\0' && strncmp(c, e->svc + 2, 2) == 0);
}

static esp_err_t fake_request(const char *cmd, char *resp, size_t resp_len,
                              TickType_t timeout)
{
    (void)timeout;
    char c[48];

    upper_nospace(cmd, c, sizeof(c));

    if (s_chip.n_sent < 96)
    {
        snprintf(s_chip.sent[s_chip.n_sent++], sizeof(s_chip.sent[0]), "%s", c);
    }

    if (strncmp(c, "AT", 2) == 0)
    {
        at(c + 2);
        snprintf(resp, resp_len, "OK\r");
        return ESP_OK;
    }

    bool ext;
    uint32_t id = tx_id(&ext);

    for (size_t i = 0; i < sizeof(ECUS) / sizeof(ECUS[0]); i++)
    {
        if (ECUS[i].rx == id && ECUS[i].ext == ext && !s_chip.cea &&
            serves(&ECUS[i], c))
        {
            answer(&ECUS[i], c, resp, resp_len);
            s_last_tx = strncmp(resp, "NO DATA", 7) == 0 ? 0 : ECUS[i].tx;
            return ESP_OK;
        }
    }

    s_last_tx = 0;
    snprintf(resp, resp_len, "NO DATA\r");
    return ESP_OK;
}

static const ap_transport_t s_fake = { .request = fake_request };

const ap_transport_t *ap_be(void)
{
    return &s_fake;
}

/* ---- what the runner calls outside the two files under test -------------- */

static int64_t s_now;
int64_t esp_timer_get_time(void) { return s_now += 1000; }

/* the car is on ISO 15765-4 11-bit 500 kbit/s, the bus guard has no
   objection, no row is on another bus */
const char *autopid_vehicle_protocol(void) { return "6"; }
const char *ap_core_std_protocol(void) { return "6"; }
bool ap_runner_proto_fallback(void) { return false; }
bool ap_guard_pin_ok(char proto) { (void)proto; return true; }
void ap_core_set_type_held(int type, bool held) { (void)type; (void)held; }
void ap_bus_leave(ap_tr_t *tr) { (void)tr; }
void ap_bus_reply(uint8_t bus, const char *resp) { (void)bus; (void)resp; }
bool ap_bus_row_setup(const char *name, uint16_t key, int pid_index,
                      const char *init, const char *rxheader, ap_tr_t *tr)
{
    (void)name; (void)key; (void)pid_index; (void)init; (void)rxheader;
    (void)tr;
    return false;
}
void ap_tr_add(ap_tr_t *t, char dir, const char *s)
{
    (void)t; (void)dir; (void)s;
}

/** As the guard reads a chain: allowed, and in @p last the protocol its
 *  last ATSP / ATTP names ('\0' = none). */
bool ap_guard_chain_ok(const char *chain, const char *owner, bool job,
                       char *last)
{
    (void)owner; (void)job;
    char c[AP_INIT_LEN];
    char pin = '\0';

    upper_nospace(chain != NULL ? chain : "", c, sizeof(c));

    for (const char *p = c; (p = strstr(p, "AT")) != NULL; p += 2)
    {
        if ((p[2] == 'S' || p[2] == 'T') && p[3] == 'P' && p[4] != '\0')
        {
            pin = (p[4] == 'A') ? p[5] : p[4];
        }
    }

    if (last != NULL)
    {
        *last = pin;
    }

    return true;
}

/* every row that answered, in order, and the id its answer came from */
static char s_answered[64][AP_NAME_LEN];
static uint32_t s_answered_by[64];
static int s_n_answered;

bool ap_runner_publish(const ap_pid_t *pid, const ap_param_t *params,
                       const uint8_t *payload, size_t payload_len,
                       int64_t ts_us)
{
    (void)params; (void)payload; (void)payload_len; (void)ts_us;

    if (s_n_answered < 64)
    {
        s_answered_by[s_n_answered] = s_last_tx;
        snprintf(s_answered[s_n_answered++], AP_NAME_LEN, "%s", pid->name);
    }
    else
    {
        s_answered_by[63] = s_last_tx;
    }

    return true;
}

/* ---- the table ----------------------------------------------------------- */

typedef struct { const char *name, *init, *cmd, *rx; } row_t;

static void make_row(ap_pid_t *p, const row_t *r)
{
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", r->name);
    snprintf(p->init, sizeof(p->init), "%s", r->init);
    snprintf(p->cmd, sizeof(p->cmd), "%s", r->cmd);
    snprintf(p->rxheader, sizeof(p->rxheader), "%s", r->rx);
    p->type = AP_PID_SPECIFIC;
    p->enabled = true;
}

#define ATLAS_29 "ATSP7;ATCP17;ATSHFC0076;ATFCSH17FC0076;ATFCSD300000;ATFCSM1"

static const row_t ATLAS[] = {
    { "eng_010C",  "ATSH7E0", "010C", "7E8" },
    { "tcm_210F",  "ATSH7E1", "22210F", "7E9" },
    { "gw_2AF7",   "ATSH710;ATFCSH710;ATFCSD300000;ATFCSM1", "222AF7", "77A" },
    { "eng_0105",  "ATSH7E0", "0105", "7E8" },
    { "tpms_A1",   "ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1", "2218A1", "775" },
    { "eng29_20A1", ATLAS_29, "2220A1", "17FE0076" },
};
#define N_ATLAS (sizeof(ATLAS) / sizeof(ATLAS[0]))

static ap_pid_t s_rows[N_ATLAS];

static void start(void)
{
    chip_reset();
    s_n_answered = 0;
    ap_runner_set_type_init(AP_PID_STD, "");
    ap_runner_set_type_init(AP_PID_CUSTOM, "");
    ap_runner_set_type_init(AP_PID_SPECIFIC, "");
    ap_runner_baseline_invalidate();
    ap_runner_reset();

    for (size_t i = 0; i < N_ATLAS; i++)
    {
        make_row(&s_rows[i], &ATLAS[i]);
    }
}

/** The row answered, and from the id it reads (its rxheader). */
static bool answered_by_own(const ap_pid_t *p, bool ok)
{
    int last = s_n_answered < 64 ? s_n_answered - 1 : 63;

    return ok && (p->rxheader[0] == '\0' || (last >= 0 &&
           s_answered_by[last] == (uint32_t)strtoul(p->rxheader, NULL, 16)));
}

static bool run(int i)
{
    return answered_by_own(&s_rows[i], ap_runner_run(&s_rows[i], i, NULL));
}

/* ---- the tests ----------------------------------------------------------- */

void test_runner_atlas_every_row_every_round(void)
{
    start();

    for (int round = 0; round < 3; round++)
    {
        for (size_t i = 0; i < N_ATLAS; i++)
        {
            char msg[64];

            snprintf(msg, sizeof(msg), "round %d, row %s", round + 1,
                     ATLAS[i].name);
            TEST_ASSERT_TRUE_MESSAGE(run((int)i), msg);
        }
    }

    TEST_ASSERT_EQUAL(3 * (int)N_ATLAS, s_n_answered);
    TEST_ASSERT_EQUAL_MESSAGE(0, s_chip.fc_wrong,
                              "a long answer's flow control went astray");
}

void test_runner_11bit_row_behind_29bit_goes_out_on_11_bits(void)
{
    start();
    TEST_ASSERT_TRUE(run(5)); /* the 29-bit row */
    TEST_ASSERT_EQUAL_CHAR('7', s_chip.proto);

    s_chip.n_sent = 0;
    TEST_ASSERT_TRUE(run(1)); /* the gearbox, ATSH7E1 only */
    TEST_ASSERT_EQUAL_CHAR('6', s_chip.proto);
    TEST_ASSERT_EQUAL_HEX8(0x18, s_chip.cp);
    TEST_ASSERT_FALSE(s_chip.fc_user);

    /* the restore went out ahead of the row's own init */
    int restore = -1, init = -1;

    for (int i = 0; i < s_chip.n_sent; i++)
    {
        if (restore < 0 && strncmp(s_chip.sent[i], "ATTP6", 5) == 0)
        {
            restore = i;
        }

        if (strcmp(s_chip.sent[i], "ATSH7E1") == 0)
        {
            init = i;
        }
    }

    TEST_ASSERT_TRUE(restore >= 0);
    TEST_ASSERT_TRUE(init > restore);
}

void test_runner_flow_control_does_not_follow_the_gateway(void)
{
    start();
    TEST_ASSERT_TRUE(run(2)); /* the gateway: its own flow control */
    TEST_ASSERT_TRUE(s_chip.fc_user);
    TEST_ASSERT_TRUE(run(3)); /* the engine, no flow control of its own */
    TEST_ASSERT_FALSE(s_chip.fc_user);
}

void test_runner_header_still_carries_within_a_type(void)
{
    /* the old promise: a row with no init finds the header the row before
       it set (no restore, nothing re-sent) */
    start();
    TEST_ASSERT_TRUE(run(0));

    ap_pid_t bare;
    row_t r = { "eng_0111", "", "0111", "7E8" };

    make_row(&bare, &r);
    s_chip.n_sent = 0;
    TEST_ASSERT_TRUE(ap_runner_run(&bare, 9, NULL));
    TEST_ASSERT_EQUAL_STRING("7E0", s_chip.sh);

    for (int i = 0; i < s_chip.n_sent; i++)
    {
        TEST_ASSERT_TRUE_MESSAGE(strncmp(s_chip.sent[i], "ATTP", 4) != 0,
                                 s_chip.sent[i]);
    }
}

void test_runner_type_init_comes_back_after_a_restore(void)
{
    /* the restore puts the chip back to the baseline: the type's init,
       sent once at the type change, has to go out again */
    start();
    ap_runner_set_type_init(AP_PID_SPECIFIC, "ATAT2");
    TEST_ASSERT_TRUE(run(5));
    s_chip.n_sent = 0;
    TEST_ASSERT_TRUE(run(1));

    bool type_init = false;

    for (int i = 0; i < s_chip.n_sent; i++)
    {
        type_init = type_init || strcmp(s_chip.sent[i], "ATAT2") == 0;
    }

    TEST_ASSERT_TRUE(type_init);
}


/* ---- more cases (2026-12-24) --------------------------------------------- */

static ap_pid_t s_extra[40];

static bool run_row(int slot, const row_t *r, int type, int pid_index)
{
    make_row(&s_extra[slot], r);
    s_extra[slot].type = (uint8_t)type;
    return answered_by_own(&s_extra[slot],
                           ap_runner_run(&s_extra[slot], pid_index, NULL));
}

/** Lines sent since n_sent was last cleared that start with @p prefix. */
static int sent_with(const char *prefix)
{
    int n = 0;

    for (int i = 0; i < s_chip.n_sent; i++)
    {
        n += strncmp(s_chip.sent[i], prefix, strlen(prefix)) == 0;
    }

    return n;
}

void test_runner_29bit_row_behind_11bit_rows_needs_no_restore(void)
{
    /* the other direction: the 29-bit row sets its protocol, priority and
       flow control itself, so whatever the 11-bit rows left is covered
       and nothing extra goes out before it */
    start();
    TEST_ASSERT_TRUE(run(1));
    TEST_ASSERT_TRUE(run(2)); /* the gateway's flow control */

    s_chip.n_sent = 0;
    TEST_ASSERT_TRUE(run(5));
    TEST_ASSERT_EQUAL_CHAR('7', s_chip.proto);
    TEST_ASSERT_EQUAL(0, sent_with("ATST96")); /* no baseline prelude */
    TEST_ASSERT_EQUAL(0, sent_with("ATFCSM0"));
}

void test_runner_priority_alone_is_put_back(void)
{
    /* two 29-bit rows of one type: the first sets ATCP17, the second sets
       its protocol and header but no priority. Before the fix it went out
       as 17DA10F1 */
    static const row_t a = { "eng29_nofc", "ATSP7;ATCP17;ATSHFC0076",
                             "2220A1", "17FE0076" };
    static const row_t b = { "mod29", "ATSP7;ATSHDA10F1", "22F40D",
                             "18DAF110" };

    start();
    TEST_ASSERT_TRUE(run_row(0, &a, AP_PID_SPECIFIC, 20));
    TEST_ASSERT_TRUE(run_row(1, &b, AP_PID_SPECIFIC, 21));
    TEST_ASSERT_EQUAL_HEX8(0x18, s_chip.cp);
}

void test_runner_flow_control_alone_is_put_back(void)
{
    /* the gateway's flow control (to 710) ahead of a module that sends a
       long answer and sets no flow control (its ids are 8 apart, so the
       chip's own flow control finds it): before the fix the module never
       heard a flow control, it went to 710 */
    static const row_t mod = { "mod_F40D", "ATSH7E2", "22F40D", "7EA" };

    start();
    TEST_ASSERT_TRUE(run(2));
    TEST_ASSERT_TRUE(run_row(0, &mod, AP_PID_SPECIFIC, 20));
    TEST_ASSERT_FALSE(s_chip.fc_user);
    TEST_ASSERT_EQUAL(0, s_chip.fc_wrong);
}

void test_runner_no_leak_no_extra_traffic(void)
{
    /* rows that set only a header, and two that each set their own flow
       control: nothing extra between them. Per row: its init, ATCRA, the
       request. Where a row without flow control follows the gateway (the
       engine, first in the next round) only `ATFCSM0` goes out, not the
       baseline */
    start();

    for (int round = 0; round < 3; round++)
    {
        s_chip.n_sent = 0;
        TEST_ASSERT_TRUE(run(0));
        /* round 1: the boot's baseline; later: the flow control undone */
        TEST_ASSERT_EQUAL(round == 0 ? 1 : 0, sent_with("ATST96"));
        TEST_ASSERT_EQUAL(round == 0 ? 0 : 1, sent_with("ATFCSM0"));

        s_chip.n_sent = 0;
        TEST_ASSERT_TRUE(run(1));
        TEST_ASSERT_TRUE(run(3));
        TEST_ASSERT_TRUE(run(4)); /* TPMS, its own flow control */
        TEST_ASSERT_TRUE(run(2)); /* the gateway, its own flow control */
        TEST_ASSERT_EQUAL(0, sent_with("ATST96"));
        TEST_ASSERT_EQUAL(0, sent_with("ATFCSM0"));
        TEST_ASSERT_EQUAL(3 + 3 + 6 + 6, s_chip.n_sent);
    }
}

void test_runner_wrap_from_last_row_to_first(void)
{
    /* the 29-bit row last in a round, the engine first in the next: the
       restore goes out between the rounds, ahead of the engine's header */
    start();

    for (size_t i = 0; i < N_ATLAS; i++)
    {
        TEST_ASSERT_TRUE(run((int)i));
    }

    s_chip.n_sent = 0;
    TEST_ASSERT_TRUE(run(0));
    TEST_ASSERT_EQUAL_CHAR('6', s_chip.proto);
    TEST_ASSERT_EQUAL(1, sent_with("ATST96")); /* one baseline prelude */
    TEST_ASSERT_EQUAL_STRING("ATSH7E0", s_chip.sent[s_chip.n_sent - 3]);
}

void test_runner_mixed_types_and_a_std_row(void)
{
    /* a standard row (no init, the functional header) and a custom row
       between rows of the specific type, after the 29-bit row */
    static const row_t std = { "std_010D", "", "010D", "" };
    static const row_t cus = { "cus_210F", "ATSH7E1", "22210F", "7E9" };

    start();
    TEST_ASSERT_TRUE(run(5));
    TEST_ASSERT_TRUE(run_row(0, &std, AP_PID_STD, 30));
    TEST_ASSERT_EQUAL_CHAR('6', s_chip.proto);
    TEST_ASSERT_TRUE(run(1));
    TEST_ASSERT_TRUE(run(5));
    TEST_ASSERT_TRUE(run_row(1, &cus, AP_PID_CUSTOM, 31));
    TEST_ASSERT_TRUE(run(3));
    TEST_ASSERT_EQUAL(0, s_chip.fc_wrong);
}

void test_runner_29bit_row_of_its_own_type(void)
{
    /* the table-side workaround (the 29-bit row as a custom row) still
       works with the fix in */
    start();
    s_rows[5].type = AP_PID_CUSTOM;

    for (int round = 0; round < 2; round++)
    {
        for (size_t i = 0; i < N_ATLAS; i++)
        {
            TEST_ASSERT_TRUE(run((int)i));
        }
    }

    TEST_ASSERT_EQUAL(0, s_chip.fc_wrong);
}

void test_runner_one_shot_test_restores(void)
{
    /* test-a-PID mid-stall: it restores the baseline itself (this is why a
       test of a stalled row answered on the car and hid the bug). The
       poller, unpaused (ap_runner_reset), then carries on */
    char raw[64], tr[512];

    start();
    TEST_ASSERT_TRUE(run(5));

    TEST_ASSERT_EQUAL(ESP_OK, ap_runner_test(AP_PID_SPECIFIC, 0, "",
                                             "ATSH7E1", "7E9", "22210F",
                                             raw, sizeof(raw), NULL, tr,
                                             sizeof(tr)));
    TEST_ASSERT_NOT_NULL(strstr(raw, "7E9"));
    TEST_ASSERT_EQUAL_CHAR('6', s_chip.proto);

    ap_runner_reset();

    for (size_t i = 0; i < N_ATLAS; i++)
    {
        TEST_ASSERT_TRUE(run((int)i));
    }

    TEST_ASSERT_TRUE(run(1)); /* after the 29-bit row again */
}

static bool next_perm(int *a, int n)
{
    int i = n - 2;

    while (i >= 0 && a[i] >= a[i + 1])
    {
        i--;
    }

    if (i < 0)
    {
        return false;
    }

    int j = n - 1;

    while (a[j] <= a[i])
    {
        j--;
    }

    int t = a[i]; a[i] = a[j]; a[j] = t;

    for (int l = i + 1, r = n - 1; l < r; l++, r--)
    {
        t = a[l]; a[l] = a[r]; a[r] = t;
    }

    return true;
}

void test_runner_any_order_every_row_answers(void)
{
    /* the groups (1 s, 10 s, 60 s) put the rows in many orders over time:
       every order of the six rows, twice over (so the wrap is in it too),
       every row answers and no flow control goes astray */
    int order[N_ATLAS];
    int orders = 0;

    for (size_t i = 0; i < N_ATLAS; i++)
    {
        order[i] = (int)i;
    }

    do
    {
        start();

        for (int pass = 0; pass < 2; pass++)
        {
            for (size_t i = 0; i < N_ATLAS; i++)
            {
                if (!run(order[i]))
                {
                    char msg[80];

                    snprintf(msg, sizeof(msg), "order %d, pass %d, row %s",
                             orders, pass + 1, ATLAS[order[i]].name);
                    TEST_FAIL_MESSAGE(msg);
                }
            }
        }

        TEST_ASSERT_EQUAL(0, s_chip.fc_wrong);
        orders++;
    } while (next_perm(order, (int)N_ATLAS));

    TEST_ASSERT_EQUAL(720, orders);
}


/* the Atlas table of 2026-12-22 as it was (34 of its 35 rows, all one type,
   in table order) */
static const row_t FULL[] = {
    { "010C", "ATSH7E0", "010C", "7E8" },
    { "010D", "ATSH7E0", "010D", "7E8" },
    { "0104", "ATSH7E0", "0104", "7E8" },
    { "0111", "ATSH7E0", "0111", "7E8" },
    { "0149", "ATSH7E0", "0149", "7E8" },
    { "tcm_210F", "ATSH7E1", "22210F", "7E9" },
    { "tcm_2131", "ATSH7E1", "222131", "7E9" },
    { "0105", "ATSH7E0", "0105", "7E8" },
    { "010F", "ATSH7E0", "010F", "7E8" },
    { "0106", "ATSH7E0", "0106", "7E8" },
    { "0107", "ATSH7E0", "0107", "7E8" },
    { "010E", "ATSH7E0", "010E", "7E8" },
    { "0123", "ATSH7E0", "0123", "7E8" },
    { "0142", "ATSH7E0", "0142", "7E8" },
    { "0144", "ATSH7E0", "0144", "7E8" },
    { "013C", "ATSH7E0", "013C", "7E8" },
    { "0170", "ATSH7E0", "0170", "7E8" },
    { "tcm_2104", "ATSH7E1", "222104", "7E9" },
    { "gw_2AF7", "ATSH710;ATFCSH710;ATFCSD300000;ATFCSM1", "222AF7", "77A" },
    { "012F", "ATSH7E0", "012F", "7E8" },
    { "0146", "ATSH7E0", "0146", "7E8" },
    { "01A6", "ATSH7E0", "01A6", "7E8" },
    { "0121", "ATSH7E0", "0121", "7E8" },
    { "0101", "ATSH7E0", "0101", "7E8" },
    { "0131", "ATSH7E0", "0131", "7E8" },
    { "0133", "ATSH7E0", "0133", "7E8" },
    { "tcm_704F", "ATSH7E1", "22704F", "7E9" },
    { "ic_224B", "ATSH714;ATFCSH714;ATFCSD300000;ATFCSM1", "22224B", "77E" },
    { "hvac_2613", "ATSH746;ATFCSH746;ATFCSD300000;ATFCSM1", "222613", "7B0" },
    { "tpms_A1", "ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1", "2218A1", "775" },
    { "tpms_A0", "ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1", "2218A0", "775" },
    { "tpms_A2", "ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1", "2218A2", "775" },
    { "tpms_A3", "ATSH70B;ATFCSH70B;ATFCSD300000;ATFCSM1", "2218A3", "775" },
    { "eng29_20A1", "ATSP7;ATCP17;ATSHFC0076;ATFCSH17FC0076;ATFCSD300000;ATFCSM1", "2220A1", "17FE0076" },
};
#define N_FULL ((int)(sizeof(FULL) / sizeof(FULL[0])))

/** Rounds of @p n rows of FULL (skipping @p skip, -1 = none) in table
 *  order; the baseline preludes (restores) of the last round. */
static int full_rounds(int n, int skip, int type, int rounds)
{
    int restores = 0;

    start();

    for (int round = 0; round < rounds; round++)
    {
        s_chip.n_sent = 0;
        restores = 0;

        for (int i = 0; i < n; i++)
        {
            if (i == skip)
            {
                continue;
            }

            char msg[64];

            snprintf(msg, sizeof(msg), "round %d, row %s", round + 1,
                     FULL[i].name);
            make_row(&s_extra[i], &FULL[i]);
            s_extra[i].type = (uint8_t)type;
            TEST_ASSERT_TRUE_MESSAGE(answered_by_own(&s_extra[i],
                ap_runner_run(&s_extra[i], 100 + i, NULL)), msg);
            restores += sent_with("ATST96");
            s_chip.n_sent = 0;
        }
    }

    TEST_ASSERT_EQUAL(0, s_chip.fc_wrong);
    return restores;
}

void test_runner_full_atlas_table(void)
{
    /* every row answers every round. In table order a round costs one
       restore with the 29-bit row (before the engine row that opens the
       next round) and none without it: where only a module's flow control
       is left (after the gateway, the TPMS rows) `ATFCSM0` alone goes out.
       The poller's real order mixes the groups, so on the car the count
       varies with it */
    int with29 = full_rounds(N_FULL, -1, AP_PID_SPECIFIC, 3);
    int without = full_rounds(N_FULL - 1, -1, AP_PID_SPECIFIC, 3);

    printf("full Atlas table, restores per round: %d (with the 29-bit row), "
           "%d (without)\n", with29, without);
    TEST_ASSERT_EQUAL(1, with29);
    TEST_ASSERT_EQUAL(0, without);
}

void test_runner_std_only_table_no_restore(void)
{
    /* a table of standard rows (no init: the functional header) costs
       nothing extra: no restore after the boot's baseline */
    static const row_t std[] = {
        { "s010C", "", "010C", "" }, { "s010D", "", "010D", "" },
        { "s0105", "", "0105", "" },
    };

    start();

    for (int round = 0; round < 3; round++)
    {
        s_chip.n_sent = 0;

        for (int i = 0; i < 3; i++)
        {
            TEST_ASSERT_TRUE(run_row(i, &std[i], AP_PID_STD, 200 + i));
        }

        TEST_ASSERT_EQUAL(round == 0 ? 1 : 0, sent_with("ATST96"));
    }
}

void test_runner_chip_matches_the_car_probes(void)
{
    /* the fake chip against the test-a-PID probes on the car (2026-12-23,
       after the 29-bit row had run): each probe restores the baseline,
       then sends its init. The id each answer came from, 0 = NO DATA */
#define FC29 "ATFCSH17FC0076;ATFCSD300000;ATFCSM1;"
    static const struct
    {
        const char *name, *init, *cmd, *rx;
        uint32_t from;
    } P[] = {
        { "P1", "ATSH7E0", "010C", "7E8", 0x7E8 },
        { "P2", "ATSP7;ATCP17;ATSH7E0", "010C", "7E8", 0x17FE0076 },
        { "P3", "ATSP7;ATCP17;ATSH7E0;" FC29, "010C", "7E8", 0x17FE0076 },
        { "P4", "ATSP7;ATCP17;ATSH7E1", "22210F", "7E9", 0x17FE0076 },
        { "P5", "ATSP7;ATCP17;ATSH7E0", "22F40C", "7E8", 0x17FE0076 },
        { "P6", "ATSP7;ATSH7E1", "22210F", "7E9", 0 },
        { "P7", "ATCP17;ATSH7E1", "22210F", "7E9", 0x7E9 },
        { "P8", FC29 "ATSH7E1", "22210F", "7E9", 0x7E9 },
        { "P9", FC29 "ATSH710", "222AF7", "77A", 0x77A },
    };
#undef FC29
    char raw[96], tr[768];

    start();
    TEST_ASSERT_TRUE(run(5)); /* the 29-bit row: its header stays */

    for (size_t i = 0; i < sizeof(P) / sizeof(P[0]); i++)
    {
        s_last_tx = 0;
        (void)ap_runner_test(AP_PID_SPECIFIC, 0, "", P[i].init, P[i].rx,
                             P[i].cmd, raw, sizeof(raw), NULL, tr,
                             sizeof(tr));
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(P[i].from, s_last_tx, P[i].name);
        ap_runner_reset(); /* the poller unpaused */
    }

    TEST_ASSERT_EQUAL_MESSAGE(0, s_chip.fc_wrong, "P9's long answer");
}

void run_runner_chip_tests(void)
{
    RUN_TEST(test_runner_atlas_every_row_every_round);
    RUN_TEST(test_runner_11bit_row_behind_29bit_goes_out_on_11_bits);
    RUN_TEST(test_runner_flow_control_does_not_follow_the_gateway);
    RUN_TEST(test_runner_header_still_carries_within_a_type);
    RUN_TEST(test_runner_type_init_comes_back_after_a_restore);
    RUN_TEST(test_runner_29bit_row_behind_11bit_rows_needs_no_restore);
    RUN_TEST(test_runner_priority_alone_is_put_back);
    RUN_TEST(test_runner_flow_control_alone_is_put_back);
    RUN_TEST(test_runner_no_leak_no_extra_traffic);
    RUN_TEST(test_runner_wrap_from_last_row_to_first);
    RUN_TEST(test_runner_mixed_types_and_a_std_row);
    RUN_TEST(test_runner_29bit_row_of_its_own_type);
    RUN_TEST(test_runner_one_shot_test_restores);
    RUN_TEST(test_runner_any_order_every_row_answers);
    RUN_TEST(test_runner_full_atlas_table);
    RUN_TEST(test_runner_std_only_table_no_restore);
    RUN_TEST(test_runner_chip_matches_the_car_probes);
}
