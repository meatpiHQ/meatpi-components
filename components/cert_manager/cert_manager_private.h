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
 * @file cert_manager_private.h
 * @brief Internal contract: the PURE validation/mapping logic
 *        (host-testable, no filesystem, no RTOS).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cert_manager.h"

/** Set names: 1..CERT_MANAGER_NAME_MAX of [a-z0-9_-], nothing that can
 *  traverse or surprise a filesystem. */
bool cm_set_name_valid(const char *name);

/** Fixed on-disk filename for a part ("ca.pem", …); NULL for junk. */
const char *cm_part_filename(cert_manager_part_t part);

/** Map an upload's `type` query value ("ca"/"cert"/"key") to a part;
 *  false for junk. */
bool cm_part_from_type(const char *type, cert_manager_part_t *out);

/** Map a multipart form FIELD name ("ca"/"client_cert"/"client_key":
 *  the legacy UI's names, preserved) to a part; false for junk. */
bool cm_part_from_field(const char *field, cert_manager_part_t *out);

/**
 * PEM sanity for an uploaded part: printable text containing the
 * expected BEGIN marker, certificates for CA/CLIENT_CERT, a private
 * key (PRIVATE KEY / RSA / EC) for CLIENT_KEY. Not a full parse: it
 * catches "uploaded the wrong file", the actual crypto validation
 * happens at TLS handshake time.
 */
bool cm_pem_plausible(cert_manager_part_t part, const char *data,
                      size_t len);

/* ---- certificate dates (PURE, cert_manager_dates.c) -------------------------- */

#include <stdint.h>

/* The two date flags of the TLS library's certificate check, as numbers
   (MBEDTLS_X509_BADCERT_EXPIRED and _FUTURE): cert_manager_verify.c stops
   the build if the library moves one. */
#define CM_FLAG_EXPIRED 0x0001u
#define CM_FLAG_FUTURE  0x0200u

/** Days since 1970-01-01 of a civil date. */
int32_t cm_day_number(int year, int month, int day);

/** A day number as "YYYY-MM-DD" (@p cap of 11 or more). */
void cm_day_text(int32_t day, char *out, size_t cap);

/** The earliest day this firmware can be running on: the day before the
 *  compiler's build date ("Dec  8 2026"; the date is the build PC's local
 *  one, which can be a day ahead of UTC). 0 for a text that is no date:
 *  no floor. */
int32_t cm_build_day(const char *date);

/** Whether the clock can judge a certificate's dates: it was set this
 *  boot (@p set) and reads no day before @p floor_day (0 = no floor).
 *  A clock behind the firmware's own build day was set wrong. */
bool cm_clock_usable(bool set, int32_t today, int32_t floor_day);

/**
 * The certificate check's flags for one certificate on a unit whose clock
 * is NOT set: what the library found about the dates is dropped (it was
 * measured against 1970), and "expired" is set again for a certificate
 * whose last day (@p not_after_day) lies before @p floor_day (0 = no
 * floor). Every other flag passes through.
 */
uint32_t cm_dates_without_clock(uint32_t flags, int32_t not_after_day,
                                int32_t floor_day);

/** Seconds since 1970-01-01 00:00:00 UTC of a civil date and time. */
int64_t cm_time_seconds(int year, int month, int day, int hour, int minute,
                        int second);

/**
 * The check's flags for one certificate on a unit whose clock IS set: the
 * two date flags as @p now (seconds since 1970) makes them, whatever the
 * library said about them. "Expired" when @p now is past @p not_after,
 * "not valid yet" when it is before @p not_before, both ends being valid
 * moments. Every other flag passes through.
 */
uint32_t cm_dates_with_clock(uint32_t flags, int64_t now, int64_t not_before,
                             int64_t not_after);

/* ---- core <-> the certificate check (esp target only) ------------------------ */

/** Parse a CA in PEM (@p len with the NUL) into a chain on the heap, kept
 *  for good. NULL when it cannot be read; @p why then holds the TLS
 *  library's code (negative), or 0 when there was no memory for it. */
void *cm_chain_parse(const char *pem, size_t len, int *why);

/** The chain that trusts NO server: what a CA that is there and cannot be
 *  read comes down to (cert_manager_attach_chain knows it). */
const void *cm_no_trust(void);

/* ---- core <-> HTTP layer (esp target only) ---------------------------------- */

#include "esp_err.h"

/** Validate + atomically store one part; rescans the registry. */
esp_err_t cm_store_part(const char *set, cert_manager_part_t part,
                        const void *data, size_t len);

/** Delete a whole set (files + directory + cache). */
esp_err_t cm_delete_set(const char *set);
