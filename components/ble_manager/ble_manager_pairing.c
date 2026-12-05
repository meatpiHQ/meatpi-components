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
 * @file ble_manager_pairing.c
 * @brief The pairing guard at run time (2026-12-04, the EU cybersecurity
 *        list's item A7): the record that outlives a restart, the lock,
 *        the log lines. The rule itself is pure (ble_manager_pairguard.c).
 *
 *        The backend reports three moments: the passkey went into play for
 *        a pairing (blm_pair_on_started), that pairing ended
 *        (blm_pair_on_result), the link ended (blm_pair_on_link_down). A
 *        pairing with the passkey in play that does not end in a secured
 *        link is one failure, whatever ended it: a wrong passkey, a peer
 *        that gave up, a timeout, the link dropped. Before it puts the
 *        passkey into play the backend asks blm_pair_waiting().
 *
 *        Callers: the Bluetooth host task (the events), esp_timer's task
 *        (the security request), the web server's task (the state and the
 *        owner's reset). The state is a handful of words under a spinlock;
 *        nothing is logged while it is held.
 *
 *        The pairing window (2026-12-05) lives here too, under the same
 *        lock: whether a new pairing is heard at all. Its rule is pure as
 *        well (ble_manager_pairguard.c). Callers on top of the three
 *        above: the task that starts the stack, and whoever opens pairing
 *        for the owner (the web server's task, the button's task).
 */
#include "ble_manager_private.h"

#include <stdio.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "security_log.h"

static const char *TAG = "ble_manager";

/* RTC slow memory: kept over a restart and a sleep, random after a
   power-on (the record checks itself). A stranger in radio range cannot
   cut the unit's supply, and a restart must not hand out a fresh row of
   free tries: a parked car's unit wakes and sleeps all night. */
static RTC_NOINIT_ATTR blm_pg_record_t s_record;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; /* internal: spinlock */
static blm_pg_t s_pg EXT_RAM_BSS_ATTR;
static bool s_ready EXT_RAM_BSS_ATTR;       /* blm_pair_boot ran */
static bool s_in_play EXT_RAM_BSS_ATTR;     /* the passkey is in play for a pairing */
static uint32_t s_refused EXT_RAM_BSS_ATTR; /* turned away since boot (the log) */

static blm_pw_t s_pw EXT_RAM_BSS_ATTR;      /* the pairing window */
static bool s_pw_ready EXT_RAM_BSS_ATTR;    /* blm_pair_window_boot ran */
static uint32_t s_closed EXT_RAM_BSS_ATTR;  /* turned away at the closed window
                                               since boot (the log) */
static esp_timer_handle_t s_pw_timer;       /* ends an opening that has an end */
static ble_manager_pairing_cb_t s_pw_cb;    /* the one listener (the LED) */

static uint32_t now_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

/** A line for the 1st to 5th, then for every power of two (standard,
 *  section 10: a client that keeps trying must not fill the log). */
static bool worth_a_line(uint32_t count)
{
    return count <= 5 || (count & (count - 1)) == 0;
}

static void window_over(void); /* below: the pairing window */

void blm_pair_boot(uint32_t passkey)
{
    uint16_t fails;
    uint32_t left;

    taskENTER_CRITICAL(&s_mux);
    blm_pg_init(&s_pg, &s_record, passkey, now_s());
    s_ready = true;
    s_in_play = false;
    fails = blm_pg_fails(&s_pg);
    left = blm_pg_left(&s_pg, now_s());
    taskEXIT_CRITICAL(&s_mux);

    if (fails > 0)
    {
        ESP_LOGW(TAG, "%u failed pairings in a row are kept from before the "
                 "restart; a new pairing is heard in %lu s (a paired phone "
                 "connects as before)", (unsigned)fails, (unsigned long)left);
    }
}

bool blm_pair_waiting(uint32_t *left_s)
{
    uint32_t left = 0;

    taskENTER_CRITICAL(&s_mux);

    if (s_ready)
    {
        left = blm_pg_left(&s_pg, now_s());
    }

    taskEXIT_CRITICAL(&s_mux);

    if (left_s != NULL)
    {
        *left_s = left;
    }

    return left > 0;
}

void blm_pair_on_started(void)
{
    taskENTER_CRITICAL(&s_mux);
    s_in_play = s_ready;
    taskEXIT_CRITICAL(&s_mux);
}

static void pairing_failed(const char *how)
{
    uint16_t fails;
    uint32_t wait;

    taskENTER_CRITICAL(&s_mux);
    wait = blm_pg_fail(&s_pg, now_s());
    fails = blm_pg_fails(&s_pg);
    taskEXIT_CRITICAL(&s_mux);
    security_log_event(SECURITY_LOG_BLE_PAIR_FAILED, SECURITY_LOG_VIA_BLE, "",
                       how);

    if (wait > 0)
    {
        ESP_LOGW(TAG, "a pairing %s: %u failed in a row, the next pairing is "
                 "heard in %lu s (a paired phone connects as before)", how,
                 (unsigned)fails, (unsigned long)wait);
    }
    else
    {
        ESP_LOGW(TAG, "a pairing %s: %u failed in a row", how, (unsigned)fails);
    }
}

void blm_pair_on_result(bool secured)
{
    bool in_play;
    bool used_up = false;
    uint16_t before = 0;

    taskENTER_CRITICAL(&s_mux);
    in_play = s_in_play;
    s_in_play = false;

    if (in_play && secured)
    {
        before = blm_pg_fails(&s_pg);
        blm_pg_ok(&s_pg);
        /* one phone an opening of the pairing window */
        used_up = s_pw_ready && blm_pw_on_paired(&s_pw);
    }

    taskEXIT_CRITICAL(&s_mux);

    if (!in_play)
    {
        return;
    }

    if (!secured)
    {
        pairing_failed("did not succeed");
        return;
    }

    security_log_event(SECURITY_LOG_BLE_PAIRED, SECURITY_LOG_VIA_BLE, "", "");

    if (used_up)
    {
        ESP_LOGI(TAG, "a phone paired: pairing is closed again (one phone an "
                 "opening)");
        window_over();
    }

    if (before > 0)
    {
        ESP_LOGI(TAG, "a pairing succeeded: the %u failed before it are "
                 "forgotten", (unsigned)before);
    }
}

void blm_pair_on_link_down(void)
{
    bool in_play;

    taskENTER_CRITICAL(&s_mux);
    in_play = s_in_play;
    s_in_play = false;
    taskEXIT_CRITICAL(&s_mux);

    if (in_play)
    {
        pairing_failed("ended with the link");
    }
}

void blm_pair_on_refused(void)
{
    uint16_t fails = 0;
    uint32_t left = 0;
    uint32_t count;

    taskENTER_CRITICAL(&s_mux);
    count = ++s_refused;

    if (s_ready)
    {
        fails = blm_pg_fails(&s_pg);
        left = blm_pg_left(&s_pg, now_s());
    }

    taskEXIT_CRITICAL(&s_mux);
    security_log_event(SECURITY_LOG_BLE_PAIR_FAILED, SECURITY_LOG_VIA_BLE, "",
                       "turned away");

    if (worth_a_line(count))
    {
        ESP_LOGW(TAG, "a pairing was turned away: %u failed in a row, the next "
                 "one is heard in %lu s (%lu turned away since boot)",
                 (unsigned)fails, (unsigned long)left, (unsigned long)count);
    }
}

void blm_pair_reset(void)
{
    uint16_t fails = 0;

    taskENTER_CRITICAL(&s_mux);

    if (s_ready)
    {
        fails = blm_pg_fails(&s_pg);
        blm_pg_ok(&s_pg);
    }

    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "the pairing wait was lifted by the owner (%u failed "
             "pairings forgotten)", (unsigned)fails);
}

