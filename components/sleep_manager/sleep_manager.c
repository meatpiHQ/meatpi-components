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
 * @file sleep_manager.c
 * @brief Lifecycle and the state task: policy at 1 Hz, the light-sleep
 *        nap loop, the boot-loop guard, and wake-by-reboot (see
 *        include/sleep_manager.h for the model). Settings live in
 *        sleep_manager_settings.c (standard §4.1); the entry sequence, the
 *        board's low-power state and the OBD-asleep verification after
 *        every nap in sleep_manager_nap.c; a client's requests (keep
 *        awake, sleep now, a wake time) in sleep_manager_request.c.
 */
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "battery_monitor.h"
#include "dev_status_manager.h"
#include "log_manager.h"
#include "restart_tracker.h"

#include "sleep_manager_private.h"

static const char *TAG = "sleep_manager";

static sm_policy_t s_policy;
static sm_critical_t s_crit;  /* the critical battery floor tracker */
static volatile bool s_run;
static volatile uint32_t s_test_wake_s; /* !=0: forced bench sleep */
static TaskHandle_t s_task;
static StaticTask_t s_tcb;                    /* internal: FreeRTOS */
/* INTERNAL stack: this task calls esp_light_sleep_start, which runs
 * with the cache disabled; a PSRAM stack here = interrupt-watchdog
 * reset at the first nap (hit on the bench 2026-07-07; legacy's
 * static-DRAM stack was load-bearing, not habit) */
static StackType_t s_stack[4096];

static sleep_manager_status_t s_status;

/* The countdown the surfaces report ("sleeps in N s"): cause and deadline
 * as ONE word (sm_pending_pack), written under s_lock, so a reader on
 * another task never sees half an update. */
static volatile uint32_t s_pending;

/* The hold (Ali, 2026-10-06). The policy and the floor tracker belong to
 * the state task; a request from the web UI lands on the httpd task, so
 * the two deadlines are touched under this lock only: the task holds it
 * for the evaluation of a pass, never across the entry sequence or a nap. */
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;          /* internal: FreeRTOS */
static uint32_t s_hold_until;                 /* ms, while s_hold_active */
static bool     s_hold_active;
static uint8_t  s_holds_used;                 /* per boot */
/* The activity hold (2026-11-06): a log read while a countdown runs. Edited
 * under s_lock like the hold; the httpd task brings the reads. */
static sm_activity_t s_activity;
/* what holds it (the status's `activity_why`): "log" for a log read,
 * "chip_update" for the OBD chip firmware update (2026-11-08), "fw_update"
 * for the device's own image (2026-11-21) */
const char SM_WHY_LOG[] = "log";
const char SM_WHY_CHIP_UPDATE[] = "chip_update";
const char SM_WHY_FW_UPDATE[] = "fw_update";
const char SM_WHY_ECU_FLASH[] = "ecu_flash";
static const char *s_activity_why = "";

/* ---- sleep entry / nap loop ---------------------------------------------- */

/* The entry sequence itself is sm_entry_sequence() (sleep_manager_nap.c).
 * @p cause is what the status says from here on (`entering`: the last push
 * to Home Assistant reads it, 2026-12-01) and what `sleep.entering` carries. */
static void enter_sleep_sequence(float volts, const char *cause)
{
    s_status.entering = cause;
    sm_request_entering(); /* a lease that kept the car polled is over */
    sm_entry_sequence(volts, cause, sm_request_wake_after_s());
    sm_wake_entered(sm_now_ms()); /* rules and alerts: asleep from here */
}

/* `sleep.state` = sleeping for an entry the ladder did not take (a request,
 * the critical floor, the boot-loop guard): BEFORE the entry sequence, as the
 * ladder's own is. Published behind it (until 2026-12-10, issue #1128), a
 * rule that logs the state handed its row to a logger the sequence had
 * stopped, and a logger that is stopped for a sleep takes no row.
 * Once: the guard can trip while the unit sleeps already (it has no test for
 * that), and the state was said then. */
static void state_sleeping(float volts)
{
    if (s_status.state == SLEEP_MANAGER_SLEEPING)
    {
        return;
    }

    s_status.state = SLEEP_MANAGER_SLEEPING;
    sm_events_state(sm_state_name(SLEEP_MANAGER_SLEEPING), volts);
}

/* one 2 s light-sleep nap + OBD-still-asleep verification (the nap, the
 * check, the re-sleep and its fault codes: sleep_manager_nap.c) */
