/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file ota_manager.c
 * @brief esp_ota glue around the pure session: partition selection, flash
 *        I/O, the SHA-256 digest (PSA), the boot-partition switch, the
 *        confirm of a pending image, and the mutex that serializes
 *        transports. Every esp_ota call runs through flash_jobs_run()
 *        (2026-10-31): in line for an internal-stack caller, on the flash
 *        worker for the HTTP server task (its stack is in PSRAM since that
 *        day; the upload routes write the flash chunk by chunk). The pipe
 *        for PSRAM-stack producers that must not wait per chunk is
 *        ota_pipe.c (fw_update's fetch).
 *
 *        2026-12-04: the image's signature. main names the keys this
 *        firmware trusts (ota_manager_set_signing()); the session then
 *        judges every image, and takes one without a trusted signature only
 *        from the owner's upload and only while the owner allows it
 *        (developer mode). A build that names no key checks nothing.
 */
#include "ota_manager.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "psa/crypto.h"

#include "flash_jobs.h"
#include "log_manager.h"

#include "ota_manager_private.h"

static const char *TAG = "ota_manager";

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf; /* internal: FreeRTOS object */

static ota_session_t s_session;
static esp_ota_handle_t s_handle;
static const esp_partition_t *s_target;
static bool s_inited;
static ota_manager_event_cb_t s_event_cb;

/* the digest of the session (PSA: mbedtls 4.1 has no mbedtls_sha256 API) */
static psa_hash_operation_t s_hash;
static bool s_hash_open;

/* an expected digest armed for the next begin (the upload route's ?sha256=) */
static bool s_expect_armed;
static uint8_t s_expect[32];

/* the signature (2026-12-04): the keys main named, the sector that waits
   while the digest runs behind (external RAM: 4 KB, touched by the session
   alone), and what the last judged session found */
static ota_manager_signing_t s_signing EXT_RAM_BSS_ATTR;
static uint8_t s_sig_buf[OTA_SIG_SECTOR_LEN] EXT_RAM_BSS_ATTR;
static ota_sig_result_t s_sig_result EXT_RAM_BSS_ATTR;
static uint32_t s_sig_ms EXT_RAM_BSS_ATTR; /* what the last check took */
/* of the last session that ended */
static ota_sig_verdict_t s_last_verdict EXT_RAM_BSS_ATTR;
static char s_origin[40] EXT_RAM_BSS_ATTR; /* who sent this session's image */

/** Fire the state-change callback (outside s_lock: the callback may do
 *  I/O, e.g. main's LED-indication glue). */
static void notify(ota_manager_state_t before, ota_manager_state_t after)
{
    if (s_event_cb != NULL && before != after)
    {
        s_event_cb(after);
    }
}

/* ---- the injected flash backend (esp_ota) ------------------------------------ */

/** A running image the bootloader still waits to hear about is confirmed
 *  before a new session: esp_ota_begin refuses otherwise with the rollback
 *  option on, and a restart into the new image would otherwise fall back
 *  to the one that was never confirmed. */
static esp_err_t confirm_job(void *arg)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;

    (void)arg;

    if (running == NULL ||
        esp_ota_get_state_partition(running, &st) != ESP_OK)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (st == ESP_OTA_IMG_VALID || st == ESP_OTA_IMG_UNDEFINED)
    {
        return ESP_OK; /* nothing to confirm */
    }

    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "running image %s confirmed (was %s)", running->label,
                 ota_manager_img_state_str(st));
    }
    else
    {
        ESP_LOGW(TAG, "running image not confirmed: %s", esp_err_to_name(err));
    }

    return err;
}

esp_err_t ota_manager_confirm_running(void)
{
    /* the otadata read and write: flash, on an internal stack */
    return flash_jobs_run(confirm_job, NULL);
}

static esp_err_t begin_job(void *arg)
{
    size_t total_size = *(const size_t *)arg;

    s_target = esp_ota_get_next_update_partition(NULL);

    if (s_target == NULL)
    {
        ESP_LOGE(TAG, "no OTA partition available");
        return ESP_ERR_NOT_FOUND;
    }

    (void)ota_manager_confirm_running(); /* a job inside a job: in line */

    ESP_LOGI(TAG, "update session -> %s (%s size, erased as written)",
             s_target->label, (total_size > 0) ? "announced" : "unknown");
    /* OTA_WITH_SEQUENTIAL_WRITES: esp_ota erases each sector right before
       its first write. Any other size erases the whole image size up front
       in ONE call (IDF esp_ota_begin), 4 to 5 s with the cache off for a
       3.8 MB image: IDLE0 starved and the task watchdog fired in the
       middle of an upload (the release test, 2026-10-21). The session
       writes in sequence (the held-back head goes first) and still
       enforces the announced size on overrun. */
    return esp_ota_begin(s_target, OTA_WITH_SEQUENTIAL_WRITES, &s_handle);
}

