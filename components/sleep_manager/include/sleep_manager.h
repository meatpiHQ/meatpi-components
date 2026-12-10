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
 * @file sleep_manager.h
 * @brief WiCAN low-power manager (feature component): rewrite of
 *        legacy `sleep_mode.c` (TASK_sleep_manager.md).
 *
 * Model: battery voltage (from battery_monitor, this component owns
 * NO ADC) drives a pure policy ladder: NORMAL → LOW_VOLTAGE (below
 * sleep_voltage, a countdown of sleep_delay_min) → SLEEPING →
 * WAKE_PENDING (voltage recovered and stable) → **reboot**
 * (restart_tracker POWER_WAKE) rather than resume-in-place: every
 * manager restarts clean, the legacy-proven approach.
 *
 * SLEEPING = repeated LIGHT sleep with a 2 s timer wake (voltage still
 * sampled between naps; the timer wake doubles as meatpi's bench
 * failsafe: the device can never be stranded in a state only an
 * external signal can leave). Entry sequence: `sleep.entering` event →
 * wait for autopid idle → main's prepare callback (ordered component
 * stops, composition-root glue, so this component doesn't depend on
 * wifi/ble/mqtt/...) → CAN transceiver standby → OBD chip sleep
 * (the STSLEEP0 word, then the pin, since 2026-11-07; verified each nap,
 * ≤6 re-sleeps then recovery reboot; a re-sleep is the reset pulse, the
 * chip's 1.5 s boot, the word, the pin) → USB power rail held low.
 *
 * Boot-loop guard (legacy parity): ≥3 unexpected resets while the
 * battery reads below the error threshold forces sleep instead of
 * another crash lap. Critical floor (2026-10-01): a battery under
 * 11.90 V for 5 min (300 s since 2026-10-06, 120 s before) sleeps
 * regardless of the `enabled` setting and of a longer sleep delay; the
 * normal wake rules apply afterwards.
 *
 * Bench-safety (meatpi 2026-07-07): the state task arms only after a
 * 15 s boot grace period (a bootloop still leaves a flash window),
 * and all sleeping is timer-woken light sleep: no deep sleep, no
 * wake source that can silently never fire.
 *
 * Settings schema v3 (2026-10-01): `wake_mv` is a setting of its own
 * (12100..15000, default 13200; documents from v2 get sleep + 100 mV).
 * The applied wake threshold is never under sleep + 0.1 V.
 * Schema v4 (2026-10-01): `wake_delay_ms` (100..5000, default 500) is how
 * long the battery must stay above the wake voltage before the wake
 * reboot (was a fixed 1 s); older documents get the default.
 *
 * The countdown (2026-10-06): the status says which rule will put the
 * awake device to sleep first (the sleep delay, or the critical floor,
 * which overtakes a longer delay) and in how many seconds, so the UI can
 * count it down instead of the device going quiet on the user. The hold
 * (same day): the UI offers ten more minutes, three times per boot
 * (sleep_manager_hold(), `POST /api/sleep/hold`, `sleep hold`).
 *
 * A client's requests (Ali, 2026-12-01: Home Assistant and apps): keep the
 * device awake for a time (a lease over the sleep delay, 24 h at most a
 * request, renewed by its owner; the critical floor does not know it; the
 * car stays polled under the sleep voltage unless the request says no),
 * put it to sleep now, and put it to sleep with a wake time (10 s to 7
 * days). Runtime only, never saved. sleep_manager_keep_awake(),
 * sleep_manager_request_sleep(), `POST /api/sleep/keep_awake`,
 * `POST /api/sleep/now`, `sleep keep`, `sleep now`.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    SLEEP_MANAGER_NORMAL = 0,
    SLEEP_MANAGER_LOW_VOLTAGE,   /**< below threshold, countdown runs */
    SLEEP_MANAGER_SLEEPING,
    SLEEP_MANAGER_WAKE_PENDING,  /**< recovered, stability hold       */
} sleep_manager_state_t;

