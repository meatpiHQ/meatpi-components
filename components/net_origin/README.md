# net_origin: where a connection comes from

**Summary.** Some of the unit's servers ask for no credential, because the
programs they serve cannot send one: the TCP and UDP servers of
`socket_manager` (an OBD app on port 35000) and the log tail of `log_sinks`.
The EU cybersecurity work (EN 18031, items B1 and B3 of the plan, 2026-12-04)
limits such a server to the networks that only the owner of the unit is on:

| Origin | What it is | Local |
|---|---|---|
| `NET_ORIGIN_SELF` | a task of the unit itself (loopback to loopback) | yes |
| `NET_ORIGIN_AP` | a client of the unit's own access point | yes |
| `NET_ORIGIN_USB` | the computer on the USB network link (`usb_net_device`) | yes |
| `NET_ORIGIN_ELSEWHERE` | the home network the station joined, a USB or Ethernet uplink, a VPN, anything that cannot be told | no |

This component is the one place that tells the four apart. Whether a server
may answer "elsewhere" is the server's own setting (`allow_lan` of a socket
server, `tcp_allow_lan` of the log tail); this component only answers the
question. Library class: no task, no settings, no init call.

**Why a connection is judged by both of its addresses.** The older rule in
the tree (the gate of `j2534_server`) asks one thing: which of the unit's
addresses did the connection land on. Read in ESP-IDF 6.1's lwIP, that is not
enough:

- lwIP is a weak host: `ip4_input` takes a packet for any of the unit's
  addresses on any interface. A host on the home network that knows the access
  point's address (192.168.0.10 unless changed) can send a packet for it to
  the station's address as the next hop.
- The answer would leave on the access point, because IDF routes an outbound
  packet by its source address first (`ip4_route_src_hook`), and the home
  network's host never sees it. So a TCP connection made that way does not
  complete, with one exception: a VPN peer. The project's `ip4_routes` hook is
  asked before IDF's and sends an answer for a routed network back into the
  tunnel, whatever its source address is.

So a TCP connection is local when it was made **to** a local link's own
address **from** an address inside that link's network, both read from the
socket (`getsockname`, `getpeername`) and compared with the link as it is now
(`esp_netif`, interface keys `WIFI_AP_DEF` and `USBND`). A link that is down,
or has no address, matches nothing.

One case is left to the handshake alone: a home network that uses the same
numbers as the access point (192.168.0.x is common). A host there can write a
packet for the access point's address with a sender that lies inside the
access point's network, and the two addresses would read as local. Its
connection still does not complete: the answer leaves on the access point,
by the source address, and `ip4_routes` keeps a destination inside a directly
connected network on that network even when a VPN route names it. An
accepted socket therefore never has such a peer. Read from the code, not
provoked on the bench.

