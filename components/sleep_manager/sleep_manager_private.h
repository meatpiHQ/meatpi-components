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
 * @file sleep_manager_private.h
 * @brief Internals: the PURE policy ladder and the PURE watch on the OBD
 *        chip through the naps (both host-tested) + glue hooks.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sleep_manager.h"

/* legacy-carried constants */
#define SM_WAKE_DELTA_V     0.1f     /* minimum wake_v - sleep_v band  */
#define SM_CRITICAL_V       11.90f   /* below: no periodic wakeups, and the floor */
#define SM_CRITICAL_HYST_V  0.05f    /* the floor's timer resets above V + this */
/* the floor: this long under V = sleep. 5 min (Ali, 2026-10-06): the 2 min of
 * 2026-10-01 put a default device to sleep in the middle of a Quick Setup on
 * an 11.6 V supply, ahead of its own 5 min sleep delay */
#define SM_CRITICAL_DELAY_MS 300000u
#define SM_ERROR_V          12.10f   /* boot-loop guard voltage gate   */
#define SM_WAKE_DELAY_MS    500u     /* default wake_delay_ms (v4)     */
#define SM_BOOT_GRACE_MS    15000u   /* meatpi: flash window on loops  */
#define SM_NAP_US           (2u * 1000u * 1000u)
#define SM_RESLEEP_MAX      6        /* OBD re-sleeps before recovery  */
#define SM_RESLEEP_BOOT_MS  1500u    /* the chip's boot, waited when the
                                        re-sleep's reset by command was not
                                        confirmed, then the sleep word    */
#define SM_AUTOPID_IDLE_MS  20000u

/* ---- sleep_manager_chip.c: PURE (host-tested) ------------------------------
 * What the naps see of the OBD chip, and which of it is a fault
 * (2026-11-12). The two codes are latched by dev_status_manager and stay
 * until they are cleared by hand (`faults -c`, POST /api/faults/clear). */

/** The chip was asleep and a later nap found it awake, the sleep pin low. */
#define SM_FAULT_CHIP_WOKE     "obd_chip_woke"
/** SM_RESLEEP_MAX re-sleeps in a row failed: the recovery reboot follows. */
#define SM_FAULT_CHIP_NO_SLEEP "obd_chip_no_sleep"

typedef struct
{
    bool     slept;    /* a nap of this sleep found the chip asleep          */
    uint8_t  in_a_row; /* naps in a row that found it awake                  */
    uint32_t wakes;    /* times it was found awake AFTER it had slept        */
} sm_chip_watch_t;

typedef enum
{
    SM_CHIP_ASLEEP = 0, /* as it should be                                   */
    SM_CHIP_RESLEEP,    /* awake, and not a new fault: it never slept in
                           this sleep yet, or this wake is flagged already;
                           put it back                                       */
    SM_CHIP_WOKE,       /* awake after it had slept: put it back and latch
                           SM_FAULT_CHIP_WOKE                                */
    SM_CHIP_GIVE_UP,    /* awake behind SM_RESLEEP_MAX re-sleeps in a row:
                           latch SM_FAULT_CHIP_NO_SLEEP, recovery reboot     */
} sm_chip_verdict_t;

void sm_chip_watch_init(sm_chip_watch_t *w);

/** One nap's reading of READY, @p awake = the chip reads ready. */
sm_chip_verdict_t sm_chip_watch_feed(sm_chip_watch_t *w, bool awake);

/* ---- sleep_manager_policy.c: PURE (host-tested) -------------------------- */

typedef enum
{
    SM_ACT_NONE = 0,
    SM_ACT_ENTER_SLEEP,     /* run the shutdown sequence, start napping */
    SM_ACT_WAKE_REBOOT,     /* voltage recovered: POWER_WAKE reboot     */
    SM_ACT_PERIODIC_WAKE,   /* periodic check-in: POWER_WAKE reboot     */
    SM_ACT_TIMED_WAKE,      /* the wake time a requested sleep gave:
                               TIMER_WAKE reboot (2026-12-01)            */
} sm_action_t;