/** The rule that will put an awake device to sleep first (2026-10-06). */
typedef enum
{
    SLEEP_MANAGER_PENDING_NONE = 0,
    SLEEP_MANAGER_PENDING_DELAY,    /**< under sleep_v: the sleep delay runs   */
    SLEEP_MANAGER_PENDING_CRITICAL, /**< under the critical floor: fixed delay */
    SLEEP_MANAGER_PENDING_REQUEST,  /**< a client asked for it (2026-12-01): the
                                         entry follows within seconds           */
} sleep_manager_pending_t;

/** Room for who asked (sleep_manager_keep_awake(), _request_sleep()). */
#define SLEEP_MANAGER_BY_LEN 24

typedef struct
{
    bool                  enabled;
    sleep_manager_state_t state;
    float                 voltage;      /**< latest battery reading   */
    float                 sleep_v;      /**< boot-applied threshold   */
    float                 wake_v;       /**< boot-applied wake (v3 setting, >= sleep + 0.1) */
    uint32_t              naps;         /**< light-sleep cycles       */
    uint32_t              chip_resleeps;/**< OBD re-sleep retries     */
    sleep_manager_pending_t pending;    /**< what sleeps it first     */
    uint32_t              sleep_in_s;   /**< seconds to that entry (0 with none) */
    float                 critical_v;   /**< the critical floor (fixed) */
    uint32_t              critical_s;   /**< the floor's fixed delay  */
    uint32_t              hold_s;       /**< seconds left of a hold (0: none) */
    uint8_t               holds_left;   /**< holds still allowed this boot */
    uint8_t               holds_max;    /**< the cap per boot (3)      */
    uint32_t              activity_s;   /**< seconds left of the extension a
                                             log read gave (0: none) */
    const char           *activity_why; /**< what gave it (2026-11-08): "log"
                                             (a log read), "chip_update"
                                             (the OBD chip firmware update)
                                             or "fw_update" (the device's
                                             own image, 2026-11-21); ""
                                             while activity_s is 0 */
    /* a client's requests (2026-12-01) */
    uint32_t              keep_awake_s; /**< seconds left of a keep-awake
                                             lease (0: none) */
    bool                  keep_awake_poll; /**< that lease keeps the car
                                             polled under the sleep voltage
                                             (false with none) */
    char                  keep_awake_by[SLEEP_MANAGER_BY_LEN]; /**< who asked
                                             for it ("" with none) */
    uint32_t              wake_after_s; /**< the wake time of a sleep that was
                                             asked for and is pending or under
                                             way (0: none, or by voltage only) */
    char                  request_by[SLEEP_MANAGER_BY_LEN]; /**< who asked for
                                             that sleep ("" with none) */
    const char           *entering;     /**< "" while awake; once the entry
                                             sequence has begun, why: "delay",
                                             "critical", "request", "guard"
                                             (the boot-loop guard) or "test" */
    /* the short wake and the battery alerts (2026-12-10) */
    bool                  short_wake;   /**< awake only to send something: no
                                             countdown, back to sleep once
                                             that is out */
    uint32_t              short_wake_s; /**< ... within this many seconds */
    uint16_t              alert_wakes;  /**< short wakes since the unit last
                                             fell asleep in the ordinary way */
    bool                  battery_low;  /**< the low-battery warning was given
                                             and the battery has not recovered */
    float                 battery_low_v;/**< its level (0: the warning is off) */
    float                 low_last_v;   /**< the reading at the last warning
                                             since power was applied (0: none) */
    int64_t               low_last_time;/**< when that was, epoch s (0: none,
                                             or no clock yet) */
    bool                  protect;      /**< the battery protection acted (the
                                             floor) and the battery has not
                                             been back at the wake voltage */
    float                 protect_v;    /**< the reading at that moment (0: never) */
    int64_t               protect_time; /**< when, epoch s (0: never, or the
                                             clock was not set) */
    uint32_t              protect_count;/**< how often since the first start */
} sleep_manager_status_t;

/* ---- the short wake and the battery alerts (2026-12-10) -------------------- */

/** What a wake that is asked for is for. */
#define SLEEP_MANAGER_WAKE_NET 0x01u    /**< the network: something is to be sent */
#define SLEEP_MANAGER_WAKE_CAR 0x02u    /**< the car: a request goes to the bus   */

