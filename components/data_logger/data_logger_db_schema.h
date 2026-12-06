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
 * @file data_logger_db_schema.h
 * @brief The sqlite engine's schema and the check of a database file that
 *        is not trusted, shared by the three files of the engine
 *        (data_logger_db.c, data_logger_db_schema.c,
 *        data_logger_db_salvage.c). Private to the component; writer task
 *        only, like everything that touches sqlite.
 */
#pragma once

#include "esp_err.h"

#include "sqlite3.h"

/* ---- the schema, said once ------------------------------------------------------
   Each object from its name on, exactly as the statement that creates it
   says it. sqlite keeps that text in the file ("CREATE TABLE " + the text),
   and dl_sq_file_verdict compares a resumed file with it byte for byte: a
   changed letter here makes every file written before it a stranger (it is
   set aside and its rows are copied out). A new object is ADDED to the
   list; an old one keeps its words. */
#define SQ_T_PARAMS  "params (id INTEGER PRIMARY KEY, source TEXT, name TEXT, " \
                     "UNIQUE(source, name))"
#define SQ_T_RECORDS "records (ts INTEGER, param_id INTEGER, value REAL)"
#define SQ_T_FRAMES  "frames (ts INTEGER, id INTEGER, ext INTEGER, rtr INTEGER, " \
                     "dlc INTEGER, data BLOB)"
/* the clock stepped while the file was open (2026-10-13): rows with
   ts <= the step's ts - delta_ms were stamped on the old clock */
#define SQ_T_CLOCK   "clock_steps (ts INTEGER, delta_ms INTEGER, source TEXT)"
#define SQ_I_RECORDS "records_ts ON records(ts)"
#define SQ_I_FRAMES  "frames_ts ON frames(ts)"

typedef enum
{
    DL_SQ_FILE_OURS,     /* every object is the logger's own (some may be missing) */
    DL_SQ_FILE_STRANGER, /* something else is in the schema, or it does not read as one */
    DL_SQ_FILE_UNREAD,   /* the card or the unit's memory: no verdict about the file */
} dl_sq_verdict_t;

/** One statement on @p db; a failure is logged with sqlite's message.
 *  (data_logger_db.c) */
esp_err_t dl_exec(sqlite3 *db, const char *sql);

/** The logger's tables / its two indexes / both, made when they are missing. */
esp_err_t dl_sq_tables(sqlite3 *db);
esp_err_t dl_sq_indexes(sqlite3 *db);
esp_err_t dl_sq_schema(sqlite3 *db);

/** The settings sqlite.org names for a file that is not trusted, on one
 *  connection. Every connection of the engine gets them. */
void dl_sq_harden(sqlite3 *db);

/** Is every object of the file's schema one of the logger's own, word for
 *  word? Asked before a file is resumed. */
dl_sq_verdict_t dl_sq_file_verdict(sqlite3 *db, const char *path);