/* ---- the short wake and the battery alerts (2026-12-10) ------------------- */
#define SM_ALERT_HOLD_MS      60000u /* under the level this long = low      */
#define SM_ALERT_REARM_V      0.30f  /* above the level by this = recovered  */
#define SM_SHORT_WAKE_MIN_MS  5000u  /* everything has started by then       */
#define SM_SHORT_WAKE_MAX_MS  45000u /* awake only to send: never longer     */
#define SM_LAST_WORD_MS       10000u /* after the protection's notice: a wake
                                        may be asked for under the floor     */
#define SM_ALERT_ASKS_MAX     3      /* wakes spent on one built-in alert    */
#define SM_ASLEEP_WORK_MAX_MS 500u   /* the rule engine's time between naps  */
#define SM_LOG_MOMENT_MS      20u    /* the log task's time before a wake's
                                        restart                              */

typedef struct
{
    float    sleep_v;
    float    wake_v;
    uint32_t wake_hold_ms;   /* recovery must hold this long (v4 setting) */
    uint32_t delay_ms;       /* LOW_VOLTAGE countdown                  */
    bool     periodic;
    uint32_t interval_ms;    /* periodic check-in while SLEEPING       */
    /* v5 (2026-12-10) */
    bool     alert;          /* "Warn me when the battery is low"      */
    float    alert_v;        /* its level                              */
    float    car_v;          /* no wake for the car under this         */
    uint32_t gap_ms;         /* between two short wakes of a sleep     */
} sm_cfg_t;

typedef struct
{
    sleep_manager_state_t state;
    uint32_t              t_low;      /* LOW_VOLTAGE deadline          */
    uint32_t              t_stable;   /* WAKE_PENDING deadline         */
    uint32_t              t_periodic; /* next periodic check-in        */
    /* a client's requests (2026-12-01), "A client's requests" below */
    bool                  keep;       /* a keep-awake lease runs       */
    uint32_t              t_keep;     /* its end                       */
    bool                  keep_poll;  /* it keeps the car polled too   */
    bool                  timed;      /* this sleep has a wake time    */
    uint32_t              t_wake;     /* that wake time                */
    bool                  volt_armed; /* a wake by voltage is armed:
                                         false only in a requested sleep
                                         that began with the battery not
                                         under the wake voltage, until it
                                         has dropped under it           */
} sm_policy_t;

void sm_policy_init(sm_policy_t *p);

/* A CLIENT'S REQUESTS (Ali, 2026-12-01: Home Assistant and apps keep the
 * device awake, put it to sleep, and put it to sleep with a wake time).
 * Runtime only, never saved; a restart drops all of it.
 *
 * KEEP AWAKE is a lease: while it runs the ladder's sleep delay does not
 * put the device to sleep (the entry waits for the later of the delay and
 * the lease's end). It may be set at any time, also on a healthy battery,
 * ends by itself, and its owner renews it. The critical floor does not
 * know it: a battery under SM_CRITICAL_V still sleeps the device (Ali:
 * "low battery always wins"), and so does the boot-loop guard. A lease
 * keeps the car polled as well unless its owner says no (Ali, "optional,
 * on by default"): AutoPID's pause under the sleep voltage waits for the
 * lease's end (sm_keep_polls(), sleep_manager_keep_awake_polls()). Awake
 * and silent is what a download wants, not what a charging session wants.
 *
 * A REQUESTED SLEEP goes straight to SLEEPING. With a wake time it wakes
 * by that timer (not while the battery is under the critical floor, the
 * periodic check-in's rule) or earlier by the voltage rule. The voltage
 * rule needs the battery to have been under the wake voltage first: a
 * request made with the engine running or on a charger would wake at once
 * otherwise. "Under" = at least SM_WAKE_DELTA_V under it, so a reading at
 * the threshold does not arm and wake in turns. A request without a wake
 * time is refused while that wake is not armed (Ali): it would leave the
 * device asleep on a steady supply with a power cut as the only way back. */