/**
 * Ask the sleeping unit for a short wake: a restart (planned reason
 * `alert_wake`) after which it stays up only until what was to be sent is
 * out, 45 s at most, and goes back into the sleep it left. The first wake
 * of a sleep comes at once, the next ones `wake_gap_min` apart.
 * @return ESP_OK a wake will come; ESP_ERR_NOT_ALLOWED the battery forbids
 *         it (at or under the floor, or under `car_wake_mv` for a wake that
 *         was for the car alone); ESP_ERR_INVALID_STATE the unit is not
 *         asleep; ESP_ERR_INVALID_ARG no or unknown flags. Any task.
 */
esp_err_t sleep_manager_wake_request(uint32_t flags, const char *by);

/** True from the boot of a short wake until the unit sleeps again or the
 *  wake becomes a normal one (the battery is back, a client asked to stay
 *  awake). AutoPID's poller stays off the bus while it is. Any task. */
bool sleep_manager_short_wake(void);

typedef enum
{
    SLEEP_MANAGER_ALERT_LOW = 0,    /**< under the user's level (`batt_alert_mv`) */
    SLEEP_MANAGER_ALERT_PROTECT,    /**< the battery protection acted (the floor) */
} sleep_manager_alert_kind_t;

typedef struct
{
    sleep_manager_alert_kind_t kind;
    float   volts;      /**< the reading when it happened */
    float   level;      /**< the level it fell under */
    int64_t time;       /**< when, epoch s. The unit had no clock then:
                             the first time it had one afterwards (0: it
                             still has none) */
    bool    recovered;  /**< the battery has recovered since: the alert is
                             handed out late (nothing could take it at the
                             time) and no longer stands */
    uint32_t seq;       /**< another number for every new alert of a kind
                             (within one boot): the hook's own bookkeeping */
} sleep_manager_alert_t;

/** The built-in alerts' way out, the composition's (it knows what is set
 *  up). Both run in the sleep task and must not block. */
typedef struct
{
    /** Something is set up that would take an alert (a broker, Home
     *  Assistant): only then does the unit wake to send one. */
    bool (*has_destination)(void);
    /** Hand one alert out. Awake only, once a second until it returns true
     *  = every destination that is set up has it. An alert nothing took is
     *  kept, across sleeps and after the battery has recovered. @p progress
     *  is one byte of the hook's own, kept with the alert across restarts
     *  and zero at a new alert: a hook with two destinations notes there
     *  which one has the alert, so that a later try does not hand it to
     *  that one again. */
    bool (*send)(const sleep_manager_alert_t *alert, uint8_t *progress);
} sleep_manager_wake_hooks_t;

/** Boot context, before sleep_manager_start(). The struct is copied. */
esp_err_t sleep_manager_set_wake_hooks(const sleep_manager_wake_hooks_t *hooks);

/** Ordered shutdown glue the composition root provides (stop radios,
 *  loggers, tunnels... in main's dependency order). Runs in the sleep
 *  task right before the hardware is powered down. */
typedef void (*sleep_manager_prepare_cb_t)(void);

/** Register descriptors (settings/log/events). No hardware access. */
esp_err_t sleep_manager_init(void);

/** Create the state task when enabled (15 s boot grace first). */
esp_err_t sleep_manager_start(void);

/** Park the state task (no more sleep entries; never wakes hardware). */
esp_err_t sleep_manager_stop(void);

esp_err_t sleep_manager_status(sleep_manager_status_t *out);

/** Composition-root glue (ONE callback, main wires it). */
esp_err_t sleep_manager_set_prepare_cb(sleep_manager_prepare_cb_t cb);

/** Keep the device awake for @p minutes more (1..30) on a person's request
 *  (Ali, 2026-10-06): the sleep delay and the critical floor both move out
 *  to now + minutes where that is later. Runtime only, never saved, three
 *  per boot. ESP_ERR_INVALID_ARG out of range, ESP_ERR_INVALID_STATE when
 *  nothing is counting (healthy battery, or asleep), ESP_ERR_NOT_ALLOWED
 *  past the third. */
esp_err_t sleep_manager_hold(uint32_t minutes);

