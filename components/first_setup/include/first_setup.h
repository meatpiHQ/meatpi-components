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
 * @file first_setup.h
 * @brief The factory default mode of a device that is not set up yet.
 *
 * A device whose access point still has the factory password (which is the
 * same on every device and public) starts no radio and no service. The LED
 * cycles through three colours. Holding the button for 5 s opens the setup
 * window: the access point with the factory password, WPA3 only, for one
 * station, and a page that asks for two passwords and nothing else, the
 * access point's and the admin password. The passwords are stored when the
 * button is pressed once more, briefly, and the device restarts into normal
 * use. A window nobody uses closes by itself (3 min without a request of
 * the page, 10 min at most) with a restart back into the factory default
 * mode.
 *
 * The component owns the button's two gestures, the window's clock, the
 * LED's patterns, the two routes under /api/setup/ and the console command
 * `setup`. What it does not own: which components the device starts in the
 * factory default mode, and how the access point and the web server come
 * up. That is the composition root's, through first_setup_ops_t.
 *
 * No settings. Depends on wifi_manager (the factory password, the stored
 * access point password), http_server_manager (the routes, the admin
 * password), settings_manager, led_manager, restart_tracker,
 * cmdline_manager and log_manager.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The button (GPIO8, active low: the device's one button). */
#define FIRST_SETUP_BUTTON_GPIO 8

/** The routes' prefix, for http_server_manager_serve_only(). */
#define FIRST_SETUP_ROUTE_PREFIX "/api/setup/"

typedef enum
{
    FIRST_SETUP_OFF = 0,  /* not started: the device is set up              */
    FIRST_SETUP_IDLE,     /* no radio, no service: waiting for the button   */
    FIRST_SETUP_OPENING,  /* the hold was given: the access point comes up  */
    FIRST_SETUP_OPEN,     /* the window: the page asks for the passwords    */
    FIRST_SETUP_PENDING,  /* the passwords are in: waiting for the press    */
    FIRST_SETUP_STORED,   /* stored: the device restarts into normal use    */
} first_setup_phase_t;

typedef struct
{
    first_setup_phase_t phase;
    uint32_t left_s;     /* until the window closes by itself (OPEN, PENDING) */
    bool     admin_set;  /* an admin password is stored already: the page
                            asks for the access point's password alone       */
    char     error[96];  /* why the last store failed, "" = it did not        */
} first_setup_status_t;

typedef struct
{
    /** Bring up the access point of the window and the web server. Called
     *  once, on the task that runs first_setup_run() (the boot task: the
     *  radio starts where it starts in a normal boot). An error ends the
     *  boot with a restart. */
    esp_err_t (*open)(void);

    /** The window is open: nothing may put the device to sleep for
     *  @p seconds. Optional. */
    void (*awake)(uint32_t seconds);

    /** Called about once a minute from the loop, for the composition
     *  root's own housekeeping. Optional. */
    void (*minute)(void);
} first_setup_ops_t;

/** The log descriptor and the settings descriptor ({cli}). Call with the
 *  other inits, in every boot, before settings_manager_start(). */
esp_err_t first_setup_init(void);

/**
 * @brief Enter the factory default mode: the two routes and the button's
 *        pin. ONLY when the device is in that mode
 *        (the composition root decides: wifi_manager_ap_password_is_factory()
 *        after the settings' boot apply), and before
 *        http_server_manager_start().
 * @param ops  copied; `open` is required.
 */
esp_err_t first_setup_start(const first_setup_ops_t *ops);

/** The mode's loop: the button, the window, the LED. Never returns (the
 *  mode ends with a restart). Call on the boot task after
 *  first_setup_start(). */
void first_setup_run(void) __attribute__((noreturn));

/** Open the window, as the 5 s hold does. @p by: who asks, for the log.
 *  ESP_ERR_INVALID_STATE unless the device waits for the button. */
esp_err_t first_setup_open(const char *by);

/** Confirm the passwords the page sent, as the short press does.
 *  ESP_ERR_INVALID_STATE unless the device waits for that press. */
esp_err_t first_setup_press(const char *by);

/** The device goes to sleep (call from the sleep manager's prepare
 *  callback): the loop leaves the LED, the button and the window alone from
 *  here on. A wake is a restart, which starts the mode again. */
void first_setup_sleeping(void);

/** The mode as it is now (FIRST_SETUP_OFF when it was never started). */
esp_err_t first_setup_status(first_setup_status_t *out);

/** "off", "idle", "opening", "open", "pending", "stored". */
const char *first_setup_phase_name(first_setup_phase_t phase);

/** The `setup` console command. The component calls it itself from its
 *  settings' apply, behind the `cli` setting. */
esp_err_t first_setup_register_cli(void);

#ifdef __cplusplus
}
#endif