#define SM_KEEP_MIN_S        1u
#define SM_KEEP_MAX_S        86400u   /* 24 h a request (Ali)             */
#define SM_WAKE_AFTER_MIN_S  10u
#define SM_WAKE_AFTER_MAX_S  604800u  /* 7 days: inside the signed ms math */
#define SM_REQUEST_GRACE_MS  3000u    /* request to entry: the answer and
                                         the last push get out             */
#define SM_BY_LEN            SLEEP_MANAGER_BY_LEN /* who asked, with the
                                                     terminator            */

/** Start or replace the lease: it ends @p keep_ms from @p now_ms. @p poll:
 *  the car stays polled under the sleep voltage while it runs. */
void sm_keep_set(sm_policy_t *p, uint32_t now_ms, uint32_t keep_ms, bool poll);

/** End it now. */
void sm_keep_end(sm_policy_t *p);

/** What is left of it at @p now_ms, in ms (0: none, or run out). */
uint32_t sm_keep_left_ms(const sm_policy_t *p, uint32_t now_ms);

/** A lease runs at @p now_ms and keeps the car polled. */
bool sm_keep_polls(const sm_policy_t *p, uint32_t now_ms);

/** One pass over the lease: true ONCE, when it has run out (and is dropped). */
bool sm_keep_expired(sm_policy_t *p, uint32_t now_ms);

typedef enum
{
    SM_REQ_OK = 0,
    SM_REQ_ASLEEP,          /* asleep already: nobody can be asking       */
    SM_REQ_NEEDS_WAKE_TIME, /* no wake time, and the battery is not under
                               the wake voltage: nothing would wake it    */
} sm_req_verdict_t;

/** May a sleep be asked for now? @p timed: the request gives a wake time. */
sm_req_verdict_t sm_request_check(const sm_policy_t *p, const sm_cfg_t *cfg,
                                  float volts, bool timed);

/** The entry of a requested sleep: SLEEPING, the wake time (@p wake_after_ms,
 *  0 = none), the voltage wake armed or not by @p volts, the lease ended. */
void sm_request_enter(sm_policy_t *p, const sm_cfg_t *cfg, float volts,
                      uint32_t now_ms, uint32_t wake_after_ms);

/** Who asked, as it is logged and reported: letters, digits, space and
 *  `_ . -` are kept, anything else is dropped (the text goes into JSON as
 *  it is), cut at @p len - 1. NULL or nothing left gives "". */
void sm_by_copy(char *dst, size_t len, const char *src);

/* The CRITICAL FLOOR (Ali, 2026-10-01): a battery that reads under
 * SM_CRITICAL_V for SM_CRITICAL_DELAY_MS puts the device to sleep
 * regardless of the `enabled` setting and without waiting out the
 * user's sleep delay. Pure tracker: arms on the first reading under the
 * floor, holds through the small hysteresis band, resets at or above
 * SM_CRITICAL_V + SM_CRITICAL_HYST_V, returns true ONCE when the delay
 * has elapsed (and re-arms on the next reading under the floor). */
typedef struct
{
    bool     armed;
    uint32_t t_trip;
} sm_critical_t;

void sm_critical_init(sm_critical_t *c);
bool sm_critical_eval(sm_critical_t *c, float volts, uint32_t now_ms);