**A listener for both families.** The web server (ESP-IDF's `esp_http_server`)
listens on one IPv6 socket that also takes IPv4 clients. The stack then names
such a client, and the unit's address it connected to, as an IPv6 address
that carries the IPv4 one: `::ffff:192.168.0.11`. `net_origin_of_socket`
takes the IPv4 address out of that form and judges it by the same rule. Until
2026-12-05 it read every socket that was not plain IPv4 as elsewhere, so the
first web server user of this component (the rule of `http_server_manager`
that the unit's own access point is always answered in clear) sent a client
of the access point on to https. Found by the `https` bench's access point
leg. The form cannot be forged over IPv6: lwIP's `ip6_input` drops a packet
that names such an address as its source or its destination, so a socket
only ever shows it for a connection that came in over IPv4. Any other IPv6
address (link-local, global) stays elsewhere.

**Why a datagram is judged by the interface it arrived on.** A UDP sender
writes any source address it likes and needs no answer, so the two addresses
prove nothing. lwIP records the interface a packet arrived on, and with
`CONFIG_LWIP_NETBUF_RECVINFO=y` hands it to `recvmsg` as `IP_PKTINFO`
(`ipi_ifindex`). A datagram is local when it arrived on a local link and
names a sender inside that link's network; loopback to loopback is the unit
itself. A tunnel's interface (WireGuard, Tailscale) is not an Ethernet
interface and leaves the number 0, which reads as elsewhere. Without the
option the build has no way to tell and every datagram is elsewhere
(`net_origin_udp_enable` says so with `ESP_ERR_NOT_SUPPORTED`): the
firmware's `sdkconfig.defaults` sets the option, a test app that wants local
UDP has to set it too.

## API (`include/net_origin.h`)

| Function | What |
|---|---|
| `net_origin_is_local(origin)` | true for self, the access point and the USB link |
| `net_origin_name(origin)` | `"elsewhere"`, `"self"`, `"ap"`, `"usb"` for a log line or a status field |
| `net_origin_of_addrs(local_ip4, peer_ip4)` | the rule for a TCP connection, both addresses in network byte order |
| `net_origin_of_socket(fd)` | the same for a connected or accepted TCP socket, of an IPv4 listener or of one for both families (see below); elsewhere when the socket's addresses cannot be read, and for a real IPv6 connection |
| `net_origin_udp_enable(fd)` | ask the stack for the arrival interface of a UDP socket's datagrams, once after `socket()`; `ESP_ERR_NOT_SUPPORTED` in a build without the option |
| `net_origin_recvfrom(fd, buf, len, &from, &origin)` | `recvfrom` that also says where the datagram came from; returns what `recvmsg` returns |

All of them may be called from any task. None blocks beyond the socket call
it wraps.

## Limits

- IPv4 only: a connection that really came in over IPv6 is elsewhere. The
  socket servers and the log tail bind IPv4 sockets; the web server's socket
  is for both families and its IPv4 clients are judged (see above).
- A task of the unit that connects to one of the unit's own addresses on the
  home network (not to 127.0.0.1) reads as elsewhere.
- The stack's number of an interface is asked for in the network stack's own
  task, so the two numbers are kept for 1 s. For that long after a local link
  went away, an interface that took over its number would be read as that
  link; its datagram would still have to name a sender inside the old link's
  network, and the link's address is read fresh every time and is 0 once the
  link is down.
- `j2534_server` still has its own gate, by the local address alone. It was
  not moved onto this component (open, 2026-12-04): a VPN peer that addresses
  the access point's address through the tunnel would pass it. Read from the
  code, not reproduced.

## Dependencies

`esp_netif` (the two links: address, mask, state, the stack's interface
number), `lwip` (the socket calls), `esp_timer` (the age of the kept
interface numbers). All private. Used by `socket_manager`, `log_sinks` and
`http_server_manager` (which origin is sent on from plain http to https).

## Settings

None. The switch that lets a server answer elsewhere belongs to that server.

## Memory footprint (measured 2026-12-05, the sections of `libnet_origin.a`)

| Where | What | Size |
|---|---|---|
| Flash | code and constants | 1,325 B |
| Internal RAM | a spinlock (it cannot live in external RAM) | 8 B |
| PSRAM `.bss` | the two kept interface numbers, their age, a flag (in internal RAM until 2026-12-05) | 17 B |
| Heap | none | 0 |

No task. `CONFIG_LWIP_NETBUF_RECVINFO` itself makes lwIP keep the destination
address with every received datagram while it waits in a socket (lwIP's own
memory, not measured).

## Testing

`host_test/` (Unity, linux target, 11 tests): the pure rule
(`net_origin_core.c`) with the links given as numbers. The IPv4 address
inside an IPv6 one of a listener for both families (and the IPv6 addresses
that carry none); a connection from the unit itself, from the access point,
from the USB link, with a link that is down, and from the home network with
the access point's numbers (to its address from outside its network, and
from inside its network to another address); a datagram by the link it
arrived on, with a false sender, and from the unit itself.

On the device the rule is exercised through its users: the bench of the
socket servers and the log tail (`.\test.ps1 reach`, firmware repo
`testing/reach.md`), and the web server's bench, whose access point leg
joins the unit's own access point and asks it in clear while every other
network is sent on to https (`.\test.ps1 https`, `testing/https.md`).
