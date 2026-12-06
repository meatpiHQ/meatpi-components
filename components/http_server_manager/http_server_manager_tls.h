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
 * @file http_server_manager_tls.h
 * @brief HTTPS inside the component (2026-12-05, the EU cybersecurity
 *        list's items C2 to C4): the parts without a device, the unit's own
 *        certificate and the second server. Private to the component.
 */
#pragma once

#include "http_server_manager_private.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HSM_TLS_FP_TEXT  (3 * HSM_SHA256_LEN) /* "AB:CD:...:EF" and its NUL */
#define HSM_TLS_NAME_MAX 63
#define HSM_TLS_ALT_MAX  4

/* the parts without a device (http_server_manager_tls_core.c, host-tested) */

/** A request is sent on to https: the owner wants it (@p redirect), there
 *  is an HTTPS server to send it to, it came in clear, and not from the
 *  unit itself, its own access point or the USB link (@p local). */
bool hsm_tls_redirects(bool redirect, bool tls_running, bool over_tls,
                       bool local);

/** "https://<host>[:port]<uri>" from a request's Host header (its own port
 *  dropped) and target. false when the header is no host, the target holds
 *  a character no header may carry, or @p cap is too small. */
bool hsm_tls_location(const char *host, const char *uri, uint16_t port,
                      char *out, size_t cap);

/** A SHA-256 as people compare it: 32 pairs of capital hex digits with
 *  colons between them. */
void hsm_tls_fingerprint_text(const uint8_t sha[HSM_SHA256_LEN],
                              char out[HSM_TLS_FP_TEXT]);

/** "192.168.80.1" as its four bytes; false for anything else. */
bool hsm_tls_ip4(const char *text, uint8_t out[4]);

/** A name a certificate of ours may hold: letters, digits, '-', '.', '_',
 *  at most HSM_TLS_NAME_MAX characters, no dot or hyphen at either end. */
bool hsm_tls_name_ok(const char *name);

/* the unit's own certificate (http_server_manager_cert.c) */

/** Read the stored key and certificate, or make and store a new pair when
 *  there is none. Blocks: about a second when a pair is made. */
esp_err_t hsm_cert_boot(void);
/** The pair as DER, valid until the next hsm_cert_boot(). */
bool hsm_cert_get(const uint8_t **cert, size_t *cert_len,
                  const uint8_t **key, size_t *key_len);
/** The SHA-256 of the certificate; false when there is none. */
bool hsm_cert_fingerprint(uint8_t out[HSM_SHA256_LEN]);
/** The certificate's last day, "2049-12-31". */
const char *hsm_cert_not_after(void);
/** The certificate task of this start: the bytes of its stack (@p size of
 *  them) it never used, and whether it made a new pair (@p made) or read
 *  the stored one. 0 before the first hsm_cert_boot(). */
uint32_t hsm_cert_task_stack_left(uint32_t *size, bool *made);

/* the HTTPS server (http_server_manager_tls.c) */

typedef struct
{
    bool        enabled;     /* the setting                                */
    bool        running;
    bool        redirect;    /* the setting `plain_http` = redirect        */
    uint16_t    port;
    uint32_t    opened;      /* TLS sessions since the start               */
    uint32_t    ended;
    uint32_t    failed;      /* handshakes that did not end                */
    const char *not_after;
    char        fingerprint[HSM_TLS_FP_TEXT]; /* "" without a certificate  */
} hsm_tls_state_t;

/** The two settings, before the start. */
void hsm_tls_configure(bool on, bool redirect);
/** The HTTPS server beside the one in clear, with @p base as that one's
 *  configuration. ESP_OK also when the setting keeps it off. */
esp_err_t hsm_tls_start(const httpd_config_t *base);
void hsm_tls_stop(void);
/** A socket is about to close: it stops counting as a TLS session. */
void hsm_tls_session_closed(int fd);
/** Socket @p fd's bit in a set of all sockets (32 at most, asserted beside
 *  it); false for a number that is no socket. */
bool hsm_fd_bit(int fd, uint32_t *bit);

/* which sessions are WebSockets (http_server_manager_lock.c) */

/** A WebSocket handshake on @p fd passed the gates. */
void hsm_ws_session_note(int fd);
/** @p fd is a session whose WebSocket handshake passed the gates: what
 *  comes on it are frames, not requests. Until the session ends. */
bool hsm_ws_session_is(int fd);
/** This request came in clear and is sent on to https. */
bool hsm_tls_must_redirect(httpd_req_t *req);
/** The answer to such a request: 307 with the https address. */
esp_err_t hsm_tls_redirect(httpd_req_t *req);
void hsm_tls_state(hsm_tls_state_t *out);

#ifdef __cplusplus
}
#endif
