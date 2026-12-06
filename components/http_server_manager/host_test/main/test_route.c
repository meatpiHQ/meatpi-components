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
 * @file test_route.c
 * @brief The route table's matching (2026-12-03): the path of a request
 *        line as the server reads it, the first registered route whose
 *        template and method fit, what stands behind the table (the asset
 *        catch-all for a GET, 405 for any other method), and the test that
 *        refuses a route which could never be reached.
 */
#include <string.h>

#include "unity.h"

#include "http_server_manager_private.h"

static esp_err_t h(httpd_req_t *req)
{
    (void)req;
    return ESP_OK;
}

/* a table like the firmware's: exact routes, the same path with two
   methods, a wildcard behind a specific route, an optional slash, a route
   for every method */
static const httpd_uri_t ROUTES[] =
{
    { .uri = "/api/status",      .method = HTTP_GET,    .handler = h },
    { .uri = "/api/settings",    .method = HTTP_GET,    .handler = h },
    { .uri = "/api/settings",    .method = HTTP_PUT,    .handler = h },
    { .uri = "/api/fs/list",     .method = HTTP_GET,    .handler = h },
    { .uri = "/api/fs/*",        .method = HTTP_GET,    .handler = h },
    { .uri = "/api/fs/*",        .method = HTTP_DELETE, .handler = h },
    { .uri = "/api/scripts/?",   .method = HTTP_GET,    .handler = h },
    { .uri = "/api/echo",        .method = HTTP_ANY,    .handler = h },
};

#define N_ROUTES (sizeof(ROUTES) / sizeof(ROUTES[0]))

static hsm_route_verdict_t find(const char *path, int method, size_t *idx)
{
    *idx = 999;
    return hsm_route_find(ROUTES, N_ROUTES, path, strlen(path), method, idx);
}

void test_route_path_of_an_origin_form_target(void)
{
    size_t len = 0;
    const char *uri = "/api/status?x=1#frag";
    const char *path = hsm_route_path(uri, false, &len);

    TEST_ASSERT_EQUAL_PTR(uri, path);
    TEST_ASSERT_EQUAL_UINT(strlen("/api/status"), len);

    path = hsm_route_path("/", false, &len);
    TEST_ASSERT_NOT_NULL(path);
    TEST_ASSERT_EQUAL_UINT(1, len);
}

void test_route_path_of_an_absolute_target(void)
{
    size_t len = 0;
    const char *uri = "http://192.168.0.10:80/api/fs/a.txt?raw=1";
    const char *path = hsm_route_path(uri, false, &len);

    TEST_ASSERT_NOT_NULL(path);
    TEST_ASSERT_EQUAL_UINT(strlen("/api/fs/a.txt"), len);
    TEST_ASSERT_EQUAL_INT(0, strncmp(path, "/api/fs/a.txt", len));
}

void test_route_path_none(void)
{
    size_t len = 77;

    /* a CONNECT target is a host, it has no path */
    TEST_ASSERT_NULL(hsm_route_path("192.168.0.10:443", true, &len));
    TEST_ASSERT_NULL(hsm_route_path("", false, &len));
    TEST_ASSERT_NULL(hsm_route_path("not a target", false, &len));
    TEST_ASSERT_NULL(hsm_route_path(NULL, false, &len));
    TEST_ASSERT_NULL(hsm_route_path("/a", false, NULL));
    TEST_ASSERT_EQUAL_UINT(77, len);
}

void test_route_exact_path_and_method(void)
{
    size_t idx;

    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/status", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(0, idx);
    /* the same path, the route of its own method */
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/settings", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(1, idx);
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/settings", HTTP_PUT, &idx));
    TEST_ASSERT_EQUAL_UINT(2, idx);
    /* a longer or a shorter path is another path */
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/api/statusx", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/api/statu", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/api/status/", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(999, idx);
}

void test_route_the_length_given_is_the_path(void)
{
    size_t idx = 999;
    const char *uri = "/api/status?verbose=1";

    /* the query is behind the length: not part of the match */
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT,
                      hsm_route_find(ROUTES, N_ROUTES, uri,
                                     strlen("/api/status"), HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(0, idx);
    /* with the query counted in, no route has that path */
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET,
                      hsm_route_find(ROUTES, N_ROUTES, uri, strlen(uri),
                                     HTTP_GET, &idx));
}