/* The COUNTDOWN (2026-10-06): which rule puts an awake device to sleep
 * first, and its deadline (ms, the clock of @p now_ms; untouched with
 * NONE). The ladder counts only while it runs (@p ladder_on: sleep
 * enabled) and sits in LOW_VOLTAGE; the floor counts whenever it is
 * armed, and overtakes a longer sleep delay (when the floor was 2 min, a
 * default device at 11.6 V slept after 2 min and not after its 5 min
 * delay: the report that asked for this). The floor wins a tie, which a
 * default device under the floor is since the floor is 5 min too: the
 * task evaluates it first. NONE once asleep. With a keep-awake lease that
 * runs past the sleep delay (2026-12-01) the ladder's deadline is the
 * lease's end; the floor's is its own, the lease does not move it. */
sleep_manager_pending_t sm_pending_eval(const sm_policy_t *p, bool ladder_on,
                                        const sm_critical_t *c,
                                        uint32_t now_ms,
                                        uint32_t *deadline_ms);

/* The HOLD (Ali, 2026-10-06: "prompt the user to extend if he needs more
 * time"): a person at the web UI asks for more time before the entry, and
 * both deadlines, the ladder's and the floor's, move out to @p now_ms +
 * @p hold_ms where that is later than they are (a hold shorter than what is
 * left changes nothing). Only what is counting moves: the ladder when it
 * runs (@p ladder_on) and sits in LOW_VOLTAGE, the floor when it is armed.
 * Returns false when nothing counts (nothing to hold) or the device is
 * already asleep. States are untouched: a battery that recovers above the
 * wake voltage still ends the countdown. Not a setting: never saved, and a
 * restart drops it; the caller counts the presses (SM_HOLD_MAX per boot). */
#define SM_HOLD_MAX        3u
#define SM_HOLD_MIN_MIN    1u
#define SM_HOLD_MAX_MIN    30u
bool sm_hold_apply(sm_policy_t *p, bool ladder_on, sm_critical_t *c,
                   uint32_t now_ms, uint32_t hold_ms);

/* The ACTIVITY hold (2026-11-06, store and forward): a consumer reading the
 * device's log (the Home Assistant backfill after a drive, the dashboard's
 * history) keeps a counting device awake a little longer so the read can
 * finish before the entry. Every read pushes both counting deadlines out
 * to @p now_ms + @p hold_ms where that is later, and never past the cap
 * the first read of a countdown set (that read's now + @p cap_ms): a
 * reader that never stops cannot hold a flat battery awake for good. The
 * tracker forgets the cap once nothing counts (the caller resets it with
 * the hold). Returns false when nothing counts or the device is asleep.
 * Not a setting, never saved; a restart drops it. */
#define SM_ACTIVITY_HOLD_MS 60000u
#define SM_ACTIVITY_CAP_MS  600000u
typedef struct
{
    bool     active;
    uint32_t cap_until;   /* the countdown's first read + cap_ms   */
    uint32_t until;       /* where the last read pushed to          */
} sm_activity_t;

/* An ECU being flashed (2026-11-27): the ladder's countdown is pushed out
 * to @p until_ms where that is later, with NO cap: a flash that stops
 * half-way leaves an ECU that does not start, worse than a battery that
 * drains a little further. The critical floor is not touched here: its
 * deadline keeps the activity cap, so it stays the battery's last word. */
void sm_ladder_push(sm_policy_t *p, bool ladder_on, uint32_t until_ms);

void sm_activity_init(sm_activity_t *a);
bool sm_activity_apply(sm_policy_t *p, bool ladder_on, sm_critical_t *c,
                       sm_activity_t *a, uint32_t now_ms, uint32_t hold_ms,
                       uint32_t cap_ms);

/* The countdown as ONE word, for a reader on another task: the cause in
 * the top two bits, the low 30 bits of the deadline below; and back, as
 * the seconds left at @p now_ms (rounded up, 0 when due and with NONE).
 * A deadline keeps the answer exact at the moment of the read, however
 * long ago it was published. 30 bits of ms are 12 days and a countdown is
 * 30 min at most: a deadline more than half that range ahead is one that
 * has passed. */
