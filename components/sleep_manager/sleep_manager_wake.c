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
 * @file sleep_manager_wake.c
 * @brief The short wake and the battery alerts (2026-12-10), the target half
 *        of sleep_manager_alert.c.
 *
 * Asleep every way out is off, so telling anybody anything takes a wake: a
 * restart with the planned reason `alert_wake`. The boot after it is a short
 * wake: it stays up until what was to be sent is out (SM_SHORT_WAKE_MAX_MS
 * at most) and goes back into the sleep it left, with that sleep's cause,
 * its wake time and its check-in. What carries over the restart is s_rec in
 * RTC memory. Who may ask for such a wake: the built-in alerts below (the
 * setting `batt_alert`) and the rule engine, for a rule with `asleep`
 * (sleep_manager_wake_request()). The guards are pure: nothing at or under
 * the floor but the one wake after the protection's notice, nothing for the
 * car under `car_wake_mv`, `wake_gap_min` between two wakes.
 *
 * Everything here runs in the state task (internal stack: NVS is its to
 * touch) but the request, the status and the two getters, which read and
 * write s_wake and a few words under s_mux.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "battery_monitor.h"
#include "event_manager.h"
#include "restart_tracker.h"

#include "sleep_manager.h"
#include "sleep_manager_private.h"

static const char *TAG = "sleep_manager";

#define NOTE_NAMESPACE "sleep_mgr"
#define NOTE_KEY       "protect"
#define NOTE_VERSION   1
#define CLOCK_SET_S    1700000000 /* a clock before this was never set */

static RTC_NOINIT_ATTR sm_resume_t s_rec;
static sm_resume_t s_left;          /* the record as the short wake found it */
static sm_note_t s_note;
static sm_alert_t s_alert;
static sm_critical_t s_floor;       /* the floor, watched asleep too        */
static sm_wake_t s_wake;            /* under s_mux                          */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static sleep_manager_wake_hooks_t s_hooks;

static volatile bool s_short;       /* this boot is a short wake            */
static volatile bool s_client;      /* a client asked to stay awake         */
static volatile bool s_asleep;      /* the entry sequence is through        */
static volatile float s_last_v;     /* the pass's reading, for a request    */
static bool s_was_short;            /* this boot began as one               */
static uint32_t s_seq[2];           /* alerts of each kind, this boot       */
static char s_by[SM_BY_LEN];        /* who asked for the wake that waits    */

/* ---- the protection's note (NVS) ------------------------------------------ */

