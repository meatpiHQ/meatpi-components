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
 * @file ota_sig.h
 * @brief The signature of a firmware image (2026-12-04): who signed the
 *        file an update session received.
 *
 * The format is ESP-IDF's Secure Boot v2 signature sector, so the standard
 * tool signs (`espsecure sign_data --version 2`): the image is padded with
 * 0xFF to a 4 KB boundary and ONE sector of 4096 bytes follows it. The
 * sector holds up to three blocks of 1216 bytes, the rest is 0xFF. A block:
 *
 *   | Bytes | What |
 *   |---|---|
 *   | 0 | magic 0xE7 |
 *   | 1 | version 0x02 |
 *   | 2..3 | reserved |
 *   | 4..35 | SHA-256 of every byte before the sector |
 *   | 36..419 | the RSA-3072 modulus, little-endian |
 *   | 420..423 | the public exponent, little-endian |
 *   | 424..811 | two values the ROM's verifier wants (rinv, mdash) |
 *   | 812..1195 | the RSA-PSS signature of the digest, little-endian |
 *   | 1196..1199 | CRC-32 of bytes 0..1195 |
 *   | 1200..1215 | zero |
 *
 * The check is ours and not ESP-IDF's: ESP-IDF's is compiled in and cannot
 * be told "the owner allows an own build". A key is trusted by its digest,
 * the SHA-256 of a block's bytes 36..811, which is what
 * `espsecure digest_sbv2_public_key` prints and what hardware Secure Boot
 * would burn into the chip.
 *
 * Everything here is pure: the two crypto primitives are injected
 * (`ota_sig_crypto_psa()` is the real pair), so the rules are host tests on
 * files the tool signed.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTA_SIG_SECTOR_LEN 4096U
#define OTA_SIG_BLOCK_LEN  1216U
#define OTA_SIG_BLOCKS     3U
#define OTA_SIG_DIGEST_LEN 32U
#define OTA_SIG_RSA_LEN    384U /* RSA-3072 */

typedef enum
{
    OTA_SIG_UNCHECKED = 0, /* nobody looked (no session, or a build without a key) */
    OTA_SIG_TRUSTED,       /* a block is valid and its key is one of ours          */
    OTA_SIG_NONE,          /* the file ends in no signature sector                 */
    OTA_SIG_DAMAGED,       /* a sector, and no block in it holds                   */
    OTA_SIG_UNKNOWN_KEY,   /* signed, with a key this firmware does not know       */
} ota_sig_verdict_t;

typedef struct
{
    /** SHA-256 of @p len bytes into @p out. False: not available. */
    bool (*sha256)(const uint8_t *data, size_t len,
                   uint8_t out[OTA_SIG_DIGEST_LEN]);
    /** RSA-PSS (SHA-256, MGF1 with SHA-256, a salt of 32 bytes) of
     *  @p digest under the public key (@p n_le, @p e). The modulus and the
     *  signature are OTA_SIG_RSA_LEN bytes, little-endian, as a block
     *  holds them. True: the signature is this key's. */
    bool (*rsa_pss_verify)(const uint8_t *n_le, uint32_t e,
                           const uint8_t digest[OTA_SIG_DIGEST_LEN],
                           const uint8_t *sig_le);
} ota_sig_crypto_t;

typedef struct
{
    ota_sig_verdict_t verdict;
    int8_t  block; /* the block that decided, -1: none                    */
    int8_t  key;   /* its key's place in the trusted table, -1: not there */
    /** The digest of the deciding block's key (a trusted or an unknown
     *  one), all zero otherwise. Public, fit for a log. */
    uint8_t key_digest[OTA_SIG_DIGEST_LEN];
} ota_sig_result_t;