static esp_err_t io_begin(void *io, size_t total_size)
{
    (void)io;
    return flash_jobs_run(begin_job, &total_size);
}

typedef struct
{
    const void *data;
    size_t      len;
} write_args_t;

static esp_err_t write_job(void *arg)
{
    const write_args_t *a = arg;

    /* the source may be in PSRAM (the receive buffer): esp_flash bounces
       it through an internal buffer during the cache-off write */
    return esp_ota_write(s_handle, a->data, a->len);
}

static esp_err_t io_write(void *io, const void *data, size_t len)
{
    write_args_t a = { data, len };

    (void)io;
    return flash_jobs_run(write_job, &a);
}

static esp_err_t end_job(void *arg)
{
    (void)arg;

    esp_err_t err = esp_ota_end(s_handle); /* validates magic + digest */

    if (err == ESP_OK)
    {
        err = esp_ota_set_boot_partition(s_target);
    }

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "image valid; next boot from %s", s_target->label);
    }

    return err;
}

static esp_err_t io_end(void *io)
{
    (void)io;
    return flash_jobs_run(end_job, NULL);
}

static esp_err_t abort_job(void *arg)
{
    (void)arg;
    esp_ota_abort(s_handle);
    return ESP_OK;
}

static void io_abort(void *io)
{
    (void)io;
    (void)flash_jobs_run(abort_job, NULL);
    ESP_LOGW(TAG, "update session aborted");
}

static void io_hash_reset(void *io)
{
    (void)io;

    if (s_hash_open)
    {
        psa_hash_abort(&s_hash);
    }

    s_hash = psa_hash_operation_init();
    s_hash_open = psa_hash_setup(&s_hash, PSA_ALG_SHA_256) == PSA_SUCCESS;

    if (!s_hash_open)
    {
        ESP_LOGW(TAG, "SHA-256 not available: the digest check is off");
    }
}

static void io_hash_update(void *io, const void *data, size_t len)
{
    (void)io;

    if (s_hash_open && psa_hash_update(&s_hash, data, len) != PSA_SUCCESS)
    {
        psa_hash_abort(&s_hash);
        s_hash_open = false;
    }
}

static void io_hash_final(void *io, uint8_t out[32])
{
    size_t n = 0;

    (void)io;
    memset(out, 0, 32);

    if (s_hash_open)
    {
        (void)psa_hash_finish(&s_hash, out, 32, &n);
        s_hash_open = false;
    }
}

/** The digest of the bytes so far; the session's hash goes on. All zero
 *  when there is no hash: no signature block carries that digest. */
static void io_hash_peek(void *io, uint8_t out[32])
{
    psa_hash_operation_t copy = psa_hash_operation_init();
    size_t n = 0;

    (void)io;
    memset(out, 0, 32);

    if (!s_hash_open || psa_hash_clone(&s_hash, &copy) != PSA_SUCCESS)
    {
        return;
    }

    if (psa_hash_finish(&copy, out, 32, &n) != PSA_SUCCESS || n != 32)
    {
        (void)psa_hash_abort(&copy);
        memset(out, 0, 32);
    }
}

static ota_sig_verdict_t io_judge(void *io, const uint8_t *sector,
                                  const uint8_t digest[32])
{
    TickType_t t0 = xTaskGetTickCount();

    (void)io;

    ota_sig_verdict_t v = ota_sig_check(sector, digest, s_signing.trusted,
                                        s_signing.trusted_count,
                                        ota_sig_crypto_psa(), &s_sig_result);

    /* what the check cost (the RSA verification, when it came to one): the
       log line of a taken image carries it */
    s_sig_ms = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount() - t0);
    return v;
}

static const ota_session_ops_t IO_OPS =
{
    .begin = io_begin,
    .write = io_write,
    .end = io_end,
    .abort = io_abort,
    .hash_reset = io_hash_reset,
    .hash_update = io_hash_update,
    .hash_final = io_hash_final,
    .hash_peek = io_hash_peek,
    .judge = io_judge,
};

/* ---- lifecycle ----------------------------------------------------------------- */

esp_err_t ota_manager_init(void)
{
    if (s_inited)
    {
        return ESP_OK;
    }

    static const log_descriptor_t LOG_DESC = { "ota_manager", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC);
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    ota_session_init(&s_session, &IO_OPS, NULL);
    ota_session_set_sig_buffer(&s_session, s_sig_buf);
    (void)psa_crypto_init();
    s_inited = true;
    return ESP_OK;
}

