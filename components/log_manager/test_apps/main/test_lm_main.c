/**
 * @file test_lm_main.c
 * @brief On-target test app for log_manager: vprintf capture end-to-end,
 *        custom sink routing, runtime level control, the flush before a
 *        restart, drop-oldest backpressure, and PSRAM ring persistence
 *        across a real esp_restart() (two-phase, like the restart_tracker
 *        app).
 */
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "log_manager.h"
#include "settings_manager.h"

static const char *TAG = "lm_test";

#define PHASE_MARK "RINGPHASE1-UNIQUE-7B3F"
#define FLUSH_WORD "flushline"              /* in every line of the flush test */
#define FLUSH_MARK "FLUSHED-LAST-LINE-5D1C" /* in its last one                 */

/* capture sink: counts lines and remembers whether a probe string passed */
static volatile int s_sink_lines;
static volatile int s_sink_flush_lines;
static volatile bool s_sink_saw_probe;

static esp_err_t capture_write(const char *line, size_t len)
{
    (void)len;
    s_sink_lines++;

    if (strstr(line, FLUSH_WORD) != NULL)
    {
        /* a slow sink for these lines: the task that logs them is far ahead
           of the log task, whatever the console's speed, so the flush has
           lines to wait for */
        vTaskDelay(pdMS_TO_TICKS(5));
        s_sink_flush_lines++;
    }

    if (strstr(line, "PROBE-42") != NULL)
    {
        s_sink_saw_probe = true;
    }

    return ESP_OK;
}

static const log_sink_t CAPTURE_SINK = { "capture", capture_write };

/* Burst ABOVE the log task's priority so it cannot drain concurrently:
 * the queue must overflow and drop-oldest (never block us). */
static volatile bool s_burst_done;

static void burst_task(void *arg)
{
    (void)arg;

    for (int i = 0; i < 300; i++)
    {
        ESP_LOGI(TAG, "burst %d", i);
    }

    s_burst_done = true;
    vTaskDelete(NULL);
}

/* The flush, from a task ABOVE the log task's priority, as a restart's
 * caller is: 21 lines, then log_manager_flush(). When it returns they are
 * all on the capture sink and the last one is in the ring, with no wait of
 * the caller's own. `before` is how many were there when the last one had
 * been logged: the lines the flush had to wait for are the rest, and there
 * must be some (the capture sink takes 5 ms a line), or a flush that does
 * nothing would pass. */
#define FLUSH_LINES 21

static volatile bool s_flush_done;
static volatile bool s_flush_ok;
static volatile bool s_flush_in_ring;
static volatile int s_flush_before;
static volatile int s_flush_after;

static void flush_task(void *arg)
{
    static char text[4096];
    size_t n = 0;

    (void)arg;

    for (int i = 0; i < FLUSH_LINES - 1; i++)
    {
        ESP_LOGI(TAG, FLUSH_WORD " %d", i);
    }

    ESP_LOGI(TAG, FLUSH_WORD " %s", FLUSH_MARK);
    s_flush_before = s_sink_flush_lines;
    s_flush_ok = (log_manager_flush(2000) == ESP_OK);
    s_flush_after = s_sink_flush_lines;

    if (log_manager_ring_read(text, sizeof(text) - 1, &n) == ESP_OK)
    {
        text[n] = '\0';
        s_flush_in_ring = (strstr(text, FLUSH_MARK) != NULL);
    }

    s_flush_done = true;
    vTaskDelete(NULL);
}

