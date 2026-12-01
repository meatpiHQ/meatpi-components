/**
 * @file test_reply_time.c
 * @brief How long a request waits for its answer (2026-12-02, GitHub issue
 *        #1114): the caller's time is the longest SILENCE of the chip it
 *        accepts, not the length of the answer. The production request
 *        engine (test_request.c's fake chip) with a slow ECU behind it: a
 *        long reply whose frames come one by one, the way the chip prints
 *        them (it ends a reply by itself: `ATST` is its wait for the next
 *        frame). Until this day the caller's time ran over the whole
 *        answer: 70 frames with 25 ms between them, 1.8 s on the wire, were
 *        left at AutoPID's 1.5 s (bench 2026-12-02), where the legacy
 *        firmware allowed ten seconds of silence.
 */
#include "obd_chip.h"

#include <stdio.h>
#include <string.h>

#include "unity.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "obd_chip_private.h"

extern bool (*test_chip_hook)(const char *line, const char **reply);
void test_fake_chip_reset(void);

#define PROMPT   "\r\r>"
#define T_AT     pdMS_TO_TICKS(500)
#define T_SHORT  pdMS_TO_TICKS(60)
#define GAP_MS   30

static int s_frames;        /* the frames the ECU sends                     */
static int s_pause_behind;  /* a pause behind this frame (0 = none)         */
static int s_pause_ms;
static volatile bool s_ecu_done;

static void ecu_task(void *arg)
{
    char line[96];

    (void)arg;

    for (int f = 0; f < s_frames; f++)
    {
        vTaskDelay(pdMS_TO_TICKS(GAP_MS));

        if (s_pause_behind > 0 && f == s_pause_behind)
        {
            vTaskDelay(pdMS_TO_TICKS(s_pause_ms));
        }

        unsigned b = (unsigned)(f & 0xFF);

        snprintf(line, sizeof(line),
                 "\r765 2%X %02X %02X %02X %02X %02X %02X %02X ", b & 0x0F, b,
                 b, b, b, b, b, b);
        obd_core_fanout((const uint8_t *)line, strlen(line));
    }

    obd_core_fanout((const uint8_t *)PROMPT, strlen(PROMPT));
    s_ecu_done = true;
    vTaskDelete(NULL);
}

static bool slow_chip(const char *line, const char **reply)
{
    if (strncmp(line, "AT", 2) == 0)
    {
        *reply = "\rOK" PROMPT;
        return true;
    }

    if (strcmp(line, "220123") == 0)
    {
        /* nothing at once: the frames come one by one */
        *reply = NULL;
        s_ecu_done = false;
        xTaskCreate(ecu_task, "ecu", 4096, NULL, 5, NULL);
        return true;
    }

    return false;
}

static void slow_ecu(int frames, int pause_behind, int pause_ms)
{
    TEST_ASSERT_EQUAL(ESP_OK, obd_cmd_engine_init());
    test_fake_chip_reset();
    obd_cmd_memory_reset();
    s_frames = frames;
    s_pause_behind = pause_behind;
    s_pause_ms = pause_ms;
    s_ecu_done = true;
    test_chip_hook = slow_chip;
}

static void ecu_out(void)
{
    for (int i = 0; i < 200 && !s_ecu_done; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    vTaskDelay(pdMS_TO_TICKS(20));
    test_chip_hook = NULL;
}

void test_reply_time_an_answer_that_keeps_arriving_is_read_whole(void)
{
    static char resp[512];

    /* ten frames, 30 ms apart: 300 ms on the wire, five times the caller's
       60 ms. Every frame comes inside the caller's time of the one before */
    slow_ecu(10, 0, 0);

    TickType_t t0 = xTaskGetTickCount();

    TEST_ASSERT_EQUAL(ESP_OK,
                      obd_chip_request("220123", resp, sizeof(resp), T_SHORT));
    TEST_ASSERT_TRUE(xTaskGetTickCount() - t0 >= pdMS_TO_TICKS(10 * GAP_MS - 20));
    TEST_ASSERT_NOT_NULL(strstr(resp, "765 20 00 00 00 00 00 00 00"));
    TEST_ASSERT_NOT_NULL(strstr(resp, "765 29 09 09 09 09 09 09 09"));
    ecu_out();
}

void test_reply_time_silence_ends_it(void)
{
    static char resp[512];

    /* the ECU stops for 200 ms behind its fourth frame: the caller's 60 ms
       of silence are over, as they always were for an answer that is late */
    slow_ecu(10, 4, 200);

    TickType_t t0 = xTaskGetTickCount();

    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT,
                      obd_chip_request("220123", resp, sizeof(resp), T_SHORT));

    TickType_t took = xTaskGetTickCount() - t0;

    /* four frames in, then the caller's time: not at once, not the whole */
    TEST_ASSERT_TRUE(took >= pdMS_TO_TICKS(4 * GAP_MS + 60 - 20));
    TEST_ASSERT_TRUE(took < pdMS_TO_TICKS(4 * GAP_MS + 200));
    ecu_out();

    /* the engine is free behind it: the next word is answered */
    char one[32];

    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_request("ATI", one, sizeof(one), T_AT));
    TEST_ASSERT_EQUAL_STRING("OK", one);
}

void test_reply_time_the_rule(void)
{
    /* behind a chunk: the caller's time again */
    TEST_ASSERT_EQUAL_UINT32(160, obd_reply_deadline(100, 60, 10000));
    TEST_ASSERT_EQUAL_UINT32(1560, obd_reply_deadline(60, 1500, 10000));

    /* never past the cap: a chip that never stops printing ends there */
    TEST_ASSERT_EQUAL_UINT32(10000, obd_reply_deadline(9990, 60, 10000));
    TEST_ASSERT_EQUAL_UINT32(10000, obd_reply_deadline(10000, 60, 10000));
    TEST_ASSERT_EQUAL_UINT32(10000, obd_reply_deadline(12000, 1500, 10000));

    /* the cap is the legacy firmware's ten seconds */
    TEST_ASSERT_EQUAL_INT(10000, OBD_REPLY_CAP_MS);
}
