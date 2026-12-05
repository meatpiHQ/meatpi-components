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
 * @file first_setup.c
 * @brief The factory default mode's loop: the button, the window, the LED,
 *        the store. One loop on the caller's task (the boot task), no task
 *        of its own; the routes (the server's task) and the console command
 *        reach it through a few words under one lock.
 *
 *        The mode has one way out, a restart: into normal use once the
 *        passwords are stored, back into itself when the window ran out.
 *        Nothing that was started for the window is ever taken down again
 *        by hand.
 */
#include "first_setup.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "cJSON.h"

#include "http_server_manager.h"
#include "led_manager.h"
#include "log_manager.h"
#include "restart_tracker.h"
#include "security_log.h"
#include "settings_manager.h"
#include "wifi_manager.h"

#include "first_setup_private.h"

static const char *TAG = "first_setup";

#define FS_STORED_HOLD_MS 3000u /* "stored" stays readable for the page    */
#define FS_MINUTE_TICKS   (60000u / FS_TICK_MS)

static first_setup_ops_t s_ops EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_lock EXT_RAM_BSS_ATTR;
static StaticSemaphore_t s_lock_buf; /* internal: FreeRTOS object */

/* under s_lock; zeroes at the start, and FIRST_SETUP_OFF is 0 */
static first_setup_phase_t s_phase EXT_RAM_BSS_ATTR;
static fs_window_t s_window EXT_RAM_BSS_ATTR;
static bool s_open_req EXT_RAM_BSS_ATTR;  /* the console asked for the window */
static bool s_press_req EXT_RAM_BSS_ATTR; /* the console stood in for the press */
static char s_ap_pw[FS_AP_PW_MAX + 1] EXT_RAM_BSS_ATTR;
static char s_admin_pw[FS_ADMIN_PW_MAX + 1] EXT_RAM_BSS_ATTR;
static bool s_admin_given EXT_RAM_BSS_ATTR;
static char s_error[96] EXT_RAM_BSS_ATTR;

/* the sleep manager's task writes it once, the loop reads it */
static volatile bool s_sleeping EXT_RAM_BSS_ATTR;

static uint32_t now_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000LL);
}

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

/* ---- the LED ---------------------------------------------------------------- */

static void led(led_manager_mode_t mode, uint8_t r, uint8_t g, uint8_t b)
{
    static led_manager_state_t s_shown EXT_RAM_BSS_ATTR;
    static bool s_any EXT_RAM_BSS_ATTR;
    led_manager_state_t want = { .mode = mode, .r = r, .g = g, .b = b };

    /* the chip is written when the picture changes, not at every step */
    if (s_any && memcmp(&want, &s_shown, sizeof(want)) == 0)
    {
        return;
    }

    if (led_manager_set(LED_MANAGER_PRIO_ALERT, &want) == ESP_OK)
    {
        s_shown = want;
        s_any = true;
    }
}

static void led_for(first_setup_phase_t phase, uint32_t tick)
{
    uint32_t second = tick / (1000u / FS_TICK_MS);

    switch (phase)
    {
        case FIRST_SETUP_IDLE:
            /* three colours, a second each: the factory default mode */
            switch (second % 3u)
            {
                case 0:  led(LED_MANAGER_SOLID, 255, 0, 0); break;
                case 1:  led(LED_MANAGER_SOLID, 0, 255, 0); break;
                default: led(LED_MANAGER_SOLID, 0, 0, 255); break;
            }
            break;

        case FIRST_SETUP_OPENING:
            led(LED_MANAGER_SOLID, 135, 206, 235);
            break;

        case FIRST_SETUP_OPEN:
            /* the pattern of config mode: yellow and blue in turn */
            if (second % 2u == 0)
            {
                led(LED_MANAGER_SOLID, 255, 255, 0);
            }
            else
            {
                led(LED_MANAGER_SOLID, 0, 0, 255);
            }
            break;

        case FIRST_SETUP_PENDING:
            /* "press me" */
            led(LED_MANAGER_BLINK_FAST, 255, 255, 255);
            break;

        case FIRST_SETUP_STORED:
            led(LED_MANAGER_SOLID, 0, 255, 0);
            break;

        default:
            break;
    }
}

