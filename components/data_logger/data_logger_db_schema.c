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
 * @file data_logger_db_schema.c
 * @brief The sqlite engine's schema, and what keeps a database file from the
 *        card from running SQL of its own (2026-12-03, ROBUSTNESS.md "A
 *        database file that is not the logger's"). Out of data_logger_db.c
 *        since 2026-12-05 (the file size rule); no statement changed.
 *        Writer task only.
 */
#include "data_logger_db_schema.h"

#include <stdbool.h>
#include <string.h>

#include "esp_log.h"

#include "sqlite3.h"

static const char *TAG = "data_logger";

esp_err_t dl_sq_tables(sqlite3 *db)
{
    if (dl_exec(db, "CREATE TABLE IF NOT EXISTS " SQ_T_PARAMS ";") != ESP_OK ||
        dl_exec(db, "CREATE TABLE IF NOT EXISTS " SQ_T_RECORDS ";") != ESP_OK ||
        dl_exec(db, "CREATE TABLE IF NOT EXISTS " SQ_T_FRAMES ";") != ESP_OK ||
        dl_exec(db, "CREATE TABLE IF NOT EXISTS " SQ_T_CLOCK ";") != ESP_OK)
    {
        return ESP_FAIL;
    }

    return ESP_OK;
}

esp_err_t dl_sq_indexes(sqlite3 *db)
{
    if (dl_exec(db, "CREATE INDEX IF NOT EXISTS " SQ_I_RECORDS ";") != ESP_OK ||
        dl_exec(db, "CREATE INDEX IF NOT EXISTS " SQ_I_FRAMES ";") != ESP_OK)
    {
        return ESP_FAIL;
    }

    return ESP_OK;
}

/* ---- a file from the card is not trusted (2026-12-03) ---------------------------
   The card comes out of the unit, and a file can be uploaded to it. A
   database file carries SQL of its own (its schema: triggers, views,
   expressions in an index or a default), and sqlite compiles and runs that
   text when the file is used. Two things keep it out:

   - dl_sq_harden, on every connection: the settings sqlite.org/security.html
     names for a file that is not trusted. No trigger fires, no view opens,
     a function in the schema runs only if sqlite marks it harmless, the
     schema table cannot be written, a damaged cell is caught on the page,
     and the limits are sized for the logger's own statements.
   - dl_sq_file_verdict, before a file is resumed: every object of its schema
     must be one of the logger's own, word for word. Anything else makes the
     file a stranger: the writer sets it aside like a corrupt one, copies
     out the rows sqlite can read (dl_sq_salvage, a hardened connection
     too) and goes on in a fresh file.

   The schema's own words are in data_logger_db_schema.h. */

void dl_sq_harden(sqlite3 *db)
{
    (void)sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, (int *)NULL);
    (void)sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, (int *)NULL);
    (void)sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_TRIGGER, 0, (int *)NULL);
    (void)sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_VIEW, 0, (int *)NULL);

    (void)sqlite3_limit(db, SQLITE_LIMIT_LENGTH, 1000000);
    (void)sqlite3_limit(db, SQLITE_LIMIT_SQL_LENGTH, 4096);
    (void)sqlite3_limit(db, SQLITE_LIMIT_COLUMN, 16);
    (void)sqlite3_limit(db, SQLITE_LIMIT_EXPR_DEPTH, 10);
    (void)sqlite3_limit(db, SQLITE_LIMIT_COMPOUND_SELECT, 2);
    (void)sqlite3_limit(db, SQLITE_LIMIT_VDBE_OP, 25000);
    (void)sqlite3_limit(db, SQLITE_LIMIT_FUNCTION_ARG, 8);
    (void)sqlite3_limit(db, SQLITE_LIMIT_ATTACHED, 0);
    (void)sqlite3_limit(db, SQLITE_LIMIT_LIKE_PATTERN_LENGTH, 50);
    (void)sqlite3_limit(db, SQLITE_LIMIT_VARIABLE_NUMBER, 10);
    (void)sqlite3_limit(db, SQLITE_LIMIT_TRIGGER_DEPTH, 1);
    (void)sqlite3_limit(db, SQLITE_LIMIT_WORKER_THREADS, 0);
    /* the parser's stack grows on the heap up to here (the default is
       2500 entries); sqlite's own fixed stack was 100 until 3.45 */
    (void)sqlite3_limit(db, SQLITE_LIMIT_PARSER_DEPTH, 100);

    /* asks for nothing from the file. It does not run today (the port
       answers every PRAGMA itself, the file's head); no harm either way */
    (void)sqlite3_exec(db, "PRAGMA cell_size_check=ON;", NULL, NULL, NULL);
}

