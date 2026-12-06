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
 * @file http_server_manager_cert.c
 * @brief The unit's own certificate for HTTPS (2026-12-05, the EU
 *        cybersecurity list's item C2): an ECDSA P-256 key made on the unit
 *        and a certificate the unit signs itself, kept in one NVS record.
 *
 * Made once, at the first start of the HTTPS server, and again only when
 * the record is gone (a factory reset erases it) or cannot be read. No two
 * units share a key, and none leaves the factory with one.
 *
 * The record is ONE blob (the key and the certificate together), so a
 * power cut during the write leaves the old pair or the new one, never a
 * key with another key's certificate.
 *
 * The dates in the certificate are fixed (2025-01-01 to 2049-12-31): the
 * unit's clock is not known to be right at its first start, and a client
 * that refuses a certificate "not valid yet" would lock its owner out. They
 * say nothing about when the unit was made. Who trusts this certificate
 * does so by its fingerprint, which the page, the console and
 * GET /api/auth/state show.
 *
 * Random numbers: the key comes from the crypto library's generator, which
 * the chip's hardware source feeds. That source is fed by the radio while
 * WiFi or Bluetooth runs (the access point is on from the factory, and the
 * product starts WiFi before this server) and by the chip's second source,
 * an internal oscillator, otherwise.
 *
 * The work runs on a short-lived task of its own with a stack in external
 * RAM: the elliptic curve arithmetic needs several KB of stack, which the
 * caller (the product's start sequence) does not have to spare. The record
 * is read and written by the flash_jobs worker, like every other record of
 * this component.
 */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "mbedtls/oid.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include "flash_jobs.h"

#include "http_server_manager_private.h"
#include "http_server_manager_tls.h"

static const char *TAG = "http_server_manager";

#define TLS_NVS_NS  "hsm_tls"
#define TLS_NVS_KEY "identity"

#define TLS_RECORD_VERSION 1
#define TLS_KEY_MAX        256   /* a P-256 key in DER is 121 bytes        */
#define TLS_CERT_MAX       1024  /* the certificate in DER: about 500      */
#define TLS_WORK_BYTES     2048  /* the library writes at a buffer's END   */
#define TLS_TASK_STACK     12288 /* external RAM                           */

#define TLS_NOT_BEFORE "20250101000000"
#define TLS_NOT_AFTER  "20491231235959"

typedef struct
{
    uint16_t version;
    uint16_t key_len;
    uint16_t cert_len;
    uint16_t reserved;
    uint8_t  bytes[TLS_KEY_MAX + TLS_CERT_MAX]; /* the key, then the cert */
} tls_record_t;

#define TLS_RECORD_HEAD (sizeof(tls_record_t) - TLS_KEY_MAX - TLS_CERT_MAX)

static tls_record_t s_rec EXT_RAM_BSS_ATTR;
static uint8_t      s_sha[HSM_SHA256_LEN] EXT_RAM_BSS_ATTR;
static bool         s_have EXT_RAM_BSS_ATTR;
/* the certificate task of this start, for `http auth`: the bytes of its
   stack it never used, and whether it made a pair or read the stored one */
static uint32_t     s_task_left EXT_RAM_BSS_ATTR;
static bool         s_task_made EXT_RAM_BSS_ATTR;

/* the names the certificate holds, set by the product before the start */
static char s_cn[HSM_TLS_NAME_MAX + 1] EXT_RAM_BSS_ATTR;
static char s_alt[HSM_TLS_ALT_MAX][HSM_TLS_NAME_MAX + 1] EXT_RAM_BSS_ATTR;

esp_err_t http_server_manager_set_tls_names(const char *common_name,
                                            const char *const *alt_names,
                                            size_t count)
{
    if (!hsm_tls_name_ok(common_name) || count > HSM_TLS_ALT_MAX ||
        (count > 0 && alt_names == NULL))
    {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t i = 0; i < count; i++)
    {
        if (!hsm_tls_name_ok(alt_names[i]))
        {
            return ESP_ERR_INVALID_ARG;
        }
    }

    memset(s_alt, 0, sizeof(s_alt));
    strlcpy(s_cn, common_name, sizeof(s_cn));

    for (size_t i = 0; i < count; i++)
    {
        strlcpy(s_alt[i], alt_names[i], sizeof(s_alt[i]));
    }

    return ESP_OK;
}

/* ---- the record ------------------------------------------------------------- */

static size_t record_len(const tls_record_t *r)
{
    return TLS_RECORD_HEAD + r->key_len + r->cert_len;
}

static bool record_sane(const tls_record_t *r, size_t len)
{
    return len >= TLS_RECORD_HEAD && r->version == TLS_RECORD_VERSION &&
           r->key_len > 0 && r->key_len <= TLS_KEY_MAX &&
           r->cert_len > 0 && r->cert_len <= TLS_CERT_MAX &&
           record_len(r) == len;
}

static esp_err_t load_job(void *arg)
{
    size_t *len = arg;
    nvs_handle_t h;

    *len = 0;

    if (nvs_open(TLS_NVS_NS, NVS_READONLY, &h) != ESP_OK)
    {
        return ESP_ERR_NOT_FOUND;
    }

    size_t n = sizeof(s_rec);
    esp_err_t err = nvs_get_blob(h, TLS_NVS_KEY, &s_rec, &n);

    nvs_close(h);

    if (err == ESP_OK)
    {
        *len = n;
    }

    return err;
}

static esp_err_t save_job(void *arg)
{
    (void)arg;

    nvs_handle_t h;
    esp_err_t err = nvs_open(TLS_NVS_NS, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    err = nvs_set_blob(h, TLS_NVS_KEY, &s_rec, record_len(&s_rec));

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

/* ---- on the helper task ------------------------------------------------------- */

/** The stored pair is one the TLS library reads. */
static bool record_reads(void)
{
    mbedtls_x509_crt crt;
    mbedtls_pk_context pk;

    mbedtls_x509_crt_init(&crt);
    mbedtls_pk_init(&pk);

    bool ok = mbedtls_x509_crt_parse_der(&crt, s_rec.bytes + s_rec.key_len,
                                         s_rec.cert_len) == 0 &&
              mbedtls_pk_parse_key(&pk, s_rec.bytes, s_rec.key_len, NULL,
                                   0) == 0;

    mbedtls_pk_free(&pk);
    mbedtls_x509_crt_free(&crt);
    return ok;
}

static int add_names(mbedtls_x509write_cert *crt,
                     mbedtls_x509_san_list *nodes, uint8_t ip[][4])
{
    mbedtls_x509_san_list *first = NULL;
    mbedtls_x509_san_list *last = NULL;

    for (size_t i = 0; i < HSM_TLS_ALT_MAX; i++)
    {
        if (s_alt[i][0] == '\0')
        {
            continue;
        }

        mbedtls_x509_san_list *n = &nodes[i];

        memset(n, 0, sizeof(*n));

        if (hsm_tls_ip4(s_alt[i], ip[i]))
        {
            n->node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
            n->node.san.unstructured_name.p = ip[i];
            n->node.san.unstructured_name.len = 4;
        }
        else
        {
            n->node.type = MBEDTLS_X509_SAN_DNS_NAME;
            n->node.san.unstructured_name.p = (unsigned char *)s_alt[i];
            n->node.san.unstructured_name.len = strlen(s_alt[i]);
        }

        if (last != NULL)
        {
            last->next = n;
        }
        else
        {
            first = n;
        }

        last = n;
    }

    return (first != NULL)
               ? mbedtls_x509write_crt_set_subject_alternative_name(crt, first)
               : 0;
}

/** A new key and its certificate into s_rec. 0, or the library's error. */
static int make_pair(uint8_t *work)
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t id = 0;
    mbedtls_pk_context pk;
    mbedtls_x509write_cert crt;
    mbedtls_x509_san_list nodes[HSM_TLS_ALT_MAX];
    uint8_t ip[HSM_TLS_ALT_MAX][4];
    uint8_t serial[16];
    char subject[HSM_TLS_NAME_MAX + 32];
    /* what the certificate is for: a TLS server, nothing else */
    mbedtls_asn1_sequence usage =
    {
        .buf =
        {
            .tag = MBEDTLS_ASN1_OID,
            .len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH),
            .p = (unsigned char *)MBEDTLS_OID_SERVER_AUTH,
        },
        .next = NULL,
    };

    mbedtls_pk_init(&pk);
    mbedtls_x509write_crt_init(&crt);

    int ret = (int)psa_crypto_init();

    if (ret == 0)
    {
        psa_set_key_type(&attr,
                         PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
        psa_set_key_bits(&attr, 256);
        psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_HASH |
                                           PSA_KEY_USAGE_VERIFY_HASH |
                                           PSA_KEY_USAGE_EXPORT);
        psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
        ret = (int)psa_generate_key(&attr, &id);
    }

    if (ret == 0)
    {
        /* a key object of the library's own, independent of the generator's
           copy, which goes right away */
        ret = mbedtls_pk_copy_from_psa(id, &pk);
        (void)psa_destroy_key(id);
    }

    if (ret == 0)
    {
        ret = mbedtls_pk_write_key_der(&pk, work, TLS_WORK_BYTES);

        if (ret > 0 && ret <= TLS_KEY_MAX)
        {
            s_rec.key_len = (uint16_t)ret;
            memcpy(s_rec.bytes, work + TLS_WORK_BYTES - ret, (size_t)ret);
            ret = 0;
        }
        else if (ret > 0)
        {
            ret = -1;
        }
    }

    /* the copy of the key in the work buffer does not stay there */
    memset(work, 0, TLS_WORK_BYTES);

    if (ret == 0)
    {
        esp_fill_random(serial, sizeof(serial));
        serial[0] = (uint8_t)((serial[0] & 0x7F) | 0x01); /* positive, not 0 */
        snprintf(subject, sizeof(subject), "CN=%s,O=MeatPi Electronics",
                 s_cn[0] != '\0' ? s_cn : "device");

        mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&crt, &pk);
        mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
        ret = mbedtls_x509write_crt_set_serial_raw(&crt, serial,
                                                   sizeof(serial));
    }

    if (ret == 0)
    {
        ret = mbedtls_x509write_crt_set_subject_name(&crt, subject);
    }

    if (ret == 0)
    {
        ret = mbedtls_x509write_crt_set_issuer_name(&crt, subject);
    }

    if (ret == 0)
    {
        ret = mbedtls_x509write_crt_set_validity(&crt, TLS_NOT_BEFORE,
                                                 TLS_NOT_AFTER);
    }

    if (ret == 0)
    {
        ret = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
    }

    if (ret == 0)
    {
        ret = mbedtls_x509write_crt_set_key_usage(
            &crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
    }

    if (ret == 0)
    {
        ret = mbedtls_x509write_crt_set_ext_key_usage(&crt, &usage);
    }

    if (ret == 0)
    {
        ret = add_names(&crt, nodes, ip);
    }

    if (ret == 0)
    {
        ret = mbedtls_x509write_crt_der(&crt, work, TLS_WORK_BYTES);

        if (ret > 0 && ret <= TLS_CERT_MAX)
        {
            s_rec.cert_len = (uint16_t)ret;
            memcpy(s_rec.bytes + s_rec.key_len, work + TLS_WORK_BYTES - ret,
                   (size_t)ret);
            ret = 0;
        }
        else if (ret > 0)
        {
            ret = -1;
        }
    }

    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    return ret;
}

typedef struct
{
    size_t            loaded;  /* the stored record's length, 0 = none */
    bool              made;
    int               err;     /* the library's, 0 = fine               */
    uint32_t          stack_left; /* of the task's stack, never used    */
    SemaphoreHandle_t done;
} identity_job_t;

static void identity_task(void *arg)
{
    identity_job_t *job = arg;

    if (!record_sane(&s_rec, job->loaded) || !record_reads())
    {
        uint8_t *work = heap_caps_malloc(TLS_WORK_BYTES,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

        memset(&s_rec, 0, sizeof(s_rec));
        s_rec.version = TLS_RECORD_VERSION;
        job->err = (work != NULL) ? make_pair(work) : -1;
        job->made = (job->err == 0);
        heap_caps_free(work);
    }

    job->stack_left = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    xSemaphoreGive(job->done);
    vTaskSuspend(NULL); /* the starter deletes this task: its stack is not
                           the task's own to free */
}

esp_err_t hsm_cert_boot(void)
{
    static StaticSemaphore_t s_done_buf; /* internal: FreeRTOS object */
    identity_job_t job = { 0 };
    TaskHandle_t task = NULL;

    s_have = false;
    (void)flash_jobs_run(load_job, &job.loaded);
    job.done = xSemaphoreCreateBinaryStatic(&s_done_buf);

    if (xTaskCreateWithCaps(identity_task, "hsm_cert", TLS_TASK_STACK, &job,
                            tskIDLE_PRIORITY + 2, &task,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
    {
        ESP_LOGW(TAG, "https: no task for the certificate");
        return ESP_ERR_NO_MEM;
    }

    (void)xSemaphoreTake(job.done, portMAX_DELAY);
    vTaskDeleteWithCaps(task);
    s_task_left = job.stack_left;
    s_task_made = job.made;

    if (job.err != 0)
    {
        ESP_LOGW(TAG, "https: the certificate could not be made (-0x%04x)",
                 (unsigned)(-job.err));
        memset(&s_rec, 0, sizeof(s_rec));
        return ESP_FAIL;
    }

    if (!hsm_sha256(s_rec.bytes + s_rec.key_len, s_rec.cert_len, s_sha))
    {
        return ESP_FAIL;
    }

    if (job.made)
    {
        char text[HSM_TLS_FP_TEXT];
        esp_err_t err = flash_jobs_run(save_job, NULL);

        hsm_tls_fingerprint_text(s_sha, text);

        if (err != ESP_OK)
        {
            /* served all the same: the next start makes another, and who
               pinned this one is told by the mismatch */
            ESP_LOGW(TAG, "https: the new certificate could not be stored "
                     "(%s): it lasts until the next restart",
                     esp_err_to_name(err));
        }

        ESP_LOGW(TAG, "https: a new certificate was made for this unit "
                 "(%s), SHA-256 fingerprint %s",
                 job.loaded > 0 ? "the stored one could not be read"
                                : "none was stored",
                 text);
    }

    s_have = true;
    return ESP_OK;
}

bool hsm_cert_get(const uint8_t **cert, size_t *cert_len,
                  const uint8_t **key, size_t *key_len)
{
    if (!s_have)
    {
        return false;
    }

    *key = s_rec.bytes;
    *key_len = s_rec.key_len;
    *cert = s_rec.bytes + s_rec.key_len;
    *cert_len = s_rec.cert_len;
    return true;
}

bool hsm_cert_fingerprint(uint8_t out[HSM_SHA256_LEN])
{
    if (!s_have)
    {
        return false;
    }

    memcpy(out, s_sha, HSM_SHA256_LEN);
    return true;
}

const char *hsm_cert_not_after(void)
{
    return "2049-12-31";
}

uint32_t hsm_cert_task_stack_left(uint32_t *size, bool *made)
{
    *size = TLS_TASK_STACK;
    *made = s_task_made;
    return s_task_left;
}
