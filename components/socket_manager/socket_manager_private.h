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
 * @file socket_manager_private.h
 * @brief Internal API between socket_manager translation units, and the pure
 *        policy layer (host-testable: no lwIP dependency).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "cJSON.h"

#include "tx_backlog.h"

/* The pace of a TCP client's stream (tx_backlog.h): a client that gets
 * units faster than one every SM_PACE_GAP_US gets them together, one send
 * each SM_PACE_TICK_MS, once SM_PACE_AFTER units in a row came that fast.
 * A bus at 4,200 frames a second then leaves in about 330 segments a
 * second instead of 4,200. An OBD request's answer, a few pieces and then
 * a pause, is never held. The gap is a little under the tick so that a
 * tick always finds the gap over. */
#define SM_PACE_GAP_US  2500
#define SM_PACE_TICK_MS 3
#define SM_PACE_AFTER   8

#ifdef __cplusplus
extern "C" {
#endif

/* ---- pure policy (socket_manager_policy.c: host-tested) ------------------- */

/** Listener retry backoff progression: 1 s → 2 s → 4 s → 8 s (cap).
 *  prev_ms == 0 (fresh failure) yields the first step. */
uint32_t smp_backoff_next_ms(uint32_t prev_ms);

typedef enum
{
    SMP_ACCEPT = 0,        /* take the client                         */
    SMP_REJECT,            /* at max_clients: accept-then-close (§2)  */
} smp_accept_verdict_t;

smp_accept_verdict_t smp_accept_decision(int connected_count, int max_clients);

/**
 * Validate the "servers" array (already schema-validated for types/ranges):
 * cross-item rules, unique names, unique ports among enabled servers,
 * max_clients within the static table. Pure; used by on_validate.
 */
esp_err_t smp_validate_servers(const cJSON *servers, char *err,
                               size_t err_len);

/* ---- parsed per-server config (filled by on_apply) -------------------------- */

typedef struct
{
    bool     enabled;
    bool     is_udp;
    bool     allow_lan;   /* answers the home network and the VPN too */
    char     name[16];
    uint16_t port;
    uint8_t  max_clients;
    uint16_t keepalive_s;
} smp_server_cfg_t;

/** Parse one settings array item into @p out (code defaults for optional
 *  keys: max_clients=2, keepalive_s=30, enabled=false, allow_lan=false).
 *  Pure. */
esp_err_t smp_parse_server(const cJSON *item, smp_server_cfg_t *out);

/**
 * The settings document of @p from_version made the current one, in place
 * (on_migrate). Version 1 had no `allow_lan` and every server answered every
 * network: each server that was switched on gets `allow_lan: true`, so a
 * unit in use keeps what it had at the update (Ali, 2026-12-03); a server
 * that was switched off gets `false`, what a new unit has. A server that
 * brings the key keeps its value. A document without a `servers` array is
 * left alone. Pure. ESP_ERR_INVALID_ARG: no document; ESP_ERR_NO_MEM.
 */
esp_err_t smp_migrate(uint32_t from_version, cJSON *settings);

/* ---- a client's backlog (socket_manager_policy.c: host-tested) ------------ */

/* What one TCP client has not taken yet is a tx_backlog_t (the tx_backlog
 * component: the ring, the pool that lends its storage, the socket push).
 * It was born here on 2026-11-17 and moved there the day after, when the
 * WebSocket channels needed the same. */

/* ---- one TCP client's send side (socket_manager_tx.c) ----------------------
 * Callers hold the net lock: the pool and the sockets are shared. */

/** What one client that is behind may have waiting, in bytes. */
uint32_t sm_tx_buffer_bytes(void);

/** A client's slot starts or ends: an empty backlog, its buffer returned. */
void sm_tx_reset(tx_backlog_t *b);

/** Send what waits, then @p data (may be NULL / 0: only what waits). Never
 *  blocks: what the socket does not take waits in the backlog, a chunk the
 *  backlog cannot hold is dropped and counted in @p tx_drops. Sent bytes add
 *  to @p bytes_out. false: a hard socket error, the caller closes the
 *  client. @p name is the server's, for the log. */
bool sm_tx_push(int fd, tx_backlog_t *b, const uint8_t *data, size_t len,
                const char *name, uint32_t *bytes_out, uint32_t *tx_drops);

/** The client has taken nothing for the stall limit (logs why). */
bool sm_tx_gone(const tx_backlog_t *b, const char *name);

/* ---- one server's sockets (socket_manager_sock.c) --------------------------
 * Callers hold the net lock. @p idx is the server's slot (the log's pace). */

struct sockaddr_in;

/** Create, bind and (TCP) listen: the server's socket, non-blocking; -1 on
 *  failure. Every interface: who is answered is judged below. */
int sm_sock_open(const smp_server_cfg_t *cfg);

/** An accepted client: non-blocking, no Nagle delay, keepalive. */
void sm_sock_client_options(int fd, uint16_t keepalive_s);

/** Whether the server answers the accepted client @p fd: always with
 *  allow_lan, otherwise only the unit's own access point, the USB link and
 *  the unit itself. false: counted in @p refused_lan and said in the log
 *  (paced); the caller closes @p fd. */
bool sm_sock_tcp_allowed(int idx, const smp_server_cfg_t *cfg, int fd,
                         uint32_t *refused_lan);

/** recvfrom() for a UDP server. A datagram the server does not answer (the
 *  same rule) is read, counted in @p refused_lan and returned as 0. */
int sm_sock_udp_recv(int idx, const smp_server_cfg_t *cfg, int fd, void *buf,
                     size_t len, struct sockaddr_in *from,
                     uint32_t *refused_lan);

/* ---- net layer (socket_manager_net.c): indexed like the config array ------ */

esp_err_t sm_net_start(void);
void      sm_net_stop(void);
esp_err_t sm_net_send(int idx, const uint8_t *data, size_t len);
/** Push every TCP client that has something waiting (takes the net lock).
 *  true while one of them still has. The pace task's work. */
bool      sm_net_pace_push(void);

/* ---- the pace task (socket_manager_pace.c) ---------------------------------- */

esp_err_t sm_pace_start(void);
void      sm_pace_stop(void);
/** Something waits for a client: wake the pace task. Safe before start. */
void      sm_pace_kick(void);
esp_err_t sm_net_subscribe(int idx, void *queue_handle);
esp_err_t sm_net_unsubscribe(int idx, void *queue_handle);
esp_err_t sm_net_stats(int idx, void *stats_out);

/* ---- settings (socket_manager_settings.c) ----------------------------------- */

/** Register the "socket_manager" descriptor with settings_manager. */
esp_err_t sm_settings_register(void);

/** Boot-applied config for slot @p idx; NULL past the configured count. */
const smp_server_cfg_t *sm_core_config(int idx);

int  sm_settings_count(void);         /* configured server slots           */
bool sm_settings_is_configured(void); /* boot apply ran (standard §4.3)    */

#ifdef __cplusplus
}
#endif
