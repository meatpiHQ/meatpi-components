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
 * @file http_server_manager_crypto.c
 * @brief SHA-256 and PBKDF2-HMAC-SHA256 through the PSA interface of the
 *        build's crypto library (nothing of our own: the two calls an app
 *        token and the admin password's record need). No IDF call, so the
 *        host suite runs it against the published vectors.
 */
#include <string.h>

#include "psa/crypto.h"

#include "http_server_manager_private.h"

bool hsm_sha256(const void *data, size_t len, uint8_t out[HSM_SHA256_LEN])
{
    size_t n = 0;

    return psa_hash_compute(PSA_ALG_SHA_256, data, len, out, HSM_SHA256_LEN,
                            &n) == PSA_SUCCESS &&
           n == HSM_SHA256_LEN;
}

bool hsm_pbkdf2_sha256(const char *password, const uint8_t *salt,
                       size_t salt_len, uint32_t iterations,
                       uint8_t out[HSM_SHA256_LEN])
{
    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    psa_status_t st;

    if (password == NULL || salt == NULL || iterations == 0)
    {
        return false;
    }

    st = psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256));

    if (st == PSA_SUCCESS)
    {
        st = psa_key_derivation_input_integer(
            &op, PSA_KEY_DERIVATION_INPUT_COST, iterations);
    }

    if (st == PSA_SUCCESS)
    {
        st = psa_key_derivation_input_bytes(
            &op, PSA_KEY_DERIVATION_INPUT_SALT, salt, salt_len);
    }

    if (st == PSA_SUCCESS)
    {
        st = psa_key_derivation_input_bytes(
            &op, PSA_KEY_DERIVATION_INPUT_PASSWORD,
            (const uint8_t *)password, strlen(password));
    }

    if (st == PSA_SUCCESS)
    {
        st = psa_key_derivation_output_bytes(&op, out, HSM_SHA256_LEN);
    }

    (void)psa_key_derivation_abort(&op);
    return st == PSA_SUCCESS;
}
