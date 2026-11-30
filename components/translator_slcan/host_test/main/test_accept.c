/**
 * @file test_accept.c
 * @brief Host tests of an slcan client's acceptance filter (2026-11-30):
 *        the SJA1000's code and mask registers in software
 *        (translator_slcan_accept.c), both filter modes, with the example
 *        of the Lawicel manuals and the values a WiCAN 4.13 client set;
 *        and the codec around it: `M` / `m` / `W` read on encode and
 *        applied on decode, the shapes that stay absorbed, the hook, the
 *        client that goes away.
 */
#include <string.h>

#include "unity.h"

#include "bridge_manager.h"
#include "can_frame_wire.h"

#include "translator_slcan_accept.h"
#include "translator_slcan_private.h"

extern const bridge_translator_t translator_slcan_desc;

#define SLCAN_CTX(name) uint64_t name[32]

/* ---- the filter itself --------------------------------------------------- */

static slcan_acc_t acc_of(uint32_t code, uint32_t mask, bool single)
{
    slcan_acc_t a = { .code = code, .mask = mask, .single = single };

    return a;
}

static bool pass_std(const slcan_acc_t *a, uint32_t id, bool rtr, int dlc,
                     uint8_t d0, uint8_t d1)
{
    can_core_frame_t f = { .id = id, .rtr = rtr, .dlc = (uint8_t)dlc };

    f.data[0] = d0;
    f.data[1] = d1;
    return slcan_acc_pass(a, &f);
}

static bool pass_ext(const slcan_acc_t *a, uint32_t id, bool rtr)
{
    can_core_frame_t f = { .id = id, .ext = true, .rtr = rtr, .dlc = 0 };

    return slcan_acc_pass(a, &f);
}

static void test_power_on_passes_everything(void)
{
    slcan_acc_t a;

    slcan_acc_reset(&a);
    TEST_ASSERT_EQUAL_HEX32(0x00000000, a.code);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, a.mask);
    TEST_ASSERT_FALSE(a.single);
    TEST_ASSERT_TRUE(pass_std(&a, 0x000, false, 8, 0xFF, 0xFF));
    TEST_ASSERT_TRUE(pass_std(&a, 0x7FF, true, 0, 0, 0));
    TEST_ASSERT_TRUE(pass_ext(&a, 0x1FFFFFFF, false));

    /* in single filter mode too */
    a.single = true;
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 2, 1, 2));
    TEST_ASSERT_TRUE(pass_ext(&a, 0x18DAF110, true));
}

/* The example of the Lawicel CAN232 and CANUSB manuals ("Setting Acceptance
   Code and Mask registers"): M00006000 m00001FF0 "will set a filter to only
   receive all 11bit ID's from 0x300 to 0x3FF", by filter 2 of the dual
   filter mode; "Filter 1 is turned off". */
static void test_dual_the_lawicel_manual_example(void)
{
    slcan_acc_t a = acc_of(0x00006000, 0x00001FF0, false);

    TEST_ASSERT_FALSE(pass_std(&a, 0x2FF, false, 1, 0xAA, 0));
    TEST_ASSERT_TRUE(pass_std(&a, 0x300, false, 1, 0xAA, 0));
    TEST_ASSERT_TRUE(pass_std(&a, 0x355, false, 8, 0x12, 0x34));
    TEST_ASSERT_TRUE(pass_std(&a, 0x3FF, false, 0, 0, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x400, false, 1, 0xAA, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x7FF, false, 1, 0xAA, 0));

    /* the mask as written lets RTR frames in... */
    TEST_ASSERT_TRUE(pass_std(&a, 0x355, true, 0, 0, 0));

    /* ..."the last byte in the mask could also be 0xE0 instead of 0xF0,
       then we filter out the RTR bit as well" */
    a.mask = 0x00001FE0;
    TEST_ASSERT_FALSE(pass_std(&a, 0x355, true, 0, 0, 0));
    TEST_ASSERT_TRUE(pass_std(&a, 0x355, false, 1, 0xAA, 0));
}

/* What "turned off" is in the controller: filter 1 of that example compares
   every bit against zero, so it takes the ID 000 with a first data byte of
   00, and nothing else. */