void app_main(void)
{
    /* compose like main: log pipeline first, then settings */
    ESP_ERROR_CHECK(log_manager_init());
    ESP_ERROR_CHECK(settings_manager_init());
    ESP_ERROR_CHECK(log_manager_register_settings());
    ESP_ERROR_CHECK(settings_manager_start()); /* applies level + sink enables */
    ESP_ERROR_CHECK(log_manager_start());

    static const log_descriptor_t desc = { "lm_test", ESP_LOG_INFO };

    ESP_ERROR_CHECK(log_manager_register(&desc));
    printf("INIT ok=1\n");

    /* ---- phase detection: did the previous boot leave our marker? -------- */
    static char ring[4096];
    size_t n = 0;

    ESP_ERROR_CHECK(log_manager_ring_read(ring, sizeof(ring) - 1, &n));
    ring[n] = '\0';

    if (strstr(ring, PHASE_MARK) == NULL)
    {
        /* ---- phase 1 ------------------------------------------------------ */

        /* custom sink sees what ESP_LOGx emits */
        ESP_ERROR_CHECK(log_manager_add_sink(&CAPTURE_SINK));
        ESP_LOGI(TAG, "PROBE-42 through the pipeline");
        vTaskDelay(pdMS_TO_TICKS(200)); /* let the log task drain */
        printf("SINK saw_probe=%d lines_gt0=%d\n", s_sink_saw_probe,
               s_sink_lines > 0);

        /* runtime level: DEBUG is off at INFO, on after set_level */
        int before = s_sink_lines;

        ESP_LOGD(TAG, "invisible debug line");
        vTaskDelay(pdMS_TO_TICKS(100));

        int mid = s_sink_lines;

        log_manager_set_level("lm_test", ESP_LOG_DEBUG);
        ESP_LOGD(TAG, "visible debug line");
        vTaskDelay(pdMS_TO_TICKS(100));
        printf("LEVEL filtered=%d passed=%d\n", mid == before,
               s_sink_lines > mid);
        log_manager_set_level("lm_test", ESP_LOG_INFO);

        /* quiet tags: a descriptor below INFO keeps its level across a
           wildcard set (IDF drops every per-tag level on one, and the
           settings send one at every boot), is let through when raised by
           name, and is quiet again after the next wildcard */
        static const log_descriptor_t quiet = { "lm_quiet", ESP_LOG_ERROR };

        ESP_ERROR_CHECK(log_manager_register(&quiet));
        log_manager_set_level("*", ESP_LOG_INFO);

        int q0 = s_sink_lines;

        ESP_LOGW("lm_quiet", "kept out by the descriptor");
        vTaskDelay(pdMS_TO_TICKS(100));

        int q1 = s_sink_lines;

        log_manager_set_level("lm_quiet", ESP_LOG_WARN);
        ESP_LOGW("lm_quiet", "let through by name");
        vTaskDelay(pdMS_TO_TICKS(100));

        int q2 = s_sink_lines;

        log_manager_set_level("*", ESP_LOG_INFO);
        ESP_LOGW("lm_quiet", "kept out again");
        vTaskDelay(pdMS_TO_TICKS(100));
        printf("QUIET kept=%d raised=%d again=%d\n", q1 == q0, q2 > q1,
               s_sink_lines == q2);

        size_t lv_used = 0;
        size_t lv_cap = 0;

        log_manager_levels_capacity(&lv_used, &lv_cap);
        printf("LEVELS used=%u cap_ge_64=%d\n", (unsigned)lv_used,
               lv_cap >= 64);

        /* flush: what was logged before the call is written when it
           returns (restart_tracker_restart()'s last step); with nothing
           queued it returns at once, also with no time to wait */
        xTaskCreate(flush_task, "flush", 4096, NULL, 5, NULL);

        while (!s_flush_done)
        {
            vTaskDelay(pdMS_TO_TICKS(50));
        }

        vTaskDelay(pdMS_TO_TICKS(200)); /* this task's own lines: written */

        bool flush_all = (s_flush_after == FLUSH_LINES);
        bool flush_waited = (s_flush_before < FLUSH_LINES);
        bool flush_idle = (log_manager_flush(0) == ESP_OK);

        printf("FLUSH ok=%d all=%d ring=%d waited=%d idle=%d\n", s_flush_ok,
               flush_all, s_flush_in_ring, flush_waited, flush_idle);
        printf("FLUSHINFO there_before=%d of %d\n", s_flush_before,
               FLUSH_LINES);

        /* the stage that runs this app looks for the last line and for a
           crash and compares no marker, so this check withholds the last
           line: no restart, no phase 2 */
        if (!s_flush_ok || !flush_all || !s_flush_in_ring || !flush_waited ||
            !flush_idle)
        {
            printf("TEST FAILED: the flush before a restart (FLUSH)\n");
            return;
        }

        /* sink disable stops routing to it */
        int off_base = s_sink_lines;

        ESP_ERROR_CHECK(log_manager_sink_set_enabled("capture", false));
        ESP_LOGI(TAG, "not for the capture sink");
        vTaskDelay(pdMS_TO_TICKS(100));
        printf("DISABLE unchanged=%d\n", s_sink_lines == off_base);

        /* backpressure: burst >> queue depth must never block, only drop */
        xTaskCreate(burst_task, "burst", 4096, NULL, 5, NULL);

        while (!s_burst_done)
        {
            vTaskDelay(pdMS_TO_TICKS(50));
        }

        vTaskDelay(pdMS_TO_TICKS(500));
        printf("BACKPRESSURE dropped_gt0=%d\n",
               log_manager_dropped_count() > 0);

        /* ring already holds everything above; add the phase marker and
           reboot to prove noinit survival */
        ESP_LOGI(TAG, "%s", PHASE_MARK);
        vTaskDelay(pdMS_TO_TICKS(200));
        printf("PHASE1 rebooting\n");
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    }

    /* ---- phase 2: the marker logged BEFORE the reset is still here -------- */
    printf("RING survived=1 has_boot_mark=%d\n",
           strstr(ring, "---- boot ----") != NULL);

    ESP_ERROR_CHECK(log_manager_ring_clear());
    ESP_ERROR_CHECK(log_manager_ring_read(ring, sizeof(ring) - 1, &n));
    printf("RINGCLEAR empty=%d\n", n == 0);

    printf("TEST DONE\n");
}
