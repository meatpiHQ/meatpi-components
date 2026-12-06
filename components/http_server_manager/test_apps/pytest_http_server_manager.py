"""On-target tests for http_server_manager over lwIP loopback.

Run (QEMU or hardware):
    pytest --target esp32 pytest_http_server_manager.py
"""
import pytest


@pytest.mark.esp32
def test_http_server_manager(dut):
    # Two routes that could never be reached are refused at registration:
    # the same path and method again, and a path behind a wildcard.
    dut.expect_exact("REFUSED same=ESP_ERR_HTTPD_HANDLER_EXISTS "
                     "behind_wildcard=ESP_ERR_HTTPD_HANDLER_EXISTS")

    # Specific API route wins over the catch-all.
    dut.expect("PING status=200")

    # The component's own routes (the app tokens) are there from init: with
    # the admin password off the list is open and empty.
    dut.expect_exact('TOKENS status=200 body={"auth_enabled":false,"cap":8,"tokens":[]}')

    # Embedded asset served, "/" maps to /index.html, body matches exactly.
    dut.expect("INDEX status=200 match=1")

    # Filesystem file served through a /prefix/* table entry.
    dut.expect("FSFILE status=200 body=hello-from-fs")

    # Fetch-on-miss: first request triggers exactly one fetch, second is local.
    dut.expect("MISS1 status=200 body=fetched-content fetches=1")
    dut.expect("MISS2 status=200 body=fetched-content fetches=1")

    # Unknown path 404s; traversal is rejected with 400.
    dut.expect("NOPE status=404")
    dut.expect("TRAVERSAL status=400")

    # The manager's own route matching (2026-12-03): registration order
    # decides inside a family, a method no route has is 405, a route
    # registered after the start is served, a WebSocket route after the
    # start is refused, and the table holds the routes that were accepted
    # (ping, the family's two, the late one, the three token routes and,
    # since 2026-12-04, the four of the page's own login: login, logout,
    # state, password; the table's room went from 160 to 176 that day).
    # Read on the unit on 2026-12-05: until then this line still expected
    # used=7 cap=160, and the stage does not compare markers.
    dut.expect_exact("FAMILY one=200:one other=200:family")
    dut.expect_exact("METHOD route=405 unknown=405")
    dut.expect_exact("LATE reg=ESP_OK status=200 body=late")
    dut.expect_exact("LATEWS reg=ESP_ERR_INVALID_STATE")
    dut.expect_exact("TABLE used=12 cap=176")

    # The request lock leaves the server task's priority alone (2026-12-06):
    # a handler takes a mutex, a task 10 above waits for it (the kernel lends
    # the handler's task that priority), the handler gives the mutex back,
    # and its priority is its own again while the request is still served.
    # With a mutex as the request lock this line read "lent=+10 after=+10",
    # and the app then ends with "TEST FAILED" in place of "TEST DONE".
    dut.expect_exact("PRIO status=200 lent=+10 after=+0")

    dut.expect_exact("TEST DONE")