void blm_pair_status(uint16_t *fails, uint32_t *left_s)
{
    uint16_t f = 0;
    uint32_t left = 0;

    taskENTER_CRITICAL(&s_mux);

    if (s_ready)
    {
        left = blm_pg_left(&s_pg, now_s());
        f = blm_pg_fails(&s_pg);
    }

    taskEXIT_CRITICAL(&s_mux);

    if (fails != NULL)
    {
        *fails = f;
    }

    if (left_s != NULL)
    {
        *left_s = left;
    }
}

/* ---- the pairing window --------------------------------------------------------- */

static security_log_via_t via_of(ble_manager_pairing_by_t by)
{
    switch (by)
    {
        case BLE_MANAGER_PAIRING_BY_PAGE:    return SECURITY_LOG_VIA_HTTP;
        case BLE_MANAGER_PAIRING_BY_CONSOLE: return SECURITY_LOG_VIA_CONSOLE;
        case BLE_MANAGER_PAIRING_BY_BUTTON:  return SECURITY_LOG_VIA_BUTTON;
        default:                             return SECURITY_LOG_VIA_DEVICE;
    }
}

static const char *by_words(ble_manager_pairing_by_t by)
{
    switch (by)
    {
        case BLE_MANAGER_PAIRING_BY_PAGE:    return "the page";
        case BLE_MANAGER_PAIRING_BY_CONSOLE: return "the console";
        case BLE_MANAGER_PAIRING_BY_BUTTON:  return "the button";
        default:                             return "the firmware";
    }
}

esp_err_t ble_manager_set_pairing_cb(ble_manager_pairing_cb_t cb)
{
    s_pw_cb = cb;
    return ESP_OK;
}

/** An opening with an end began: its timer, and the listener. */
static void window_began(uint32_t lasts)
{
    ble_manager_pairing_cb_t cb = s_pw_cb;

    if (s_pw_timer != NULL)
    {
        (void)esp_timer_stop(s_pw_timer); /* an opening that was on starts again */
        (void)esp_timer_start_once(s_pw_timer, (uint64_t)lasts * 1000000ULL);
    }

    if (cb != NULL)
    {
        cb(true);
    }
}

/** An opening with an end is over, whatever ended it. */
static void window_over(void)
{
    ble_manager_pairing_cb_t cb = s_pw_cb;

    if (s_pw_timer != NULL)
    {
        (void)esp_timer_stop(s_pw_timer);
    }

    if (cb != NULL)
    {
        cb(false);
    }
}

