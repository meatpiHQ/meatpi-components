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
 * @file net_origin_core.c
 * @brief The pure rule: which of the unit's local links, if any, a
 *        connection or a datagram belongs to. Host-tested; addresses in
 *        host byte order.
 */
#include <stddef.h>
#include <string.h>

#include "net_origin_private.h"

#define LOOPBACK_NET 127u /* 127.0.0.0/8 */

static bool is_loopback(uint32_t addr)
{
    return (addr >> 24) == LOOPBACK_NET;
}

bool net_origin_is_local(net_origin_t origin)
{
    return origin == NET_ORIGIN_SELF || origin == NET_ORIGIN_AP ||
           origin == NET_ORIGIN_USB;
}

const char *net_origin_name(net_origin_t origin)
{
    switch (origin)
    {
        case NET_ORIGIN_SELF:
            return "self";

        case NET_ORIGIN_AP:
            return "ap";

        case NET_ORIGIN_USB:
            return "usb";

        default:
            return "elsewhere";
    }
}

bool net_origin_on_link(const net_origin_link_t *link, uint32_t addr)
{
    if (link == NULL || link->ip == 0 || link->mask == 0)
    {
        return false;
    }

    return ((addr ^ link->ip) & link->mask) == 0;
}

bool net_origin_ip4_of_mapped(const uint8_t *addr6, uint32_t *ip4)
{
    /* ::ffff:a.b.c.d: ten zero bytes, two of 0xFF, the IPv4 address */
    static const uint8_t prefix[12] =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };

    if (addr6 == NULL || ip4 == NULL ||
        memcmp(addr6, prefix, sizeof(prefix)) != 0)
    {
        return false;
    }

    *ip4 = ((uint32_t)addr6[12] << 24) | ((uint32_t)addr6[13] << 16) |
           ((uint32_t)addr6[14] << 8) | (uint32_t)addr6[15];
    return true;
}

/* made to the link's own address, from inside the link's network */
static bool made_on_link(const net_origin_link_t *link, uint32_t local,
                         uint32_t peer)
{
    return link->ip != 0 && local == link->ip &&
           net_origin_on_link(link, peer);
}

net_origin_t net_origin_classify(const net_origin_links_t *links,
                                 uint32_t local, uint32_t peer)
{
    if (is_loopback(local) && is_loopback(peer))
    {
        return NET_ORIGIN_SELF;
    }

    if (links == NULL)
    {
        return NET_ORIGIN_ELSEWHERE;
    }

    if (made_on_link(&links->ap, local, peer))
    {
        return NET_ORIGIN_AP;
    }

    if (made_on_link(&links->usb, local, peer))
    {
        return NET_ORIGIN_USB;
    }

    return NET_ORIGIN_ELSEWHERE;
}

net_origin_t net_origin_classify_datagram(const net_origin_links_t *links,
                                          net_origin_t arrived,
                                          uint32_t dest, uint32_t peer)
{
    if (is_loopback(dest) && is_loopback(peer))
    {
        return NET_ORIGIN_SELF;
    }

    if (links == NULL)
    {
        return NET_ORIGIN_ELSEWHERE;
    }

    if (arrived == NET_ORIGIN_AP && net_origin_on_link(&links->ap, peer))
    {
        return NET_ORIGIN_AP;
    }

    if (arrived == NET_ORIGIN_USB && net_origin_on_link(&links->usb, peer))
    {
        return NET_ORIGIN_USB;
    }

    return NET_ORIGIN_ELSEWHERE;
}
