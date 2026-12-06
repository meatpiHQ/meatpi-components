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
 * @file autopid_scan_probe_private.h
 * @brief The profile probe part of autopid_private.h: what the Quick Setup's
 *        "Which car is this?" hands to the detection job, and the job's run
 *        of it (autopid_scan_probe.c, target only).
 *        A FRAGMENT: included by autopid_private.h only, behind
 *        autopid_vehicle.h (it uses its sizes); split out 2026-12-06 to keep
 *        autopid_private.h under the 700-line rule.
 */
#pragma once

#ifndef AP_VEH_PROFILE_LEN
#error "include autopid_private.h, not this fragment"
#endif

/* the job's profile probe (autopid_scan_probe.c, 2026-10-26): what the
   Quick Setup's "Which car is this?" sends with POST .../vehicles/detect.
   Armed by the httpd task before the start, consumed once by the job.
   Target only: ap_veh_seen_t is the store's target half. */
#define AP_PROBE_CMDS_MAX 3
#define AP_PROBE_CMD_LEN  16
typedef struct
{
    bool    armed;
    char    profile[AP_VEH_PROFILE_LEN];     /* the published name        */
    char    name[AP_VEH_NAME_LEN];           /* the entry's name, "" = the
                                                default                   */
    char    protocol;                        /* the init's ATSP, '\0' none */
    char    init[AP_VEH_INIT_LEN];           /* the profile's init chain  */
    char    cmds[AP_PROBE_CMDS_MAX][AP_PROBE_CMD_LEN]; /* its requests   */
    char    cmd_inits[AP_PROBE_CMDS_MAX][AP_VEH_INIT_LEN]; /* a request's
                                                own init (a profile that
                                                addresses one ECU per
                                                request), "" = none      */
    uint8_t n_cmds;
} ap_scan_probe_t;
void ap_scan_probe_set(const ap_scan_probe_t *p);   /* NULL = clear      */
void ap_scan_probe_clear(void);
const ap_scan_probe_t *ap_scan_probe(void);
/** Scan task: the prelude for the probe's protocol, the init chain, then
 *  the requests until one answers positively. True = confirmed: @p seen
 *  carries the responders (bitmap 0), the protocol, the dialect obd2 and
 *  confirmed_by profile; @p answered the request that did. The bus guard is
 *  asked for every protocol the profile sets, like a row's (2026-11-10);
 *  @p refused = it kept something of the profile off the bus. */
bool ap_scan_probe_run(char *resp, size_t resp_len, ap_veh_seen_t *seen,
                       char *answered, size_t answered_cap, bool *refused);
