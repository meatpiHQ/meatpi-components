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
 * @file http_client_manager_keep.c
 * @brief A connection that stays open between the requests of one caller
 *        (2026-12-16, http_client_keep_t): looked at before it is used,
 *        used, held again or closed. The decisions are pure and live in
 *        http_client_manager_keep_core.c.
 *
 * An old client is never reconnected: a connection that is of no more use
 * goes with its client, and the request path builds a new one as it does
 * for every other request.
 *
 * Two looks at the socket make a held connection safe to use. Before the
 * request: anything to read on an idle connection is the far end closing it
 * (a FIN, a TLS close alert, a reset), so it is not used. After the request:
 * a far end that is gone without a word (a router that forgot the
 * connection, a server that lost its power) acknowledges none of the bytes,
 * and one that is only slow acknowledges some. How long that may take is
 * learned from the replies before (hc_keep_ack_ms()). lwIP has no socket
 * option for that (no TCP_INFO, no SIOCOUTQ): the TCP control block is read
 * in lwIP's own task.
 */
#include "http_client_manager.h"

#include <errno.h>
#include <string.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "lwip/api.h"
#include "lwip/netif.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/sockets.h"
#include "lwip/tcp.h"

#include "cert_manager.h"

#include "http_client_manager_engine.h"
#include "http_client_manager_private.h"

static const char *TAG = HC_TAG;

/* ---- what lwIP knows (its own task) ------------------------------------------- */

typedef struct
{
    uint32_t local_ip4; /* in: the connection's own address, 0 = not IPv4 */
    uint32_t mark;      /* out: the network, 0 = the address is gone      */
} net_mark_t;

/** The default interface and its address as one number. A connection whose
 *  own address sits on no interface any more (a tunnel that went down) has
 *  none. The link is not asked: a tunnel's is down between two sessions. */
static esp_err_t read_net(void *arg)
{
    net_mark_t *m = arg;
    const struct netif *d = netif_default;
    const struct netif *n;
    bool here = m->local_ip4 == 0;

    NETIF_FOREACH(n)
    {
        if (netif_is_up(n) &&
            ip4_addr_get_u32(netif_ip4_addr(n)) == m->local_ip4)
        {
            here = true;
        }
    }

    m->mark = 0;

    if (here && d != NULL && netif_is_up(d))
    {
        /* never 0: an interface's index starts at 1 */
        m->mark = ip4_addr_get_u32(netif_ip4_addr(d)) ^
                  ((uint32_t)netif_get_index(d) * 0x9E3779B1u);
        m->mark = (m->mark != 0) ? m->mark : 1;
    }

    return ESP_OK;
}

static uint32_t net_mark(uint32_t local_ip4)
{
    net_mark_t m = { .local_ip4 = local_ip4 };

    return (esp_netif_tcpip_exec(read_net, &m) == ESP_OK) ? m.mark : 0;
}

typedef struct
{
    int      fd;
    bool     known; /* out: the connection is there                     */
    uint32_t to;    /* out: the far end acknowledged everything up to it */
} acked_t;

static esp_err_t read_acked(void *arg)
{
    acked_t *a = arg;
    const struct lwip_sock *s = lwip_socket_dbg_get_socket(a->fd);

    a->known = false;

    if (s != NULL && s->conn != NULL &&
        NETCONNTYPE_GROUP(netconn_type(s->conn)) == NETCONN_TCP &&
        s->conn->pcb.tcp != NULL)
    {
        a->to = s->conn->pcb.tcp->lastack;
        a->known = true;
    }

    return ESP_OK;
}

/** How far the far end acknowledged what was sent on @p fd. */
static acked_t acked(int fd)
{
    acked_t a = { .fd = fd };

    if (esp_netif_tcpip_exec(read_acked, &a) != ESP_OK)
    {
        a.known = false;
    }

    return a;
}

/* ---- the socket ---------------------------------------------------------------- */

/** Nothing to read and no error: what an idle connection looks like. */
static bool socket_idle(int fd)
{
    uint8_t b;

    return fd >= 0 && recv(fd, &b, 1, MSG_PEEK | MSG_DONTWAIT) < 0 &&
           (errno == EAGAIN || errno == EWOULDBLOCK);
}

/** The socket ended: closed or reset by the far end, nothing to read. */
static bool socket_ended(int fd)
{
    uint8_t b;
    int r = recv(fd, &b, 1, MSG_PEEK | MSG_DONTWAIT);

    return r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK);
}

/** Wait @p ms for something to read. */
static bool socket_readable(int fd, int ms)
{
    fd_set rd;
    struct timeval tv = { .tv_sec = ms / 1000, .tv_usec = (ms % 1000) * 1000 };

    FD_ZERO(&rd);
    FD_SET(fd, &rd);
    return select(fd + 1, &rd, NULL, NULL, &tv) > 0;
}

/* ---- the slot ------------------------------------------------------------------ */

static void drop(http_client_keep_t *k, const char *why)
{
    if (k->client != NULL)
    {
        ESP_LOGD(TAG, "held connection closed: %s", why);
        esp_http_client_cleanup(k->client);
        k->client = NULL;
    }
}

/** What verifies the server of @p req now: a certificate set's CA is parsed
 *  again when its files change, and a connection the old one let in is not
 *  used any further. */
