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
 * @file socket_manager_sock.c
 * @brief One server's sockets: the listener, a client's options, and who a
 *        server answers (2026-12-04, the EU cybersecurity list's item B1).
 *
 * A server asks for no credential: an OBD app cannot send one. So a server
 * answers the unit's own access point, the USB network link and the unit
 * itself, and everybody else (the home network, an uplink, the VPN) only
 * when its row says `allow_lan`. Where a connection or a datagram came
 * from is net_origin's answer. A refused TCP client is accepted and closed
 * at once, like one over `max_clients`; a refused datagram is read and
 * dropped. Both are counted in `refused_lan` and said in the log, one W
 * line per server every SM_REFUSAL_LINE_GAP_S at most.
 *
 * Called from the net task with the net lock held.
 */
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"

#include "net_origin.h"

#include "socket_manager.h"
#include "socket_manager_private.h"

static const char *TAG = "socket_manager";

#define SM_REFUSAL_LINE_GAP_S 10

static int64_t s_said_us[SOCKET_MANAGER_MAX_SERVERS] EXT_RAM_BSS_ATTR;
static bool    s_said[SOCKET_MANAGER_MAX_SERVERS] EXT_RAM_BSS_ATTR;

static void set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);

    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

void sm_sock_client_options(int fd, uint16_t keepalive_s)
{
    int on = 1;
    int idle = (keepalive_s > 0) ? keepalive_s : 30;
    int intvl = 5;
    int cnt = 3;

    set_nonblock(fd);

    /* interactive request/response streams (ELM327 apps): a response
       often leaves the chip as two small writes (data line, then the
       prompt after its multi-ECU wait): with Nagle on, the second one
       sits until the peer ACKs the first (delayed ACK: 40-200 ms). Ship
       every write at once; the bridge already batches by chunk. */
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
}

int sm_sock_open(const smp_server_cfg_t *cfg)
{
    int fd = socket(AF_INET, cfg->is_udp ? SOCK_DGRAM : SOCK_STREAM,
                    cfg->is_udp ? IPPROTO_UDP : IPPROTO_TCP);

    if (fd < 0)
    {
        return -1;
    }

    int on = 1;

    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    /* every interface: who is answered is decided per connection and per
       datagram below, because the unit takes a packet for any of its
       addresses on any interface (net_origin.h) */
    struct sockaddr_in addr =
    {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_ANY),
        .sin_port = htons(cfg->port),
    };

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        (!cfg->is_udp && listen(fd, 2) != 0))
    {
        close(fd);
        return -1;
    }

    if (cfg->is_udp && !cfg->allow_lan && net_origin_udp_enable(fd) != ESP_OK)
    {
        /* said at every open: a listener is opened once a boot unless it
           failed */
        ESP_LOGW(TAG, "%s: this build cannot tell which interface a "
                 "datagram arrived on, so every datagram is refused until "
                 "the server's allow_lan is on", cfg->name);
    }

    set_nonblock(fd);
    return fd;
}

/* one line per server every SM_REFUSAL_LINE_GAP_S at most: a client that
   keeps trying must not fill the log */
static void say_refused(int idx, const smp_server_cfg_t *cfg, uint32_t peer,
                        uint32_t count)
{
    int64_t now = esp_timer_get_time();
    char ip[16] = "?";
    struct in_addr a = { .s_addr = peer };

    if (s_said[idx] &&
        now - s_said_us[idx] < (int64_t)SM_REFUSAL_LINE_GAP_S * 1000000)
    {
        return;
    }

    s_said[idx] = true;
    s_said_us[idx] = now;
    (void)inet_ntoa_r(a, ip, sizeof(ip));
    ESP_LOGW(TAG, "%s: refused %s, which is not on the unit's own access "
             "point or USB link (%lu since the start). To answer the home "
             "network and the VPN on port %u: Settings, Connections",
             cfg->name, ip, (unsigned long)count, (unsigned)cfg->port);
}

bool sm_sock_tcp_allowed(int idx, const smp_server_cfg_t *cfg, int fd,
                         uint32_t *refused_lan)
{
    struct sockaddr_in peer = { 0 };
    socklen_t plen = sizeof(peer);

    if (cfg->allow_lan || net_origin_is_local(net_origin_of_socket(fd)))
    {
        return true;
    }

    (void)getpeername(fd, (struct sockaddr *)&peer, &plen);
    (*refused_lan)++;
    say_refused(idx, cfg, peer.sin_addr.s_addr, *refused_lan);
    return false;
}

int sm_sock_udp_recv(int idx, const smp_server_cfg_t *cfg, int fd, void *buf,
                     size_t len, struct sockaddr_in *from,
                     uint32_t *refused_lan)
{
    net_origin_t origin = NET_ORIGIN_ELSEWHERE;
    int n;

    if (cfg->allow_lan)
    {
        socklen_t from_len = sizeof(*from);

        return recvfrom(fd, buf, len, 0, (struct sockaddr *)from, &from_len);
    }

    n = net_origin_recvfrom(fd, buf, len, from, &origin);

    if (n > 0 && !net_origin_is_local(origin))
    {
        (*refused_lan)++;
        say_refused(idx, cfg, from->sin_addr.s_addr, *refused_lan);
        return 0; /* read and dropped: the caller sees no datagram */
    }

    return n;
}
