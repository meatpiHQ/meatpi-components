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
 * @file ota_sig.c
 * @brief The PURE half of the image signature check: the sector's layout,
 *        which block decides, and the window that keeps a stream's last
 *        sector back. No crypto library, no ESP-IDF: SHA-256 and RSA-PSS
 *        are injected (ota_sig.h).
 */
#include "ota_sig.h"

#include <string.h>

#define BLOCK_MAGIC     0xE7U
#define BLOCK_VERSION   0x02U
#define OFF_DIGEST      4U
#define OFF_KEY         36U   /* the modulus: the key material starts here */
#define OFF_EXPONENT    420U
#define OFF_SIGNATURE   812U  /* the key material ends here                */
#define OFF_CRC         1196U

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/** CRC-32 as zlib computes it (the tool's `zlib.crc32`): reflected,
 *  polynomial 0xEDB88320, start and final XOR 0xFFFFFFFF. Bit by bit: three
 *  blocks of 1196 bytes at the end of an update are no load. */
static uint32_t crc32_of(const uint8_t *p, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= p[i];

        for (int bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }

    return crc ^ 0xFFFFFFFFU;
}

/** How much a verdict tells: the most telling one of the blocks is the
 *  answer when none holds. */
static int rank(ota_sig_verdict_t v)
{
    switch (v)
    {
        case OTA_SIG_UNKNOWN_KEY: return 2;
        case OTA_SIG_DAMAGED:     return 1;
        default:                  return 0;
    }
}

ota_sig_verdict_t ota_sig_check(const uint8_t *sector,
                                const uint8_t image_digest[OTA_SIG_DIGEST_LEN],
                                const uint8_t (*trusted)[OTA_SIG_DIGEST_LEN],
                                size_t trusted_count,
                                const ota_sig_crypto_t *crypto,
                                ota_sig_result_t *out)
{
    ota_sig_result_t res;
    bool can = crypto != NULL && crypto->sha256 != NULL &&
               crypto->rsa_pss_verify != NULL;

    memset(&res, 0, sizeof(res));
    res.verdict = OTA_SIG_NONE;
    res.block = -1;
    res.key = -1;

    if (sector == NULL || image_digest == NULL)
    {
        if (out != NULL)
        {
            *out = res;
        }

        return res.verdict;
    }

    for (size_t b = 0; b < OTA_SIG_BLOCKS; b++)
    {
        const uint8_t *blk = sector + b * OTA_SIG_BLOCK_LEN;
        ota_sig_verdict_t v = OTA_SIG_DAMAGED;
        uint8_t key_digest[OTA_SIG_DIGEST_LEN];
        int key = -1;

        if (blk[0] != BLOCK_MAGIC || blk[1] != BLOCK_VERSION)
        {
            continue; /* no block here (0xFF in a sector with fewer) */
        }

        memset(key_digest, 0, sizeof(key_digest));

        if (can && rd32(blk + OFF_CRC) == crc32_of(blk, OFF_CRC) &&
            memcmp(blk + OFF_DIGEST, image_digest, OTA_SIG_DIGEST_LEN) == 0 &&
            crypto->sha256(blk + OFF_KEY, OFF_SIGNATURE - OFF_KEY, key_digest))
        {
            for (size_t k = 0; k < trusted_count && key < 0; k++)
            {
                if (memcmp(trusted[k], key_digest, OTA_SIG_DIGEST_LEN) == 0)
                {
                    key = (int)k;
                }
            }

            if (key < 0)
            {
                v = OTA_SIG_UNKNOWN_KEY;
            }
            else if (crypto->rsa_pss_verify(blk + OFF_KEY,
                                            rd32(blk + OFF_EXPONENT),
                                            image_digest, blk + OFF_SIGNATURE))
            {
                v = OTA_SIG_TRUSTED;
            }
            else
            {
                memset(key_digest, 0, sizeof(key_digest));
            }
        }

        if (v == OTA_SIG_TRUSTED || rank(v) > rank(res.verdict))
        {
            res.verdict = v;
            res.block = (int8_t)b;
            res.key = (int8_t)key;
            memcpy(res.key_digest, key_digest, sizeof(res.key_digest));
        }

        if (v == OTA_SIG_TRUSTED)
        {
            break;
        }
    }

    if (out != NULL)
    {
        *out = res;
    }

    return res.verdict;
}

const char *ota_sig_verdict_name(ota_sig_verdict_t verdict)
{
    switch (verdict)
    {
        case OTA_SIG_TRUSTED:     return "trusted";
        case OTA_SIG_NONE:        return "none";
        case OTA_SIG_DAMAGED:     return "damaged";
        case OTA_SIG_UNKNOWN_KEY: return "unknown_key";
        default:                  return "unchecked";
    }
}

const char *ota_sig_verdict_text(ota_sig_verdict_t verdict)
{
    switch (verdict)
    {
        case OTA_SIG_TRUSTED:     return "signed by MeatPi";
        case OTA_SIG_NONE:        return "this firmware is not signed";
        case OTA_SIG_DAMAGED:     return "this firmware's signature is not valid";
        case OTA_SIG_UNKNOWN_KEY: return "this firmware is not signed by MeatPi";
        default:                  return "the signature was not checked";
    }
}

/* ---- the last sector of a stream --------------------------------------------- */

void ota_sig_tail_reset(ota_sig_tail_t *tail, uint8_t *buf)
{
    tail->buf = buf;
    tail->len = 0;
}

void ota_sig_tail_feed(ota_sig_tail_t *tail, const uint8_t *data, size_t len,
                       ota_sig_emit_fn emit, void *ctx)
{
    if (tail->buf == NULL || data == NULL || len == 0)
    {
        return;
    }

    /* how many bytes leave: everything beyond one sector */
    size_t have = tail->len + len;
    size_t out = (have > OTA_SIG_SECTOR_LEN) ? have - OTA_SIG_SECTOR_LEN : 0;
    size_t from_tail = (out < tail->len) ? out : tail->len;
    size_t from_data = out - from_tail;

    if (from_tail > 0)
    {
        if (emit != NULL)
        {
            emit(ctx, tail->buf, from_tail);
        }

        memmove(tail->buf, tail->buf + from_tail, tail->len - from_tail);
        tail->len -= from_tail;
    }

    if (from_data > 0 && emit != NULL)
    {
        emit(ctx, data, from_data);
    }

    memcpy(tail->buf + tail->len, data + from_data, len - from_data);
    tail->len += len - from_data;
}