static uintptr_t trust_of(const http_client_request_t *req)
{
    if (!hc_url_is_tls(req->url) || req->cert_set == NULL ||
        req->cert_set[0] == '\0')
    {
        return 0;
    }

    return (uintptr_t)cert_manager_ca_chain(req->cert_set);
}

/** Send @p req on the held connection and wait until the far end has some of
 *  it. False = the connection is dead; @p silent = without a word. */
static bool send_held(esp_http_client_handle_t client, int fd,
                      const http_client_request_t *req, int ack_ms,
                      bool *silent)
{
    /* nothing was under way on it: each acknowledgement from here on is for
       this request */
    acked_t before = acked(fd);

    *silent = false;
    esp_http_client_set_timeout_ms(client, ack_ms);

    /* on a client that is connected, open() only sends the request's head */
    if (esp_http_client_open(client, (int)req->body_len) != ESP_OK)
    {
        return false;
    }

    if (req->body_len > 0 &&
        esp_http_client_write(client, req->body, (int)req->body_len) !=
            (int)req->body_len)
    {
        *silent = !socket_ended(fd);
        return false;
    }

    if (socket_readable(fd, ack_ms))
    {
        return !socket_ended(fd);
    }

    acked_t now = acked(fd);

    *silent = !(before.known && now.known && now.to != before.to);
    return !*silent;
}

void hc_keep_for(const http_client_request_t *req, hc_keep_for_t *out)
{
    out->print = hc_keep_print(req, trust_of(req));
    out->net = net_mark(0);
}

bool hc_keep_request(const http_client_request_t *req,
                     const hc_keep_for_t *now,
                     esp_http_client_handle_t *client, int *status)
{
    http_client_keep_t *k = req->keep;

    *client = NULL;

    if (k->client == NULL)
    {
        return false;
    }

    int64_t t0 = esp_timer_get_time();
    esp_http_client_handle_t held = k->client;
    int fd = esp_http_client_get_socket(held);

    if (!hc_keep_usable(k, now->print, net_mark(k->local_ip4), t0) ||
        !socket_idle(fd))
    {
        drop(k, "not this one any more, or closed by the server");
        return false;
    }

    bool silent = false;
    int ack_ms = hc_keep_ack_ms(req->timeout_ms, k->reply_ms);
    bool alive = send_held(held, fd, req, ack_ms, &silent);

    if (alive)
    {
        esp_http_client_set_timeout_ms(
            held, hc_keep_left_ms(req->timeout_ms,
                                  esp_timer_get_time() - t0));

        int64_t len = esp_http_client_fetch_headers(held);

        *status = (len >= 0) ? esp_http_client_get_status_code(held) : -1;

        if (len >= 0 || len == -ESP_ERR_HTTP_EAGAIN)
        {
            /* answered, or taken and not answered in time: the request is
               over, as it would be on a connection of its own */
            if (len >= 0)
            {
                hc_keep_note_reused(k);
                hc_keep_note_reply(k, (esp_timer_get_time() - t0) / 1000);
            }

            k->client = NULL; /* the request path has it now */
            *client = held;
            return true;
        }
    }

    /* not a byte of a reply: nothing is lost with the connection */
    k->resent++;
    drop(k, silent ? "dead without a word" : "closed under the request");

    int pause = silent ? hc_keep_note_silent(k, esp_timer_get_time()) : 0;

    if (pause > 0)
    {
        ESP_LOGI(TAG, "connections that stay open die on this network: one "
                      "for each request for the next %d s", pause / 1000);
    }

    return false;
}

void hc_keep_opened(const http_client_request_t *req)
{
    hc_keep_note_opened(req->keep);
}

bool hc_keep_hold(const http_client_request_t *req,
                  const hc_keep_for_t *now, esp_http_client_handle_t client,
                  int status, bool whole, uint32_t local_ip4)
{
    http_client_keep_t *k = req->keep;
    int64_t now_us = esp_timer_get_time();

    hc_keep_note_where(k, now->print, now->net);

    if (!hc_keep_holds(k, now_us, status, whole,
                       esp_http_client_is_persistent_connection(client)))
    {
        return false;
    }

    k->net = now->net;
    k->local_ip4 = local_ip4;
    k->print = now->print;
    k->used_us = now_us;
    k->client = client;
    return true;
}

/* ---- public -------------------------------------------------------------------- */

void http_client_manager_keep_close(http_client_keep_t *k)
{
    if (k != NULL)
    {
        drop(k, "asked for");
    }
}

void http_client_manager_keep_tidy(http_client_keep_t *k)
{
    if (k == NULL || k->client == NULL)
    {
        return;
    }

    if (hc_keep_idle_over(k, esp_timer_get_time()))
    {
        drop(k, "idle for too long");
    }
    else if (!socket_idle(esp_http_client_get_socket(k->client)))
    {
        drop(k, "closed by the server");
    }
}

void http_client_manager_keep_info(const http_client_keep_t *k,
                                   http_client_keep_info_t *out)
{
    out->open = k->client != NULL;
    out->lasting = hc_keep_lasting(k);
    out->opened = k->opened;
    out->reused = k->reused;
    out->resent = k->resent;
}
