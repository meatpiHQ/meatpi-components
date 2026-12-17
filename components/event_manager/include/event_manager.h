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
 * @file event_manager.h
 * @brief The device automation engine: components PUBLISH typed events
 *        and REGISTER named actions/pull-values; user rules (settings,
 *        UI-edited) wire them together with conditions and templates.
 *        The manager knows no component by name (bridge_manager's
 *        ownership inversion). Design: TASK_event_manager.md.
 *
 * Threading:
 *  - declare/register calls are BOOT-CONTEXT ONLY (component init/start;
 *    plain static-array writes, no lock) and live forever.
 *  - event_manager_publish() is callable from ANY TASK (not ISRs): it
 *    copies into a bounded queue and never blocks (queue full =
 *    drop-oldest + counter).
 *  - Inline action + value handlers run in the DISPATCHER task (8 KB
 *    PSRAM stack). A `blocking` action instead runs on a bounded WORKER
 *    POOL (PSRAM stacks) so a slow network/bus call can't stall the
 *    dispatcher. Either way a handler MUST NOT touch flash/LittleFS
 *    (standard §2 corollary: all these stacks are PSRAM); network calls
 *    use their component's existing timeouts.
 *
 * All timestamps are esp_timer 64-bit µs: the 32-bit tick types never
 * appear here (meatpi 2026-07-06).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EM_KV_MAX   6
#define EM_STR_MAX  48

/* The stack of one worker of the blocking lane, in BYTES (StackType_t is
   one byte on xtensa). Public so that the owner of a blocking action with
   a stack budget of its own checks it at build time: http.post runs the
   TLS handshake of an https:// request on the worker, and on the 4 KB
   this was until 2026-11-16 the first such post overflowed it (issue
   1067). Measured use and headroom: the README, "Memory footprint". */
#define EVENT_MANAGER_WORKER_STACK (16 * 1024)

typedef enum
{
    EM_VAL_F64 = 0,
    EM_VAL_I64,
    EM_VAL_STR,
    EM_VAL_BOOL,
} em_val_type_t;

typedef struct
{
    const char   *key;              /* "param", "value", "topic" …        */
    em_val_type_t type;
    union
    {
        double  f64;
        int64_t i64;
        bool    b;
        char    str[EM_STR_MAX];
    } v;
} em_kv_t;

/** One occurrence: flat, bounded, trivially JSON-serializable. */
typedef struct
{
    char    source[16];             /* component: "autopid", "mqtt" …      */
    char    name[16];               /* event type: "param", "rx" …         */
    int64_t ts_us;                  /* esp_timer_get_time() at publish     */
    uint8_t n;
    em_kv_t kv[EM_KV_MAX];
} em_event_t;

/* ---- source declaration (UI dropdowns + validation) ------------------------ */

typedef struct
{
    const char   *key;
    em_val_type_t type;
} em_key_decl_t;

typedef struct
{
    const char          *source;    /* "battery"                           */
    const char          *name;      /* "threshold"                         */
    const char          *description;
    const em_key_decl_t *keys;      /* what the event carries              */
    uint8_t              n_keys;
} em_source_decl_t;

/* ---- action / pull-value registration --------------------------------------- */

/** What an action needs while the unit sleeps (2026-12-10): every output is
 *  off then (the radios, the OBD chip, the CAN transceiver, the card), so a
 *  rule runs asleep only when its user switched that on (`asleep`) and its
 *  action says here what it takes. */
typedef enum
{
    EM_ASLEEP_NO = 0,   /* of no use asleep (the default): never runs then   */
    EM_ASLEEP_LOCAL,    /* touches nothing that is off: runs between naps    */
    EM_ASLEEP_NET,      /* needs the network: kept, the unit wakes to send   */
    EM_ASLEEP_CAR,      /* reaches the car: kept, the wake is for the car
                           and the rule needs `wake_car` as well             */
} em_asleep_t;

/** Where an action's output stands (em_action_t.output). */
typedef enum
{
    EM_OUT_READY = 0,   /* the action can run now                            */
    EM_OUT_WAIT,        /* not yet (no link after a wake): asked again       */
    EM_OUT_OFF,         /* not set up at all: nothing is kept for it, and
                           no wake is asked on its account                   */
} em_out_t;

typedef struct
{
    const char *name;               /* "mqtt.publish", "obd.request"       */
    const char *params_schema;      /* JSON Schema for `with` (flash str)  */
    esp_err_t (*run)(const cJSON *with, const em_event_t *trigger);
    /* true = a SLOW action (network/bus round-trip). It runs on the
       bounded worker pool instead of the dispatcher, so it can't stall
       other events. Like every action, run() MUST NOT touch flash (the
       workers are PSRAM stacks: §2 corollary). Default false = inline. */
    bool        blocking;
    /* true = the action can be reversed: a rule with `undo:true` (a
       "while" rule) calls run() again with "undo":true added to `with`
       when its conditions stop holding (autopid.group restores the
       configured group state, led.indicate clears). Default false =
       settings validation rejects `undo` on the action. 2026-09-17 */
    bool        undoable;
    /* what the action needs while the unit sleeps; EM_ASLEEP_NO (the
       default) = settings validation rejects `asleep` on a rule that
       uses it. 2026-12-10 */
    em_asleep_t asleep;
    /* optional, NET and CAR actions: where the output stands. Asked
       before an action that was kept across a wake is run, and (OFF only)
       before one is kept. NULL = always ready. Any task, no blocking. */
    em_out_t  (*output)(void);
} em_action_t;

