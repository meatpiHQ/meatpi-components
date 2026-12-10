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
 * @file sleep_manager_nap.c
 * @brief The entry sequence, the board and the OBD chip through the naps:
 *        the ordered way down, the board's low-power state, and after
 *        every nap the check that the chip is still asleep, its re-sleep
 *        and the two fault codes (sleep_manager_chip.c has the verdicts).
 *        Moved out of sleep_manager.c on 2026-11-12 (the 700-line rule)
 *        with the fault codes; the entry sequence, the nap and the USB
 *        rail's release followed on 2026-12-01, when a client's requests
 *        came into the state task.
 */
#include <stdio.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_newlib.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "battery_monitor.h"
#include "dev_status_manager.h"
#include "event_manager.h"
#include "obd_chip.h"
#include "restart_tracker.h"

#include "sleep_manager_private.h"

static const char *TAG = "sleep_manager";

static sleep_manager_prepare_cb_t s_prepare_cb;

esp_err_t sleep_manager_set_prepare_cb(sleep_manager_prepare_cb_t cb)
{
    s_prepare_cb = cb;
    return ESP_OK;
}

/* Wall-clock ms for policy deadlines. NOT esp_log_timestamp(): manual
 * esp_light_sleep_start does NOT step the FreeRTOS tick (only the
 * esp_pm auto-sleep path does), so tick time crawls ~40x slow inside
 * the nap loop: a tick-based 1 s wake-stable window took ~80 s of
 * real time (2026-07-21 wake bug). esp_timer IS slept-time
 * compensated. */