static void nap_and_verify(void)
{
    sm_nap(&s_status.naps, &s_status.chip_resleeps);
}

/* boot-loop guard: repeated unexpected resets on a sagging battery
 * mean crash-loop-until-flat: sleep instead (legacy parity) */
static bool bootloop_guard_trips(float volts)
{
    restart_tracker_state_t rt;

    if (restart_tracker_get_state(&rt) != ESP_OK)
    {
        return false;
    }

    return rt.unexpected_reset_count >= 3 && volts < SM_ERROR_V;
}

/* under s_lock: what will put the device to sleep first, and when; a hold
 * is over once its window has passed or nothing counts any more */
static void publish_pending(uint32_t now)
{
    uint32_t deadline = now;
    sleep_manager_pending_t cause =
        sm_pending_eval(&s_policy, s_run, &s_crit, now, &deadline);

    /* a sleep that was asked for comes first: it is seconds away */
    if (sm_request_pending(&deadline))
    {
        cause = SLEEP_MANAGER_PENDING_REQUEST;
    }

    s_pending = sm_pending_pack(cause, deadline);

    if (s_hold_active && (cause == SLEEP_MANAGER_PENDING_NONE ||
                          (int32_t)(now - s_hold_until) >= 0))
    {
        s_hold_active = false;
    }

    if (cause == SLEEP_MANAGER_PENDING_NONE)
    {
        s_activity.active = false; /* the next countdown gets a fresh cap */
    }
}

/* ---- state task -------------------------------------------------------------- */