/* ---- lifecycle ---------------------------------------------------------------- */

/** Register settings ("event_manager") + log descriptors, create the
 *  queue. Call EARLY in main's init pass (before components that declare
 *  sources/actions is not required (declares are static writes) but
 *  before settings_manager_start). */
esp_err_t event_manager_init(void);

/** Create the dispatcher task + arm the settings-defined timers.
 *  ESP_ERR_INVALID_STATE when unconfigured (§4.3 step 5). */
esp_err_t event_manager_start(void);
esp_err_t event_manager_stop(void);

/* ---- while the unit sleeps (2026-12-10) ----------------------------------------- */

typedef enum
{
    EVENT_MANAGER_AWAKE = 0,    /* every rule runs (boot default)            */
    EVENT_MANAGER_ASLEEP,       /* the outputs are off: only rules with
                                   `asleep`; NET and CAR actions are kept    */
    EVENT_MANAGER_SHORT_WAKE,   /* awake only to send: only rules with
                                   `asleep`, and what was kept is delivered  */
} event_manager_mode_t;

/** The sleep manager says where the unit stands. @p car: this short wake
 *  was granted for the car too (kept CAR actions may run). Entering ASLEEP
 *  closes the wake before it: what a short wake did not deliver asks for the
 *  next one (three wakes at most per entry), what a normal wake could not
 *  deliver waits for any later wake. Any task. */
void event_manager_set_mode(event_manager_mode_t mode, bool car);

/** How a kept action asks for a wake: ESP_OK = a wake will come,
 *  ESP_ERR_NOT_ALLOWED = refused (the battery guard), anything else = not
 *  now. Called from the dispatcher, and from the task that sets the mode. */
typedef esp_err_t (*event_manager_wake_fn_t)(bool car, const char *rule);
void event_manager_set_wake_hook(event_manager_wake_fn_t fn);

/** Asleep, between two naps: an event waits or a rule is being worked on,
 *  so the sleep task gives the dispatcher a moment before the next nap.
 *  Always false when no enabled rule has `asleep`. Any task. */
bool event_manager_asleep_busy(void);

/** A kept action still waits for its one attempt of this boot (a short wake
 *  stays up for it, within its limit). Also true before the engine has
 *  started while an earlier boot's kept actions wait. Any task. */
bool event_manager_deferred_pending(void);

/** Right before a planned restart out of the sleep (every wake is one): a
 *  change of the kept actions that is under way ends first (200 ms at
 *  most), and none begins after it. The task that restarts the unit. */
void event_manager_before_restart(void);

/* ---- the four registries ------------------------------------------------------- */

esp_err_t event_manager_declare_source(const em_source_decl_t *decl);
esp_err_t event_manager_register_action(const em_action_t *action);

/**
 * Register a pull-value provider: templates resolve `${<name>}` through
 * it at dispatch time (dispatcher context, bounded; NO flash access).
 * The provider RENDERS the value as a string (numbers formatted by the
 * owner: templates paste raw). A @p name ending in '.' registers a
 * PREFIX: `${autopid.rpm}` resolves through the "autopid." provider,
 * which receives the FULL name. Exact names win over prefixes.
 */
typedef esp_err_t (*em_value_read_t)(const char *name, char *out,
                                     size_t out_len);
esp_err_t event_manager_register_value(const char *name,
                                       em_value_read_t read);

/**
 * The age of the values of @p name (2026-12-03), registered after the value
 * itself with the same name (a prefix ending in '.' too): a while-rule's
 * `fresh_s` asks it, and a value older than that does not hold. Without it
 * a provider's values count as fresh. ESP_ERR_NOT_FOUND when @p name was
 * never registered. Dispatcher context: no flash, no blocking.
 */
typedef esp_err_t (*em_value_age_t)(const char *name, uint32_t *age_ms);

/**
 * The state the active while rules of @p action set was reset by its owner
 * (2026-12-03: new AutoPID tables put every group back to its configured
 * state): the dispatcher runs those rules' action again on its next 1 s
 * pass, as when they became true (with their last event). Any task; never
 * blocks. One action pending at a time: a second call before the pass
 * replaces the first.
 */
void event_manager_reapply(const char *action);

/**
 * The age reader of the values registered under @p name (2026-12-03): what
 * a while rule's `fresh_s` asks. Optional: a value without one counts as
 * young at any age, so `fresh_s` does nothing on it. After the value's own
 * registration; ESP_ERR_NOT_FOUND when @p name is not registered.
 */
esp_err_t event_manager_register_value_age(const char *name,
                                           em_value_age_t age);