/** Keep the device awake for @p seconds from now (1..86400) on a client's
 *  request (Ali, 2026-12-01: Home Assistant, an app). A lease: while it runs
 *  the sleep delay does not put the device to sleep (the entry waits for the
 *  later of the two), it may be asked for at any time, also on a healthy
 *  battery, it ends by itself, and a new call replaces it (the owner renews
 *  it). The critical floor and the boot-loop guard do not know it: a battery
 *  that low sleeps the device all the same. Runtime only, never saved.
 *  @p by: who asks, for the log and the status (NULL = not said).
 *  @p poll (Ali, 2026-12-01: optional, on by default in the routes): the car
 *  stays polled while the lease runs. AutoPID pauses its requests under the
 *  sleep voltage so a parked car's ECUs are not kept awake; a device that is
 *  kept awake for its values (a charging session) would then stay awake and
 *  bring none. false: awake only, the pause as the settings have it.
 *  ESP_ERR_INVALID_ARG out of range, ESP_ERR_INVALID_STATE before the start
 *  or asleep, ESP_ERR_NOT_ALLOWED while a sleep that was asked for is about
 *  to begin. */
esp_err_t sleep_manager_keep_awake(uint32_t seconds, const char *by, bool poll);

/** End a keep-awake lease now (ESP_OK with none running too). */
esp_err_t sleep_manager_keep_awake_end(void);

/** True while a keep-awake lease runs that keeps the car polled. For
 *  AutoPID's poller, once a pass: no lock, one byte read. */
bool sleep_manager_keep_awake_polls(void);

/** Put the device to sleep on a client's request (Ali, 2026-12-01), whatever
 *  the `enabled` setting says; the entry begins a few seconds later, so the
 *  caller's answer and the last push to Home Assistant get out. @p
 *  wake_after_s 0: it wakes by the voltage rule. 10..604800 (7 days): it
 *  wakes after that time (counted from the entry; not while the battery is
 *  under the critical floor), or earlier by the voltage rule. That rule needs
 *  the battery to have been under the wake voltage first, so a request made
 *  with the engine running does not wake at once. A keep-awake lease ends
 *  with it. @p by: who asks (NULL = not said).
 *  ESP_ERR_INVALID_ARG out of range, ESP_ERR_INVALID_STATE before the start
 *  or asleep, ESP_ERR_NOT_ALLOWED without a wake time while the battery is
 *  not under the wake voltage (nothing would wake the device),
 *  ESP_ERR_NOT_FINISHED while firmware is being written (the OBD chip's, the
 *  device's own image, an ECU). */
esp_err_t sleep_manager_request_sleep(uint32_t wake_after_s, const char *by);

/** Something is reading the device's log (the Home Assistant backfill after
 *  a drive, the dashboard's history; the composition root wires
 *  data_logger's reader hook here, 2026-11-06): a counting device stays
 *  awake @p seconds more from now where that is later than its deadline,
 *  but never longer than 10 minutes past the first such read of the
 *  countdown. Runtime only, counts against nothing. ESP_ERR_INVALID_ARG out
 *  of 1..600, ESP_ERR_INVALID_STATE when nothing counts. */
esp_err_t sleep_manager_activity(uint32_t seconds);

/** Another firmware writer (2026-11-27: the script engine's ECU flash):
 *  @p fn returns a short reason while it must not be put to sleep, NULL
 *  otherwise. Treated like the device's own firmware update: a running
 *  countdown is held away, and the entry sequence waits for it, both
 *  within the same bounds. One check; NULL removes it. */
void sleep_manager_set_busy_check(const char *(*fn)(void));

/** Force a sleep entry for the bench: enters the full sequence, then
 *  auto-reboots after @p wake_after_s regardless of voltage (so a
 *  USB-powered bench unit always comes back). */
esp_err_t sleep_manager_test_sleep(uint32_t wake_after_s);

/** The board-level half of the sleep entry, on its own: CAN transceiver to
 *  standby, OBD chip's sleep pin, USB power rail off and held. Pins only:
 *  it needs no init, no settings and no task, so the composition root's
 *  crash park can call it from a boot that started nothing (one copy of
 *  the sequence, the sleep entry calls it too). A restart undoes it the
 *  way a wake does. */
void sleep_manager_board_down(void);

/** Optional /api/sleep route (§9.1; main wires it). */
esp_err_t sleep_manager_register_http(void);

/** `sleep` CLI; registered internally on the settings apply. */
esp_err_t sleep_manager_register_cli(void);

#ifdef __cplusplus
}
#endif
