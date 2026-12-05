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
 * @file net_origin_private.h
 * @brief The pure rule of net_origin (net_origin_core.c, host-tested): no
 *        lwIP, no esp_netif. Addresses are in HOST byte order here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "net_origin.h"

#ifdef __cplusplus
extern "C" {
#endif

/** One of the unit's own local links as it is right now. */
typedef struct
{
    uint32_t ip;   /* the unit's address on the link; 0: the link is down */
    uint32_t mask; /* the link's netmask; 0 counts as down                */
} net_origin_link_t;

typedef struct
{
    net_origin_link_t ap;  /* the unit's own access point */
    net_origin_link_t usb; /* the USB network link        */
} net_origin_links_t;

/** @p addr is inside @p link's network (false for a link that is down). */
bool net_origin_on_link(const net_origin_link_t *link, uint32_t addr);

/**
 * The IPv4 address inside an IPv6 one (@p addr6: its 16 bytes as they are on
 * the wire) of the form ::ffff:a.b.c.d, in HOST byte order into @p ip4. That
 * is how a listener for both families names its IPv4 clients, and its own
 * address they connected to. false, and @p ip4 untouched, for any other
 * IPv6 address: a real IPv6 connection is not judged by this component.
 */
bool net_origin_ip4_of_mapped(const uint8_t *addr6, uint32_t *ip4);

/**
 * A TCP connection, by the address it was made to (@p local) and its
 * client's (@p peer): the rule in net_origin.h.
 */
net_origin_t net_origin_classify(const net_origin_links_t *links,
                                 uint32_t local, uint32_t peer);

/**
 * A datagram, by the link it arrived on (@p arrived: NET_ORIGIN_AP,
 * NET_ORIGIN_USB or NET_ORIGIN_ELSEWHERE, the caller's reading of the
 * stack's interface number), the address it was sent to (@p dest) and its
 * sender's (@p peer). A datagram to the loopback network from the loopback
 * network is the unit's own whatever @p arrived says: the stack takes
 * such a datagram on its loopback interface only. A datagram that arrived
 * on a local link still has to name a sender inside that link's network.
 */
net_origin_t net_origin_classify_datagram(const net_origin_links_t *links,
                                          net_origin_t arrived,
                                          uint32_t dest, uint32_t peer);

#ifdef __cplusplus
}
#endif
