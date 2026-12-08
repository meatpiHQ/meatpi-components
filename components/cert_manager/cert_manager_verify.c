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
 * @file cert_manager_verify.c
 * @brief The certificate check of this firmware's TLS clients (2026-12-08,
 *        the EU cybersecurity list's C6): one callback behind esp-tls's
 *        `crt_bundle_attach` hook, for the built-in bundle and for a CA of
 *        the caller's own.
 *
 * It does three things the library alone does not:
 *
 * - **The dates on a unit without a clock.** The library compares every
 *   certificate with the system clock (CONFIG_MBEDTLS_HAVE_TIME_DATE). A
 *   unit whose clock is not set would refuse every server as "not valid
 *   yet"; the rule for it is in cert_manager_dates.c. The callback judges
 *   the dates itself in both cases, from one reading of the clock: the
 *   library's reading is older, and a boot's first time sync may fall
 *   between the two.
 * - **A CA that is there and cannot be read refuses every server.** The
 *   owner named a CA so that nothing else is trusted: the built-in
 *   bundle never takes its place (cm_no_trust).
 * - **Why the check said no.** esp-tls of IDF 6.1 does not hand the check's
 *   flags over for a handshake that failed (it asks for the peer
 *   certificate first, and there is none before the handshake is done).
 *   The callback sees them and keeps them for the task that connects.
 *
 * Both the trust named for a connection and the flags are per TASK
 * (`__thread`): a TLS connection is set up and checked on the task that
 * opens it, so two tasks never see each other's.
 */
#include "cert_manager.h"

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include "rtc_manager.h"

#include "cert_manager_private.h"

static const char *TAG = "cert_manager";

_Static_assert(CM_FLAG_EXPIRED == MBEDTLS_X509_BADCERT_EXPIRED, "TLS flag");
_Static_assert(CM_FLAG_FUTURE == MBEDTLS_X509_BADCERT_FUTURE, "TLS flag");

/* a parsed CA is shared by every connection that uses it and is never
   freed; this option of the TLS library frees a configuration's CA after
   its first handshake */
#ifdef CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT
#error "cert_manager shares parsed CAs: CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT off"
#endif

typedef int (*cm_vrfy_t)(void *, mbedtls_x509_crt *, int, uint32_t *);

/* what esp_crt_bundle_attach() installs on a configuration: the same two
   values for every connection, read back once */
static cm_vrfy_t s_bundle_vrfy;
static void *s_bundle_ctx;

/* the trust of a CA that cannot be read: an empty certificate, so that
   the library has a CA to look through and finds no issuer in it */
static mbedtls_x509_crt s_no_trust EXT_RAM_BSS_ATTR;

static int32_t s_floor_day;   /* the firmware's build day; 0 = none      */
static bool s_floor_known;
static bool s_no_clock_said;  /* the W line of a boot without a clock     */

static __thread const void *t_trust; /* the CA this task connects with    */
static __thread uint32_t t_flags;    /* what its last check found         */

/* ---- the clock ----------------------------------------------------------------- */

static int32_t floor_day(void)
{
    if (!s_floor_known)
    {
        s_floor_day = cm_build_day(esp_app_get_description()->date);
        s_floor_known = true;
    }

    return s_floor_day;
}

/** Whether the clock can judge a date, and the reading that says so
 *  (@p now_out may be NULL). The "set" is read first: a clock that was
 *  set by then reads right a moment later. */
static bool clock_usable(int64_t *now_out)
{
    bool set = rtc_manager_time_valid();
    int64_t now = (int64_t)time(NULL);

    if (now_out != NULL)
    {
        *now_out = now;
    }

    return cm_clock_usable(set, (int32_t)(now / 86400), floor_day());
}

static int64_t x509_seconds(const mbedtls_x509_time *t)
{
    return cm_time_seconds(t->year, t->mon, t->day, t->hour, t->min, t->sec);
}

/* ---- the callback ---------------------------------------------------------------- */

/** One certificate of the chain, before the bundle's own callback sees it. */
static void dates_rule(const mbedtls_x509_crt *crt, uint32_t *flags)
{
    int64_t now = 0;

    /* a certificate that was not parsed from a server's chain has no
       dates: the root the bundle makes up from a name and a key. The
       bundle's callback deals with what the library said about it. */
    if (crt->raw.p == NULL)
    {
        return;
    }

    /* ONE reading of the clock judges this certificate. The library took
       its own before it checked the signatures: when the first time
       sync of a boot falls in between, its "not valid yet" (measured
       against 1970) would stand beside a clock that is right by now. */
    if (clock_usable(&now))
    {
        *flags = cm_dates_with_clock(*flags, now,
                                     x509_seconds(&crt->valid_from),
                                     x509_seconds(&crt->valid_to));
        return;
    }

    *flags = cm_dates_without_clock(
        *flags,
        cm_day_number(crt->valid_to.year, crt->valid_to.mon,
                      crt->valid_to.day),
        floor_day());

    if (!s_no_clock_said)
    {
        char day[12] = "";

        s_no_clock_said = true;
        cm_day_text(floor_day(), day, sizeof(day));
        ESP_LOGW(TAG, "the clock is not set: a certificate's dates are not "
                      "judged until it is (one that ran out before %s is "
                      "still refused)", day);
    }
}

