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
 */
#include "ble_manager_private.h"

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
    uint16_t before = 0;

    taskENTER_CRITICAL(&s_mux);
    in_play = s_in_play;
    s_in_play = false;

    if (in_play && secured)
    {
        before = blm_pg_fails(&s_pg);
        blm_pg_ok(&s_pg);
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