#define SM_PENDING_MS_MASK 0x3FFFFFFFu
uint32_t sm_pending_pack(sleep_manager_pending_t cause, uint32_t deadline_ms);
sleep_manager_pending_t sm_pending_unpack(uint32_t word, uint32_t now_ms,
                                          uint32_t *sleep_in_s);

/* Settings v3 (2026-10-01): the wake voltage is a setting of its own.
 * Resolve the stored millivolt pair into the policy thresholds; a wake
 * voltage not at least SM_WAKE_DELTA_V above sleep is pulled up to that
 * band. Returns true when it had to clamp (on_apply logs one W). */
bool sm_resolve_thresholds(int sleep_mv, int wake_mv,
                           float *sleep_v, float *wake_v);

/* v2 -> v3 migration rule: the wake_mv a document without one gets
 * (the old derived band, sleep + 100 mV) clamped into [lo, hi]. */
int sm_migrated_wake_mv(int sleep_mv, int lo, int hi);

/* v3 -> v4 migration rule (2026-10-01): the wake_delay_ms a document
 * without one gets (the old fixed window was 1 s; the new default is
 * SM_WAKE_DELAY_MS). Returns 0 when nothing has to be added. */
int sm_migrated_wake_delay_ms(uint32_t from_version, bool present);

/* one evaluation step; timestamps are ms and may wrap (deadline math
 * is subtraction-based) */
sm_action_t sm_policy_eval(sm_policy_t *p, const sm_cfg_t *cfg,
                           float volts, uint32_t now_ms);

/* ---- settings (sleep_manager_settings.c) -----------------------------------
 * `sleep_` prefix, not `sm_`: socket_manager already links sm_settings_*. */

/** Register the "sleep_manager" descriptor with settings_manager. */
esp_err_t sleep_settings_register(void);

/** Boot-applied config; valid once sleep_settings_is_configured(). */
const sm_cfg_t *sleep_settings_config(void);
bool sleep_settings_enabled(void);
bool sleep_settings_is_configured(void); /* boot apply ran (standard §4.3) */

/* ---- the naps (sleep_manager_nap.c, target only) ---------------------------- */

/* WiCAN Pro power pins (legacy hw_config.h) */
#define SM_CAN_STDBY_GPIO CONFIG_WICAN_SLEEP_CAN_STDBY_GPIO
#define SM_USB_PWR_GPIO   CONFIG_WICAN_SLEEP_USB_PWR_GPIO

/** After a nap: is the OBD chip still asleep? Re-sleeps it when it is not
 *  (a reset by command, the sleep word, the pin), latches the fault codes
 *  above and ends in the recovery reboot when it will not sleep. @p nap is
 *  the nap's number (the fault's detail), @p resleeps the status counter. */
void sm_nap_verify_chip(uint32_t nap, uint32_t *resleeps);

/** The entry sequence (the state task, never under its lock): a running
 *  update waited for, `sleep.entering`, the status bits, autopid idle, main's
 *  prepare callback, the board down. @p cause and @p wake_after_s go into the
 *  event (the status's `entering` words; 0 = no wake time). */
void sm_entry_sequence(float volts, const char *cause, uint32_t wake_after_s);

/** One 2 s light-sleep nap and the check on the OBD chip behind it. */
void sm_nap(uint32_t *naps, uint32_t *resleeps);

/** Give the USB rail's pin back after a wake (sleep_manager_init()). */
void sm_usb_rail_release(void);

/* ---- sleep_manager_request.c: a client's requests (2026-12-01) --------------
 * The state of a sleep that was asked for and who asked for what. All of it
 * is guarded by the state task's lock: the public calls take it through
 * sm_task_claim(), the four below are called by the state task and by the
 * status read while they hold it. */

/** A sleep was asked for and its grace runs: true, and its entry time. */
bool sm_request_pending(uint32_t *due_ms);

/** Once a pass: true when the sleep that was asked for is due and the policy
 *  has entered it (the caller runs the entry sequence). A request that can
 *  no longer be honoured (the battery rose in the grace and it has no wake
 *  time) is dropped with one W line. */