/* ---- the store ---------------------------------------------------------------- */

/** The access point's new password into wifi_manager's stored document.
 *  Reboot-to-apply: nothing changes on the air before the restart. */
static esp_err_t store_ap_password(const char *password, char *why,
                                   size_t why_len)
{
    cJSON *doc = NULL;
    esp_err_t err = settings_manager_get("wifi_manager", &doc);

    if (err != ESP_OK || doc == NULL)
    {
        snprintf(why, why_len, "the WiFi settings could not be read");
        return err != ESP_OK ? err : ESP_FAIL;
    }

    cJSON_DeleteItemFromObjectCaseSensitive(doc, "ap_password");

    if (cJSON_AddStringToObject(doc, "ap_password", password) == NULL)
    {
        cJSON_Delete(doc);
        snprintf(why, why_len, "no memory for the WiFi settings");
        return ESP_ERR_NO_MEM;
    }

    bool changed = false;

    err = settings_manager_set("wifi_manager", doc, why, why_len, &changed);
    cJSON_Delete(doc);

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "the access point's password is stored%s",
                 changed ? "" : " (it was this one already)");
        security_log_event(SECURITY_LOG_SETUP, SECURITY_LOG_VIA_DEVICE, "",
                           "access point password");
    }

    return err;
}

/** Both passwords. The access point's first: when the admin password then
 *  fails, the device is "in use, without an admin password" at its next
 *  start, and the page asks for one before it shows anything. */
static bool store(void)
{
    char ap[FS_AP_PW_MAX + 1];
    char admin[FS_ADMIN_PW_MAX + 1];
    char why[96] = "";
    bool with_admin;

    lock();
    memcpy(ap, s_ap_pw, sizeof(ap));
    memcpy(admin, s_admin_pw, sizeof(admin));
    with_admin = s_admin_given;
    memset(s_ap_pw, 0, sizeof(s_ap_pw));
    memset(s_admin_pw, 0, sizeof(s_admin_pw));
    s_admin_given = false;
    unlock();

    esp_err_t err = store_ap_password(ap, why, sizeof(why));

    if (err == ESP_OK && with_admin)
    {
        err = http_server_manager_set_admin_password(admin);

        if (err != ESP_OK)
        {
            snprintf(why, sizeof(why), "the admin password could not be "
                     "stored (%s)", esp_err_to_name(err));
        }
    }

    memset(ap, 0, sizeof(ap));
    memset(admin, 0, sizeof(admin));

    lock();

    if (err == ESP_OK)
    {
        s_error[0] = '\0';
        s_phase = FIRST_SETUP_STORED;
    }
    else
    {
        snprintf(s_error, sizeof(s_error), "%s",
                 why[0] != '\0' ? why : "the passwords could not be stored");
        s_phase = FIRST_SETUP_OPEN;
    }

    unlock();

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "nothing stored: %s", why);
    }

    return err == ESP_OK;
}

/* ---- for the routes and the console ------------------------------------------- */

/** Why @p admin cannot be the admin password, or NULL. The length and the
 *  factory password are said in this page's words, which has two passwords
 *  to tell apart (the pure rule); the web server has the last word. */
static const char *admin_reason(const char *admin)
{
    const char *why = fs_admin_password_reason(
        admin, wifi_manager_factory_ap_password());

    if (why == NULL && http_server_manager_password_reason(admin) != NULL)
    {
        why = "the admin password has a character that cannot be used";
    }

    return why;
}

const char *fs_take_passwords(const char *ap, const char *admin)
{
    const char *why = fs_ap_password_reason(ap, wifi_manager_factory_ap_password());
    bool stored = http_server_manager_admin_password_set();

    if (why != NULL)
    {
        return why;
    }

    if (stored && admin != NULL && admin[0] != '\0')
    {
        return "an admin password is stored already: only the access "
               "point's password is asked for";
    }

    if (!stored)
    {
        why = admin_reason(admin);

        if (why != NULL)
        {
            return why;
        }
    }

    const char *refused = NULL;

    lock();

    if (s_phase != FIRST_SETUP_OPEN && s_phase != FIRST_SETUP_PENDING)
    {
        refused = "the setup window is not open";
    }
    else
    {
        snprintf(s_ap_pw, sizeof(s_ap_pw), "%s", ap);
        snprintf(s_admin_pw, sizeof(s_admin_pw), "%s", stored ? "" : admin);
        s_admin_given = !stored;
        s_error[0] = '\0';
        s_press_req = false; /* a press confirms what was sent BEFORE it */
        s_phase = FIRST_SETUP_PENDING;
        fs_window_request(&s_window, now_s());
    }

    unlock();

    if (refused == NULL)
    {
        ESP_LOGI(TAG, "the passwords are in: waiting for a press of the "
                 "button");
    }

    return refused;
}

