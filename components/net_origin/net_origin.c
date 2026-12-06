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
 * @file net_origin.c
 * @brief The device part of net_origin: the unit's two local links as they
 *        are now (esp_netif), a socket's addresses, a datagram's arrival
 *        interface. The rule itself is net_origin_core.c.
 */
#include "net_origin.h"

#include <string.h>

#include "sdkconfig.h"

#include "esp_attr.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sockets.h"

#include "net_origin_private.h"

/* The interface keys of the two local links: the SoftAP (esp_netif's own
 * name for it) and usb_net_device's NCM link. */
#define IFKEY_AP  "WIFI_AP_DEF"
#define IFKEY_USB "USBND"

/* An interface's number is asked for in the network stack's own task (a
 * round trip), so the two numbers are kept this long. The price: for up
 * to this long after a local link went away, an interface that took over
 * its number would be read as that link. Its datagrams would still have
 * to name a sender inside the old link's network, and the link's address
 * is read fresh every time and is 0 once it is down. */
#define INDEX_AGE_US 1000000

static void link_now(const char *ifkey, net_origin_link_t *out)
{
    esp_netif_t *n = esp_netif_get_handle_from_ifkey(ifkey);
    esp_netif_ip_info_t ip;

    out->ip = 0;
    out->mask = 0;

    if (n != NULL && esp_netif_is_netif_up(n) &&
        esp_netif_get_ip_info(n, &ip) == ESP_OK)
    {
        out->ip = ntohl(ip.ip.addr);
        out->mask = ntohl(ip.netmask.addr);
    }
}

static void links_now(net_origin_links_t *out)
{
    link_now(IFKEY_AP, &out->ap);
    link_now(IFKEY_USB, &out->usb);
}

net_origin_t net_origin_of_addrs(uint32_t local_ip4, uint32_t peer_ip4)
{
    net_origin_links_t links;

    links_now(&links);
    return net_origin_classify(&links, ntohl(local_ip4), ntohl(peer_ip4));
}

/* A socket address as an IPv4 address in host byte order. An IPv4 one as it
 * is. An IPv6 one only when it carries an IPv4 address (::ffff:a.b.c.d): the
 * web server listens for both families on one socket, and the stack then
 * names every IPv4 client, and the address it connected to, that way
 * (found 2026-12-05: a client of the unit's own access point read as
 * elsewhere). Such an address never comes from an IPv6 packet: lwIP's
 * ip6_input drops a packet that names one as its source or destination. */
static bool ip4_of(const struct sockaddr_storage *sa, uint32_t *ip4)
{
    if (sa->ss_family == AF_INET)
    {
        *ip4 = ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr);
        return true;
    }

#if LWIP_IPV6
    if (sa->ss_family == AF_INET6)
    {
        const struct sockaddr_in6 *a6 = (const struct sockaddr_in6 *)sa;

        return net_origin_ip4_of_mapped((const uint8_t *)&a6->sin6_addr, ip4);
    }
#endif

    return false;
}

net_origin_t net_origin_of_socket(int fd)
{
    struct sockaddr_storage local;
    struct sockaddr_storage peer;
    socklen_t llen = sizeof(local);
    socklen_t plen = sizeof(peer);
    uint32_t local_ip4;
    uint32_t peer_ip4;
    net_origin_links_t links;

    if (getsockname(fd, (struct sockaddr *)&local, &llen) != 0 ||
        getpeername(fd, (struct sockaddr *)&peer, &plen) != 0 ||
        !ip4_of(&local, &local_ip4) || !ip4_of(&peer, &peer_ip4))
    {
        return NET_ORIGIN_ELSEWHERE;
    }

    links_now(&links);
    return net_origin_classify(&links, local_ip4, peer_ip4);
}

#if CONFIG_LWIP_NETBUF_RECVINFO

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; /* internal: spinlock */
static int64_t s_index_at EXT_RAM_BSS_ATTR;
static int     s_index_ap EXT_RAM_BSS_ATTR;
static int     s_index_usb EXT_RAM_BSS_ATTR;
static bool    s_index_set EXT_RAM_BSS_ATTR;

