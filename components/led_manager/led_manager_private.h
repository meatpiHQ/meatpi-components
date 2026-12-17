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
 * @file led_manager_private.h
 * @brief Internal contracts: the PURE arbitration policy (host-testable,
 *        no I2C/RTOS) and the AW2023 chip layer.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#include "led_manager.h"

/* ---- pure arbitration policy (led_manager_policy.c) ---------------------- */

typedef struct
{
    bool                occupied[LED_MANAGER_PRIO_COUNT];
    led_manager_state_t state[LED_MANAGER_PRIO_COUNT];
    uint32_t            alert_seq; /* bumped by every set/clear of ALERT */
} lm_arbiter_t;

/** A timed preview over the ALERT layer (2026-12-15): what the layer held
 *  before it (saved) and the sequence the preview itself left behind. Zero
 *  = no preview. */
typedef struct
{
    bool                live;
    bool                had;        /* ALERT was occupied before the preview */
    led_manager_state_t prev;       /* ... with this state                   */
    uint32_t            seq;        /* alert_seq right after the preview set */
} lm_preview_t;

void lm_arbiter_reset(lm_arbiter_t *a);
esp_err_t lm_arbiter_set(lm_arbiter_t *a, int prio,
                         const led_manager_state_t *state);
esp_err_t lm_arbiter_clear(lm_arbiter_t *a, int prio);

/** Show @p state at ALERT as a preview. Saves what ALERT held, unless @p tok is
 *  still a live preview that is showing (a second preview over the first keeps
 *  the first's saved layer, so the end restores the real alert and not the
 *  earlier preview). ESP_ERR_INVALID_ARG: bad state (nothing changed). */
esp_err_t lm_arbiter_preview_begin(lm_arbiter_t *a,
                                   const led_manager_state_t *state,
                                   lm_preview_t *tok);

/** End the preview: restore the saved ALERT layer only when no other ALERT set
 *  or clear happened since; otherwise leave the newer alert as it is. Returns
 *  true when it restored. The token is spent either way. */
bool lm_arbiter_preview_end(lm_arbiter_t *a, lm_preview_t *tok);

/** Highest occupied indication; returns its priority, or -1 when none
 *  (out gets LED_MANAGER_OFF). */
int lm_arbiter_active(const lm_arbiter_t *a, led_manager_state_t *out);

/* ---- AW2023 chip layer (led_manager_aw2023.c) ------------------------------ */

esp_err_t lm_aw2023_init(void);                        /* attach + chip setup */
esp_err_t lm_aw2023_apply(const led_manager_state_t *s);
esp_err_t lm_aw2023_device_id(uint8_t *id);

/** Raw register read for diagnostics (`led -d`). Note ISR (0x02) is
 *  clear-on-read by hardware. */
esp_err_t lm_aw2023_read_reg(uint8_t reg, uint8_t *val);

/* event_manager glue (led_manager_events.c) */
void lm_events_register(void);

/* ---- settings (led_manager_settings.c) -------------------------------------- */

/** Register the "led_manager" descriptor with settings_manager. */
esp_err_t lm_settings_register(void);

/** The settings-defined idle indication (boot-applied). */
const led_manager_state_t *lm_settings_idle(void);

bool lm_settings_enabled(void);       /* the LED is driven at all           */
int  lm_settings_brightness(void);     /* percent 1..100 (2026-12-16)       */
bool lm_settings_is_configured(void); /* boot apply ran (standard §4.3)     */

/* ---- status table (led_manager_status.c, 2026-12-15) ---------------------------- */

esp_err_t lm_status_init(void);                       /* lock; led_manager_init */
esp_err_t lm_status_apply(const cJSON *settings);   /* boot: table + flag */
esp_err_t lm_status_check(const cJSON *settings, char *err, size_t len);
void lm_status_resume(void);   /* the LED is on: task, observer, look now      */
void lm_status_pause(void);    /* the LED is off (sleep): no more once-a-second */

/** The `status` object of GET /api/led: {enabled, row, name, error_rows}. */
cJSON *lm_status_json(void);

/** POST /api/led/try: show @p st at the ALERT layer for @p seconds, then give
 *  back what the layer held (an existing alert comes back; one set or cleared
 *  meanwhile stays as it is). ESP_ERR_INVALID_STATE: the LED
 *  is not running. */
esp_err_t lm_status_try(const led_manager_state_t *st, int seconds);

/* ALERT preview (led_manager.c): the pure arbiter saves and restores the layer
 * (lm_arbiter_preview_*); these take the lock and apply the result. */
esp_err_t lm_alert_preview_begin(const led_manager_state_t *st,
                                 lm_preview_t *tok);
void lm_alert_preview_end(lm_preview_t *tok);