/** Copy @p ev into the queue (never blocks; drop-oldest when full).
 *  ts_us is stamped here when the caller left it 0. Any task, not ISRs. */
esp_err_t event_manager_publish(const em_event_t *ev);

/* ---- status providers (2026-12-15) ------------------------------------------- */

/**
 * A yes/no state of the device that rules, scripts and the LED can use as a
 * condition: "Wi-Fi connected", "VPN connected", "MQTT broker connected". Any
 * component (an add-on included) registers its own at init; the core knows
 * none of them, so a build without the component has no entry. The reader is
 * a cheap getter: any task, no blocking, no flash.
 */
typedef bool (*em_status_read_t)(void);

/**
 * Register status @p id (1..15 of [a-z0-9_], e.g. "wifi", "usb_gps", "mqtt")
 * with a human @p label (up to 39 characters, for the UI). Init time, before
 * the dispatcher runs; both strings are copied. Also makes the pull value
 * `status.<id>` ("true"/"false"): `${status.wifi}` in a rule's `when` or
 * a template. ESP_ERR_INVALID_ARG: bad id, label or
 * reader; ESP_ERR_INVALID_STATE: the id is registered; ESP_ERR_NO_MEM: 16
 * are registered.
 */
esp_err_t event_manager_register_status(const char *id, const char *label,
                                        em_status_read_t read);

/**
 * The provider calls this on an EDGE: publishes `status.changed {id, ready}`
 * (ready as the provider reads it now), the one event a rule can trigger on for
 * every provider. The dispatcher also polls every provider once a second and
 * announces a change the provider did not call in; both share one last value,
 * so an edge is announced once (2026-12-15). An unknown id is ignored. Any
 * task, never blocks.
 */
void event_manager_status_changed(const char *id);

/**
 * One observer (the LED's status table) is called after every announced edge,
 * from the task that saw it (a provider's, or the dispatcher's once-a-second
 * poll): it must only wake something up. NULL clears it. Set at init.
 */
void event_manager_set_status_observer(void (*fn)(void));

/** Edge helper: remember @p now in @p last (start value 0 = false), true
 *  when it differs from what was there. Atomic, any task. */
bool event_manager_status_edge(volatile uint8_t *last, bool now);

/**
 * Evaluate a rule's `when` array (the same JSON as in a rule: conditions on
 * live values, `{"value":"${status.wifi}","op":"==","val":true}`) against the
 * pull values right now. @p out: all hold (an empty array holds). A condition
 * on a trigger field never holds (there is no trigger). ESP_ERR_INVALID_ARG
 * with @p err when the array does not parse. Uses about 3 KB of stack.
 */
esp_err_t event_manager_eval_when(const cJSON *when, bool *out, char *err,
                                  size_t err_len);

/* ---- helpers for publishers ----------------------------------------------------- */

/** Convenience kv constructors (value copied; key must be static). */
em_kv_t em_kv_f64(const char *key, double v);
em_kv_t em_kv_i64(const char *key, int64_t v);
em_kv_t em_kv_bool(const char *key, bool v);
em_kv_t em_kv_str(const char *key, const char *v);   /* truncates at 47 */

/**
 * Enabled rules' `match` values for one selector/key: how a source
 * derives its pre-filter (the hot-source rule): mqtt asks for
 * (`"mqtt.rx"`, `"topic"`) at start and subscribes ONLY those topics.
 * Valid after the settings boot pass. @return entries written.
 */
int event_manager_rule_match_values(const char *selector, const char *key,
                                    char (*out)[64], int max);

/* ---- observability ---------------------------------------------------------------- */

typedef struct
{
    uint32_t published;
    uint32_t dropped;           /* event queue full (oldest evicted)       */
    uint32_t fired;             /* rule matched + action ran OK            */
    uint32_t action_errors;
    uint32_t suppressed;        /* cooldown holds                          */
    uint32_t blocking_dropped;  /* worker-pool job queue full (oldest)     */
    uint16_t sources, actions, values, rules, timers;
    bool     running;
    /* while the unit sleeps (2026-12-10) */
    uint8_t  mode;              /* event_manager_mode_t                    */
    uint8_t  asleep_rules;      /* enabled rules with `asleep`             */
    uint8_t  kept_now;          /* actions waiting for a wake              */
    uint32_t kept;              /* actions kept for a wake, this boot      */
    uint32_t kept_sent;         /* kept actions that ran OK after a wake   */
    uint32_t kept_dropped;      /* kept actions given up (refused wake, a
                                   full store, an output that is off)      */
} event_manager_stats_t;

esp_err_t event_manager_stats(event_manager_stats_t *out);

/** Registry occupancy for the WICAN CAPS boot line / health surface
 *  (standard §12): sources and actions are the cross-component tables. */
void event_manager_capacity(size_t *src_used, size_t *src_cap,
                            size_t *act_used, size_t *act_cap);

/** The /api/events discovery + log routes (own-routes pattern §9.1). */
esp_err_t event_manager_register_http(void);

#ifdef __cplusplus
}
#endif
