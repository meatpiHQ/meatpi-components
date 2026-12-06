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
 * @file http_server_manager_route.c
 * @brief The route table's matching (2026-12-03), pure and host-tested: the
 *        path of a request line, the route that answers it, and whether a
 *        route about to be registered could ever be reached.
 *
 * The manager matches a request against its own table instead of handing
 * every route to the server (README "Routes are matched by the manager").
 * The rule is the server's own, so nothing a client sees changes: the
 * routes in registration order, the template compared by
 * httpd_uri_match_wildcard(), the first route whose template and method
 * fit. The asset catch-all (GET on every path) stands behind the table.
 */
#include <string.h>

#include "http_parser.h"

#include "http_server_manager_private.h"

const char *hsm_route_path(const char *uri, bool connect, size_t *len_out)
{
    struct http_parser_url url;

    if (uri == NULL || len_out == NULL)
    {
        return NULL;
    }

    /* the server's own parse of the request line (httpd_parse.c): an
       origin-form target ("/a?b"), or an absolute one ("http://host/a?b",
       what a proxy sends) whose path starts behind the host */
    http_parser_url_init(&url);

    if (http_parser_parse_url(uri, strlen(uri), connect ? 1 : 0, &url) != 0 ||
        (url.field_set & (1 << UF_PATH)) == 0)
    {
        return NULL;
    }

    *len_out = url.field_data[UF_PATH].len;
    return uri + url.field_data[UF_PATH].off;
}

hsm_route_verdict_t hsm_route_find(const httpd_uri_t *routes, size_t count,
                                   const char *path, size_t path_len,
                                   int method, size_t *idx_out)
{
    if (routes != NULL && path != NULL)
    {
        for (size_t i = 0; i < count; i++)
        {
            const httpd_uri_t *r = &routes[i];

            if (r->uri == NULL ||
                !httpd_uri_match_wildcard(r->uri, path, path_len))
            {
                continue;
            }

            if ((int)r->method == method || r->method == HTTP_ANY)
            {
                if (idx_out != NULL)
                {
                    *idx_out = i;
                }

                return HSM_ROUTE_HIT;
            }
        }
    }

    /* Behind the table stands the asset catch-all, a GET on every path. So
       a GET no route took is the asset server's (which answers 404 for a
       file it does not have), and any other method finds a path that is
       known with a method that is not: 405, never 404. */
    return (method == HTTP_GET) ? HSM_ROUTE_ASSET : HSM_ROUTE_METHOD;
}

int hsm_route_taken_by(const httpd_uri_t *routes, size_t count,
                       const char *uri, int method)
{
    if (routes == NULL || uri == NULL)
    {
        return -1;
    }

    size_t len = strlen(uri);

    /* the server's own test at a registration (httpd_register_uri_handler):
       the new template, read as a path, already has a route with this
       method. That covers the same route twice and a route behind a
       wildcard that takes its path. */
    for (size_t i = 0; i < count; i++)
    {
        const httpd_uri_t *r = &routes[i];

        if (r->uri != NULL && httpd_uri_match_wildcard(r->uri, uri, len) &&
            ((int)r->method == method || r->method == HTTP_ANY))
        {
            return (int)i;
        }
    }

    return -1;
}