/**
 * Judge the signature sector of an image.
 *
 * @param sector        the file's last OTA_SIG_SECTOR_LEN bytes.
 * @param image_digest  the SHA-256 of every byte before them.
 * @param trusted       the digests of the keys this firmware trusts.
 * @param trusted_count their number; 0 makes every signed image an
 *                      OTA_SIG_UNKNOWN_KEY.
 * @param crypto        the two primitives; NULL or an incomplete pair makes
 *                      every block fail (the check never passes for want of
 *                      a primitive).
 * @param out           nullable: which block, which key.
 *
 * A block counts when its magic and version are right. It holds when its
 * CRC is right, its digest is @p image_digest, its key is in @p trusted
 * and the signature verifies under that key. The first block that holds
 * decides: OTA_SIG_TRUSTED. Otherwise the verdict is the most telling
 * thing seen: OTA_SIG_UNKNOWN_KEY (a block with a right CRC and the right
 * digest whose key is not in the table; its signature is NOT computed, an
 * unknown key proves nothing either way), then OTA_SIG_DAMAGED, then
 * OTA_SIG_NONE (no block at all).
 */
ota_sig_verdict_t ota_sig_check(const uint8_t *sector,
                                const uint8_t image_digest[OTA_SIG_DIGEST_LEN],
                                const uint8_t (*trusted)[OTA_SIG_DIGEST_LEN],
                                size_t trusted_count,
                                const ota_sig_crypto_t *crypto,
                                ota_sig_result_t *out);

/** `trusted`, `none`, `damaged`, `unknown_key`, `unchecked`: for an API. */
const char *ota_sig_verdict_name(ota_sig_verdict_t verdict);

/** One sentence for the person who sent the image (under 64 characters). */
const char *ota_sig_verdict_text(ota_sig_verdict_t verdict);

/** The real primitives: PSA (mbedtls). `psa_crypto_init()` is the caller's. */
const ota_sig_crypto_t *ota_sig_crypto_psa(void);

/* ---- the last sector of a stream --------------------------------------------- */

/**
 * A stream's length is not always known ahead (a multipart upload), and the
 * signature covers every byte EXCEPT the last sector. So the digest runs
 * one sector behind the stream: the newest OTA_SIG_SECTOR_LEN bytes wait
 * here, and a byte is handed on (to the digest) only when that many newer
 * ones have arrived. When the stream ends, what waits is the candidate
 * sector and what was handed on is everything before it.
 */
typedef struct
{
    uint8_t *buf; /* OTA_SIG_SECTOR_LEN bytes, the caller's */
    size_t   len; /* how many of them wait                  */
} ota_sig_tail_t;

typedef void (*ota_sig_emit_fn)(void *ctx, const void *data, size_t len);

/** Start a stream: nothing waits. @p buf is the caller's sector buffer. */
void ota_sig_tail_reset(ota_sig_tail_t *tail, uint8_t *buf);

/** @p len more bytes of the stream. The bytes that are now more than one
 *  sector from its end go to @p emit, in the stream's order, in at most
 *  two calls. */
void ota_sig_tail_feed(ota_sig_tail_t *tail, const uint8_t *data, size_t len,
                       ota_sig_emit_fn emit, void *ctx);

/* ---- a whole stream, for a caller without a session --------------------------- */

/**
 * The same judgement for a caller that receives an image by itself (safe
 * mode writes the flash without ota_manager): feed every byte, then ask.
 * SHA-256 and the window are inside, from the heap (about 4.4 KB between
 * begin and end), through the PSA API: `psa_crypto_init()` first.
 */
typedef struct ota_sig_stream ota_sig_stream_t;

/** NULL: no memory, or no SHA-256. Nothing can be judged then: refuse. */
ota_sig_stream_t *ota_sig_stream_begin(void);

void ota_sig_stream_feed(ota_sig_stream_t *stream, const void *data,
                         size_t len);

/** Who signed what was fed (ota_sig_check() on its last sector; a stream
 *  that is not a whole number of sectors, or shorter than two, is
 *  OTA_SIG_NONE). Frees the stream, also when @p stream is all there is to
 *  free. NULL is OTA_SIG_UNCHECKED. */
ota_sig_verdict_t ota_sig_stream_end(ota_sig_stream_t *stream,
                                     const uint8_t (*trusted)[OTA_SIG_DIGEST_LEN],
                                     size_t trusted_count,
                                     ota_sig_result_t *out);

#ifdef __cplusplus
}
#endif
