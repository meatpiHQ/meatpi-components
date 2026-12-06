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
 * @file security_log.h
 * @brief The security log (2026-12-04, EN 18031-2 logging): who logged in,
 *        who was refused, what was changed that protects the device, and
 *        what was done with the recorded data, kept across a power cut.
 *
 * The log ring of log_manager is 16 KB of RAM, counts its time from the
 * start and is gone at power-off. This log is the other kind: a short
 * record per event with the wall-clock time (or a mark that the clock was
 * not set), stored in three files under `/data/seclog`. No route erases it,
 * the file routes do not reach its folder (filesystem_api_hidden()), and a
 * flood of wrong passwords cannot push the record of a change out: every
 * kind of event lives in a ring of its own.
 *
 *   access  logins, wrong passwords, refused tokens, Bluetooth pairings
 *   change  the admin password, app tokens, settings, firmware, a factory
 *           reset, a backup, developer mode, the first setup, and
 *           (2026-12-05) a log file that somebody removed or replaced, a
 *           format of the SD card
 *   data    (2026-12-05) who took recorded data off the device: a log
 *           file, the logged values or a track handed out; and the logger
 *           removing its oldest file by its own rule. An app that reads
 *           the export after every drive fills this ring and no other: it
 *           cannot push a login, a change or a removal out.
 *
 * The same event from the same peer inside ten minutes is one record with
 * a count. A factory reset erases the log with everything else in /data:
 * the first record of the new log is the reset.
 *
 * Callers: any task, never blocks (a queue; the file is written by the
 * component's own task through the filesystem's atomic replace). An event
 * reported before security_log_start() waits in the queue.
 *
 * How soon an event is in its file: a change at once, a new access record
 * within 5 s, a repeat that only raises a count within 60 s, and all of it
 * before a planned restart (a pre-restart hook). A new record of the data
 * class within 5 s, a count of it that only went up within ten minutes: a
 * page that reads the logged values while the car drives raises one count
 * for hours, and a write a minute for that would be what the firmware's
 * flash watch calls churn. A power cut can cost the last seconds of the
 * access class and of the data class (of a count there, ten minutes), and
 * nothing of the changes but an event whose write was under way.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Text sizes of a record, the NUL included. */
#define SECURITY_LOG_WHO_LEN    40 /* an IPv6 address written out in full */
#define SECURITY_LOG_DETAIL_LEN 32

/** Records kept per class. With all three rings full the log holds 384. */
#define SECURITY_LOG_CAPACITY 128

/** What happened. The numbers are stored: append, never renumber. */
typedef enum
{
    SECURITY_LOG_NONE = 0,
    SECURITY_LOG_LOGIN = 1,           /**< a login with the admin password      */
    SECURITY_LOG_LOGIN_FAILED = 2,    /**< a wrong admin password               */
    SECURITY_LOG_LOGOUT = 3,
    SECURITY_LOG_TOKEN_REFUSED = 4,   /**< an app token that is not valid       */
    SECURITY_LOG_CROSS_SITE = 5,      /**< a request by another site's page     */
    SECURITY_LOG_BLE_PAIRED = 6,
    SECURITY_LOG_BLE_PAIR_FAILED = 7,
    /* 8 to 31: kept for further access events */
    SECURITY_LOG_PASSWORD = 32,       /**< the admin password set, changed, removed (detail) */
    SECURITY_LOG_TOKEN_CREATED = 33,  /**< detail: the token's name             */
    SECURITY_LOG_TOKEN_REVOKED = 34,
    SECURITY_LOG_SETTINGS = 35,       /**< a settings document changed (detail: its name) */
    SECURITY_LOG_FW_INSTALLED = 36,   /**< a firmware image taken (detail: its version) */
    SECURITY_LOG_FW_REFUSED = 37,     /**< an image refused (detail: why)       */
    SECURITY_LOG_FACTORY_RESET = 38,
    SECURITY_LOG_BACKUP_EXPORT = 39,  /**< a settings backup handed out         */
    SECURITY_LOG_BACKUP_RESTORE = 40,
    SECURITY_LOG_BLE_PASSKEY = 41,    /**< the Bluetooth passkey changed, the bonds dropped */
    SECURITY_LOG_DEVELOPER_MODE = 42, /**< developer mode is on at this start   */
    SECURITY_LOG_SETUP = 43,          /**< the first setup (detail: what)       */
    SECURITY_LOG_FW_ROLLBACK = 44,    /**< the firmware went back to the previous one */
    SECURITY_LOG_DATA_DELETED = 45,   /**< somebody removed or replaced a log file
                                           (detail: its name)                   */
    SECURITY_LOG_CARD_FORMAT = 46,    /**< a format of the SD card started: it
                                           erases the card (detail: what the
                                           card was found to be)                */
    SECURITY_LOG_BLE_PAIRING = 47,    /**< Bluetooth pairing was opened for a new
                                           phone (detail: for how long, or why
                                           the device opened it itself)         */
    /* 48 to 63: kept for further changes */
    SECURITY_LOG_DATA_READ = 64,      /**< recorded data handed out (detail: export,
                                           track, or the log file's name)       */
    SECURITY_LOG_DATA_EXPIRED = 65,   /**< the logger removed its oldest file by
                                           its own rule (detail: why)           */
} security_log_event_t;