static void test_dual_filter_one_of_the_example(void)
{
    slcan_acc_t a = acc_of(0x00006000, 0x00001FF0, false);

    TEST_ASSERT_TRUE(pass_std(&a, 0x000, false, 1, 0x00, 0));
    TEST_ASSERT_TRUE(pass_std(&a, 0x000, false, 0, 0, 0)); /* no byte to compare */
    TEST_ASSERT_FALSE(pass_std(&a, 0x000, false, 1, 0x01, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x000, false, 1, 0x10, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x001, false, 1, 0x00, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x000, true, 0, 0, 0));
}

/* Dual mode, filter 1 with its data byte: the ID 123 whose first byte is
   12 (its high half in AC1 bits 3..0, its low half in AC3 bits 3..0). */
static void test_dual_filter_one_reads_the_first_data_byte(void)
{
    slcan_acc_t a = acc_of(0x24610002, 0x00000000, false);

    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 2, 0x12, 0x99));
    TEST_ASSERT_FALSE(pass_std(&a, 0x123, false, 2, 0x13, 0x99));
    TEST_ASSERT_FALSE(pass_std(&a, 0x123, false, 2, 0x22, 0x99));
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 0, 0, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x124, false, 2, 0x12, 0x99));

    /* filter 2 of this setting: the ID 000, no RTR */
    TEST_ASSERT_TRUE(pass_std(&a, 0x000, false, 1, 0x77, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x000, true, 0, 0, 0));
}

/* Dual mode on 29-bit IDs: each filter is the upper 16 bits of the ID. */
static void test_dual_extended_is_a_group_of_ids(void)
{
    slcan_acc_t a = acc_of(0xC6D7C6D7, 0x00000000, false);

    TEST_ASSERT_TRUE(pass_ext(&a, 0x18DAF110, false));
    TEST_ASSERT_TRUE(pass_ext(&a, 0x18DAE000, false));
    TEST_ASSERT_TRUE(pass_ext(&a, 0x18DAFFFF, true));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x18DB0000, false));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x18D9FFFF, false));

    /* the manual's example lets these 29-bit IDs in as well: the
       controller does not compare the kind of a frame */
    a = acc_of(0x00006000, 0x00001FF0, false);
    TEST_ASSERT_TRUE(pass_ext(&a, 0x0C000000, false));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x18DAF110, false));
}

/* Single filter mode, as the WiCAN firmware 4.13 set it on the controller:
   the 11-bit ID 123 alone is code 123 << 21, with RTR and the data bytes
   not compared. */
static void test_single_one_11bit_id(void)
{
    slcan_acc_t a = acc_of(0x24600000, 0x001FFFFF, true);

    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 8, 0xDE, 0xAD));
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 0, 0, 0));
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, true, 0, 0, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x124, false, 1, 0, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x12B, false, 1, 0, 0));
    TEST_ASSERT_FALSE(pass_std(&a, 0x323, false, 1, 0, 0));

    /* the 29-bit IDs whose top 11 bits read 123 pass too */
    TEST_ASSERT_TRUE(pass_ext(&a, 0x048C0000, false));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x04900000, false));

    /* the same registers in dual mode: filter 2 is wide open */
    a.single = false;
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 1, 0, 0));
    TEST_ASSERT_TRUE(pass_std(&a, 0x124, false, 1, 0, 0));
}

static void test_single_11bit_with_data_bytes(void)
{
    /* the ID 123, no RTR, first byte 11, second byte not compared */
    slcan_acc_t a = acc_of(0x24601100, 0x000F00FF, true);

    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 2, 0x11, 0x22));
    TEST_ASSERT_FALSE(pass_std(&a, 0x123, false, 2, 0x12, 0x22));
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 0, 0, 0)); /* no byte to compare */
    TEST_ASSERT_FALSE(pass_std(&a, 0x123, true, 0, 0, 0));

    /* both bytes compared */
    a = acc_of(0x24601122, 0x000F0000, true);
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 2, 0x11, 0x22));
    TEST_ASSERT_FALSE(pass_std(&a, 0x123, false, 2, 0x11, 0x23));
    TEST_ASSERT_TRUE(pass_std(&a, 0x123, false, 1, 0x11, 0x99)); /* one byte only */
}