/* esp_timer's task: the opening's time is over */
static void window_timer(void *arg)
{
    bool open;

    (void)arg;
    taskENTER_CRITICAL(&s_mux);
    open = blm_pw_is_open(&s_pw, now_s()); /* ends the opening */
    taskEXIT_CRITICAL(&s_mux);

    if (!open)
    {
        ESP_LOGI(TAG, "pairing is closed again (its time is over)");
        window_over();
    }
}

void blm_pair_window_boot(uint32_t window_s, bool open, const char *why)
{
    bool first;
    uint32_t lasts = 0;

    if (s_pw_timer == NULL && window_s != 0)
    {
        const esp_timer_create_args_t args =
            { .callback = window_timer, .name = "ble_pairing" };

        if (esp_timer_create(&args, &s_pw_timer) != ESP_OK)
        {
            /* the opening still ends: the next question about it ends it */
            ESP_LOGW(TAG, "no timer for the pairing window: the LED may show "
                     "an opening that is over");
            s_pw_timer = NULL;
        }
    }

    taskENTER_CRITICAL(&s_mux);
    first = !s_pw_ready;

    if (first)
    {
        blm_pw_init(&s_pw, window_s);
        s_pw_ready = true;

        if (open)
        {
            lasts = blm_pw_open(&s_pw, now_s());
        }
    }

    taskEXIT_CRITICAL(&s_mux);

    if (!first)
    {
        return; /* a stop and a start of the stack: the window stays as it is */
    }

    if (!open)
    {
        ESP_LOGI(TAG, "pairing is closed: a paired phone connects as before, a "
                 "new one pairs once pairing is opened (the Bluetooth "
                 "settings, or a short press of the button)");
    }
    else if (lasts == 0)
    {
        ESP_LOGI(TAG, "pairing is open, with no end (no pairing window)");
    }
    else
    {
        /* the owner's change opened it: filed as the device's own doing */
        security_log_event(SECURITY_LOG_BLE_PAIRING, SECURITY_LOG_VIA_DEVICE, "",
                           why);
        ESP_LOGI(TAG, "pairing is open for %lu s (%s)", (unsigned long)lasts, why);
        window_began(lasts);
    }
}

uint32_t blm_pair_window_open(ble_manager_pairing_by_t by, const char *who)
{
    char what[SECURITY_LOG_DETAIL_LEN];
    uint32_t lasts = 0;

    taskENTER_CRITICAL(&s_mux);

    if (s_pw_ready)
    {
        lasts = blm_pw_open(&s_pw, now_s());
    }

    taskEXIT_CRITICAL(&s_mux);

    if (lasts == 0)
    {
        snprintf(what, sizeof(what), "no end");
    }
    else
    {
        snprintf(what, sizeof(what), "%lu min", (unsigned long)((lasts + 59) / 60));
    }

    security_log_event(SECURITY_LOG_BLE_PAIRING, via_of(by), who != NULL ? who : "",
                       what);
    ESP_LOGI(TAG, "pairing was opened by %s (%s): a new phone can pair with "
             "the passkey", by_words(by), what);

    if (lasts != 0)
    {
        window_began(lasts);
    }

    return lasts;
}

void blm_pair_window_close(void)
{
    bool was = false;
    bool had_end = false;

    taskENTER_CRITICAL(&s_mux);

    if (s_pw_ready)
    {
        was = blm_pw_is_open(&s_pw, now_s());
        had_end = s_pw.window_s != 0;
        blm_pw_close(&s_pw);
    }

    taskEXIT_CRITICAL(&s_mux);

    if (was)
    {
        ESP_LOGI(TAG, "pairing was closed");

        if (had_end)
        {
            window_over();
        }
    }
}

bool blm_pair_window_is_open(uint32_t *left_s)
{
    bool open = false;
    uint32_t left = 0;

    taskENTER_CRITICAL(&s_mux);

    if (s_pw_ready)
    {
        open = blm_pw_is_open(&s_pw, now_s());
        left = blm_pw_left(&s_pw, now_s());
    }

    taskEXIT_CRITICAL(&s_mux);

    if (left_s != NULL)
    {
        *left_s = left;
    }

    return open;
}

uint32_t blm_pair_window_s(void)
{
    uint32_t window_s;

    taskENTER_CRITICAL(&s_mux);
    window_s = s_pw_ready ? s_pw.window_s : 0;
    taskEXIT_CRITICAL(&s_mux);
    return window_s;
}

void blm_pair_on_closed(void)
{
    uint32_t count;

    taskENTER_CRITICAL(&s_mux);
    count = ++s_closed;
    taskEXIT_CRITICAL(&s_mux);
    security_log_event(SECURITY_LOG_BLE_PAIR_FAILED, SECURITY_LOG_VIA_BLE, "",
                       "pairing is closed");

    if (worth_a_line(count))
    {
        ESP_LOGW(TAG, "a pairing was turned away: pairing is closed (%lu since "
                 "boot). The owner opens it on the Bluetooth settings or with "
                 "a short press of the button", (unsigned long)count);
    }
}
