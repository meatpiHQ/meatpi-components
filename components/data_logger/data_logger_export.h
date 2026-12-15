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
 * @file data_logger_export.h
 * @brief The export routes (`GET /api/logger/export`, `GET /api/logger/gpx`):
 *        their pure rules (data_logger_cursor.c, host-tested: where a
 *        request starts, the files it lists, the `since` parse, the walk
 *        of a file window), the record of an answered request
 *        (data_logger_reads.c) and the two handlers. Private to the
 *        component; split from data_logger_private.h on 2026-12-15, when
 *        the list of the last requests came.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_err.h"

#include "data_logger.h"
#include "data_logger_private.h"

/* where an export starts in the ascending list of a stream's file epochs
 * for a `since` value (2026-11-06): an EXACT cursor ("<epoch>:<offset>")
 * resumes at that file with its offset, a retired epoch at the next newer
 * file from its start; a PLAIN epoch ("the rows from that moment": a
 * client that remembers the time of its last import) starts at the newest
 * file opened at or before it, from its start, since a file holds the rows
 * written while it was open; nothing or 0 starts at the oldest file.
 * Returns the index (n when every file is older than an exact cursor) and
 * leaves *off alone only for an exact hit. */
int dl_export_start(const int64_t *epochs, int n, int64_t since_epoch,
                    bool exact, long *off);
/* The files one request of the export routes walks (2026-12-15). A card
 * holds up to `max_files` of a stream (500), a request lists `cap` of them:
 * the oldest ones from the request's `since` on, in the order of their
 * names, whatever order the folder hands them over in. Until then a request
 * took the first 64 entries of the folder, which is the order the files
 * were made in: on a card with more, the file being written was never
 * listed, the route answered "no rows, nothing more" at the end of the 64th
 * file for ever, and a reader could not tell that from a car that had
 * recorded nothing (a user's Store and forward stopped after a few days).
 * `more` says that the card holds newer files than the list: the route
 * then tells the reader to come again from the cursor. Feed every file's
 * epoch to _add(), then call _done(): it returns the count, and
 * dl_export_start() finds the request's first file in the list as before. */
typedef struct
{
    int64_t *epochs;    /* ascending, `n` of `cap` in use                  */
    int      cap;
    int      n;
    int64_t  since;     /* the request's epoch; 0 = from the oldest file   */
    bool     exact;     /* a cursor: its file, or the next newer one       */
    int64_t  before;    /* a plain epoch: the newest file at or before it  */
    bool     more;      /* the card holds newer files than the list        */
    int      seen;      /* the stream's files in this format on the card   */
} dl_export_files_t;

void dl_export_files_init(dl_export_files_t *f, int64_t *epochs, int cap,
                          int64_t since_epoch, bool exact);
void dl_export_files_add(dl_export_files_t *f, int64_t epoch);
int  dl_export_files_done(dl_export_files_t *f);

/* One request the export routes answered, as `GET /api/logger` shows it in
 * `export.recent[]` (2026-12-15): what was asked, what was served and where
 * it ended. Kept for the last DL_EXPORT_READS_KEEP requests since the boot,
 * so that "Home Assistant did not fill in the drive" can be read off the
 * unit: was it asked at all, from where, and what did it answer. */
#define DL_EXPORT_READS_KEEP 8

typedef struct
{
    uint32_t mono_ms;       /* when it was answered (uptime); 0 = empty    */
    int64_t  since_epoch;   /* as asked: 0 = from the oldest file          */
    long     since_off;
    bool     since_exact;   /* a cursor (true) or a moment in time         */
    int64_t  end_epoch;     /* the cursor it was answered with             */
    long     end_off;
    uint32_t rows;          /* rows (points, for a track) it carried       */
    uint32_t bytes;
    uint16_t files;         /* the stream's files of the format on the card */
    bool     more;          /* it told the reader to come again            */
    bool     gone;          /* the reader went away before the end         */
    bool     track;         /* /api/logger/gpx, not /api/logger/export     */
    char     peer[40];      /* the reader's address                        */
} dl_export_read_t;