esp_err_t ota_manager_start(void)
{
    if (!s_inited)
    {
        return ESP_ERR_INVALID_STATE;
    }

    /* the confirm of a pending image is fw_update's (the verify milestone),
       not a boot-time formality: a run that confirmed itself at start could
       never be rolled back by the bootloader */
    ESP_LOGI(TAG, "ready (running from %s, image check %s)",
             esp_ota_get_running_partition()->label,
             s_session.check_head ? s_session.product : "off");

    if (s_signing.trusted_count == 0)
    {
        ESP_LOGI(TAG, "image signature: not checked (this build names no key)");
    }
    else if (ota_manager_unsigned_ok())
    {
        /* a state the owner chose and should see in a log */
        ESP_LOGW(TAG, "image signature: %u key(s); developer mode is ON, an "
                 "upload is taken without one", (unsigned)s_signing.trusted_count);
    }
    else
    {
        ESP_LOGI(TAG, "image signature: required (%u key(s))",
                 (unsigned)s_signing.trusted_count);
    }

    return ESP_OK;
}

esp_err_t ota_manager_stop(void)
{
    return ota_manager_abort();
}

esp_err_t ota_manager_set_product(const char *product,
                                  const char *const *prefixes, size_t count)
{
    if (!s_inited || product == NULL || prefixes == NULL || count == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    ota_session_set_product(&s_session, product, prefixes, count,
                            OTA_SESSION_CHIP_ESP32S3);
    return ESP_OK;
}

esp_err_t ota_manager_set_signing(const ota_manager_signing_t *signing)
{
    if (!s_inited || signing == NULL ||
        (signing->trusted_count > 0 && signing->trusted == NULL))
    {
        return ESP_ERR_INVALID_ARG;
    }

    s_signing = *signing; /* before any session: main, after init */
    return ESP_OK;
}

bool ota_manager_signing(void)
{
    return s_signing.trusted_count > 0;
}

bool ota_manager_unsigned_ok(void)
{
    return s_signing.trusted_count == 0 ||
           (s_signing.unsigned_ok != NULL && s_signing.unsigned_ok());
}

/** What this session does with the signature. @p strict: a source that is
 *  never the owner's own build. */
static ota_sig_policy_t policy_for(bool strict)
{
    if (s_signing.trusted_count == 0)
    {
        return OTA_SIG_POLICY_OFF;
    }

    return (!strict && ota_manager_unsigned_ok()) ? OTA_SIG_POLICY_REPORT
                                                  : OTA_SIG_POLICY_REQUIRED;
}

/** One line for the session that ended: who signed what was received. */
static void log_signature(esp_err_t end_err)
{
    ota_sig_verdict_t v = s_session.verdict;

    if (s_session.policy == OTA_SIG_POLICY_OFF ||
        (v == OTA_SIG_UNCHECKED && end_err != ESP_ERR_NOT_ALLOWED))
    {
        return; /* no check, or the session ended before the signature's turn */
    }

    if (v == OTA_SIG_TRUSTED)
    {
        ESP_LOGI(TAG, "image signature valid (key %d of %u, block %d, %u ms)",
                 s_sig_result.key + 1, (unsigned)s_signing.trusted_count,
                 s_sig_result.block, (unsigned)s_sig_ms);
    }
    else if (s_session.policy == OTA_SIG_POLICY_REQUIRED)
    {
        ESP_LOGW(TAG, "update refused: %s (signature %s)",
                 ota_sig_verdict_text(v), ota_sig_verdict_name(v));
    }
    else if (end_err == ESP_OK)
    {
        ESP_LOGW(TAG, "developer mode: an image is installed that MeatPi did "
                 "not sign (signature %s)", ota_sig_verdict_name(v));
    }
}

esp_err_t ota_manager_expect_sha256(const uint8_t sha256[32])
{
    if (!s_inited)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_expect_armed = sha256 != NULL;

    if (s_expect_armed)
    {
        memcpy(s_expect, sha256, sizeof(s_expect));
    }

    xSemaphoreGive(s_lock);
    return ESP_OK;
}

/* ---- session API (mutex-serialized; transports call these) --------------------- */

static esp_err_t begin_with(size_t total_size, bool strict, const char *who)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);

    ota_manager_state_t before = s_session.state;
    const uint8_t *expected = s_expect_armed ? s_expect : NULL;
    esp_err_t err = ota_session_begin_ex(&s_session, total_size, expected,
                                         policy_for(strict));
    ota_manager_state_t after = s_session.state;

    if (err != ESP_ERR_INVALID_STATE)
    {
        s_expect_armed = false; /* consumed by this session, hit or miss */
        s_last_verdict = OTA_SIG_UNCHECKED; /* a new session: nothing judged yet */
        strlcpy(s_origin, (who != NULL) ? who : "", sizeof(s_origin));
    }

    xSemaphoreGive(s_lock);
    notify(before, after);
    return err;
}

