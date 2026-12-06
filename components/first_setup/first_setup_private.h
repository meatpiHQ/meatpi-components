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
 * @file first_setup_private.h
 * @brief The pure rules (first_setup_core.c, host-tested) and what the
 *        component's files share.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "first_setup.h"

/* ---- the button's two gestures (core, pure) ------------------------------- */

#define FS_TICK_MS       50u    /* the loop's step, and a button sample      */
#define FS_HOLD_MS       5000u  /* held this long: the window opens          */
#define FS_PRESS_MIN_MS  100u   /* shorter is a glitch (two samples at least) */
#define FS_PRESS_MAX_MS  2000u  /* longer is no press                        */

typedef enum
{
    FS_BTN_NONE = 0,
    FS_BTN_PRESS, /* released after a short press                           */
    FS_BTN_HOLD,  /* held for FS_HOLD_MS; once per hold, while still held   */
} fs_btn_event_t;

typedef struct
{
    uint32_t down_ms; /* how long the button has been down                  */
    bool     fired;   /* this hold already gave its event                   */
} fs_btn_t;

void fs_btn_reset(fs_btn_t *b);

/** One sample: @p pressed is the button's level, @p dt_ms the time since
 *  the sample before. */
fs_btn_event_t fs_btn_step(fs_btn_t *b, bool pressed, uint32_t dt_ms);

/* ---- the window's clock (core, pure) --------------------------------------- */

#define FS_WINDOW_IDLE_S  180u  /* without a request of the page            */
#define FS_WINDOW_CAP_S   600u  /* at most, whatever the page does          */

typedef struct
{
    uint32_t opened_s; /* seconds since boot                                 */
    uint32_t last_s;   /* the last request of the page, or the opening       */
} fs_window_t;

void fs_window_open(fs_window_t *w, uint32_t now_s);

/** A request of the page arrived. */
void fs_window_request(fs_window_t *w, uint32_t now_s);

/** Seconds until the window closes by itself; 0 = it has run out. */
uint32_t fs_window_left_s(const fs_window_t *w, uint32_t now_s);

/* ---- the access point's new password (core, pure) --------------------------- */

#define FS_AP_PW_MIN 8
#define FS_AP_PW_MAX 63

/** Why @p password cannot be the access point's password: a text for the
 *  page, or NULL when it can. 8 to 63 printable ASCII characters (a WPA
 *  passphrase), and not @p factory. */
const char *fs_ap_password_reason(const char *password, const char *factory);

#define FS_ADMIN_PW_MIN 8
#define FS_ADMIN_PW_MAX 64

/** The same for the admin password, as far as this component judges it:
 *  8 to 64 bytes, and not @p factory (the access point's public password
 *  must not become the admin password either). Which characters it takes
 *  is the web server's rule. */
const char *fs_admin_password_reason(const char *password, const char *factory);

/* ---- shared by the component's files ---------------------------------------- */

/** The page sent its passwords (first_setup_http.c). @p admin NULL: an
 *  admin password is stored already and none was sent. Copies both.
 *  @return NULL when the device now waits for the press, or why not. */
const char *fs_take_passwords(const char *ap, const char *admin);

/** A request of the page: the window's clock starts again. */
void fs_page_request(void);

esp_err_t fs_register_routes(void);

/** The settings descriptor, {cli} (first_setup_settings.c). */
esp_err_t fs_settings_register(void);