/* the entry as one JSON object (no line end); strlen, or -1 when it does
 * not fit @p cap. DL_EXPORT_READ_JSON_MAX holds every entry there can be
 * (239 characters with the longest numbers and an IPv6 peer; host-tested) */
#define DL_EXPORT_READ_JSON_MAX 256
int dl_export_read_json(const dl_export_read_t *r, uint32_t now_ms, char *out,
                        size_t cap);
/* the `since` query value of both routes, raw from the query string
 * (2026-11-21): percent-decoded ("%3A" is the cursor's colon), then
 * "<epoch>:<offset>" (exact) or "<epoch>" (seconds, or milliseconds over
 * 1e11, returned as seconds) or empty (0). False for anything else: the
 * route answers 400. Outputs are 0/false on a refusal. */
bool dl_export_parse_since(const char *raw, int64_t *epoch, long *off,
                           bool *exact);

/* ---- data_logger_export.c: GET /api/logger/export ------------------------ */
struct httpd_req;
/* the export's pure line rules (data_logger_cursor.c, host-tested): the
   `?name=` filter, the clock-step marker, and the walk of one file window
   against a page's line and byte budgets through a sink (one call per
   line; false = the client went away). The walk returns the bytes
   consumed: 0 with `stop` set when the first complete line did not fit. */
/* a query value's %XX decoded in place (the cursor's colon, a name's space) */
void dl_export_unescape(char *s);
bool dl_export_line_matches(const char *line, size_t len, const char *name,
                            bool csv);
bool dl_export_line_is_marker(const char *line, size_t len, bool csv);
typedef bool (*dl_export_send_fn)(void *ctx, const char *data, size_t len);
size_t dl_export_walk(const char *buf, size_t n, const char *name, bool csv,
                      int limit, int *lines_left, int *bytes_left,
                      dl_export_send_fn send, void *ctx, bool *stop,
                      bool *aborted);
esp_err_t dl_export_get_handler(struct httpd_req *req);
/* the 400 of both routes when the params stream is sqlite or binary: an
   expected answer, sent without a log line (data_logger_export.c) */
esp_err_t dl_export_refuse_format(struct httpd_req *req);
/* the 400 of both routes for a `since` that dl_export_parse_since()
   refuses (2026-11-21), sent the same way */
esp_err_t dl_export_refuse_since(struct httpd_req *req);
/* the params files a request walks: the folder read into @p files (the
   rule is dl_export_files_add's), the list in @p out; returns the count */
int dl_export_list_files(dl_export_files_t *files, int64_t *out, int cap,
                         const char *ext, int64_t since_epoch, bool exact);
/* the ACTIVE file is held by the writer: pause the gate and open it
   (sets *gated_here; the caller restores the gate); NULL when it never
   opened. The caller gates once per request. */
FILE *dl_export_open_locked(const char *path, bool *gated_here);

/* ---- data_logger_reads.c: what the export routes served ------------------ */
void dl_export_stats(data_logger_stats_t *out);   /* the export_* fields */
/* a request was answered: the counters, the last cursor, the list of the
   last requests, the reader hook (rows > 0). @p read is filled by the route
   but for `mono_ms` and `peer`, which are taken here (@p req) */
void dl_export_note_read(dl_export_read_t *read, struct httpd_req *req);
/* entry @p i of the last requests, the oldest first, as a JSON object in
   @p out; false when there is no such entry */
bool dl_export_recent_json(int i, char *out, size_t cap);
/* the audit listener (data_logger_set_audit_cb): what was done, and for a
   request the peer's address (@p req NULL: the device itself) */
void dl_audit(data_logger_audit_t what, struct httpd_req *req);

/* ---- data_logger_gpx.c: GET /api/logger/gpx (the GPS track) -------------- */
esp_err_t dl_gpx_get_handler(struct httpd_req *req);