uint32_t sm_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Every wake is a restart. The planned reason is what the next boot reports
 * (restart history, the web UI's "Last wake-up"): a voltage recovery, the
 * periodic check-in, a request's wake time and a short wake must be told
 * apart (meatpi 2026-09-07). The rule engine may be keeping an action for
 * this very wake: the restart waits for that change of its store to end.
 *
 * The lines of this pass (who asked for a short wake, why the unit wakes) sit
 * in the log task's queue, and a restart takes the queue with it: on
 * 2026-12-10 the line that names who asked for a short wake was on the
 * console and missing in the log ring the next boot reads, and the line of
 * this function was in neither. The log task gets SM_LOG_MOMENT_MS to write
 * them first (asleep nothing else wants the time). */
void sm_wake_reboot(const char *why, int reason)
{
    ESP_LOGI(TAG, "waking by reboot (%s)", why);
    vTaskDelay(pdMS_TO_TICKS(SM_LOG_MOMENT_MS));
    event_manager_before_restart();
    restart_tracker_restart((restart_tracker_planned_reason_t)reason,
                            RESTART_TRACKER_SOURCE_SLEEP_MODE, 0);
}

/* The sleep entry latches the USB rail's enable low with a pad hold
 * (sleep_manager_board_down), a wake is a reboot, and a hold outlives a reset.
 * The OBD sleep pin's hold is released at chip bring-up (obd_pin_wake());
 * this one never was: after the first wake the rail stayed off until the
 * next power cycle, every USB device on the connector unpowered, `usb vbus
 * 1` moving nothing and /api/usb still saying vbus on (bench 2026-10-05:
 * 89 mA awake after a wake against 165 mA after a power cycle; the switch
 * worth 76 mA after a power cycle and 0 after a wake). Give the pin back
 * before anyone drives it: released, the board's pull-up has the rail on,
 * as after a power-on, and usb_host_manager owns it from there. */
void sm_usb_rail_release(void)
{
    gpio_sleep_set_pull_mode(SM_USB_PWR_GPIO, GPIO_FLOATING);
    gpio_hold_dis(SM_USB_PWR_GPIO);
    gpio_reset_pin(SM_USB_PWR_GPIO);
}

/* The system clock before the first nap (issue #1127). In this build the wall
 * clock is a boot time + an offset + the high-resolution timer, and the offset
 * is read from the RTC slow counter: once at boot, then again at the end of
 * EVERY light sleep (esp_light_sleep_start()). That counter runs on the chip's
 * internal RC oscillator, and until the first nap nobody has read it: the
 * first nap turns the ticks of the whole uptime into time with the period
 * measured at boot, so the offset it takes carries the oscillator's error over
 * the whole uptime and the wall clock jumps by it, with nobody having set it
 * (bench 2026-12-10: 5.3 s after 8 minutes of uptime; the reporter's car: 2
 * hours after 2.2 days). A deep sleep and a restart settle this with
 * esp_sync_timekeeping_timers(), which moves the error into the boot time; a
 * light sleep does not. So the same here, once, with the offset read again
 * right behind it: the IDF call alone leaves the wall clock wrong by the error
 * until the first nap's end. Between the two calls the clock IS wrong by it:
 * the top priority keeps this core's tasks out of those microseconds. Not the
 * other core's: a task there that reads the clock right then gets the error
 * once (the IDF has no call that moves the boot time and the offset as one,
 * and its own nap end stores the offset in the same way). From here on every
 * nap finds a counter that was read 2 s ago, against a period measured at
 * that nap's entry. */
static void clock_settle(void)
{
    UBaseType_t prio = uxTaskPriorityGet(NULL);

    vTaskPrioritySet(NULL, configMAX_PRIORITIES - 1);
    esp_sync_timekeeping_timers();
    esp_set_time_from_rtc();
    vTaskPrioritySet(NULL, prio);
}

void sm_entry_sequence(float volts, const char *cause, uint32_t wake_after_s)
{
    /* a firmware update still running, the OBD chip's or the device's own
       image: waited for, bounded (sleep_manager_update.c) */
    sm_update_wait();

    ESP_LOGW(TAG, "entering sleep (%.2f V)", volts);
    /* rules get one shot BEFORE teardown */
    sm_events_entering(volts, cause, wake_after_s);
    vTaskDelay(pdMS_TO_TICKS(500)); /* let the dispatcher drain */

    dev_status_manager_clear(DEV_STATUS_BIT_AWAKE);
    dev_status_manager_set(DEV_STATUS_BIT_SLEEP);

    if (dev_status_manager_get() & DEV_STATUS_BIT_AUTOPID_ENABLED)
    {
        (void)dev_status_manager_wait_all(DEV_STATUS_BIT_AUTOPID_IDLE,
                                          pdMS_TO_TICKS(
                                              SM_AUTOPID_IDLE_MS));
    }

    if (s_prepare_cb != NULL)
    {
        s_prepare_cb(); /* main's ordered component stops */
    }

    sleep_manager_board_down();

    ESP_LOGI(TAG, "components down; napping (wake >= %.2f V)",
             sleep_settings_config()->wake_v);
    vTaskDelay(pdMS_TO_TICKS(1000));
    clock_settle(); /* last: the first nap is milliseconds away */
}

/* one 2 s light-sleep nap + OBD-still-asleep verification. No battery
 * reading is under way while the chip enters or leaves the nap: one in
 * flight on the other core deadlocks the entry, and the unit resets by the
 * interrupt watchdog (battery_monitor_adc_hold(), 2026-12-10). */
void sm_nap(uint32_t *naps, uint32_t *resleeps)
{
    esp_sleep_enable_timer_wakeup(SM_NAP_US);
    battery_monitor_adc_hold(true);
    esp_light_sleep_start();
    battery_monitor_adc_hold(false);
    (*naps)++;
    sm_nap_verify_chip(*naps, resleeps);
}

void sleep_manager_board_down(void)
{
    /* CAN transceiver to standby */
    gpio_set_direction(SM_CAN_STDBY_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(SM_CAN_STDBY_GPIO, 1);

    (void)obd_chip_sleep(true);

    /* keep the USB power rail off through the naps (legacy) */
    gpio_set_direction(SM_USB_PWR_GPIO, GPIO_MODE_OUTPUT_OD);
    gpio_set_level(SM_USB_PWR_GPIO, 0);
    gpio_sleep_set_pull_mode(SM_USB_PWR_GPIO, GPIO_PULLDOWN_ONLY);
    gpio_pulldown_en(SM_USB_PWR_GPIO);
    gpio_hold_en(SM_USB_PWR_GPIO);
}

void sm_nap_verify_chip(uint32_t nap, uint32_t *resleeps)
{
    /* zero = sm_chip_watch_init(): a sleep ends in a reboot, so the watch
       lives exactly as long as one sleep */
    static sm_chip_watch_t s_chip;
    char detail[48];

    /* READY reads ready = the chip is awake */
    sm_chip_verdict_t verdict = sm_chip_watch_feed(&s_chip, obd_chip_status_ok());

    if (verdict == SM_CHIP_ASLEEP)
    {
        return;
    }

    (*resleeps)++;

    if (verdict == SM_CHIP_GIVE_UP)
    {
        ESP_LOGE(TAG, "OBD chip will not sleep; recovery reboot");
        (void)dev_status_manager_fault_raise(
            SM_FAULT_CHIP_NO_SLEEP, "6 re-sleeps in a row failed: recovery reboot");
        restart_tracker_restart(RESTART_TRACKER_PLANNED_REASON_INTERNAL_RECOVERY,
                                RESTART_TRACKER_SOURCE_SLEEP_MODE, 0);
        return;
    }

    if (verdict == SM_CHIP_WOKE)
    {
        /* it had slept and is awake again, the sleep pin still low: a
           fault, latched until someone clears it (the wake's reboot throws
           the log and the counters away) */
        snprintf(detail, sizeof(detail), "awake at nap %lu after it had slept",
                 (unsigned long)nap);
        (void)dev_status_manager_fault_raise(SM_FAULT_CHIP_WOKE, detail);
    }

    ESP_LOGW(TAG, "OBD chip awake during sleep; re-sleeping (%u/%u)",
             (unsigned)s_chip.in_a_row, (unsigned)SM_RESLEEP_MAX);

    /* a reset by command FIRST: a chip mid-monitor (ATMA) ignores the sleep
       pin and the sleep word (`elm_monitor`, 2026-07-21). Legacy's re-sleep:
       a soft ATZ, STSLEEP0, the pin. Until 2026-11-12 a pulse on the reset
       line stood here: a chip that answers gets none any more (issue #1023,
       obd_chip's README). Not confirmed = the chip may have reset with its
       banner lost: its boot time, so the word finds it listening */
    if (obd_chip_soft_reset() != ESP_OK)
    {
        vTaskDelay(pdMS_TO_TICKS(SM_RESLEEP_BOOT_MS));
    }

    (void)obd_chip_sleep(true);
    vTaskDelay(pdMS_TO_TICKS(100));
}