bool sm_request_due(sm_policy_t *p, const sm_cfg_t *cfg, float volts,
                    uint32_t now_ms);

/** Once a pass: a lease that ran out is dropped, one I line; what
 *  sleep_manager_keep_awake_polls() answers is brought up to date. */
void sm_request_tick(sm_policy_t *p, uint32_t now_ms);

/** A sleep entry begins, whatever its cause: no lease keeps the car polled
 *  from here on. The state task, in front of the entry sequence. */
void sm_request_entering(void);

/** The status's request fields (`keep_awake_*`, `wake_after_s`, `request_by`). */
void sm_request_status(sleep_manager_status_t *out, const sm_policy_t *p,
                       uint32_t now_ms);

/** The wake time of the sleep that was asked for, in s (0: none). */
uint32_t sm_request_wake_after_s(void);
/** A short wake goes back into its sleep: what is left to its wake time. */
void sm_request_resumed(uint32_t wake_after_s);

/* ---- the state task's lock, for a request from another task (sleep_manager.c) */

/** Takes the lock and hands out the policy it guards, with the policy's clock
 *  in @p now_ms. NULL, and nothing taken, while the state task does not run. */
sm_policy_t *sm_task_claim(uint32_t *now_ms);

/** Gives it back; the countdown is published first. */
void sm_task_release(void);

/* ---- sleep_manager_update.c: no sleep while firmware is written ------------ */

/* what holds a countdown (the status's `activity_why`); compared by address */
extern const char SM_WHY_LOG[];         /* "log": a log read                  */
extern const char SM_WHY_CHIP_UPDATE[]; /* "chip_update": the OBD chip's      */
extern const char SM_WHY_FW_UPDATE[];   /* "fw_update": the device's own image */
extern const char SM_WHY_ECU_FLASH[];   /* "ecu_flash": a script writing an ECU */

/** The update running now (one of the two SM_WHY_ words), or NULL. */
const char *sm_update_busy(void);

/** Its name for a log line ("OBD chip firmware update", "firmware update"). */
const char *sm_update_name(const char *why);

/** The entry sequence's wait for a running update, bounded. */
void sm_update_wait(void);

/** Once a pass, under the state task's lock: a running update holds a
 *  counting device awake (the activity hold, an ECU flash past its cap for
 *  the ladder). Returns what holds it, an SM_WHY_ word, when it did; NULL
 *  with no update or with nothing counting. One I line an update. */
const char *sm_update_hold(sm_policy_t *p, bool ladder_on, sm_critical_t *c,
                           sm_activity_t *a, uint32_t now_ms);

/* ---- glue ----------------------------------------------------------------- */

void sm_events_register(void);
/* BEFORE teardown; @p cause as in the status's `entering`, @p wake_after_s
   the wake time of a sleep that was asked for (0: none) */
void sm_events_entering(float volts, const char *cause, uint32_t wake_after_s);
void sm_events_state(const char *state, float volts);
const char *sm_state_name(sleep_manager_state_t st);
void sm_events_battery_low(float volts, float level);
void sm_events_battery_protect(float volts);

/* ---- sleep_manager_alert.c: PURE (host-tested), 2026-12-10 ------------------ */

/** What a document from before v5 gets: the new keys with their defaults.
 *  @return false past the last one, or when @p from_version has them. */
bool sm_migrated_v5(uint32_t from_version, int idx, const char **key,
                    int *value, bool *is_bool);

/* The low-battery warning: under the level for SM_ALERT_HOLD_MS = said once;
   armed again SM_ALERT_REARM_V above the level. */
typedef struct
{
    bool     said;      /* told for this fall                               */
    bool     below;     /* under the level: the hold runs                   */
    uint32_t t_trip;
} sm_alert_t;