static void test_single_one_29bit_id(void)
{
    /* 18DAF110 alone: code = the ID << 3, the low three bits not compared */
    slcan_acc_t a = acc_of(0xC6D78880, 0x00000007, true);

    TEST_ASSERT_TRUE(pass_ext(&a, 0x18DAF110, false));
    TEST_ASSERT_TRUE(pass_ext(&a, 0x18DAF110, true));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x18DAF111, false));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x18DAF100, false));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x08DAF110, false));
    TEST_ASSERT_FALSE(pass_std(&a, 0x123, false, 1, 0, 0));

    /* RTR compared: mask bit 2 cleared */
    a.mask = 0x00000003;
    TEST_ASSERT_TRUE(pass_ext(&a, 0x18DAF110, false));
    TEST_ASSERT_FALSE(pass_ext(&a, 0x18DAF110, true));
}

/* ---- the codec around it ------------------------------------------------- */

static char s_ascii[512];
static size_t s_alen;
static int s_nframes;
static uint32_t s_last_id;

static esp_err_t ascii_sink(void *arg, const uint8_t *out, size_t len)
{
    (void)arg;

    if (s_alen + len < sizeof(s_ascii))
    {
        memcpy(s_ascii + s_alen, out, len);
        s_alen += len;
        s_ascii[s_alen] = 0;
    }

    return ESP_OK;
}

static esp_err_t frame_sink(void *arg, const uint8_t *out, size_t len)
{
    can_core_frame_t f;

    (void)arg;

    if (can_wire_decode(out, len, &f))
    {
        s_nframes++;
        s_last_id = f.id;
    }

    return ESP_OK;
}

/* the two contexts of one bridge, as the pump prepares them */
static void bridge_up(void *dec, void *enc)
{
    translator_slcan_desc.ctx_init(dec);
    translator_slcan_desc.ctx_init(enc);
    translator_slcan_desc.ctx_pair(dec, enc);
    s_alen = 0;
    s_ascii[0] = 0;
    s_nframes = 0;
}

static esp_err_t client_says(void *enc, const char *s)
{
    return translator_slcan_desc.encode(enc, (const uint8_t *)s, strlen(s),
                                        frame_sink, NULL);
}

/* the bus carries the 11-bit IDs 2FF 300 3FF 400, one data byte AA each,
   in one coalesced chunk; returns what the client is sent */
static const char *bus_carries_four(void *dec)
{
    static const uint32_t IDS[] = { 0x2FF, 0x300, 0x3FF, 0x400 };
    uint8_t wire[4 * CAN_WIRE_MAX];
    size_t n = 0;

    for (int i = 0; i < 4; i++)
    {
        can_core_frame_t f = { .id = IDS[i], .dlc = 1 };

        f.data[0] = 0xAA;
        n += can_wire_encode(&f, wire + n);
    }

    s_alen = 0;
    s_ascii[0] = 0;
    TEST_ASSERT_EQUAL(ESP_OK, translator_slcan_desc.decode(dec, wire, n,
                                                           ascii_sink, NULL));
    return s_ascii;
}

#define ALL_FOUR "t2FF1AA\rt3001AA\rt3FF1AA\rt4001AA\r"

static void test_codec_without_a_command_sends_everything(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "C\rS6\rO\r"));
    TEST_ASSERT_EQUAL_STRING(ALL_FOUR, bus_carries_four(dec));
}

static void test_codec_m_and_m_set_the_filter(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);

    /* the manual's order: closed, speed, code, mask, open */
    TEST_ASSERT_EQUAL(ESP_OK,
                      client_says(enc, "C\rS6\rM00006000\rm00001FF0\rO\r"));
    TEST_ASSERT_EQUAL(0, s_nframes);                 /* no frame for the bus */
    TEST_ASSERT_EQUAL_STRING("t3001AA\rt3FF1AA\r", bus_carries_four(dec));

    /* and while "open": this device has no closed channel to wait for */
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "M00008000\r"));
    TEST_ASSERT_EQUAL_STRING("t4001AA\r", bus_carries_four(dec));

    /* back to power-on */
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "M00000000\rmFFFFFFFF\r"));
    TEST_ASSERT_EQUAL_STRING(ALL_FOUR, bus_carries_four(dec));
}

