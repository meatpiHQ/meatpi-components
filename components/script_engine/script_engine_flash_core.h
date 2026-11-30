/*
 * This file is part of the MeatPi components project.
 * Copyright (C) 2022-2026 MeatPi Electronics.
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
 * @file script_engine_flash_core.h
 * @brief The pure parts of ECU flashing from scripts, host-tested: the
 *        device lock's states and rules.
 *
 * The lock. A script marks its point of no return with flash_commit():
 * from then until the run ends well, or an operator releases it, the ECU
 * may be half-written and nothing else on the WiCAN may disturb the job.
 *
 *   IDLE ──flash_commit()──▶ COMMITTED ──run ends ok──▶ IDLE
 *                               │
 *               run ends with an error, or after an abort request
 *                               ▼
 *                            FAILED ──release (acknowledged)──▶ IDLE
 *   boot with the NVS record ⇒ RECOVERY (like FAILED)
 *
 * While the lock holds, only the script runner may transmit. HTTP requests
 * that change anything are refused (423) while a committed run is under
 * way, except that run's own controls; in FAILED and RECOVERY nothing is
 * being written, the record is in NVS, and the device stays manageable
 * (its settings, its firmware, a restart: it comes back locked), with the
 * bus still locked (2026-11-30; until then every change was refused in all
 * three states and the owner of a device with a failed flash could change
 * nothing, not even its WiFi). A run in FAILED or RECOVERY may commit again
 * (a recovery script).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    SE_LOCK_IDLE = 0,
    SE_LOCK_COMMITTED,  /**< a run passed its point of no return          */
    SE_LOCK_FAILED,     /**< that run ended with an error                 */
    SE_LOCK_RECOVERY,   /**< the WiCAN restarted while committed          */
} se_lock_state_t;

const char *se_lock_state_str(se_lock_state_t s);

/** The lock holds: committed, failed or recovery. */
bool se_lock_held(se_lock_state_t s);

se_lock_state_t se_lock_on_commit(se_lock_state_t s);
/** A committed run ends: IDLE only when it raised nothing AND was not
 *  asked to abort (an aborted flash leaves a half-written ECU: FAILED). */
se_lock_state_t se_lock_on_run_end(se_lock_state_t s, bool ok, bool aborted);
/** Only FAILED and RECOVERY can be released; COMMITTED never. */
se_lock_state_t se_lock_on_release(se_lock_state_t s);
se_lock_state_t se_lock_on_boot(bool committed_record);

/** May this frame go out? @p from_runner: sent by the script runner. */
bool se_lock_tx_allowed(se_lock_state_t s, bool from_runner);

/**
 * May this HTTP request run? @p read_only: GET, HEAD or OPTIONS.
 * @p uri may carry a query. Refused only in COMMITTED (a run is past its
 * point of no return), and there everything that changes something but the
 * run's own controls (stop, answer; release answers 409 by itself).
 */
bool se_lock_http_allowed(se_lock_state_t s, bool read_only, const char *uri);

/** What the NVS said when the boot asked for the commit record. */
typedef enum
{
    SE_NVS_READ = 0,   /**< a record was read                               */
    SE_NVS_NOT_FOUND,  /**< no namespace or no key: never committed         */
    SE_NVS_NO_STORE,   /**< no NVS at all on this boot (not initialised, no
                            partition): nothing can be read, or written     */
    SE_NVS_ERROR,      /**< anything else: a record that cannot be read     */
} se_nvs_said_t;

/**
 * Is that a record (the boot comes up in RECOVERY)? A record that cannot be
 * read counts as one: a restart in the middle of a flash never comes back
 * unlocked. No NVS at all is no record: such a device could not have
 * committed (the commit writes the record first and refuses without it),
 * and locking it would lock a device that never flashed anything, with a
 * release that needs the same NVS.
 */
bool se_lock_record_found(se_nvs_said_t said);

/** The longest a run that is not async may take, whatever the setting. */
#define SE_SYNC_BUDGET_MAX_MS 120000u

/**
 * The runtime budget of a run: `max_runtime_ms` for an async run (up to an
 * hour since 2026-11-27, an ECU read takes 17 minutes), and no more than
 * SE_SYNC_BUDGET_MAX_MS for any other (a rule's, the console's, a
 * synchronous POST /api/scripts/run: it holds its caller for all of its
 * time, the web server's one task included). 0 stays 0.
 */
uint32_t se_run_budget_ms(uint32_t setting_ms, bool async);

/**
 * A commit was refused after its record had been written (Stop came while
 * NVS was busy). Does the EARLIER record go back (true), or is the new one
 * erased (false)? A lock that was already held (a recovery run's: FAILED or
 * RECOVERY) keeps a record, so the next boot is still locked.
 */
bool se_lock_refused_commit_keeps_record(se_lock_state_t s);

#ifdef __cplusplus
}
#endif
