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
 * @file config_backup.h
 * @brief The configuration backup that carries everything (issue #979):
 *        a downloadable file with every part of the device that may leave
 *        it (settings, vehicles and parameters, code databases and DBC
 *        files, scripts, the dashboard layout), the copies the device keeps
 *        for itself on the internal flash and the SD card (certificates
 *        included, sealed with a key the device made once), and the restore
 *        that shows what a backup holds before anything changes.
 *
 * Key material never leaves the device through the API: the file has no
 * certificates part, and the generic /api/fs routes refuse /data/certs,
 * /data/backups and /sd/backups (filesystem_api_hidden). Routes live under
 * /api/backup (HTTP_API.md of this component). Settings: {auto_copy, cli}.
 *
 * Dependencies (init order): log_manager, settings_manager, filesystem,
 * dev_status_manager before this; the parts are read by path, so autopid,
 * cert_manager and script_engine are not dependencies.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Log descriptor + settings descriptor. No side effects. */
esp_err_t config_backup_init(void);

/** The key (made once, NVS), the copies worker, the first sweep 20 s later. */
esp_err_t config_backup_start(void);

/** Stops the worker. */
esp_err_t config_backup_stop(void);

/** The /api/backup routes (main wires it, before the HTTP server starts). */
esp_err_t config_backup_register_http(void);

/**
 * Something the copies mirror may have changed: a settings submit, a file
 * upload or delete through /api/fs. The worker sweeps about 5 s later
 * (touches within that window collapse into one sweep). Never blocks.
 */
void config_backup_touch(void);

/**
 * Refresh the copies now and wait up to @p wait_ms for the sweep (the
 * pre-wipe step of a firmware update whose partition layout formats the
 * data partitions, 2026-10-18). @p internal / @p sd (nullable) report
 * whether that copy exists afterwards. ESP_ERR_INVALID_STATE when the
 * copies are not running, ESP_ERR_TIMEOUT when the sweep is still going.
 */
esp_err_t config_backup_refresh_copies(uint32_t wait_ms, bool *internal,
                                       bool *sd);

/**
 * The factory reset (main, 2026-10-26) erases NVS and keeps the key, so
 * the copy on the SD card and every backup the device made still open
 * afterwards: config_backup_key_load() reads the key into RAM when this
 * boot has not (safe mode; ESP_OK at once when it has, ESP_ERR_NOT_FOUND
 * when the device has none yet), the caller erases and initialises NVS,
 * config_backup_key_rewrite() writes the key and its record back
 * (ESP_ERR_INVALID_STATE without a key in RAM). Flash: internal stacks.
 */
esp_err_t config_backup_key_load(void);
esp_err_t config_backup_key_rewrite(void);

/**
 * For a boot that does NOT call config_backup_start() (the factory default
 * mode, 2026-12-04): when this boot follows a factory reset, note that in
 * NVS, so that the boot which does start the copies holds the card's copy
 * from before the reset (its undo) instead of writing the fresh defaults
 * over it. Does nothing in any other boot, and writes once per reset.
 * Call after restart_tracker_init() and nvs_flash_init(), on an internal
 * stack (flash). ESP_OK also when there was nothing to note.
 */
esp_err_t config_backup_note_factory_reset(void);

#ifdef __cplusplus
}
#endif