typedef struct
{
    const char *type;
    const char *name;
    const char *sql; /* NULL: an index sqlite makes itself */
} sq_object_t;

static const sq_object_t SQ_OURS[] =
{
    { "table", "params",                    "CREATE TABLE " SQ_T_PARAMS },
    { "table", "records",                   "CREATE TABLE " SQ_T_RECORDS },
    { "table", "frames",                    "CREATE TABLE " SQ_T_FRAMES },
    { "table", "clock_steps",               "CREATE TABLE " SQ_T_CLOCK },
    { "index", "records_ts",                "CREATE INDEX " SQ_I_RECORDS },
    { "index", "frames_ts",                 "CREATE INDEX " SQ_I_FRAMES },
    { "index", "sqlite_autoindex_params_1", NULL }, /* the UNIQUE of params */
};

static bool sq_same(const unsigned char *a, const char *b)
{
    if (a == NULL || b == NULL)
    {
        return a == NULL && b == NULL;
    }

    return strcmp((const char *)a, b) == 0;
}

/* an error that says nothing about the file: the card, the memory, a lock */
static bool rc_is_not_the_file(int rc)
{
    rc &= 0xFF;
    return rc == SQLITE_IOERR || rc == SQLITE_NOMEM || rc == SQLITE_FULL ||
           rc == SQLITE_CANTOPEN || rc == SQLITE_BUSY || rc == SQLITE_LOCKED ||
           rc == SQLITE_INTERRUPT;
}

dl_sq_verdict_t dl_sq_file_verdict(sqlite3 *db, const char *path)
{
    sqlite3_stmt *st = NULL;
    dl_sq_verdict_t v = DL_SQ_FILE_OURS;
    int rc = sqlite3_prepare_v2(db, "SELECT type, name, sql FROM sqlite_master;",
                                -1, &st, NULL);

    while (rc == SQLITE_OK && (rc = sqlite3_step(st)) == SQLITE_ROW)
    {
        const unsigned char *type = sqlite3_column_text(st, 0);
        const unsigned char *name = sqlite3_column_text(st, 1);
        const unsigned char *sql = sqlite3_column_text(st, 2);
        bool ours = false;

        for (size_t i = 0; i < sizeof(SQ_OURS) / sizeof(SQ_OURS[0]) && !ours; i++)
        {
            ours = sq_same(type, SQ_OURS[i].type) &&
                   sq_same(name, SQ_OURS[i].name) &&
                   sq_same(sql, SQ_OURS[i].sql);
        }

        if (!ours)
        {
            ESP_LOGE(TAG, "%s: not a file of the logger's (its schema holds "
                     "the %.12s '%.32s', or other words for it)", path,
                     type ? (const char *)type : "?",
                     name ? (const char *)name : "?");
            v = DL_SQ_FILE_STRANGER;
            break;
        }

        rc = SQLITE_OK;
    }

    if (v == DL_SQ_FILE_OURS && rc != SQLITE_DONE)
    {
        /* the schema did not load or read to its end */
        v = rc_is_not_the_file(rc) ? DL_SQ_FILE_UNREAD : DL_SQ_FILE_STRANGER;
        ESP_LOG_LEVEL((v == DL_SQ_FILE_STRANGER) ? ESP_LOG_ERROR : ESP_LOG_WARN,
                      TAG, "%s: schema not read (%s)%s", path,
                      sqlite3_errmsg(db),
                      (v == DL_SQ_FILE_STRANGER) ? ": not a file of the logger's"
                                              : "");
    }

    sqlite3_finalize(st);
    return v;
}

esp_err_t dl_sq_schema(sqlite3 *db)
{
    return (dl_sq_tables(db) == ESP_OK && dl_sq_indexes(db) == ESP_OK) ? ESP_OK
                                                                  : ESP_FAIL;
}