static void note_load(void)
{
    nvs_handle_t h;
    size_t len = sizeof(s_note);

    memset(&s_note, 0, sizeof(s_note));

    if (nvs_open(NOTE_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
    {
        return;                     /* never written                       */
    }

    if (nvs_get_blob(h, NOTE_KEY, &s_note, &len) != ESP_OK ||
        len != sizeof(s_note) || s_note.version != NOTE_VERSION)
    {
        memset(&s_note, 0, sizeof(s_note));
    }

    nvs_close(h);
}

/* one write per trip and one per recovery: a handful per discharge */
static void note_save(void)
{
    nvs_handle_t h;

    s_note.version = NOTE_VERSION;

    if (nvs_open(NOTE_NAMESPACE, NVS_READWRITE, &h) != ESP_OK)
    {
        ESP_LOGW(TAG, "the battery protection's note was not saved");
        return;
    }

    if (nvs_set_blob(h, NOTE_KEY, &s_note, sizeof(s_note)) != ESP_OK ||
        nvs_commit(h) != ESP_OK)
    {
        ESP_LOGW(TAG, "the battery protection's note was not saved");
    }

    nvs_close(h);
}

/* ---- the built-in alerts' way out ---------------------------------------- */

esp_err_t sleep_manager_set_wake_hooks(const sleep_manager_wake_hooks_t *hooks)
{
    if (hooks == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    s_hooks = *hooks;
    return ESP_OK;
}

static bool has_destination(void)
{
    return s_hooks.has_destination != NULL && s_hooks.has_destination();
}

/* the protection acted and the battery has not been back since: the note in
   NVS says so, and the RTC record does should that write have failed */
static bool protect_open(void)
{
    return s_note.active != 0 || (s_rec.flags & SM_RES_PROTECT_SAID) != 0;
}

/* An alert of a moment without a clock gets the first time the unit has
   one: a message can then say when, and Home Assistant sees a time that is
   new. Once per alert. */
static void stamp_unsent(void)
{
    time_t t = time(NULL);

    if (t <= CLOCK_SET_S)
    {
        return;
    }

    if ((s_rec.unsent & SM_ALERT_BIT_LOW) != 0 && s_rec.low_time == 0)
    {
        s_rec.low_time = (uint32_t)t;
        sm_resume_seal(&s_rec);
    }

    if ((s_rec.unsent & SM_ALERT_BIT_PROTECT) != 0 && s_note.time == 0)
    {
        s_note.time = (int64_t)t;
        note_save();
    }
}

/* awake: hand out what is unsent; a bit is cleared once every destination
   that is set up has it (the composition's word). An alert stays unsent
   until then, also after the battery has recovered: the user hears of a
   night's low battery in the morning, with the reading and the time of it */
static void send_unsent(void)
{
    const sm_cfg_t *cfg = sleep_settings_config();
    uint8_t before = s_rec.unsent;
    uint8_t *prog = s_rec.progress;
    uint16_t prog_before = (uint16_t)((prog[0] << 8) | prog[1]);

    stamp_unsent();

    if ((s_rec.unsent & SM_ALERT_BIT_LOW) != 0)
    {
        const sleep_manager_alert_t a =
        {
            .kind = SLEEP_MANAGER_ALERT_LOW,
            .volts = (float)s_rec.low_mv / 1000.0f,
            .level = cfg->alert_v,
            .time = (int64_t)s_rec.low_time,
            .recovered = !s_alert.said,
            .seq = s_seq[SLEEP_MANAGER_ALERT_LOW],
        };

        if (s_hooks.send == NULL ||
            s_hooks.send(&a, &prog[SLEEP_MANAGER_ALERT_LOW]))
        {
            s_rec.unsent &= (uint8_t)~SM_ALERT_BIT_LOW;
        }
    }

    if ((s_rec.unsent & SM_ALERT_BIT_PROTECT) != 0)
    {
        const sleep_manager_alert_t a =
        {
            .kind = SLEEP_MANAGER_ALERT_PROTECT,
            .volts = (float)s_note.mv / 1000.0f,
            .level = SM_CRITICAL_V,
            .time = s_note.time,
            .recovered = !protect_open(),
            .seq = s_seq[SLEEP_MANAGER_ALERT_PROTECT],
        };

        if (s_hooks.send == NULL ||
            s_hooks.send(&a, &prog[SLEEP_MANAGER_ALERT_PROTECT]))
        {
            s_rec.unsent &= (uint8_t)~SM_ALERT_BIT_PROTECT;
        }
    }

    if (s_rec.unsent != before ||
        prog_before != (uint16_t)((prog[0] << 8) | prog[1]))
    {
        if (s_rec.unsent == 0)
        {
            s_rec.asks = 0;
        }

        sm_resume_seal(&s_rec);
    }
}

/* asleep: a built-in alert wants out. Only with the user's switch, and only
   when something is set up that takes it. */
static void ask_builtin(uint32_t now)
{
    const sm_cfg_t *cfg = sleep_settings_config();

    if (!cfg->alert || !has_destination())
    {
        return;
    }

    portENTER_CRITICAL(&s_mux);

    esp_err_t rc = sm_wake_ask(&s_wake, cfg, SM_WAKE_NET, s_last_v, now);

    if (rc == ESP_OK && s_by[0] == '\0')
    {
        sm_by_copy(s_by, sizeof(s_by), "battery");
    }

    portEXIT_CRITICAL(&s_mux);
}

/* the protection acted: the note first (a wake that fails still was the one
   wake), then the event, then whoever wants to say it */
static void protect(float volts, bool asleep, uint32_t now)
{
    time_t t = time(NULL);

    s_note.active = 1;
    s_note.mv = (uint16_t)(volts * 1000.0f + 0.5f);
    s_note.count++;
    s_note.time = (t > CLOCK_SET_S) ? (int64_t)t : 0;
    note_save();

    s_rec.flags |= SM_RES_PROTECT_SAID;
    s_rec.protect_mv = s_note.mv;
    s_rec.unsent |= SM_ALERT_BIT_PROTECT;
    s_rec.progress[SLEEP_MANAGER_ALERT_PROTECT] = 0;
    s_seq[SLEEP_MANAGER_ALERT_PROTECT]++;
    s_rec.asks = 0;
    sm_resume_seal(&s_rec);

    ESP_LOGW(TAG, "battery protection: %.2f V, under %.2f V for %u s%s",
             volts, SM_CRITICAL_V, SM_CRITICAL_DELAY_MS / 1000u,
             asleep ? " while asleep" : "");

    portENTER_CRITICAL(&s_mux);
    sm_wake_shut(&s_wake, true);    /* nothing wakes the unit from here ... */

    if (asleep)
    {
        sm_wake_window(&s_wake, now); /* ... but one wake asked for now    */
    }

    portEXIT_CRITICAL(&s_mux);
    sm_events_battery_protect(volts);

    if (asleep)
    {
        ask_builtin(now);
    }
    else
    {
        send_unsent();
    }
}

void sm_wake_protect_awake(float volts)
{
    if (!protect_open())
    {
        protect(volts, false, sm_now_ms());
    }
}

/* ---- boot ------------------------------------------------------------------- */

static esp_err_t rule_wake(bool car, const char *rule)
{
    return sleep_manager_wake_request(car ? SLEEP_MANAGER_WAKE_CAR
                                          : SLEEP_MANAGER_WAKE_NET, rule);
}

void sm_wake_boot(void)
{
    restart_tracker_record_t rec;
    bool alert_wake = restart_tracker_get_latest_record(&rec) == ESP_OK &&
                      rec.was_planned != 0 &&
                      rec.planned_reason ==
                          RESTART_TRACKER_PLANNED_REASON_ALERT_WAKE;

    note_load();
    sm_wake_init(&s_wake);
    sm_critical_init(&s_floor);

    if (!sm_resume_valid(&s_rec))
    {
        sm_resume_clear(&s_rec);    /* a power-on: nothing carries over   */
    }

    /* the protection acted and its note is not in NVS (the write failed):
       the record carries it over the wake, and the write is tried again */
    if ((s_rec.flags & SM_RES_PROTECT_SAID) != 0 && s_note.active == 0)
    {
        s_note.active = 1;
        s_note.mv = s_rec.protect_mv;
        s_note.count++;
        s_note.time = 0;
        note_save();
    }

    sm_wake_shut(&s_wake, protect_open());
    s_left = s_rec;
    s_short = alert_wake && (s_rec.flags & SM_RES_SHORT) != 0;
    s_was_short = s_short;

    /* read once: a crash in a short wake boots like any wake, and the
       ladder puts the unit to sleep */
    s_rec.flags &= (uint8_t)~(SM_RES_SHORT | SM_RES_CAR | SM_RES_LAST);

    if (!s_short)
    {
        s_rec.wakes = 0;            /* a wake of the ordinary kind        */
        s_rec.asks = 0;
    }

    sm_resume_seal(&s_rec);
    sm_alert_init(&s_alert, (s_rec.flags & SM_RES_LOW_SAID) != 0);
    event_manager_set_wake_hook(rule_wake);
    event_manager_set_mode(s_short ? EVENT_MANAGER_SHORT_WAKE
                                   : EVENT_MANAGER_AWAKE,
                           s_short && (s_left.flags & SM_RES_CAR) != 0);

    if (s_short)
    {
        ESP_LOGI(TAG, "short wake %u of this sleep%s: awake only to send, "
                 "back to sleep within %u s", (unsigned)s_rec.wakes,
                 (s_left.flags & SM_RES_CAR) ? " (the car may be asked)" : "",
                 SM_SHORT_WAKE_MAX_MS / 1000u);
    }
}

bool sleep_manager_short_wake(void)
{
    return s_short;
}

bool sm_wake_client(void)
{
    if (!s_short)
    {
        return false;
    }

    s_client = true;
    return true;
}

/* ---- the short wake ---------------------------------------------------------- */

const char *sm_wake_short_run(void)
{
    const sm_cfg_t *cfg = sleep_settings_config();
    sm_short_t st = { 0 };

    if (!s_short)
    {
        return NULL;
    }

    while (true)
    {
        float volts = 0.0f;
        bool have_v = battery_monitor_voltage(&volts) == ESP_OK;
        uint32_t now = sm_now_ms();

        if (s_rec.unsent != 0)
        {
            send_unsent();
        }

        bool pending = s_rec.unsent != 0 || event_manager_deferred_pending();
        sm_short_verdict_t v =
            sm_short_eval(&st, cfg, (s_left.flags & SM_RES_VOLT_ARMED) != 0,
                          have_v, volts, pending, s_client, now);

        if (v == SM_SHORT_NORMAL)
        {
            s_short = false;
            event_manager_set_mode(EVENT_MANAGER_AWAKE, false);
            ESP_LOGI(TAG, "the short wake became a normal one (%s)",
                     s_client ? "a client asked to stay awake"
                              : "the battery is back");
            return NULL;
        }

        if (v == SM_SHORT_SLEEP)
        {
            ESP_LOGI(TAG, "short wake over after %lu s (%s): back to sleep",
                     (unsigned long)(now / 1000u),
                     pending ? "the limit, something was not sent"
                             : "all sent");
            return sm_cause_name(s_left.cause);
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

uint32_t sm_wake_resume_policy(sm_policy_t *p, uint32_t now)
{
    sm_resume_policy(&s_left, p, sleep_settings_config(), now);

    if (!p->timed)
    {
        return 0;
    }

    int32_t left = (int32_t)(p->t_wake - now);

    return (left > 0) ? ((uint32_t)left + 999u) / 1000u : 1;
}

void sm_wake_entered(uint32_t now)
{
    const sm_cfg_t *cfg = sleep_settings_config();
    bool ask = false;

    portENTER_CRITICAL(&s_mux);

    if (s_was_short)
    {
        sm_wake_resumed(&s_wake, cfg, now);
    }

    portEXIT_CRITICAL(&s_mux);
    s_asleep = true;
    s_short = false;

    /* what this wake did not hand out: a short wake has cost one ask, a
       wake of the ordinary kind leaves it for any later wake */
    if (s_rec.unsent != 0 && s_rec.asks < SM_ALERT_ASKS_MAX)
    {
        s_rec.asks = s_was_short ? (uint8_t)(s_rec.asks + 1)
                                 : SM_ALERT_ASKS_MAX;
        sm_resume_seal(&s_rec);
        ask = s_rec.asks < SM_ALERT_ASKS_MAX &&
              (s_left.flags & SM_RES_LAST) == 0;
    }

    /* the rule engine: only rules with `asleep` from here on; it asks for
       a wake itself when one of its kept actions still waits */
    event_manager_set_mode(EVENT_MANAGER_ASLEEP, false);

    if (ask)
    {
        ask_builtin(now);
    }
}

/* ---- the pass ---------------------------------------------------------------- */

static void alert_wake(const sm_policy_t *p, const char *cause, uint8_t flags,
                       uint32_t now)
{
    char by[SM_BY_LEN];

    portENTER_CRITICAL(&s_mux);
    memcpy(by, s_by, sizeof(by));
    s_by[0] = '\0';
    portEXIT_CRITICAL(&s_mux);

    sm_resume_save(&s_rec, p, flags, sm_cause_index(cause), now);
    ESP_LOGI(TAG, "a short wake to send%s%s, asked by %s",
             (flags & SM_WAKE_CAR) ? ", the car may be asked" : "",
             (flags & SM_WAKE_LAST) ? ", the one wake under the floor" : "",
             (by[0] != '\0') ? by : "a rule");
    sm_wake_reboot("to send", RESTART_TRACKER_PLANNED_REASON_ALERT_WAKE);
}

void sm_wake_pass(const sm_policy_t *p, const char *cause, bool have_v,
                  float volts, bool asleep, uint32_t now)
{
    const sm_cfg_t *cfg = sleep_settings_config();

    if (!have_v)
    {
        return;
    }

    s_last_v = volts;

    if (asleep && p->state != SLEEP_MANAGER_SLEEPING)
    {
        return;                     /* the wake by voltage is under way   */
    }

    /* the battery is back at the wake voltage: the protection's note closes
       (what it says stays, and a notice nothing took yet is still handed
       out) */
    if (protect_open() && volts >= cfg->wake_v)
    {
        s_note.active = 0;
        note_save();
        s_rec.flags &= (uint8_t)~SM_RES_PROTECT_SAID;
        sm_resume_seal(&s_rec);
        portENTER_CRITICAL(&s_mux);
        sm_wake_shut(&s_wake, false);
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "battery back at %.2f V: the protection's note is "
                 "closed", volts);
    }

    if (cfg->alert)
    {
        switch (sm_alert_eval(&s_alert, cfg->alert_v, volts, now))
        {
            case SM_ALERT_LOW:
            {
                time_t t = time(NULL);

                s_rec.flags |= SM_RES_LOW_SAID;
                s_rec.low_mv = (uint16_t)(volts * 1000.0f + 0.5f);
                s_rec.low_time = (t > CLOCK_SET_S) ? (uint32_t)t : 0;
                s_rec.unsent |= SM_ALERT_BIT_LOW;
                s_rec.progress[SLEEP_MANAGER_ALERT_LOW] = 0;
                s_seq[SLEEP_MANAGER_ALERT_LOW]++;
                s_rec.asks = 0;
                sm_resume_seal(&s_rec);
                ESP_LOGI(TAG, "battery low: %.2f V, under %.2f V for %u s%s",
                         volts, cfg->alert_v, SM_ALERT_HOLD_MS / 1000u,
                         asleep ? " while asleep" : "");
                sm_events_battery_low(volts, cfg->alert_v);

                if (asleep)
                {
                    ask_builtin(now);
                }

                break;
            }

            case SM_ALERT_OK:
                s_rec.flags &= (uint8_t)~SM_RES_LOW_SAID;
                sm_resume_seal(&s_rec);
                ESP_LOGI(TAG, "battery recovered (%.2f V): the low-battery "
                         "warning is armed again", volts);
                break;

            default:
                break;
        }
    }

    if (!asleep)
    {
        if (s_rec.unsent != 0)
        {
            send_unsent();
        }

        return;
    }

    /* the floor is watched asleep too: awake its trip is the state task's
       (the unit then sleeps), asleep it is this notice */
    if (sm_critical_eval(&s_floor, volts, now) && !protect_open())
    {
        protect(volts, true, now);
    }

    /* the rule engine's moment: an event of this pass, a rule's action */
    for (uint32_t waited = 0;
         event_manager_asleep_busy() && waited < SM_ASLEEP_WORK_MAX_MS;
         waited += portTICK_PERIOD_MS)
    {
        vTaskDelay(1);
    }

    portENTER_CRITICAL(&s_mux);

    uint8_t flags = sm_wake_due(&s_wake, cfg, volts, now);

    portEXIT_CRITICAL(&s_mux);

    if (flags != 0)
    {
        alert_wake(p, cause, flags, now);
    }
}

/* ---- public ------------------------------------------------------------------ */

esp_err_t sleep_manager_wake_request(uint32_t flags, const char *by)
{
    if (flags == 0 ||
        (flags & ~(SLEEP_MANAGER_WAKE_NET | SLEEP_MANAGER_WAKE_CAR)) != 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_asleep)
    {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_mux);

    esp_err_t rc = sm_wake_ask(&s_wake, sleep_settings_config(),
                               (uint8_t)flags, s_last_v, sm_now_ms());

    if (rc == ESP_OK && s_by[0] == '\0')
    {
        sm_by_copy(s_by, sizeof(s_by), by);
    }

    portEXIT_CRITICAL(&s_mux);
    return rc;
}

void sm_wake_status(sleep_manager_status_t *out)
{
    const sm_cfg_t *cfg = sleep_settings_config();
    uint32_t now = sm_now_ms();

    out->short_wake = s_short;
    out->short_wake_s = (s_short && now < SM_SHORT_WAKE_MAX_MS)
                            ? (SM_SHORT_WAKE_MAX_MS - now + 999u) / 1000u : 0;
    out->alert_wakes = s_rec.wakes;
    out->battery_low = cfg->alert && s_alert.said;
    out->battery_low_v = cfg->alert ? cfg->alert_v : 0.0f;
    out->low_last_v = (float)s_rec.low_mv / 1000.0f;
    out->low_last_time = (int64_t)s_rec.low_time;
    out->protect = protect_open();
    out->protect_v = (float)s_note.mv / 1000.0f;
    out->protect_time = s_note.time;
    out->protect_count = s_note.count;
}