void fs_page_request(void)
{
    lock();

    if (s_phase == FIRST_SETUP_OPEN || s_phase == FIRST_SETUP_PENDING)
    {
        fs_window_request(&s_window, now_s());
    }

    unlock();
}

esp_err_t first_setup_open(const char *by)
{
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (s_lock == NULL)
    {
        return err;
    }

    lock();

    if (s_phase == FIRST_SETUP_IDLE)
    {
        s_open_req = true;
        err = ESP_OK;
    }

    unlock();

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "the setup window is asked for by %s",
                 by != NULL ? by : "a caller");
    }

    return err;
}

esp_err_t first_setup_press(const char *by)
{
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (s_lock == NULL)
    {
        return err;
    }

    lock();

    if (s_phase == FIRST_SETUP_PENDING)
    {
        s_press_req = true;
        err = ESP_OK;
    }

    unlock();

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "the press is given by %s", by != NULL ? by : "a caller");
    }

    return err;
}

void first_setup_sleeping(void)
{
    s_sleeping = true;
}

esp_err_t first_setup_status(first_setup_status_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));

    if (s_lock == NULL)
    {
        return ESP_OK; /* FIRST_SETUP_OFF */
    }

    lock();
    out->phase = s_phase;

    if (s_phase == FIRST_SETUP_OPEN || s_phase == FIRST_SETUP_PENDING)
    {
        out->left_s = fs_window_left_s(&s_window, now_s());
    }

    snprintf(out->error, sizeof(out->error), "%s", s_error);
    unlock();
    out->admin_set = http_server_manager_admin_password_set();
    return ESP_OK;
}

/* ---- lifecycle ------------------------------------------------------------------ */

esp_err_t first_setup_init(void)
{
    static const log_descriptor_t LOG_DESC = { "first_setup", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC); /* per-TAG level control (§9.2) */
    /* {cli}: the settings' apply registers the console command (§6b) */
    return fs_settings_register();
}

esp_err_t first_setup_start(const first_setup_ops_t *ops)
{
    if (ops == NULL || ops->open == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_lock != NULL)
    {
        return ESP_OK;
    }

    s_ops = *ops;
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);

    /* plain polled input, pull-up, active low: no interrupt */
    gpio_reset_pin(FIRST_SETUP_BUTTON_GPIO);
    gpio_set_direction(FIRST_SETUP_BUTTON_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(FIRST_SETUP_BUTTON_GPIO, GPIO_PULLUP_ONLY);

    esp_err_t err = fs_register_routes();

    if (err != ESP_OK)
    {
        return err; /* no page could send the passwords: no mode */
    }

    lock();
    s_phase = FIRST_SETUP_IDLE;
    unlock();

    ESP_LOGW(TAG, "the factory default mode: no radio and no service until "
             "the passwords are set. Hold the button %u s to open the setup "
             "window", (unsigned)(FS_HOLD_MS / 1000u));
    return ESP_OK;
}

static void __attribute__((noreturn)) restart(
    restart_tracker_planned_reason_t reason, restart_tracker_source_t source)
{
    vTaskDelay(pdMS_TO_TICKS(100)); /* let the line out */
    restart_tracker_restart(reason, source, 0);
}

/** The window's clock, while it is open and while it waits for the press. */
static void window_check(uint32_t left)
{
    if (left == 0)
    {
        ESP_LOGW(TAG, "the setup window ran out with nothing stored: "
                 "restart into the factory default mode");
        restart(RESTART_TRACKER_PLANNED_REASON_CONFIG_RECOVERY,
                RESTART_TRACKER_SOURCE_BUTTON);
    }
}

