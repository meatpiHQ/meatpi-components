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
 * @file ota_sig_psa.c
 * @brief The two primitives of the image signature check through the PSA
 *        API (mbedtls 4.1 has no other public one): SHA-256, and RSA-PSS
 *        with a public key that arrives as a block holds it (little-endian
 *        modulus and exponent). No ESP-IDF call: the same file is the host
 *        test's crypto. Also the stream judge for a caller without a
 *        session (safe mode).
 */
#include "ota_sig.h"

#include <stdlib.h>
#include <string.h>

#include "psa/crypto.h"

static bool sha256(const uint8_t *data, size_t len,
                   uint8_t out[OTA_SIG_DIGEST_LEN])
{
    size_t n = 0;

    return psa_hash_compute(PSA_ALG_SHA_256, data, len, out,
                            OTA_SIG_DIGEST_LEN, &n) == PSA_SUCCESS &&
           n == OTA_SIG_DIGEST_LEN;
}

/* RSAPublicKey ::= SEQUENCE { modulus INTEGER, publicExponent INTEGER }
 * in DER, which is what psa_import_key() takes for an RSA public key. The
 * modulus of a 3072-bit key has its top bit set, so its INTEGER carries a
 * leading zero: 385 content bytes. */
#define DER_N_LEN   (OTA_SIG_RSA_LEN + 1U)
#define DER_MAX     (4U + 4U + DER_N_LEN + 2U + 5U)

static bool rsa_pss_verify(const uint8_t *n_le, uint32_t e,
                           const uint8_t digest[OTA_SIG_DIGEST_LEN],
                           const uint8_t *sig_le)
{
    uint8_t e_be[5];
    size_t e_len = 0;
    size_t at = 0;

    /* a 3072-bit modulus and an odd exponent above 1, or it is no key the
       tool made */
    if ((n_le[OTA_SIG_RSA_LEN - 1U] & 0x80U) == 0U || (n_le[0] & 1U) == 0U ||
        e < 3U || (e & 1U) == 0U)
    {
        return false;
    }

    /* the key in DER and the signature turned round: about 800 bytes, from
       the heap for the moment of the check (the caller may be a small
       task: the pipe's writer has 5 KB of stack) */
    uint8_t *der = malloc(DER_MAX + OTA_SIG_RSA_LEN);

    if (der == NULL)
    {
        return false;
    }

    uint8_t *sig = der + DER_MAX;

    /* the exponent, big-endian, no leading zero byte but the one DER asks
       for when the top bit is set */
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        uint8_t byte = (uint8_t)(e >> shift);

        if (e_len == 0 && byte == 0U)
        {
            continue;
        }

        if (e_len == 0 && (byte & 0x80U) != 0U)
        {
            e_be[e_len++] = 0U;
        }

        e_be[e_len++] = byte;
    }

    size_t body = 4U + DER_N_LEN + 2U + e_len;

    der[at++] = 0x30U; /* SEQUENCE */
    der[at++] = 0x82U;
    der[at++] = (uint8_t)(body >> 8);
    der[at++] = (uint8_t)body;
    der[at++] = 0x02U; /* INTEGER: the modulus */
    der[at++] = 0x82U;
    der[at++] = (uint8_t)(DER_N_LEN >> 8);
    der[at++] = (uint8_t)DER_N_LEN;
    der[at++] = 0U;

    for (size_t i = 0; i < OTA_SIG_RSA_LEN; i++)
    {
        der[at++] = n_le[OTA_SIG_RSA_LEN - 1U - i];
        sig[i] = sig_le[OTA_SIG_RSA_LEN - 1U - i];
    }

    der[at++] = 0x02U; /* INTEGER: the exponent */
    der[at++] = (uint8_t)e_len;
    memcpy(der + at, e_be, e_len);
    at += e_len;

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key = 0;

    psa_set_key_type(&attr, PSA_KEY_TYPE_RSA_PUBLIC_KEY);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attr, PSA_ALG_RSA_PSS(PSA_ALG_SHA_256));

    if (psa_import_key(&attr, der, at, &key) != PSA_SUCCESS)
    {
        free(der);
        return false;
    }

    /* PSA_ALG_RSA_PSS verifies with a salt as long as the hash: the 32
       bytes the tool signs with */
    psa_status_t st = psa_verify_hash(key, PSA_ALG_RSA_PSS(PSA_ALG_SHA_256),
                                      digest, OTA_SIG_DIGEST_LEN, sig,
                                      OTA_SIG_RSA_LEN);

    (void)psa_destroy_key(key);
    free(der);
    return st == PSA_SUCCESS;
}