/** The first number of the change class and of the data class (see the
 *  file comment). */
#define SECURITY_LOG_FIRST_CHANGE 32
#define SECURITY_LOG_FIRST_DATA   64

/** How the event reached the device. Stored: append only. */
typedef enum
{
    SECURITY_LOG_VIA_DEVICE = 0, /**< the device itself (a start, a timer)  */
    SECURITY_LOG_VIA_HTTP = 1,   /**< the web interface or the HTTP API     */
    SECURITY_LOG_VIA_BLE = 2,
    SECURITY_LOG_VIA_CONSOLE = 3,
    SECURITY_LOG_VIA_BUTTON = 4,
} security_log_via_t;

typedef enum
{
    SECURITY_LOG_ACCESS = 0,
    SECURITY_LOG_CHANGE = 1,
    SECURITY_LOG_DATA = 2,
    SECURITY_LOG_CLASSES = 3,
} security_log_class_t;

/** One record as the readers get it. */
typedef struct
{
    uint32_t seq;      /**< counts up over all classes, 1 = the first       */
    uint32_t time;     /**< epoch seconds of the first occurrence; 0 = the
                            clock was not set (then boot + uptime_s order it) */
    uint32_t uptime_s; /**< seconds since the start, at the first occurrence */
    uint16_t boot;     /**< the start it happened in: the log's own count
                            (one more than the newest record's at every
                            start), not the restart tracker's boot number,
                            which starts over with the power              */
    uint8_t  event;    /**< security_log_event_t                            */
    uint8_t  via;      /**< security_log_via_t                              */
    uint16_t count;    /**< 1, or how often it repeated                     */
    uint16_t span_s;   /**< seconds from the first to the last occurrence   */
    char     who[SECURITY_LOG_WHO_LEN];       /**< the peer's address, "" none */
    char     detail[SECURITY_LOG_DETAIL_LEN]; /**< a name, a version, a reason */
} security_log_entry_t;

typedef struct
{
    size_t   count[SECURITY_LOG_CLASSES]; /**< records held per class       */
    uint32_t next_seq;
    uint16_t boot;        /**< this start's number (0 before start)         */
    uint32_t dropped;     /**< events lost to a full queue since the start  */
    uint32_t write_fails; /**< file writes that failed since the start      */
    uint32_t bad_records; /**< records of the files that did not check out  */
    bool     loaded;      /**< the files were read (start ran)              */
} security_log_stats_t;

/** The rings and the queue. No flash. After restart_tracker_init() (the
 *  number of this start is stored with every record). */
esp_err_t security_log_init(void);

/** Read the three files and start the writer task. After filesystem_init()
 *  (the /data mount); events reported earlier are written now. */
esp_err_t security_log_start(void);

/**
 * Report an event. Any task, never blocks, also before start.
 * @param who     the peer (an address as text), NULL or "" for none
 * @param detail  a short word for the record, NULL or "" for none; longer
 *                text is cut. Never a secret: the log is read by whoever
 *                may read the settings.
 */
void security_log_event(security_log_event_t event, security_log_via_t via,
                        const char *who, const char *detail);

/** The records, newest first. Returns how many were written to @p out. */
size_t security_log_read(security_log_entry_t *out, size_t max);

void security_log_stats(security_log_stats_t *out);

/** Wait until what was reported so far is in the files, at most
 *  @p timeout_ms. True when it is. A planned restart does this by itself
 *  (the component's pre-restart hook). */
bool security_log_flush(uint32_t timeout_ms);

const char *security_log_event_name(uint8_t event);
const char *security_log_via_name(uint8_t via);
const char *security_log_class_name(security_log_class_t cls);

/** `GET /api/security/log`. */
esp_err_t security_log_register_http(void);

/** The `seclog` console command. */
esp_err_t security_log_register_cli(void);

#ifdef __cplusplus
}
#endif
