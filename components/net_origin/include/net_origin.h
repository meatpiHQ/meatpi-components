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
 * @file net_origin.h
 * @brief Where a TCP connection or a UDP datagram came from (2026-12-04, the
 *        EU cybersecurity list's items B1 and B3): the unit itself, a client
 *        of its own access point, the computer on the USB network link, or
 *        anywhere else (the home network, a wired or modem uplink, the VPN).
 *
 * A server that asks for no credential answers the first three and leaves
 * "anywhere else" to a switch its owner sets. This component gives the
 * answer; the switch and what to do with a refusal stay with the server.
 *
 * How a TCP connection is judged: by its two addresses. It counts as the
 * access point's when it was made TO the access point's own address FROM
 * an address inside the access point's network, and the same for the USB
 * link. Both halves are needed:
 *  - the unit takes a packet for any of its addresses on any interface, so
 *    the address a connection was made to says little by itself: a VPN peer
 *    can send to the access point's address through the tunnel;
 *  - the answer to such a connection leaves on the interface that owns the
 *    address it was made to (IDF's lwIP routes by source address first), so
 *    a client that is not on that link and gives its real address never
 *    completes the handshake, and one that gives a false address never sees
 *    the answer.
 *
 * How a datagram is judged: by the interface it arrived on, which the stack
 * hands over with the datagram (IP_PKTINFO, CONFIG_LWIP_NETBUF_RECVINFO).
 * Its addresses alone would not do: a datagram needs no answer, so a false
 * sender address costs its sender nothing. A build without the option
 * cannot tell, and net_origin_recvfrom() then calls every datagram
 * NET_ORIGIN_ELSEWHERE.
 *
 * Threading: every function may be called from any task. Nothing blocks
 * longer than one call into the network stack's own task (the interface
 * numbers are read there, once a second at most).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

struct sockaddr_in;

typedef enum
{
    NET_ORIGIN_ELSEWHERE = 0, /* the home network, an uplink, the VPN        */
    NET_ORIGIN_SELF,          /* a task of the unit itself (loopback)        */
    NET_ORIGIN_AP,            /* a client of the unit's own access point     */
    NET_ORIGIN_USB,           /* the computer on the USB network link        */
} net_origin_t;

/** true for the origins a server answers without its owner's switch: the
 *  unit itself, its own access point, the USB link. */
bool net_origin_is_local(net_origin_t origin);

/** A word for the log and for a status answer: "elsewhere", "self", "ap",
 *  "usb". Never NULL. */
const char *net_origin_name(net_origin_t origin);

/**
 * Where a TCP connection came from, by its two IPv4 addresses in network
 * byte order: @p local_ip4 the unit's own address the connection was made
 * to (getsockname), @p peer_ip4 the client's (getpeername).
 */
net_origin_t net_origin_of_addrs(uint32_t local_ip4, uint32_t peer_ip4);

/** The same for a connected TCP socket, of an IPv4 listener or of one for
 *  both families (an IPv4 client is then named ::ffff:a.b.c.d and judged by
 *  the address inside). NET_ORIGIN_ELSEWHERE when the socket's addresses
 *  cannot be read, and for a real IPv6 connection. */
net_origin_t net_origin_of_socket(int fd);

/**
 * Ask the stack to hand over, with every datagram of UDP socket @p fd, the
 * interface it arrived on. Call once after the socket is made.
 * ESP_ERR_NOT_SUPPORTED: the build has no CONFIG_LWIP_NETBUF_RECVINFO.
 */
esp_err_t net_origin_udp_enable(int fd);

/**
 * recvfrom() for a UDP socket that net_origin_udp_enable() prepared: the
 * datagram in @p buf, its sender in @p from (may be NULL), where it came
 * from in @p origin. Returns what recvfrom() returns (the bytes, or -1
 * with errno). Never blocks longer than the socket does.
 */
int net_origin_recvfrom(int fd, void *buf, size_t len,
                        struct sockaddr_in *from, net_origin_t *origin);

#ifdef __cplusplus
}
#endif
