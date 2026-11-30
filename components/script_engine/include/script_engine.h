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
 * @file script_engine.h
 * @brief Berry scripting for WiCAN: runs stored scripts against the
 *        device bindings (uds.*, can.*, event.*, value.get, log, sleep).
 *
 * A script is Berry source on /data/scripts/<name>.be. One runs at a
 * time on a dedicated PSRAM-stack task with a runtime budget + a kill
 * switch. The bindings ARE the device API (SCRIPTING.md): no privileged
 * path, big UDS payloads go through the uds.* binding (script-owned),
 * never the event queue.
 *
 * Settings ("script_engine", reboot-to-apply): enabled, max_runtime_ms
 * (100..3600000 since 2026-11-27, was 100..120000: a build from before
 * that resets a stored value above 120000, and with it the whole object,
 * to the defaults), allow_reflash, exclusive, cli.
 *
 * ECU flashing (2026-11-27, script_engine_flash.c): an async run may call
 * flash_commit(). From then until it ends well (or an operator releases a
 * failed one) the device is locked: the budget and the kill switch no
 * longer apply to it, Stop becomes a request the script reads, only the
 * runner transmits, and no other run starts. A run that is not async stops
 * at 120000 ms whatever max_runtime_ms says (2026-11-30: it holds its
 * caller, the web server's one task included, for all of its time).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t script_engine_init(void);
esp_err_t script_engine_start(void);
esp_err_t script_engine_stop(void);

/**
 * Run Berry source synchronously (caller's context), capturing output.
 * Serialized: ESP_ERR_INVALID_STATE if a script is already running (an
 * async one included); ESP_ERR_NOT_ALLOWED while an ECU flash holds the
 * lock. A synchronous run cannot flash_commit().
 * @param src   Berry source.
 * @param out   optional buffer for captured print()/error output.
 * @param cap   size of @p out.
 * @return ESP_OK on clean run, ESP_FAIL on a Berry error (message in out).
 */
esp_err_t script_engine_run(const char *src, char *out, size_t cap);

/**
 * Compile @p src without running it (the editor's syntax check). Same
 * serialization and enable rules as script_engine_run; ESP_FAIL with the
 * "syntax_error: string:<line>: …" message in @p out.
 */
esp_err_t script_engine_check(const char *src, char *out, size_t cap);

/**
 * Run a STORED script: /data/scripts/<name>.be (".be" appended if
 * missing; name restricted to [A-Za-z0-9_-]). Loads the source to a
 * PSRAM buffer and runs it like script_engine_run.
 * ESP_ERR_NOT_FOUND if the file doesn't exist.
 */
esp_err_t script_engine_run_file(const char *name, char *out, size_t cap);

/** Request the running script stop (checked at every binding call). After
 *  the run's flash_commit() it is a request the script reads with
 *  flash_abort_requested(), never a kill. */
void script_engine_kill(void);

/** True while a script is executing (an async one included). */
bool script_engine_busy(void);

/**
 * The ECU flash lock's three gates. The composition root wires them right
 * behind script_engine_init(), before any other component starts (changed
 * 2026-11-30: script_engine_init() called the three setters itself, and
 * so depended on can_manager, http_server_manager and sleep_manager for
 * nothing but that). script_engine_init() has read the lock's record by
 * then, so a start that follows a restart in the middle of a flash is
 * locked from its first frame.
 */

/**
 * Why the device must not sleep or restart now, or NULL: a run past its
 * flash_commit() is writing an ECU. For sleep_manager_set_busy_check() and
 * for the restart hold (restart_tracker_set_hold), next to the OBD chip's
 * update.
 */
const char *script_engine_busy_reason(void);

/**
 * May the calling task transmit on the CAN bus? While the lock holds
 * (committed, failed, recovery) only the script runner may. For
 * can_manager_set_tx_gate().
 */
bool script_engine_tx_allowed(void);

/**
 * May this HTTP request run? @p read_only: GET, HEAD or OPTIONS; @p uri may
 * carry a query. False only while a committed run is under way, for every
 * change but that run's own controls. In failed and recovery the device
 * stays manageable (2026-11-30). For http_server_manager_set_lock_gate().
 */
bool script_engine_http_allowed(bool read_only, const char *uri);

esp_err_t script_engine_register_http(void); /* /api/scripts* */

#ifdef __cplusplus
}
#endif
