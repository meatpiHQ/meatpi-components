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
 * @file cert_manager.h
 * @brief WiCAN TLS certificate-set owner (service component).
 *
 * Owns named certificate SETS (rewrite of the legacy cert_manager) on
 * the filesystem: `/data/certs/<set>/` holding up to three PEM parts,
 * `ca.pem` (broker/server verification), `client.crt` + `client.key`
 * (mutual TLS). Consumers (mqtt_manager's `cert_set` setting today; VPN
 * or HTTPS clients later) borrow NUL-terminated, PSRAM-cached contents
 * by set name; they never touch the files.
 *
 * Upload/list/delete via `/api/certs` (own routes, HTTP_API.md §6g).
 * Parts are validated as PEM at upload. **There is deliberately no HTTP
 * read-back: key material never leaves the device.** (v1 trust note:
 * the generic `/api/fs` browser can still reach `/data/certs`, same
 * AP-trust model as the rest of the API until the auth story; revisit
 * together.)
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CERT_MANAGER_MAX_SETS     10
#define CERT_MANAGER_NAME_MAX     24   /* set name chars (a-z0-9_-)      */
#define CERT_MANAGER_PEM_MAX      8192 /* per part                       */

typedef enum
{
    CERT_MANAGER_CA = 0,     /* ca.pem                                   */
    CERT_MANAGER_CLIENT_CERT,/* client.crt                               */
    CERT_MANAGER_CLIENT_KEY, /* client.key                               */
} cert_manager_part_t;

typedef struct
{
    char name[CERT_MANAGER_NAME_MAX + 1];
    bool has_ca;
    bool has_client_cert;
    bool has_client_key;
} cert_manager_set_info_t;

/** Register the log descriptor. No filesystem access. */
esp_err_t cert_manager_init(void);

/** Ensure the certs directory exists and scan the sets. */
esp_err_t cert_manager_start(void);
esp_err_t cert_manager_stop(void);

/**
 * Borrow a part's content: NUL-terminated PEM in PSRAM, loaded on first
 * use and cached until the set changes. @p len_out (nullable) receives
 * strlen+1: the length TLS configs want for PEM. The pointer stays
 * valid until the set is deleted/re-uploaded; consumers that connect at
 * start() and never re-read (mqtt) are safe by construction.
 * ESP_ERR_NOT_FOUND when the set or part doesn't exist.
 */
esp_err_t cert_manager_get(const char *set, cert_manager_part_t part,
                           const char **out, size_t *len_out);

/** Fill @p out (capacity CERT_MANAGER_MAX_SETS); count via @p n_out. */
esp_err_t cert_manager_list(cert_manager_set_info_t *out, size_t *n_out);

/** True when @p set exists with at least a CA part. */
bool cert_manager_set_usable(const char *set);

/** Register the /api/certs routes (composition root, HTTP builds). */
esp_err_t cert_manager_register_http(void);

/* ---- the certificate check (2026-12-08, cert_manager_verify.c) ---------------
 *
 * Every TLS client of the firmware that verifies a server goes through one
 * check: esp-tls's `crt_bundle_attach` hook set to cert_manager_attach()
 * (or a hook of the client's own that calls cert_manager_attach_chain()).
 * The check applies the date rule of a unit whose clock is not set and keeps
 * what it found for the task that connects. A client that hands esp-tls a
 * CA in PEM directly gets neither.
 */

/**
 * The parsed CA of @p set, for cert_manager_trust() or
 * cert_manager_attach_chain(): parsed at the first call, on the caller's
 * stack, and kept until the set changes. Like a borrowed PEM it is never
 * freed (a connection may still hold it).
 *
 * NULL when there is no such set or it holds no CA: the caller decides
 * what verifies then (the built-in bundle, as before this check).
 * A CA that is there and cannot be read (it does not parse, or there is
 * no memory for it right now) gives a chain that trusts NO server: hand
 * it on like any other, and the connection is refused. The bundle never
 * takes a named CA's place.
 */
const void *cert_manager_ca_chain(const char *set);

/** Parse a CA of the caller's own (PEM, @p len with the NUL; a raw CA
 *  file) into a chain that is kept for good. Never NULL: a text that
 *  cannot be read gives the chain that trusts no server (one W line). */
const void *cert_manager_parse_ca(const char *pem, size_t len);

/**
 * Name the CA for the TLS connections THIS task opens from here on
 * (@p chain from the two calls above; NULL = the built-in bundle) and
 * forget what the task's last check found. Call it before every
 * connection that uses cert_manager_attach().
 */
void cert_manager_trust(const void *chain);

/** esp-tls's `crt_bundle_attach` hook: the trust this task named. */
esp_err_t cert_manager_attach(void *conf);

/** The same with the CA given (NULL = the built-in bundle), for a client
 *  whose connections are opened by a task of its own (esp-mqtt): call it
 *  from that client's own hook. */
esp_err_t cert_manager_attach_chain(void *conf, const void *chain);

/**
 * What the certificate checks of this task found since the last
 * cert_manager_trust(): the TLS library's flags (MBEDTLS_X509_BADCERT_*),
 * 0 when every check passed or none ran. Read it on the task that
 * connected, after the connection failed.
 */
uint32_t cert_manager_check_flags(void);

typedef struct
{
    bool judged;    /* the clock is set: a certificate's dates are judged  */
    char floor[12]; /* "YYYY-MM-DD", the firmware's build day: without a
                       clock a certificate that ran out before it is still
                       refused; "" = no floor                              */
} cert_manager_dates_t;

/** How certificate dates are treated right now (GET /api/certs). */
void cert_manager_dates(cert_manager_dates_t *out);

#ifdef __cplusplus
}
#endif