static void state_task(void *arg)
{
    const sm_cfg_t *cfg = sleep_settings_config();

    (void)arg;
    sm_policy_init(&s_policy);
    sm_critical_init(&s_crit);
    sm_activity_init(&s_activity);

    /* A short wake (2026-12-10) sends and goes back into the sleep it left:
     * `resume` is that sleep's cause. Any other boot: the grace (meatpi
     * bench rule: a bootloop must leave a flash window). */
    const char *resume = sm_wake_short_run();

    if (resume == NULL)
    {
        vTaskDelay(pdMS_TO_TICKS(SM_BOOT_GRACE_MS));
    }

    ESP_LOGI(TAG, "armed (sleep %.2f V, wake %.2f V, wake after %lu ms, "
             "delay %lu min, periodic %s/%lu min)", cfg->sleep_v, cfg->wake_v,
             (unsigned long)cfg->wake_hold_ms,
             (unsigned long)(cfg->delay_ms / 60000),
             cfg->periodic ? "on" : "off",
             (unsigned long)(cfg->interval_ms / 60000));

    bool guard_tripped = false;

    while (true)
    {
        float volts;
        /* Napping (or about to): the sampler task's cache goes minutes
         * stale because the RTOS tick barely advances across manual
         * light sleep, read the ADC fresh, like legacy's in-loop read
         * (the frozen cache held wake off for good, 2026-07-21). */
        bool in_sleep_states =
            s_policy.state == SLEEP_MANAGER_SLEEPING ||
            s_policy.state == SLEEP_MANAGER_WAKE_PENDING;
        bool have_v = (in_sleep_states
                           ? battery_monitor_read_now(&volts)
                           : battery_monitor_voltage(&volts)) == ESP_OK;
        uint32_t now = sm_now_ms();

        if (have_v)
        {
            s_status.voltage = volts;

            if (volts >= cfg->sleep_v)
            {
                dev_status_manager_set(DEV_STATUS_BIT_WAKE_VOLTAGE_OK);
            }
            else
            {
                dev_status_manager_clear(
                    DEV_STATUS_BIT_WAKE_VOLTAGE_OK);
            }
        }

        /* the battery alerts, and asleep a wake that was asked for */
        sm_wake_pass(&s_policy, s_status.entering, have_v,
                     have_v ? volts : 0.0f, in_sleep_states, now);

        /* bench hook: forced entry, timed wake, voltage ignored */
        if (s_test_wake_s != 0)
        {
            uint32_t naps = (s_test_wake_s * 1000u) / (SM_NAP_US / 1000u);

            enter_sleep_sequence(have_v ? volts : 0.0f, "test");
            s_status.state = SLEEP_MANAGER_SLEEPING;

            for (uint32_t i = 0; i < naps; i++)
            {
                nap_and_verify();
            }

            sm_wake_reboot("test timer", /* stands in for a voltage wake */
                        RESTART_TRACKER_PLANNED_REASON_POWER_WAKE);
        }

        /* LAST-LINE battery defense (legacy parity, meatpi 2026-07-21):
         * evaluated EVERY loop and INDEPENDENT of the sleep-enabled
         * setting, a crash-looping device on a sagging battery parks
         * itself no matter what. On trip the SLEEPING policy takes
         * over (voltage-recovery wake + periodic check-ins apply). */
        const char *forced = resume; /* a short wake is over: back asleep */

        if (forced == NULL && have_v && !guard_tripped &&
            bootloop_guard_trips(volts))
        {
            guard_tripped = true;
            ESP_LOGE(TAG, "boot-loop guard: %d+ unexpected resets "
                     "below %.2f V, sleeping to protect the battery",
                     3, SM_ERROR_V);
            forced = "guard";
        }

        if (forced != NULL)
        {
            float v = have_v ? volts : s_status.voltage;

            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_policy.state = SLEEP_MANAGER_SLEEPING;
            s_policy.t_periodic = now + cfg->interval_ms;
            sm_keep_end(&s_policy); /* a lease ends with any entry */

            if (resume != NULL)
            {
                /* its own times, and what is left to its wake time */
                sm_request_resumed(sm_wake_resume_policy(&s_policy, now));
                resume = NULL;
            }

            s_hold_active = false;
            s_activity.active = false;
            xSemaphoreGive(s_lock);
            state_sleeping(v);
            enter_sleep_sequence(v, forced);
            s_run = true; /* wake machinery runs even if sleep disabled */
        }

        /* Under the lock: the floor, the ladder and the countdown they
         * publish (a hold request from another task edits the same
         * deadlines). CRITICAL FLOOR (Ali, 2026-10-01): a battery under
         * SM_CRITICAL_V for SM_CRITICAL_DELAY_MS sleeps whatever the
         * setting says and without waiting out the user's delay. Awake
         * states only; the ladder's SLEEPING/WAKE_PENDING rules (wake
         * voltage + hold, no periodic check-in under the floor) take over
         * after the trip. */
        xSemaphoreTake(s_lock, portMAX_DELAY);

        /* A sleep a client asked for (2026-12-01), due once its grace is
         * over: the policy enters it (sleep_manager_request.c), whatever
         * the `enabled` setting says. The last known voltage serves when
         * this pass has none. */
        bool req_trip = !in_sleep_states &&
                        sm_request_due(&s_policy, cfg,
                                       have_v ? volts : s_status.voltage, now);
        bool floor_trip = !req_trip && have_v && !in_sleep_states &&
                          sm_critical_eval(&s_crit, volts, now);
        sm_action_t act = SM_ACT_NONE;

        if (floor_trip || req_trip)
        {
            /* due: a status read during the entry sequence says 0 s */
            s_pending = sm_pending_pack(req_trip ? SLEEP_MANAGER_PENDING_REQUEST
                                                 : SLEEP_MANAGER_PENDING_CRITICAL,
                                        now);
            s_hold_active = false;
            s_activity.active = false;
        }

        if (floor_trip)
        {
            s_policy.state = SLEEP_MANAGER_SLEEPING;
            s_policy.t_periodic = now + cfg->interval_ms;
            sm_keep_end(&s_policy); /* a lease ends with any entry */
        }
        else if (!req_trip)
        {
            sm_request_tick(&s_policy, now); /* a lease that ran out */

            /* an update's hold, read once a lap (sleep_manager_update.c) */
            const char *update = sm_update_hold(&s_policy, s_run, &s_crit,
                                                &s_activity, now);

            if (update != NULL)
            {
                s_activity_why = update;
            }

            /* here too: with sleep disabled the floor is the only countdown */
            publish_pending(now);

            if (s_run && have_v)
            {
                act = sm_policy_eval(&s_policy, cfg, volts, now);
                publish_pending(now); /* the ladder may have armed or cleared */
            }
        }

        xSemaphoreGive(s_lock);

        if (floor_trip)
        {
            ESP_LOGW(TAG, "critical battery: %.2f V under %.2f V for %u s; "
                     "sleeping regardless of the setting", volts,
                     SM_CRITICAL_V, SM_CRITICAL_DELAY_MS / 1000u);
            sm_wake_protect_awake(volts); /* the note, and who is told */
            state_sleeping(volts);
            enter_sleep_sequence(volts, "critical");
            s_run = true; /* wake machinery runs even if sleep disabled */
            continue;
        }

        if (req_trip)
        {
            state_sleeping(s_status.voltage);
            enter_sleep_sequence(have_v ? volts : s_status.voltage, "request");
            s_run = true; /* wake machinery runs even if sleep disabled */
            continue;
        }

        if (!s_run || !have_v)
        {
            if (in_sleep_states)
            {
                /* one racy/failed ADC read must not park the loop
                 * AWAKE (tick delays run ~40x long here): keep
                 * napping, next cycle rereads */
                nap_and_verify();
            }
            else
            {
                vTaskDelay(pdMS_TO_TICKS(1000));
            }

            continue;
        }

        if (s_status.state != s_policy.state)
        {
            s_status.state = s_policy.state;
            sm_events_state(sm_state_name(s_policy.state), volts);
            ESP_LOGI(TAG, "state: %s (%.2f V)",
                     sm_state_name(s_policy.state), volts);
        }

        switch (act)
        {
            case SM_ACT_ENTER_SLEEP:
                enter_sleep_sequence(volts, "delay");
                break;

            case SM_ACT_TIMED_WAKE:
                sm_wake_reboot("the wake time of the request",
                            RESTART_TRACKER_PLANNED_REASON_TIMER_WAKE);
                break;

            case SM_ACT_WAKE_REBOOT:
                sm_wake_reboot("voltage recovered",
                            RESTART_TRACKER_PLANNED_REASON_POWER_WAKE);
                break;

            case SM_ACT_PERIODIC_WAKE:
                sm_wake_reboot("periodic check-in",
                            RESTART_TRACKER_PLANNED_REASON_PERIODIC_WAKE);
                break;

            default:
                break;
        }

        if (s_policy.state == SLEEP_MANAGER_SLEEPING)
        {
            nap_and_verify(); /* ~2 s inside light sleep */
        }
        else
        {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

/* ---- lifecycle -------------------------------------------------------------- */

esp_err_t sleep_manager_init(void)
{
    static const log_descriptor_t LOG_DESC =
        { "sleep_manager", ESP_LOG_INFO };

    /* the pad hold of the last sleep entry outlives the wake's reset
       (sleep_manager_nap.c); init runs before usb_host_manager starts */
    sm_usb_rail_release();
    s_status.entering = "";

    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    log_manager_register(&LOG_DESC);
    sm_events_register();
    sm_wake_boot(); /* a short wake is known before anything starts */
    return sleep_settings_register();
}

esp_err_t sleep_manager_start(void)
{
    if (!sleep_settings_is_configured())
    {
        ESP_LOGE(TAG, "unconfigured; not starting");
        return ESP_ERR_INVALID_STATE; /* standard §4.3 step 5 */
    }

    /* the task runs even when sleep is DISABLED: it carries the
     * boot-loop battery guard (last-line defense: legacy parity,
     * meatpi 2026-07-21). s_run gates only the voltage-policy part. */
    s_run = sleep_settings_enabled();

    if (!s_run)
    {
        ESP_LOGI(TAG, "disabled in settings (battery guard only)");
    }

    if (s_task == NULL)
    {
        s_task = xTaskCreateStatic(state_task, "sleep_state",
                                   sizeof(s_stack) / sizeof(s_stack[0]),
                                   NULL, 5, s_stack, &s_tcb);

        if (s_task == NULL)
        {
            return ESP_FAIL;
        }
    }

    ESP_LOGI(TAG, "started (grace %u s)", SM_BOOT_GRACE_MS / 1000);
    return ESP_OK;
}

esp_err_t sleep_manager_stop(void)
{
    s_run = false;
    return ESP_OK;
}

/* ---- public API --------------------------------------------------------------- */

esp_err_t sleep_manager_status(sleep_manager_status_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out = s_status;
    /* boot-applied fields live with the settings (sleep_manager_settings.c) */
    out->enabled = sleep_settings_enabled();
    out->sleep_v = sleep_settings_config()->sleep_v;
    out->wake_v = sleep_settings_config()->wake_v;

    /* one read of the word: cause and deadline agree; the seconds are
       counted against the clock now, not against the publisher's pass */
    out->pending = sm_pending_unpack(s_pending, sm_now_ms(),
                                     &out->sleep_in_s);
    out->critical_v = SM_CRITICAL_V;
    out->critical_s = SM_CRITICAL_DELAY_MS / 1000u;
    out->hold_s = 0;
    out->holds_max = SM_HOLD_MAX;
    out->holds_left = SM_HOLD_MAX;
    out->activity_s = 0;
    out->activity_why = "";
    out->keep_awake_s = 0;
    out->keep_awake_poll = false;
    out->keep_awake_by[0] = '\0';
    out->wake_after_s = 0;
    out->request_by[0] = '\0';
    sm_wake_status(out);

    if (out->entering == NULL)
    {
        out->entering = ""; /* a read before init */
    }

    if (s_lock != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        uint32_t now = sm_now_ms();
        int32_t left = (int32_t)(s_hold_until - now);
        int32_t act = (int32_t)(s_activity.until - now);

        sm_request_status(out, &s_policy, now);

        out->hold_s = (s_hold_active && left > 0)
                          ? ((uint32_t)left + 999u) / 1000u : 0;
        out->holds_left = (uint8_t)(SM_HOLD_MAX - s_holds_used);
        out->activity_s = (s_activity.active && act > 0)
                              ? ((uint32_t)act + 999u) / 1000u : 0;
        out->activity_why = out->activity_s > 0 ? s_activity_why : "";
        xSemaphoreGive(s_lock);
    }

    return ESP_OK;
}

esp_err_t sleep_manager_activity(uint32_t seconds)
{
    if (seconds < 1 || seconds > 600)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_task == NULL || s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    bool was_active;
    bool counting;
    uint32_t now;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    now = sm_now_ms();
    was_active = s_activity.active;
    counting = sm_activity_apply(&s_policy, s_run, &s_crit, &s_activity, now,
                                 seconds * 1000u, SM_ACTIVITY_CAP_MS);

    if (counting)
    {
        s_activity_why = SM_WHY_LOG;
        publish_pending(now);
    }

    xSemaphoreGive(s_lock);

    if (!counting)
    {
        return ESP_ERR_INVALID_STATE; /* nothing counts: nothing to hold */
    }

    if (!was_active)
    {
        /* once per countdown: the reads come every second during a backfill */
        ESP_LOGI(TAG, "the log is being read while a countdown runs: held "
                 "awake %lu s at a time, %u min at most",
                 (unsigned long)seconds, SM_ACTIVITY_CAP_MS / 60000u);
    }

    return ESP_OK;
}

/* the lock and the policy, for a client's request (sleep_manager_request.c) */
sm_policy_t *sm_task_claim(uint32_t *now_ms)
{
    if (s_task == NULL || s_lock == NULL)
    {
        return NULL;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    *now_ms = sm_now_ms();
    return &s_policy;
}

void sm_task_release(void)
{
    publish_pending(sm_now_ms());
    xSemaphoreGive(s_lock);
}

esp_err_t sleep_manager_hold(uint32_t minutes)
{
    if (minutes < SM_HOLD_MIN_MIN || minutes > SM_HOLD_MAX_MIN)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_task == NULL || s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (sm_wake_client())
    {
        return ESP_OK; /* a short wake stays up: the ladder counts from here */
    }

    esp_err_t err = ESP_OK;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (s_holds_used >= SM_HOLD_MAX)
    {
        err = ESP_ERR_NOT_ALLOWED;
    }
    else
    {
        uint32_t now = sm_now_ms();

        if (!sm_hold_apply(&s_policy, s_run, &s_crit, now, minutes * 60000u))
        {
            err = ESP_ERR_INVALID_STATE; /* nothing is counting */
        }
        else
        {
            s_holds_used++;
            s_hold_active = true;
            s_hold_until = now + minutes * 60000u;
            publish_pending(now);
        }
    }

    xSemaphoreGive(s_lock);

    if (err == ESP_OK)
    {
        sleep_manager_status_t st;

        (void)sleep_manager_status(&st);
        ESP_LOGI(TAG, "held awake %lu min on request (%u of %u this boot): "
                 "sleeps in %lu s", (unsigned long)minutes,
                 (unsigned)s_holds_used, (unsigned)SM_HOLD_MAX,
                 (unsigned long)st.sleep_in_s);
    }

    return err;
}

esp_err_t sleep_manager_test_sleep(uint32_t wake_after_s)
{
    if (wake_after_s < 4 || wake_after_s > 600)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_task == NULL)
    {
        return ESP_ERR_INVALID_STATE; /* needs the (enabled) task */
    }

    ESP_LOGW(TAG, "TEST sleep: entering for ~%lu s",
             (unsigned long)wake_after_s);
    s_test_wake_s = wake_after_s;
    return ESP_OK;
}