static void test_codec_lower_case_digits_and_fragments(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);
    const char *cmd = "M00006000\rm00001ff0\r";

    bridge_up(dec, enc);

    for (size_t i = 0; cmd[i] != '\0'; i++)
    {
        TEST_ASSERT_EQUAL(ESP_OK, translator_slcan_desc.encode(
                                      enc, (const uint8_t *)&cmd[i], 1,
                                      frame_sink, NULL));
    }

    TEST_ASSERT_EQUAL_STRING("t3001AA\rt3FF1AA\r", bus_carries_four(dec));
}

static void test_codec_w_chooses_the_mode(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);

    /* the ID 300 alone, written for single filter mode (300 << 21) */
    TEST_ASSERT_EQUAL(ESP_OK,
                      client_says(enc, "W1\rM60000000\rm001FFFFF\r"));
    TEST_ASSERT_EQUAL_STRING("t3001AA\r", bus_carries_four(dec));

    /* the same registers read as two filters: filter 2 is wide open */
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "W0\r"));
    TEST_ASSERT_EQUAL_STRING(ALL_FOUR, bus_carries_four(dec));

    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "W1\r"));
    TEST_ASSERT_EQUAL_STRING("t3001AA\r", bus_carries_four(dec));
}

static void test_codec_a_chunk_nothing_passes_sends_nothing(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);
    TEST_ASSERT_EQUAL(ESP_OK,
                      client_says(enc, "W1\rM24600000\rm001FFFFF\r"));
    TEST_ASSERT_EQUAL_STRING("", bus_carries_four(dec));
    TEST_ASSERT_EQUAL(0, s_alen);
}

static void test_codec_what_the_client_sends_is_not_filtered(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "M00006000\rm00001FF0\r"));
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "t7FF1AA\r"));
    TEST_ASSERT_EQUAL(1, s_nframes);
    TEST_ASSERT_EQUAL_HEX32(0x7FF, s_last_id);
}

/* Any other shape of a line that begins with M, m or W is another
   dialect's command (CANable: M0 / M1 are the bus mode): absorbed as
   before, no refusal, and the filter stays as it was. */
static void test_codec_other_shapes_stay_absorbed(void)
{
    static const char *const LINES[] =
    {
        "M0\r", "M1\r", "M\r", "m\r", "M0000600\r", "M000060000\r",
        "M0000600G\r", "m00001FFZ\r", "W\r", "W2\r", "W10\r", "w1\r",
    };
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);

    for (size_t i = 0; i < sizeof(LINES) / sizeof(LINES[0]); i++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(ESP_OK, client_says(enc, LINES[i]),
                                  LINES[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(ALL_FOUR, bus_carries_four(dec),
                                         LINES[i]);
    }

    TEST_ASSERT_EQUAL(0, s_nframes);
}

/* An encode context nobody paired (a caller that knows nothing of the
   filter): the commands are absorbed as they always were. */
static void test_codec_unpaired_context_absorbs(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    translator_slcan_desc.ctx_init(dec);
    translator_slcan_desc.ctx_init(enc);
    s_nframes = 0;
    TEST_ASSERT_EQUAL(ESP_OK,
                      client_says(enc, "W1\rM00006000\rm00000000\r"));
    TEST_ASSERT_EQUAL_STRING(ALL_FOUR, bus_carries_four(dec));
}

static int s_said;
static uint32_t s_said_code;
static uint32_t s_said_mask;
static bool s_said_single;
static bool s_said_was_open;

static void said_hook(uint32_t code, uint32_t mask, bool single,
                      bool was_open)
{
    s_said++;
    s_said_code = code;
    s_said_mask = mask;
    s_said_single = single;
    s_said_was_open = was_open;
}

static void test_codec_hook_hears_of_every_change_once(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);
    s_said = 0;
    slcan_filter_hook = said_hook;

    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "M00006000\r"));
    TEST_ASSERT_EQUAL(1, s_said);
    TEST_ASSERT_EQUAL_HEX32(0x00006000, s_said_code);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, s_said_mask);
    TEST_ASSERT_FALSE(s_said_single);
    TEST_ASSERT_TRUE(s_said_was_open);   /* the code alone filters nothing */

    /* the mask brings the filter into force: the one call the log says
       at I (was open, is not) */
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "m00001FF0\r"));
    TEST_ASSERT_EQUAL(2, s_said);
    TEST_ASSERT_EQUAL_HEX32(0x00001FF0, s_said_mask);
    TEST_ASSERT_TRUE(s_said_was_open);

    /* a change of a filter in force: told, as one that was not open */
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "W1\r"));
    TEST_ASSERT_EQUAL(3, s_said);
    TEST_ASSERT_TRUE(s_said_single);
    TEST_ASSERT_FALSE(s_said_was_open);

    /* what changes nothing is not said: the same values again, the
       power-on values on a fresh bridge, a shape that is absorbed */
    TEST_ASSERT_EQUAL(ESP_OK,
                      client_says(enc, "M00006000\rm00001FF0\rW1\rM0\r"));
    TEST_ASSERT_EQUAL(3, s_said);

    bridge_up(dec, enc);
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "M00000000\rmFFFFFFFF\rW0\r"));
    TEST_ASSERT_EQUAL(3, s_said);

    slcan_filter_hook = NULL;
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "M00006000\r")); /* no hook */
    TEST_ASSERT_EQUAL(3, s_said);
}