esp_err_t ota_manager_begin(size_t total_size)
{
    return begin_with(total_size, false, NULL);
}

esp_err_t ota_manager_begin_from(size_t total_size, const char *who)
{
    return begin_with(total_size, false, who);
}

esp_err_t ota_manager_begin_strict(size_t total_size)
{
    return begin_with(total_size, true, NULL);
}

esp_err_t ota_manager_write(const uint8_t *data, size_t len)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);

    ota_manager_state_t before = s_session.state;
    esp_err_t err = ota_session_write(&s_session, data, len);
    ota_manager_state_t after = s_session.state;

    xSemaphoreGive(s_lock);
    notify(before, after);
    return err;
}

esp_err_t ota_manager_end(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);

    ota_manager_state_t before = s_session.state;
    esp_err_t err = ota_session_end(&s_session);
    ota_manager_state_t after = s_session.state;

    if (before == OTA_MANAGER_RECEIVING)
    {
        log_signature(err);

        /* kept for the status: a transport that answers a refusal aborts
           the session right after (the upload route), which resets it */
        if (s_session.policy != OTA_SIG_POLICY_OFF)
        {
            s_last_verdict = s_session.verdict;
        }
    }

    xSemaphoreGive(s_lock);
    notify(before, after);
    return err;
}

esp_err_t ota_manager_abort(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);

    ota_manager_state_t before = s_session.state;
    esp_err_t err = ota_session_abort(&s_session);
    ota_manager_state_t after = s_session.state;

    xSemaphoreGive(s_lock);
    notify(before, after);
    return err;
}

esp_err_t ota_manager_set_event_cb(ota_manager_event_cb_t cb)
{
    s_event_cb = cb; /* pre-start composition glue; one consumer */
    return ESP_OK;
}

esp_err_t ota_manager_status(ota_manager_status_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->state = s_session.state;
    out->received = s_session.received;
    out->total = s_session.total;
    strlcpy(out->error, s_session.error, sizeof(out->error));
    strlcpy(out->target, (s_target != NULL) ? s_target->label : "",
            sizeof(out->target));
    strlcpy(out->project_name, s_session.project_name,
            sizeof(out->project_name));
    strlcpy(out->version, s_session.version, sizeof(out->version));
    out->piped = ota_pipe_active();
    out->signing = s_signing.trusted_count > 0;
    out->unsigned_ok = ota_manager_unsigned_ok();
    /* a firmware that checks says what the last session that reached its
       end found, "unchecked" before one has (also right after the start,
       and after the abort that follows a refused upload: the bench's first
       run of 2026-12-04 read "" in both places, against the API note) */
    strlcpy(out->signature,
            out->signing ? ota_sig_verdict_name(s_last_verdict) : "",
            sizeof(out->signature));
    strlcpy(out->origin, s_origin, sizeof(out->origin));
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

bool ota_manager_busy(void)
{
    ota_manager_state_t st = s_session.state; /* one word, no lock */

    return st == OTA_MANAGER_RECEIVING || st == OTA_MANAGER_READY;
}

const char *ota_manager_img_state_str(int esp_ota_img_state)
{
    switch (esp_ota_img_state)
    {
        case ESP_OTA_IMG_NEW:            return "new";
        case ESP_OTA_IMG_PENDING_VERIFY: return "pending_verify";
        case ESP_OTA_IMG_VALID:          return "valid";
        case ESP_OTA_IMG_INVALID:        return "invalid";
        case ESP_OTA_IMG_ABORTED:        return "aborted";
        case ESP_OTA_IMG_UNDEFINED:      return "undefined";
        default:                         return "?";
    }
}

/* ---- the pipe: the public face of ota_pipe.c ---------------------------------- */

esp_err_t ota_manager_pipe_begin(size_t total_size,
                                 const uint8_t *expected_sha256)
{
    return s_inited ? ota_pipe_begin(total_size, expected_sha256)
                    : ESP_ERR_INVALID_STATE;
}

esp_err_t ota_manager_pipe_write(const uint8_t *data, size_t len,
                                 uint32_t wait_ms)
{
    return ota_pipe_write(data, len, wait_ms);
}

esp_err_t ota_manager_pipe_end(uint32_t wait_ms)
{
    return ota_pipe_end(wait_ms);
}

esp_err_t ota_manager_pipe_abort(void)
{
    return ota_pipe_abort();
}