typedef enum
{
    SM_ALERT_NONE = 0,
    SM_ALERT_LOW,       /* say it                                           */
    SM_ALERT_OK,        /* recovered: armed again                           */
} sm_alert_edge_t;

void sm_alert_init(sm_alert_t *a, bool said);
sm_alert_edge_t sm_alert_eval(sm_alert_t *a, float level_v, float volts,
                              uint32_t now_ms);

/* The wake that is asked for, and its guards. */
#define SM_WAKE_NET  0x01u  /* = SLEEP_MANAGER_WAKE_NET                     */
#define SM_WAKE_CAR  0x02u  /* = SLEEP_MANAGER_WAKE_CAR                     */
#define SM_WAKE_LAST 0x80u  /* sm_wake_due() only: the one wake under the
                               floor, after the protection's notice         */

typedef struct
{
    uint8_t  want;      /* accepted and waiting: NET / CAR                  */
    bool     last;      /* it was accepted under the floor (the window)     */
    bool     gap;       /* a short wake was taken: t_gap holds the next off */
    uint32_t t_gap;
    bool     window;    /* the protection's notice was just given           */
    uint32_t t_window;
    bool     shut;      /* the protection acted and the battery has not been
                           back: no wake but the one of the window          */
} sm_wake_t;

void sm_wake_init(sm_wake_t *w);
/** Asleep again after a short wake: the gap runs from here. */
void sm_wake_resumed(sm_wake_t *w, const sm_cfg_t *cfg, uint32_t now_ms);
/** The protection's notice was written: SM_LAST_WORD_MS to ask for a wake. */
void sm_wake_window(sm_wake_t *w, uint32_t now_ms);
/** The protection's note is open (true) or the battery is back (false). */
void sm_wake_shut(sm_wake_t *w, bool on);
/** ESP_OK accepted, ESP_ERR_NOT_ALLOWED the battery forbids it. */
esp_err_t sm_wake_ask(sm_wake_t *w, const sm_cfg_t *cfg, uint8_t flags,
                      float volts, uint32_t now_ms);
/** The flags to wake with now (SM_WAKE_LAST added for the one under the
 *  floor); 0 = not now. A wake that is given leaves nothing waiting. */
uint8_t sm_wake_due(sm_wake_t *w, const sm_cfg_t *cfg, float volts,
                    uint32_t now_ms);

/* What a short wake needs from the sleep it left, and what must not be said
   twice: a record in RTC memory (it outlives the wake's restart, not a power
   cut), magic + check. */
#define SM_RESUME_MAGIC   0x534D5257u /* "SMRW" */
#define SM_RESUME_VERSION 2

#define SM_RES_SHORT      0x01u /* the next boot is a short wake            */
#define SM_RES_CAR        0x02u /* ... granted for the car too              */
#define SM_RES_TIMED      0x04u /* the sleep has a wake time                */
#define SM_RES_VOLT_ARMED 0x08u /* its wake by voltage was armed            */
#define SM_RES_LOW_SAID   0x10u /* the low-battery warning was given        */
#define SM_RES_LAST       0x20u /* the short wake is the one under the floor */
#define SM_RES_PROTECT_SAID 0x40u /* the protection acted: beside the note in
                                     NVS, should that write have failed      */

#define SM_ALERT_BIT_LOW     0x01u
#define SM_ALERT_BIT_PROTECT 0x02u

typedef struct
{
    uint32_t magic;
    uint8_t  version;
    uint8_t  flags;             /* SM_RES_*                                 */
    uint8_t  cause;             /* sm_cause_index() of the sleep            */
    uint8_t  unsent;            /* built-in alerts not handed out yet       */
    uint8_t  asks;              /* short wakes spent on them                */
    uint8_t  reserved;
    uint16_t wakes;             /* short wakes of this sleep                */
    uint16_t low_mv;            /* the reading at the low-battery warning   */
    uint8_t  progress[2];       /* the send hook's own byte per alert kind:
                                   which destination has it already         */
    uint32_t timed_left_s;      /* to the wake time, at the short wake      */
    uint32_t periodic_left_s;   /* to the periodic check-in, likewise       */
    uint32_t low_time;          /* when the low-battery warning was given,
                                   epoch s (0: the clock was not set)       */
    uint16_t protect_mv;        /* the reading when the protection acted    */
    uint16_t reserved2;
    uint32_t check;             /* FNV-1a over all before it                */
} sm_resume_t;