const ota_sig_crypto_t *ota_sig_crypto_psa(void)
{
    static const ota_sig_crypto_t CRYPTO =
    {
        .sha256 = sha256,
        .rsa_pss_verify = rsa_pss_verify,
    };

    return &CRYPTO;
}

/* ---- a whole stream, for a caller without a session --------------------------- */

struct ota_sig_stream
{
    psa_hash_operation_t hash;
    bool           hash_ok;
    size_t         received;
    ota_sig_tail_t tail;
    uint8_t        buf[OTA_SIG_SECTOR_LEN];
};

static void stream_hash(void *ctx, const void *data, size_t len)
{
    ota_sig_stream_t *st = ctx;

    if (st->hash_ok && psa_hash_update(&st->hash, data, len) != PSA_SUCCESS)
    {
        (void)psa_hash_abort(&st->hash);
        st->hash_ok = false;
    }
}

ota_sig_stream_t *ota_sig_stream_begin(void)
{
    ota_sig_stream_t *st = calloc(1, sizeof(*st));

    if (st == NULL)
    {
        return NULL;
    }

    st->hash = psa_hash_operation_init();

    /* such a caller (safe mode) started nothing of this component: PSA is
       brought up here, which costs nothing when it already is */
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_setup(&st->hash, PSA_ALG_SHA_256) != PSA_SUCCESS)
    {
        free(st);
        return NULL;
    }

    st->hash_ok = true;
    ota_sig_tail_reset(&st->tail, st->buf);
    return st;
}

void ota_sig_stream_feed(ota_sig_stream_t *stream, const void *data, size_t len)
{
    if (stream == NULL || data == NULL || len == 0)
    {
        return;
    }

    stream->received += len;
    ota_sig_tail_feed(&stream->tail, data, len, stream_hash, stream);
}

ota_sig_verdict_t ota_sig_stream_end(ota_sig_stream_t *stream,
                                     const uint8_t (*trusted)[OTA_SIG_DIGEST_LEN],
                                     size_t trusted_count,
                                     ota_sig_result_t *out)
{
    ota_sig_verdict_t verdict = OTA_SIG_NONE;
    uint8_t digest[OTA_SIG_DIGEST_LEN];
    size_t n = 0;

    if (out != NULL)
    {
        memset(out, 0, sizeof(*out));
        out->block = -1;
        out->key = -1;
    }

    if (stream == NULL)
    {
        return OTA_SIG_UNCHECKED;
    }

    /* a digest that could not be computed is all zero: no block carries it */
    memset(digest, 0, sizeof(digest));

    if (stream->hash_ok &&
        (psa_hash_finish(&stream->hash, digest, sizeof(digest), &n) != PSA_SUCCESS ||
         n != sizeof(digest)))
    {
        (void)psa_hash_abort(&stream->hash);
        memset(digest, 0, sizeof(digest));
    }

    if (stream->tail.len == OTA_SIG_SECTOR_LEN &&
        stream->received >= 2U * OTA_SIG_SECTOR_LEN &&
        (stream->received % OTA_SIG_SECTOR_LEN) == 0U)
    {
        verdict = ota_sig_check(stream->buf, digest, trusted, trusted_count,
                                ota_sig_crypto_psa(), out);
    }
    else if (out != NULL)
    {
        out->verdict = verdict;
    }

    free(stream);
    return verdict;
}
