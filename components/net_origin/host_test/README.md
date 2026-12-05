# net_origin host test

Unity tests on the pure rule (`net_origin_core.c`): the names and which
origins count as local, the membership of an address in a link's network,
the IPv4 address inside an IPv6 one (`::ffff:a.b.c.d`, how a listener for
both families names its IPv4 clients), a TCP connection judged by both of its
addresses, and a datagram judged by the link it arrived on. The links are
given as numbers; no lwIP, no esp_netif.

Run on the bench Pi with the IDF linux target:

```
.\test.ps1 host net_origin
```

or by hand:

```
idf.py --preview set-target linux
idf.py build
./build/net_origin_host_test.elf
```

Expected output (the tail):

```
test_main.c:...:test_names_and_what_is_local:PASS
test_main.c:...:test_on_link:PASS
test_main.c:...:test_ip4_inside_a_mapped_address:PASS
test_main.c:...:test_tcp_from_the_unit_itself:PASS
test_main.c:...:test_tcp_from_the_access_point:PASS
test_main.c:...:test_tcp_from_the_usb_link:PASS
test_main.c:...:test_tcp_a_link_that_is_down:PASS
test_main.c:...:test_tcp_home_network_with_the_access_points_numbers:PASS
test_main.c:...:test_datagram_by_the_link_it_arrived_on:PASS
test_main.c:...:test_datagram_with_a_false_sender:PASS
test_main.c:...:test_datagram_from_the_unit_itself:PASS

-----------------------
11 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-05 on rpi001.