/** The hold, or the console's word for it: the access point and the page. */
static void open_window(void)
{
    lock();
    s_phase = FIRST_SETUP_OPENING;
    s_open_req = false;
    unlock();
    led_for(FIRST_SETUP_OPENING, 0);

    esp_err_t err = s_ops.open();

    if (err != ESP_OK)
    {
        /* half a radio is no state to stay in: start again */
        ESP_LOGE(TAG, "the setup window did not open (%s): restart",
                 esp_err_to_name(err));
        restart(RESTART_TRACKER_PLANNED_REASON_INTERNAL_RECOVERY,
                RESTART_TRACKER_SOURCE_BUTTON);
    }

    if (s_ops.awake != NULL)
    {
        s_ops.awake(FS_WINDOW_CAP_S + 60u);
    }

    lock();
    fs_window_open(&s_window, now_s());
    s_phase = FIRST_SETUP_OPEN;
    unlock();

    security_log_event(SECURITY_LOG_SETUP, SECURITY_LOG_VIA_DEVICE, "",
                       "window open");
    ESP_LOGW(TAG, "the setup window is open: %u min without a request of "
             "the page, %u min at most. Join the access point with the "
             "factory password and open the page",
             (unsigned)(FS_WINDOW_IDLE_S / 60u),
             (unsigned)(FS_WINDOW_CAP_S / 60u));
}

void first_setup_run(void)
{
    fs_btn_t btn;
    uint32_t tick = 0;
    uint32_t stored_ticks = 0;
    bool stale = false; /* the button went down before the passwords came */

    fs_btn_reset(&btn);

    while (true)
    {
        vTaskDelay(pdMS_TO_TICKS(FS_TICK_MS));
        tick++;

        if (s_sleeping)
        {
            /* asleep: the LED is dark and stays dark, a level read between
               two naps is no press. The wake is a restart */
            continue;
        }

        bool pressed = (gpio_get_level(FIRST_SETUP_BUTTON_GPIO) == 0);
        fs_btn_event_t ev = fs_btn_step(&btn, pressed, FS_TICK_MS);

        lock();

        first_setup_phase_t phase = s_phase;
        bool open_req = s_open_req;
        bool press_req = s_press_req;
        uint32_t left = fs_window_left_s(&s_window, now_s());

        s_press_req = false;
        unlock();

        /* a press confirms what the page sent BEFORE the finger went down:
           one that began earlier and ends now confirms nothing */
        if (ev == FS_BTN_PRESS && stale)
        {
            ev = FS_BTN_NONE;
        }

        stale = pressed && (stale || phase != FIRST_SETUP_PENDING);

        switch (phase)
        {
            case FIRST_SETUP_IDLE:
                if (ev == FS_BTN_HOLD || open_req)
                {
                    if (ev == FS_BTN_HOLD)
                    {
                        ESP_LOGI(TAG, "the button was held %u s",
                                 (unsigned)(FS_HOLD_MS / 1000u));
                    }

                    open_window();
                }
                break;

            case FIRST_SETUP_PENDING:
                if (ev == FS_BTN_PRESS || press_req)
                {
                    if (ev == FS_BTN_PRESS)
                    {
                        ESP_LOGI(TAG, "the button was pressed");
                    }

                    if (store())
                    {
                        ESP_LOGW(TAG, "the passwords are stored: the device "
                                 "restarts into normal use");
                        security_log_event(SECURITY_LOG_SETUP,
                                           SECURITY_LOG_VIA_DEVICE, "", "done");
                        stored_ticks = 0;
                    }

                    break;
                }

                window_check(left);
                break;

            case FIRST_SETUP_OPEN:
                window_check(left);
                break;

            case FIRST_SETUP_STORED:
                stored_ticks++;

                if (stored_ticks >= FS_STORED_HOLD_MS / FS_TICK_MS)
                {
                    restart(RESTART_TRACKER_PLANNED_REASON_CONFIG_APPLY,
                            RESTART_TRACKER_SOURCE_BUTTON);
                }
                break;

            default:
                break;
        }

        lock();
        phase = s_phase;
        unlock();
        led_for(phase, tick);

        if (tick % FS_MINUTE_TICKS == 0 && s_ops.minute != NULL)
        {
            s_ops.minute();
        }
    }
}