static int verify_bundle_cb(void *ctx, mbedtls_x509_crt *crt, int depth,
                            uint32_t *flags)
{
    (void)ctx;
    dates_rule(crt, flags);

    /* the bundle's callback is the one that finds the root: without it
       nothing may pass */
    int ret = (s_bundle_vrfy != NULL)
                  ? s_bundle_vrfy(s_bundle_ctx, crt, depth, flags)
                  : MBEDTLS_ERR_X509_FATAL_ERROR;

    t_flags |= *flags;
    return ret;
}

static int verify_chain_cb(void *ctx, mbedtls_x509_crt *crt, int depth,
                           uint32_t *flags)
{
    (void)ctx;
    (void)depth;
    dates_rule(crt, flags);
    t_flags |= *flags;
    return 0;
}

/** The check of a connection whose CA cannot be read: every certificate
 *  of every chain is "not trusted", whatever the library found. */
static int verify_refuse_cb(void *ctx, mbedtls_x509_crt *crt, int depth,
                            uint32_t *flags)
{
    (void)ctx;
    (void)depth;
    dates_rule(crt, flags); /* the flags it keeps read as any check's */
    *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    t_flags |= *flags;
    return 0;
}

/* ---- the chains ------------------------------------------------------------------ */

const void *cm_no_trust(void)
{
    return &s_no_trust;
}

void *cm_chain_parse(const char *pem, size_t len, int *why)
{
    *why = 0;

    if (pem == NULL || len == 0)
    {
        return NULL;
    }

    mbedtls_x509_crt *chain = heap_caps_calloc(1, sizeof(*chain),
                                               MALLOC_CAP_SPIRAM |
                                                   MALLOC_CAP_8BIT);

    if (chain == NULL)
    {
        return NULL;
    }

    mbedtls_x509_crt_init(chain);
    psa_crypto_init(); /* the parser imports the key; a second call is free */

    int ret = mbedtls_x509_crt_parse(chain, (const unsigned char *)pem, len);

    if (ret < 0 || chain->raw.p == NULL)
    {
        *why = (ret < 0) ? ret : MBEDTLS_ERR_X509_INVALID_FORMAT;
        mbedtls_x509_crt_free(chain);
        heap_caps_free(chain);
        return NULL;
    }

    if (ret > 0)
    {
        /* as esp-tls does: the certificates that did parse may be enough */
        ESP_LOGW(TAG, "%d certificate(s) of a CA file do not parse; the "
                      "others are used", ret);
    }

    return chain;
}

const void *cert_manager_parse_ca(const char *pem, size_t len)
{
    int why = 0;
    const void *chain = cm_chain_parse(pem, len, &why);

    if (chain == NULL)
    {
        ESP_LOGW(TAG, "a CA file %s (-0x%04X): the server it is for is "
                      "refused until the file can be read",
                 (why != 0) ? "does not parse as a certificate"
                            : "cannot be loaded", (unsigned)-why);
        return cm_no_trust();
    }

    return chain;
}

/* ---- public API ------------------------------------------------------------------ */

void cert_manager_trust(const void *chain)
{
    t_trust = chain;
    t_flags = 0;
}

esp_err_t cert_manager_attach_chain(void *conf, const void *chain)
{
    mbedtls_ssl_config *ssl_conf = conf;

    if (ssl_conf == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    mbedtls_ssl_conf_authmode(ssl_conf, MBEDTLS_SSL_VERIFY_REQUIRED);

    if (chain == &s_no_trust)
    {
        mbedtls_ssl_conf_ca_chain(ssl_conf, &s_no_trust, NULL);
        mbedtls_ssl_conf_verify(ssl_conf, verify_refuse_cb, NULL);
        return ESP_OK;
    }

    if (chain != NULL)
    {
        /* the library reads the chain and never writes to it; its type
           is not const */
        mbedtls_ssl_conf_ca_chain(ssl_conf, (mbedtls_x509_crt *)chain, NULL);
        mbedtls_ssl_conf_verify(ssl_conf, verify_chain_cb, NULL);
        return ESP_OK;
    }

    esp_err_t err = esp_crt_bundle_attach(ssl_conf);

    if (err != ESP_OK)
    {
        return err; /* no trust on the configuration: the handshake fails */
    }

    /* the bundle put its callback on the configuration; ours goes in
       front of it and calls it */
    s_bundle_ctx = ssl_conf->MBEDTLS_PRIVATE(p_vrfy);
    s_bundle_vrfy = ssl_conf->MBEDTLS_PRIVATE(f_vrfy);
    mbedtls_ssl_conf_verify(ssl_conf, verify_bundle_cb, NULL);
    return ESP_OK;
}

esp_err_t cert_manager_attach(void *conf)
{
    return cert_manager_attach_chain(conf, t_trust);
}

uint32_t cert_manager_check_flags(void)
{
    return t_flags;
}

void cert_manager_dates(cert_manager_dates_t *out)
{
    if (out == NULL)
    {
        return;
    }

    out->judged = clock_usable(NULL);
    out->floor[0] = '\0';

    if (floor_day() > 0)
    {
        cm_day_text(floor_day(), out->floor, sizeof(out->floor));
    }
}