void test_route_first_registered_wins(void)
{
    size_t idx;

    /* the specific route stands before the wildcard that would take it */
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/fs/list", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(3, idx);
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/fs/a/b.txt", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(4, idx);
    /* the wildcard of another method is not skipped past */
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/fs/list", HTTP_DELETE, &idx));
    TEST_ASSERT_EQUAL_UINT(5, idx);
}

void test_route_wildcard_and_optional_character(void)
{
    size_t idx;

    /* "/api/fs/" and an asterisk: everything beneath, the bare folder too,
       not the name without its slash */
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/fs/", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(4, idx);
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/api/fs", HTTP_GET, &idx));
    /* a trailing question mark: the character before it is optional */
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/scripts", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(6, idx);
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/scripts/", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(6, idx);
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/api/scripts/a", HTTP_GET, &idx));
}

void test_route_any_method(void)
{
    size_t idx;

    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/echo", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(7, idx);
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/echo", HTTP_POST, &idx));
    TEST_ASSERT_EQUAL_UINT(7, idx);
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT, find("/api/echo", HTTP_OPTIONS, &idx));
    TEST_ASSERT_EQUAL_UINT(7, idx);
}

void test_route_behind_the_table(void)
{
    size_t idx;

    /* a GET no route took is the asset server's (which answers 404 for a
       file it does not have) */
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/index.html", HTTP_GET, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET, find("/nope", HTTP_GET, &idx));
    /* any other method: a known path, a method it does not have. On a
       route's path and on a path no route has alike (the catch-all knows
       every path) */
    TEST_ASSERT_EQUAL(HSM_ROUTE_METHOD, find("/api/status", HTTP_POST, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_METHOD, find("/api/settings", HTTP_DELETE, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_METHOD, find("/nope", HTTP_POST, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_METHOD, find("/index.html", HTTP_HEAD, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_METHOD, find("/api/fs/a", HTTP_PUT, &idx));
    TEST_ASSERT_EQUAL_UINT(999, idx);
}

void test_route_empty_table_and_bad_arguments(void)
{
    size_t idx = 999;

    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET,
                      hsm_route_find(ROUTES, 0, "/api/status", 11, HTTP_GET, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_METHOD,
                      hsm_route_find(ROUTES, 0, "/api/status", 11, HTTP_POST, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET,
                      hsm_route_find(NULL, 4, "/api/status", 11, HTTP_GET, &idx));
    TEST_ASSERT_EQUAL(HSM_ROUTE_ASSET,
                      hsm_route_find(ROUTES, N_ROUTES, NULL, 0, HTTP_GET, &idx));
    TEST_ASSERT_EQUAL_UINT(999, idx);
    /* the index is optional */
    TEST_ASSERT_EQUAL(HSM_ROUTE_HIT,
                      hsm_route_find(ROUTES, N_ROUTES, "/api/status", 11,
                                     HTTP_GET, NULL));
}

void test_route_taken_by_an_earlier_route(void)
{
    /* the same path and method again */
    TEST_ASSERT_EQUAL_INT(0, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/status", HTTP_GET));
    TEST_ASSERT_EQUAL_INT(2, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/settings", HTTP_PUT));
    /* the same path with a method it does not have yet: free */
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/status", HTTP_POST));
    /* a path behind a wildcard of the same method could never be reached */
    TEST_ASSERT_EQUAL_INT(4, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/fs/usage", HTTP_GET));
    TEST_ASSERT_EQUAL_INT(5, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/fs/usage", HTTP_DELETE));
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/fs/usage", HTTP_POST));
    /* a wildcard registered AFTER a specific route of its family is fine:
       the specific one answers first (rows 3 and 4 are such a pair) */
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(ROUTES, 4, "/api/fs/*", HTTP_GET));
    /* a route for every method takes each of them; a route of one method
       does not take the one for every method */
    TEST_ASSERT_EQUAL_INT(7, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/echo", HTTP_POST));
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/status", HTTP_ANY));
    /* a new path, an empty table, bad arguments */
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(ROUTES, N_ROUTES, "/api/new", HTTP_GET));
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(ROUTES, 0, "/api/status", HTTP_GET));
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(NULL, N_ROUTES, "/api/status", HTTP_GET));
    TEST_ASSERT_EQUAL_INT(-1, hsm_route_taken_by(ROUTES, N_ROUTES, NULL, HTTP_GET));
}