bool sm_resume_valid(const sm_resume_t *r);
void sm_resume_seal(sm_resume_t *r);
void sm_resume_clear(sm_resume_t *r);       /* empty + sealed               */

/** The sleep's own state into the record, at the moment of a short wake. */
void sm_resume_save(sm_resume_t *r, const sm_policy_t *p, uint8_t wake_flags,
                    uint8_t cause, uint32_t now_ms);
/** ... and back: the policy asleep again, @p now_ms into the new boot (what
 *  that boot was awake is taken off the two times). */
void sm_resume_policy(const sm_resume_t *r, sm_policy_t *p, const sm_cfg_t *cfg,
                      uint32_t now_ms);

/** The cause words of a sleep ("delay", "critical", "request", "guard",
 *  "test"), as an index for the record. Unknown = "delay". */
uint8_t sm_cause_index(const char *cause);
const char *sm_cause_name(uint8_t idx);

/* The short wake: stay, go back to sleep, or become a normal wake. */
typedef struct
{
    bool     rising;    /* at the wake voltage: the wake delay runs         */
    uint32_t t_stable;
} sm_short_t;

typedef enum
{
    SM_SHORT_STAY = 0,
    SM_SHORT_SLEEP,     /* done, or the limit: back into the sleep          */
    SM_SHORT_NORMAL,    /* the battery is back, or a client asked           */
} sm_short_verdict_t;

sm_short_verdict_t sm_short_eval(sm_short_t *s, const sm_cfg_t *cfg,
                                 bool volt_armed, bool have_v, float volts,
                                 bool pending, bool client, uint32_t now_ms);

/* The protection's note, as it lies in NVS. */
typedef struct
{
    uint8_t  version;   /* 1                                                */
    uint8_t  active;    /* the battery has not been back since              */
    uint16_t mv;        /* the reading                                      */
    uint32_t count;     /* since the first start                            */
    int64_t  time;      /* epoch s, 0 = the clock was not set               */
} sm_note_t;

/* ---- sleep_manager_wake.c: the target half of the above --------------------- */

void sm_wake_boot(void);                    /* sleep_manager_init()         */
uint32_t sm_now_ms(void);                   /* the policy's clock           */
/** @p reason: a restart_tracker_planned_reason_t (an int here: the host
 *  suite reads this header without restart_tracker's). */
void sm_wake_reboot(const char *why, int reason);
/** State task, before its loop. NULL = a boot like any other; else the
 *  cause to go back to sleep with (the short wake is over). */
const char *sm_wake_short_run(void);
/** Under the lock: the policy asleep again as the short wake left it.
 *  Returns what is left to the sleep's wake time, in seconds (0: it has
 *  none). */
uint32_t sm_wake_resume_policy(sm_policy_t *p, uint32_t now_ms);
/** State task, every pass. @p cause: the sleep's (asleep) or "". May not
 *  return: a wake that is due restarts the unit. */
void sm_wake_pass(const sm_policy_t *p, const char *cause, bool have_v,
                  float volts, bool asleep, uint32_t now_ms);
/** The floor tripped awake: the note, the event, one send, before the entry. */
void sm_wake_protect_awake(float volts);
/** The entry sequence is through: the unit sleeps from here. */
void sm_wake_entered(uint32_t now_ms);
/** A client asked to stay awake: a short wake becomes a normal one. True
 *  when there was one. */
bool sm_wake_client(void);
void sm_wake_status(sleep_manager_status_t *out);
