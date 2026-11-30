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
 * @file script_engine_flash_core.c
 * @brief The flash lock's rules (pure).
 */
#include "script_engine_flash_core.h"

#include <string.h>

const char *se_lock_state_str(se_lock_state_t s)
{
    switch (s)
    {
        case SE_LOCK_IDLE:      return "idle";
        case SE_LOCK_COMMITTED: return "committed";
        case SE_LOCK_FAILED:    return "failed";
        case SE_LOCK_RECOVERY:  return "recovery";
        default:                return "?";
    }
}

bool se_lock_held(se_lock_state_t s)
{
    return s == SE_LOCK_COMMITTED || s == SE_LOCK_FAILED ||
           s == SE_LOCK_RECOVERY;
}

se_lock_state_t se_lock_on_commit(se_lock_state_t s)
{
    (void)s;
    return SE_LOCK_COMMITTED;
}

se_lock_state_t se_lock_on_run_end(se_lock_state_t s, bool ok, bool aborted)
{
    if (s != SE_LOCK_COMMITTED)
    {
        return s; /* a run that never committed leaves the lock as it was */
    }

    return (ok && !aborted) ? SE_LOCK_IDLE : SE_LOCK_FAILED;
}

se_lock_state_t se_lock_on_release(se_lock_state_t s)
{
    return (s == SE_LOCK_FAILED || s == SE_LOCK_RECOVERY) ? SE_LOCK_IDLE : s;
}

se_lock_state_t se_lock_on_boot(bool committed_record)
{
    return committed_record ? SE_LOCK_RECOVERY : SE_LOCK_IDLE;
}

bool se_lock_tx_allowed(se_lock_state_t s, bool from_runner)
{
    return !se_lock_held(s) || from_runner;
}

/* The path of a URI without its query. */
static bool path_is(const char *uri, const char *path)
{
    size_t n = strlen(path);

    return strncmp(uri, path, n) == 0 && (uri[n] == '\0' || uri[n] == '?');
}

bool se_lock_http_allowed(se_lock_state_t s, bool read_only, const char *uri)
{
    /* only a run past its point of no return refuses changes: in FAILED and
       RECOVERY nothing is being written and the record is in NVS, so a
       setting, an update or a restart loses nothing (it comes back locked)
       and the owner keeps the device; the bus stays locked there by the
       transmit gate and the chip's bus lock, not by this */
    if (s != SE_LOCK_COMMITTED || read_only)
    {
        return true;
    }

    if (uri == NULL)
    {
        return false;
    }

    /* the run's own controls: stop (an abort request now), answering its
       prompt; release answers 409 itself (a running job is never released) */
    return path_is(uri, "/api/scripts/stop") ||
           path_is(uri, "/api/scripts/answer") ||
           path_is(uri, "/api/scripts/release");
}

bool se_lock_record_found(se_nvs_said_t said)
{
    return said == SE_NVS_READ || said == SE_NVS_ERROR;
}

bool se_lock_refused_commit_keeps_record(se_lock_state_t s)
{
    return se_lock_held(s);
}

uint32_t se_run_budget_ms(uint32_t setting_ms, bool async)
{
    if (async || setting_ms <= SE_SYNC_BUDGET_MAX_MS)
    {
        return setting_ms;
    }

    return SE_SYNC_BUDGET_MAX_MS;
}
