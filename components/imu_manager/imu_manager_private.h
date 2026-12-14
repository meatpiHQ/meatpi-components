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
 * @file imu_manager_private.h
 * @brief Internal contracts: the PURE activity state machine with the
 *        chip's link state (time injected, no RTOS), the PURE settings
 *        migration (both host-testable) and the boot-applied settings
 *        surface.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* forward-declared so the state-machine users don't drag cJSON in */
typedef struct cJSON cJSON;

/** v1 (wom_threshold) -> v2 (smd_sensitivity). Mutates in place;
 *  missing new keys are filled from schema defaults by validation.
 *  (imu_manager_migrate.c: pure, host-tested.) */
esp_err_t imu_settings_migrate(uint32_t from_version, cJSON *settings);

/* ---- settings (imu_manager_settings.c) -------------------------------------- */

/** Boot-applied config (written only by the settings on_apply). */
typedef struct
{
    bool     enabled;
    bool     smd;               /* sustained -> activity                 */
    bool     wom;               /* bumps -> events                       */
    uint8_t  smd_sensitivity;   /* 0 = most sensitive                    */
    uint8_t  wom_threshold;     /* 1 LSB ~= 3.9 mg                       */
    uint32_t stationary_ms;
} imu_settings_t;

/** Register the "imu_manager" descriptor with settings_manager. */
esp_err_t imu_settings_register(void);

const imu_settings_t *imu_settings_config(void);
bool imu_settings_is_configured(void); /* boot apply ran (standard §4.3) */

/** States mirror imu_manager_activity_t (0 = stationary, 1 = active). */
typedef struct
{
    int      state;
    uint32_t last_motion_ms;
    uint32_t stationary_after_ms;
    uint32_t wom_throttle_ms;   /* min gap between published WOM events  */
    uint32_t last_wom_pub_ms;
    bool     wom_pub_primed;    /* first WOM always publishes            */
    uint32_t last_poll_ms;      /* the chip's link, below                */
    uint8_t  poll_fails;        /* failed polls in a row                 */
    bool     link_lost;
} imu_policy_t;

void imu_policy_init(imu_policy_t *p, uint32_t stationary_after_ms,
                     uint32_t wom_throttle_ms, uint32_t now_ms);

/** A significant-motion (SMD) event fired. Returns the new state. */
int imu_policy_on_motion(imu_policy_t *p, uint32_t now_ms);

/** Periodic tick. Returns the (possibly new) state. Wrap-safe. */
int imu_policy_on_tick(imu_policy_t *p, uint32_t now_ms);

/** WOM publish gate: true = publish this one, false = throttled.
 *  (Driving vibration fires WoM continuously: subscribers get at most
 *  one event per throttle window.) Wrap-safe. */
bool imu_policy_wom_gate(imu_policy_t *p, uint32_t now_ms);

/* ---- the chip's link (2026-12-14) -------------------------------------------
 * A poll that fails costs up to the driver's time limit (100 ms) with the
 * bus taken: the LED and the clock wait behind it. After
 * IMU_LINK_LOST_AFTER failed polls in a row the chip counts as lost: it is
 * then asked once per IMU_LINK_RETRY_MS, while the task keeps its tick so
 * the activity state still times out on time. */
#define IMU_LINK_LOST_AFTER 5
#define IMU_LINK_RETRY_MS   30000

typedef enum
{
    IMU_LINK_SAME = 0, /* nothing to say                                 */
    IMU_LINK_LOST,     /* this poll made the chip count as lost          */
    IMU_LINK_BACK,     /* the first answer after it was lost             */
} imu_link_change_t;

/** True when the chip is to be asked at this tick: always while it
 *  answers, once per IMU_LINK_RETRY_MS while it is lost. Wrap-safe. */
bool imu_policy_poll_due(const imu_policy_t *p, uint32_t now_ms);

/** Account one poll (@p ok = the chip answered). Says once that the chip
 *  is lost and once that it is back. */
imu_link_change_t imu_policy_on_poll(imu_policy_t *p, bool ok,
                                     uint32_t now_ms);

/* event_manager glue (imu_manager_events.c) */
void imu_events_register(void);
void imu_events_start(void);