/* the stack's number of the interface behind @p ifkey; -1: none, or down */
static int index_of(const char *ifkey)
{
    esp_netif_t *n = esp_netif_get_handle_from_ifkey(ifkey);

    return (n != NULL && esp_netif_is_netif_up(n))
               ? esp_netif_get_netif_impl_index(n) : -1;
}

/* which local link has the stack's interface number @p ifindex */
static net_origin_t arrived_on(unsigned ifindex)
{
    int64_t now = esp_timer_get_time();
    int ap;
    int usb;
    bool fresh;

    portENTER_CRITICAL(&s_mux);
    fresh = s_index_set && (now - s_index_at) < INDEX_AGE_US;
    ap = s_index_ap;
    usb = s_index_usb;
    portEXIT_CRITICAL(&s_mux);

    if (!fresh)
    {
        ap = index_of(IFKEY_AP);
        usb = index_of(IFKEY_USB);

        portENTER_CRITICAL(&s_mux);
        s_index_ap = ap;
        s_index_usb = usb;
        s_index_at = now;
        s_index_set = true;
        portEXIT_CRITICAL(&s_mux);
    }

    /* 0 is the stack's "no interface recorded": never a local link */
    if (ifindex != 0 && ap > 0 && ifindex == (unsigned)ap)
    {
        return NET_ORIGIN_AP;
    }

    if (ifindex != 0 && usb > 0 && ifindex == (unsigned)usb)
    {
        return NET_ORIGIN_USB;
    }

    return NET_ORIGIN_ELSEWHERE;
}

esp_err_t net_origin_udp_enable(int fd)
{
    int on = 1;

    return (setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &on, sizeof(on)) == 0)
               ? ESP_OK : ESP_FAIL;
}

int net_origin_recvfrom(int fd, void *buf, size_t len,
                        struct sockaddr_in *from, net_origin_t *origin)
{
    struct sockaddr_in peer = { 0 };
    struct iovec iov = { .iov_base = buf, .iov_len = len };
    uint8_t ctl[CMSG_SPACE(sizeof(struct in_pktinfo))];
    struct msghdr msg =
    {
        .msg_name = &peer,
        .msg_namelen = sizeof(peer),
        .msg_iov = &iov,
        .msg_iovlen = 1,
        .msg_control = ctl,
        .msg_controllen = sizeof(ctl),
    };
    int n = recvmsg(fd, &msg, 0);

    if (origin != NULL)
    {
        *origin = NET_ORIGIN_ELSEWHERE;
    }

    if (n < 0)
    {
        return n;
    }

    if (from != NULL)
    {
        *from = peer;
    }

    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c != NULL && origin != NULL;
         c = CMSG_NXTHDR(&msg, c))
    {
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO)
        {
            struct in_pktinfo info;
            net_origin_links_t links;

            memcpy(&info, CMSG_DATA(c), sizeof(info));
            links_now(&links);
            *origin = net_origin_classify_datagram(
                &links, arrived_on(info.ipi_ifindex),
                ntohl(info.ipi_addr.s_addr), ntohl(peer.sin_addr.s_addr));
            break;
        }
    }

    return n;
}

#else /* a build that cannot tell where a datagram arrived */

esp_err_t net_origin_udp_enable(int fd)
{
    (void)fd;
    return ESP_ERR_NOT_SUPPORTED;
}

int net_origin_recvfrom(int fd, void *buf, size_t len,
                        struct sockaddr_in *from, net_origin_t *origin)
{
    struct sockaddr_in peer = { 0 };
    socklen_t plen = sizeof(peer);
    int n = recvfrom(fd, buf, len, 0, (struct sockaddr *)&peer, &plen);

    if (origin != NULL)
    {
        *origin = NET_ORIGIN_ELSEWHERE;
    }

    if (n >= 0 && from != NULL)
    {
        *from = peer;
    }

    return n;
}

#endif /* CONFIG_LWIP_NETBUF_RECVINFO */