/* The client goes away (the bridge's end b has no peer left): its filter
   and the line it left half written go with it. */
static void test_codec_the_filter_ends_with_the_client(void)
{
    SLCAN_CTX(dec);
    SLCAN_CTX(enc);

    bridge_up(dec, enc);
    TEST_ASSERT_EQUAL(ESP_OK,
                      client_says(enc, "W1\rM60000000\rm001FFFFF\rt1001"));
    TEST_ASSERT_EQUAL_STRING("t3001AA\r", bus_carries_four(dec));

    translator_slcan_desc.peers_gone(dec, enc);

    /* the next client: every frame, dual mode, and a first line that is
       its own */
    TEST_ASSERT_EQUAL_STRING(ALL_FOUR, bus_carries_four(dec));
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "t2001BB\r"));
    TEST_ASSERT_EQUAL(1, s_nframes);
    TEST_ASSERT_EQUAL_HEX32(0x200, s_last_id);

    /* the ID 300 alone in SINGLE mode is wide open in dual mode: the mode
       went back as well */
    TEST_ASSERT_EQUAL(ESP_OK, client_says(enc, "M60000000\rm001FFFFF\r"));
    TEST_ASSERT_EQUAL_STRING(ALL_FOUR, bus_carries_four(dec));
}

void run_accept_tests(void)
{
    RUN_TEST(test_power_on_passes_everything);
    RUN_TEST(test_dual_the_lawicel_manual_example);
    RUN_TEST(test_dual_filter_one_of_the_example);
    RUN_TEST(test_dual_filter_one_reads_the_first_data_byte);
    RUN_TEST(test_dual_extended_is_a_group_of_ids);
    RUN_TEST(test_single_one_11bit_id);
    RUN_TEST(test_single_11bit_with_data_bytes);
    RUN_TEST(test_single_one_29bit_id);

    RUN_TEST(test_codec_without_a_command_sends_everything);
    RUN_TEST(test_codec_m_and_m_set_the_filter);
    RUN_TEST(test_codec_lower_case_digits_and_fragments);
    RUN_TEST(test_codec_w_chooses_the_mode);
    RUN_TEST(test_codec_a_chunk_nothing_passes_sends_nothing);
    RUN_TEST(test_codec_what_the_client_sends_is_not_filtered);
    RUN_TEST(test_codec_other_shapes_stay_absorbed);
    RUN_TEST(test_codec_unpaired_context_absorbs);
    RUN_TEST(test_codec_hook_hears_of_every_change_once);
    RUN_TEST(test_codec_the_filter_ends_with_the_client);
}
