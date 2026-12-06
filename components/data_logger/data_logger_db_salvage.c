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
 * @file data_logger_db_salvage.c
 * @brief The sqlite engine's salvage: what sqlite can still read of a file
 *        that was set aside is copied into a fresh one. Out of
 *        data_logger_db.c since 2026-12-05 (the file size rule); no statement
 *        changed. Writer task only.
 */
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "sqlite3.h"

#include "data_logger_db_schema.h"
#include "data_logger_private.h"

static const char *TAG = "data_logger";

/* ---- salvage (ROBUSTNESS.md case 5) -------------------------------------------
   Copy what sqlite can still read out of a set-aside file into a fresh one:
   the params dictionary first (ids keep their meaning), then the rows in
   rowid order, in 1000-row transactions, stopping at the first read error
   or when the time budget is spent. Writer task only (single toucher);
   the destination uses the fast pragmas: a crash mid-salvage leaves a
   valid partial file that the next boot resumes, and the source is never
   retried. */
esp_err_t dl_sq_salvage(const char *src, const char *dst, bool frames,
                        uint32_t budget_ms, uint32_t *rows_out)
{
    sqlite3 *in = NULL;
    sqlite3 *out = NULL;
    sqlite3_stmt *sel = NULL;
    sqlite3_stmt *ins = NULL;
    uint32_t rows = 0;
    int64_t t0 = esp_timer_get_time();

    *rows_out = 0;

    if (sqlite3_open_v2(src, &in, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK)
    {
        ESP_LOGW(TAG, "salvage: cannot open %s: %s", src,
                 (in != NULL) ? sqlite3_errmsg(in) : "?");
        sqlite3_close(in);
        return ESP_FAIL;
    }

    dl_sq_harden(in); /* the file was set aside: trusted least of all */
    unlink(dst);

    /* tables only: the indexes are built once, after the copy (an index
       maintained per insert halved the salvage rate on the bench) */
    int orc = sqlite3_open(dst, &out);

    if (out != NULL)
    {
        dl_sq_harden(out);
    }

    if (orc != SQLITE_OK ||
        dl_exec(out, "PRAGMA journal_mode=MEMORY;") != ESP_OK ||
        dl_exec(out, "PRAGMA synchronous=OFF;") != ESP_OK ||
        /* the index sort: no temp file on the card (bench: "disk I/O error") */
        dl_exec(out, "PRAGMA temp_store=MEMORY;") != ESP_OK ||
        dl_sq_tables(out) != ESP_OK)
    {
        ESP_LOGW(TAG, "salvage: cannot create %s", dst);
        sqlite3_close(in);
        sqlite3_close(out);
        unlink(dst);
        return ESP_FAIL;
    }

    if (sqlite3_prepare_v2(in, "SELECT id, source, name FROM params "
                           "ORDER BY id;", -1, &sel, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(out, "INSERT OR IGNORE INTO params "
                           "(id, source, name) VALUES (?, ?, ?);", -1,
                           &ins, NULL) == SQLITE_OK &&
        dl_exec(out, "BEGIN;") == ESP_OK)
    {
        while (sqlite3_step(sel) == SQLITE_ROW)
        {
            sqlite3_reset(ins);
            sqlite3_bind_int(ins, 1, sqlite3_column_int(sel, 0));
            sqlite3_bind_text(ins, 2,
                              (const char *)sqlite3_column_text(sel, 1), -1,
                              SQLITE_TRANSIENT);
            sqlite3_bind_text(ins, 3,
                              (const char *)sqlite3_column_text(sel, 2), -1,
                              SQLITE_TRANSIENT);

            if (sqlite3_step(ins) != SQLITE_DONE)
            {
                break;
            }
        }

        dl_exec(out, "COMMIT;");
    }

    sqlite3_finalize(sel);
    sqlite3_finalize(ins);
    sel = NULL;
    ins = NULL;

    const char *q = frames
        ? "SELECT ts, id, ext, rtr, dlc, data FROM frames ORDER BY rowid;"
        : "SELECT ts, param_id, value FROM records ORDER BY rowid;";
    const char *iq = frames
        ? "INSERT INTO frames (ts, id, ext, rtr, dlc, data) "
          "VALUES (?, ?, ?, ?, ?, ?);"
        : "INSERT INTO records (ts, param_id, value) VALUES (?, ?, ?);";

    if (sqlite3_prepare_v2(in, q, -1, &sel, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(out, iq, -1, &ins, NULL) == SQLITE_OK)
    {
        bool open_tx = dl_exec(out, "BEGIN;") == ESP_OK;

        while (open_tx && sqlite3_step(sel) == SQLITE_ROW)
        {
            sqlite3_reset(ins);

            if (frames)
            {
                sqlite3_bind_int64(ins, 1, sqlite3_column_int64(sel, 0));
                sqlite3_bind_int64(ins, 2, sqlite3_column_int64(sel, 1));
                sqlite3_bind_int(ins, 3, sqlite3_column_int(sel, 2));
                sqlite3_bind_int(ins, 4, sqlite3_column_int(sel, 3));
                sqlite3_bind_int(ins, 5, sqlite3_column_int(sel, 4));
                sqlite3_bind_blob(ins, 6, sqlite3_column_blob(sel, 5),
                                  sqlite3_column_bytes(sel, 5),
                                  SQLITE_TRANSIENT);
            }
            else
            {
                sqlite3_bind_int64(ins, 1, sqlite3_column_int64(sel, 0));
                sqlite3_bind_int(ins, 2, sqlite3_column_int(sel, 1));
                sqlite3_bind_double(ins, 3, sqlite3_column_double(sel, 2));
            }

            if (sqlite3_step(ins) != SQLITE_DONE)
            {
                break;
            }

            rows++;

            if ((rows % 5000) == 0)
            {
                dl_exec(out, "COMMIT;");

                if ((esp_timer_get_time() - t0) / 1000 > (int64_t)budget_ms)
                {
                    ESP_LOGW(TAG, "salvage: time budget spent after %lu rows",
                             (unsigned long)rows);
                    open_tx = false;
                    break;
                }

                open_tx = dl_exec(out, "BEGIN;") == ESP_OK;
            }
        }

        if (open_tx)
        {
            dl_exec(out, "COMMIT;");
        }
    }

    sqlite3_finalize(sel);
    sqlite3_finalize(ins);
    sqlite3_close(in);

    if (rows > 0)
    {
        /* the ts index needs a sort; the port has no temp files (its VFS
           answered "disk I/O error" on the bench), so give the sorter room
           in PSRAM and take a miss as a warning: readers stay correct */
        char *errmsg = NULL;

        (void)sqlite3_exec(out, "PRAGMA cache_size=-4096;", NULL, NULL, NULL);

        if (sqlite3_exec(out, "CREATE INDEX IF NOT EXISTS " SQ_I_RECORDS "; "
                         "CREATE INDEX IF NOT EXISTS " SQ_I_FRAMES ";",
                         NULL, NULL, &errmsg) != SQLITE_OK)
        {
            ESP_LOGW(TAG, "salvage: ts index not built (%s); the file is "
                     "complete, queries just walk it", errmsg ? errmsg : "?");
            sqlite3_free(errmsg);
        }
    }

    sqlite3_close(out);

    if (rows == 0)
    {
        unlink(dst);
    }

    *rows_out = rows;
    return ESP_OK;
}
