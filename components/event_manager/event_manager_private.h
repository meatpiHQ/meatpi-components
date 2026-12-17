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
 * @file event_manager_private.h
 * @brief Internal types + pure-module contracts shared by the .c files
 *        and the host suite. Not part of the public API.
 */
#pragma once

#include "event_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

/* bounds (settings arrays cap at 16 per the validator; meatpi OK'd) */
#define EM_RULES_MAX   16
#define EM_TIMERS_MAX  4
#define EM_MATCH_MAX   4
#define EM_WHEN_MAX    4
#define EM_SOURCES_MAX 40    /* 30 registered 2026-12-15 (status.changed); add-ons (§12) */
#define EM_ACTIONS_MAX 24    /* 14 registered                              */
#define EM_VALUES_MAX  24    /* 7 registered                               */
#define EM_WITH_MAX    384   /* serialized `with` object per rule        */
#define EM_RING        32    /* /api/events/log entries                  */

#define EM_NAME_LEN 32
#define EM_SEL_LEN  33       /* "source.name"                            */
#define EM_KEY_LEN  16
#define EM_VALUE_LEN 40      /* a live-value template in `when`         */

/* while the unit sleeps (2026-12-10) */
#define EM_ASLEEP_GAP_MS  60000u /* a rule fires once a minute at most     */
#define EM_DEFER_MAX      8      /* actions kept for a wake                */
#define EM_DEFER_WITH     768    /* a kept action's rendered `with`        */
#define EM_DEFER_ASKS_MAX 3      /* wakes one kept action may ask for      */
#define EM_DEFER_TRIES_MAX 6     /* runs of one kept action that may fail  */

typedef enum
{
    EM_OP_EQ = 0,
    EM_OP_NE,
    EM_OP_GT,
    EM_OP_GE,
    EM_OP_LT,
    EM_OP_LE,
    EM_OP_CHANGED,
    EM_OP_CONTAINS,
} em_op_t;

typedef struct
{
    char   key[EM_KEY_LEN];
    bool   is_num;              /* number (or bool as 0/1) vs string      */
    double num;
    char   str[EM_STR_MAX];
} em_operand_t;

typedef struct
{
    char         key[EM_KEY_LEN];
    em_op_t      op;
    em_operand_t val;           /* unused for `changed`                   */
    /* "${autopid.SOC}": a LIVE value rendered when the rule fires (then
       key is empty), conditions on state the trigger does not carry
       (2026-09-17, the Rules Builder) */
    char         value[EM_VALUE_LEN];
} em_when_t;

typedef struct
{
    char         name[EM_NAME_LEN];
    bool         enabled;
    char         on[EM_SEL_LEN];            /* "source.name"              */
    em_operand_t match[EM_MATCH_MAX];       /* key inside operand         */
    uint8_t      n_match;
    em_when_t    when[EM_WHEN_MAX];
    uint8_t      n_when;
    char         action[EM_NAME_LEN];       /* `do`                       */
    char         with_json[EM_WITH_MAX];    /* serialized object or ""    */
    uint32_t     cooldown_ms;
    /* a "while" rule: the action is applied when the conditions come
       true and reversed (run with "undo":true) when they stop holding,
       on the next trigger event, or on the 1 s live re-check */
    bool         undo;
    /* "Run while WiCAN sleeps" (2026-12-10): without it the rule is not
       looked at while the unit sleeps or is awake only to send */
    bool         asleep;
    /* "May wake the car": a rule whose action reaches the car needs it on
       top of `asleep` */
    bool         wake_car;
    /* 2026-12-03 (GitHub issue #1048: a group polled only while the car
       says so is a while-rule): the undo waits this long after the
       conditions stop holding, and does not come when they hold again
       meanwhile (a blip; the time a car's modules stay awake) */
    uint32_t     hold_ms;
    /* a live value older than this does not hold (a bus gone quiet leaves
       its last "on" behind); 0 = any age. Needs a provider that knows the
       age (event_manager_register_value_age), else every value is fresh */
    uint32_t     fresh_ms;
} em_rule_t;

/** Per-rule runtime state (RAM only; `changed` is per-boot by design). */
typedef struct
{
    int64_t last_fire_us;       /* 0 = never                              */
    struct
    {
        bool   valid;
        bool   is_num;
        double num;
        char   str[EM_STR_MAX];
    } last[EM_WHEN_MAX];        /* previous value per `changed` condition */
    bool       active;          /* undo rules: the action is in effect    */
    uint32_t   fired;           /* the action ran (or was queued) OK      */
    int64_t    last_fired_us;   /* 0 = never                              */
    em_event_t last_ev;         /* undo rules: the event that (re)armed
                                   them, re-checked against live values */
    bool       ev_failed;       /* the last event's conditions failed    */
    int64_t    release_us;      /* hold_ms: the conditions stopped holding
                                   at, the undo waits; 0 = not waiting    */
    bool       let_go_stale;    /* undone for a value's age alone: the
                                   pass between events applies the rule
                                   again when the value is back as it was
                                   (2026-12-11)                           */
} em_rule_state_t;

/** Settings-applied timer config (the engine owns the esp_timer handles). */
typedef struct
{
    char     name[EM_KEY_LEN];
    uint32_t period_s;
} em_timer_cfg_t;

/* ---- pure: rules parse (event_manager_rules.c) + evaluation
        (event_manager_eval.c), both host-tested ------------------------------ */

/** Parse+shape-validate the rules array. Registry-existence checks are
 *  the caller's (they need the live registries). */
esp_err_t em_rules_parse(const cJSON *rules, em_rule_t *out, int max,
                         int *count, char *err, size_t err_len);

const em_kv_t *em_event_get(const em_event_t *ev, const char *key);

/** All `match` filters hold (typed equality). */
bool em_rule_match(const em_rule_t *r, const em_event_t *ev);

/** All `when` conditions hold (AND). Updates the `changed` slots in
 *  @p st for EVERY call (i.e. every event that passed `match`). */
bool em_rule_when(const em_rule_t *r, const em_event_t *ev,
                  em_rule_state_t *st);

/** Cooldown gate: true = allowed to fire (stamps last_fire_us). */
bool em_rule_cooldown_ok(const em_rule_t *r, em_rule_state_t *st,
                         int64_t now_us);

/* ---- pure: templates (event_manager_template.c, host-tested) --------------- */

/** Resolver for names not carried by the event (pull values): renders
 *  the value into @p out as a string. May be NULL. */
typedef esp_err_t (*em_tpl_resolver_t)(const char *name, char *out,
                                       size_t out_len);

/**
 * Substitute ${key} in @p tpl: event kv first (+ builtins `ts` = ts_us,
 * `source`, `name`), then @p resolver, else the literal `null`.
 * Event values render raw (f64 %g, i64 decimal, bool true/false,
 * strings verbatim: the template author adds JSON quotes).
 * ESP_ERR_INVALID_SIZE when @p out overflows.
 */
esp_err_t em_template_render(const char *tpl, const em_event_t *ev,
                             em_tpl_resolver_t resolver, char *out,
                             size_t out_len);

/** Render one kv value as a raw string (the template formatting rules). */
void em_kv_render(const em_kv_t *kv, char *out, size_t out_len);

/** `when` with live values: conditions carrying `value` ("${...}") are
 *  rendered through @p resolver (NULL = they never hold); the rest read
 *  the trigger's fields as before. Updates `changed` slots like
 *  em_rule_when. */
bool em_rule_when_ex(const em_rule_t *r, const em_event_t *ev,
                     em_rule_state_t *st, em_tpl_resolver_t resolver);

/** True when any condition reads a live value. */
bool em_rule_has_live(const em_rule_t *r);

/** The between-events re-check of an ACTIVE undo rule: only its
 *  live-value conditions (never `changed`, never trigger fields, those
 *  move only with a new event), against the stored last_ev. True when
 *  there is nothing live to re-check. */
/** Every condition is a live value the pass between events can judge
 *  (none on the trigger's own field, none `changed`), and there is one. */
bool em_rule_all_live(const em_rule_t *r);

/** What the live-value conditions say now. */
typedef enum
{
    EM_LIVE_HOLDS = 0,  /* every one holds, on a value young enough        */
    EM_LIVE_STALE,      /* none fails, but a value is older than fresh_ms  */
    EM_LIVE_FAILS,      /* one fails on a value that is young enough       */
} em_live_t;

em_live_t em_rule_live(const em_rule_t *r, const em_rule_state_t *st,
                       em_tpl_resolver_t resolver);

bool em_rule_live_holds(const em_rule_t *r, const em_rule_state_t *st,
                        em_tpl_resolver_t resolver);

/** What a matched event means for a rule (pure, host-tested): plain rules
 *  RUN whenever `when` holds; a while-rule (`undo`) RUNs on the first
 *  holding event (the caller sets st->active once the action was applied,
 *  after its cooldown check), stores that event for the live re-check,
 *  and UNDOes on the first event where the conditions stop holding. */
typedef enum
{
    EM_STEP_NONE = 0,
    EM_STEP_RUN,
    EM_STEP_UNDO,
} em_step_t;

em_step_t em_rule_step(const em_rule_t *r, em_rule_state_t *st, bool holds,
                       const em_event_t *ev, int64_t now_us);

/** The engine's whole per-event decision for one rule: selector + `match`
 *  filter, `when` (live values through @p resolver), the while-rule step,
 *  the cooldown gate (RUN only when it passes; @p suppressed set when it
 *  did not). The caller runs the action and, on success, calls
 *  em_rule_applied() so an undo rule becomes active. Pure: the host
 *  scenario tests replay whole rule combinations through it. */
em_step_t em_rule_decide(const em_rule_t *r, em_rule_state_t *st,
                         const em_event_t *ev, const char *selector,
                         int64_t now_us, em_tpl_resolver_t resolver,
                         bool *suppressed);
void em_rule_applied(const em_rule_t *r, em_rule_state_t *st);

/** em_rule_decide() with a floor under the rule's cooldown: asleep a rule
 *  fires once per @p min_cooldown_ms at most, whatever its own says. */
em_step_t em_rule_decide_min(const em_rule_t *r, em_rule_state_t *st,
                             const em_event_t *ev, const char *selector,
                             int64_t now_us, em_tpl_resolver_t resolver,
                             bool *suppressed, uint32_t min_cooldown_ms);

/** The dispatcher's periodic pass over ACTIVE while-rules with live
 *  conditions: true (and st->active cleared) when the undo is due, the
 *  caller runs the action with undo against st->last_ev. */
/** Between events: a while rule that em_rule_recheck() undid for a
 *  value's age alone (`let_go_stale`) and whose live conditions hold again
 *  on young values. True = apply the action again (then
 *  em_rule_applied()). Without it such a rule stayed off for good when
 *  the value came back as it was: a value is announced when it changes,
 *  so no event came (2026-12-11; the rule of GitHub issue #1048). A value
 *  that is back and fails ends the wait. Pure. */
bool em_rule_rearm(const em_rule_t *r, em_rule_state_t *st, int64_t now_us,
                   em_tpl_resolver_t resolver);

bool em_rule_recheck(const em_rule_t *r, em_rule_state_t *st,
                     int64_t now_us, em_tpl_resolver_t resolver);

/** The age of a live value (2026-12-03, a rule's fresh_ms): ESP_OK and
 *  @p age_ms, or an error when its provider does not say (then it counts
 *  as fresh). The engine sets the registry's; the host tests their own. */
typedef esp_err_t (*em_age_reader_t)(const char *name, uint32_t *age_ms);
void em_eval_set_age_reader(em_age_reader_t reader);

/** `undo` is only valid on actions that can reverse themselves; the
 *  settings validator supplies the registry lookup. Error names the rule. */
esp_err_t em_rules_validate_undo(const em_rule_t *rules, int count,
                                 bool (*undoable)(const char *action),
                                 char *err, size_t err_len);

/* ---- pure: while the unit sleeps (event_manager_defer.c, host-tested) ------ */

/** `asleep` and `wake_car` against the action's class; the settings
 *  validator supplies the registry lookup (an em_asleep_t, -1 = unknown
 *  action, checked elsewhere). Error names the rule. */
esp_err_t em_rules_validate_asleep(const em_rule_t *rules, int count,
                                   int (*class_of)(const char *action),
                                   char *err, size_t err_len);

/** What the mode means for a rule that fired. */
typedef enum
{
    EM_GATE_SKIP = 0,   /* not while the unit sleeps                       */
    EM_GATE_RUN,        /* run it now                                      */
    EM_GATE_KEEP,       /* keep it for a wake                              */
    EM_GATE_DROP,       /* nothing to do with it (output off, no car)      */
} em_gate_t;

em_gate_t em_asleep_gate(event_manager_mode_t mode, bool car,
                         const em_rule_t *r, em_asleep_t cls, em_out_t out);

/** One kept action. No pointer is stored: the trigger's keys are text, the
 *  record is read by a later boot, possibly of another firmware. */
typedef struct
{
    char    key[EM_KEY_LEN];
    uint8_t type;                   /* em_val_type_t                       */
    union
    {
        double  f64;
        int64_t i64;
        bool    b;
        char    str[EM_STR_MAX];
    } v;
} em_defer_kv_t;

typedef struct
{
    uint8_t       used;
    uint8_t       cls;              /* em_asleep_t                         */
    uint8_t       asks;             /* wakes spent on it, undelivered      */
    uint8_t       n;                /* trigger fields                      */
    uint16_t      seq;              /* age: the lowest is the oldest       */
    uint8_t       parked;           /* asks no more: waits for any wake    */
    uint8_t       tries;            /* runs that did not deliver it        */
    char          rule[EM_NAME_LEN];
    char          action[EM_NAME_LEN];
    char          source[16];
    char          name[16];
    em_defer_kv_t kv[EM_KV_MAX];
    char          with[EM_DEFER_WITH];
} em_defer_entry_t;

#define EM_DEFER_MAGIC   0x454D4B31u /* "EMK1" */
#define EM_DEFER_VERSION 2

/** The store, as it lies in PSRAM .noinit (standard §2: the guard first,
 *  magic + version + size + CRC, the owner syncs after every change). */
typedef struct
{
    uint8_t          mspi_tuning_guard[64];
    uint32_t         magic;
    uint16_t         version;
    uint16_t         size;          /* sizeof(em_defer_store_t)            */
    uint16_t         next_seq;
    uint16_t         reserved;
    uint32_t         crc;           /* over e[]                            */
    em_defer_entry_t e[EM_DEFER_MAX];
} em_defer_store_t;

bool em_defer_valid(const em_defer_store_t *s);
void em_defer_reset(em_defer_store_t *s);       /* empty + sealed          */
void em_defer_seal(em_defer_store_t *s);        /* after a change          */
int  em_defer_count(const em_defer_store_t *s);

/** Keep one action: a rule has one entry, its newest firing. That one
 *  inherits the wakes the last one has cost (three wakes at most for what a
 *  rule has undelivered, however often it fires meanwhile) and may ask
 *  again where the last one was parked. A full store gives up its oldest
 *  entry (@p evicted set). Returns the slot, or -1 when @p with does not
 *  fit. Sealed. */
int em_defer_put(em_defer_store_t *s, const char *rule, const char *action,
                 em_asleep_t cls, const char *with, const em_event_t *trigger,
                 bool *evicted);

/** The trigger of a kept action; the keys point into @p e. */
void em_defer_event(const em_defer_entry_t *e, em_event_t *out);

void em_defer_take(em_defer_store_t *s, int slot);  /* delivered or given up */

/** A wake is over. A short wake: what is left has cost one ask. A normal
 *  one: what is left is parked (it waits for any later wake), and a firing
 *  of its rule in the sleep that begins has its three wakes again. Sealed. */
void em_defer_wake_end(em_defer_store_t *s, bool short_wake);

/** Entries that may still ask for a wake, by what they need (each may be
 *  NULL): the network, the car. True = one at least. */
bool em_defer_wants_wake(const em_defer_store_t *s, bool *net, bool *car);

/** May this entry ask for a wake? */
bool em_defer_asks(const em_defer_store_t *s, int slot);

/** This entry asks no more: it waits for any later wake. Sealed. */
void em_defer_park(em_defer_store_t *s, int slot);

/** The battery guard refused a wake for the car (@p car) or for the
 *  network: the entries that asked for the car are given up (their count is
 *  returned), those for the network are parked. Sealed. */
int em_defer_refuse(em_defer_store_t *s, bool car);

/** One more run of this entry begins. False = it has had its
 *  EM_DEFER_TRIES_MAX: give it up. Sealed. */
bool em_defer_try(em_defer_store_t *s, int slot);

/** A kept action on its way carries a ticket: the slot and the entry's own
 *  number, so that its end never touches another firing that took the slot
 *  meanwhile. -1 = not a kept action. */
#define EM_KEPT_NONE (-1)
int  em_kept_ticket(const em_defer_store_t *s, int slot);
bool em_kept_is(const em_defer_store_t *s, int ticket, int *slot);

/* ---- status providers (event_manager_status_core.c, pure; _status.c) ---- */

#define EM_STATUS_MAX       16
#define EM_STATUS_ID_LEN    16   /* with the NUL */
#define EM_STATUS_LABEL_LEN 40   /* with the NUL */

typedef struct
{
    char             id[EM_STATUS_ID_LEN];
    char             label[EM_STATUS_LABEL_LEN];
    em_status_read_t read;
    uint8_t          last;   /* the value last announced; the dispatcher's only */
} em_status_t;

/** The table (append-only; ids unique). Same results as the public call, minus
 *  the pull value (event_manager_status.c adds that). */
esp_err_t em_status_add(const char *id, const char *label, em_status_read_t read);
int em_status_count(void);
const em_status_t *em_status_at(int i);               /* NULL past the end */
const em_status_t *em_status_find(const char *id);    /* NULL when unknown */
int em_status_index(const char *id);                  /* -1 when unknown   */

/** The poll's edge logic (2026-12-15), dispatcher only: read provider @p i
 *  now into @p ready and remember it; true when it differs from the last value
 *  announced. An unknown index: false. When the announcement then fails (the
 *  queue is not taking events), em_status_unobserve() puts the old value back
 *  so the next pass finds the edge again. */
bool em_status_observe(int i, bool *ready);
void em_status_unobserve(int i, bool ready);

/** The hint a provider leaves (event_manager_status_changed): any task. The
 *  dispatcher takes it (true once per mark) and looks at every provider. */
void em_status_mark_dirty(void);
bool em_status_dirty(void);        /* peek, for the dispatcher's wait loop */
bool em_status_take_dirty(void);
void em_status_reset(void);                           /* host tests only   */

/** status.changed {id, ready} */
void em_status_fill(em_event_t *ev, const char *id, bool ready);

/** The dispatcher's pass (once a second, or at once after a provider's hint):
 *  every provider whose reading differs from the last one announced publishes
 *  status.changed and tells the observer. The ONLY place that reads, compares
 *  and publishes (event_manager_status.c). */
void em_status_poll(void);

/** Declare the status.changed source and the status. value prefix
 *  (event_manager_init). */
void em_status_declare(void);

/** `when` (a rule's array) against @p res; see event_manager_eval_when(). */
esp_err_t em_eval_when(const cJSON *when, em_tpl_resolver_t res, bool *out,
                       char *err, size_t err_len);

#ifndef EM_HOST_TEST
/* ---- asleep half (event_manager_asleep.c): the mode, the store of kept
        actions and their delivery after a wake ------------------------------- */

void em_asleep_boot(void);                      /* the store: valid or empty */
event_manager_mode_t em_asleep_mode(bool *car);
void em_asleep_count_rules(int n);              /* settings apply            */

/** Keep a rendered action for a wake and ask for one. Takes @p with. */
void em_asleep_keep(const em_rule_t *rule, const em_action_t *action,
                    cJSON *with, const em_event_t *ev);

/** Dispatcher, every pass: one attempt per kept action and boot. */
void em_asleep_pump(void);

/** The attempt on a kept action is over (dispatcher or a worker). */
void em_asleep_done(int ticket, bool ok);

void em_asleep_dispatching(bool on);            /* for asleep_busy()        */
void em_asleep_stats(event_manager_stats_t *out);

/** A rule with `asleep` and an event, while the unit sleeps or is awake
 *  only to send: decide, then run, keep or leave. True = ran or kept. */
bool em_asleep_fire(const em_rule_t *rule, int r, em_rule_state_t *st,
                    const em_event_t *ev, const char *selector, int64_t now_us,
                    event_manager_mode_t mode, bool car, bool *suppressed);

/* the engine half's, for the asleep half (dispatcher only) */
cJSON *em_render_action(const em_rule_t *rule, const em_event_t *ev, bool undo);

/** Run (inline) or queue (blocking) a rendered action. Takes @p with.
 *  @p kept: the ticket of the kept action it is, EM_KEPT_NONE for a rule's
 *  own firing. */
bool em_exec_action(const em_action_t *action, cJSON *with,
                    const em_event_t *ev, int rule, int kept);
int em_events_waiting(void);
const em_rule_state_t *em_rule_state(int r);  /* NULL past the table */
em_rule_state_t *em_rule_state_rw(int r);     /* the dispatcher's own */
/** Render the rule's `with` and run (inline) or queue (blocking) its
 *  action; @p undo = its undo. True = ran OK or was queued. */
bool em_run_action(const em_rule_t *rule, int r, const em_event_t *ev,
                   bool undo);
/** The pass between events (event_manager_recheck.c). Dispatcher only. */
void em_recheck_pass(void);
int em_jobs_active(void);       /* blocking actions queued or running */

/* ---- registry half (event_manager_registry.c): registries, the log
        ring, the JSON builders. The engine half (event_manager.c) owns
        the queue/dispatcher/rules/settings/timers. ----------------------- */

const em_action_t *em_find_action(const char *name);
esp_err_t em_value_resolve(const char *name, char *out, size_t out_len);
/** A live value's age (its provider's age reader), for a rule's fresh_ms */
esp_err_t em_value_age(const char *name, uint32_t *age_ms);

/** The action event_manager_reapply() asked for, once: true and its name in
 *  @p out and when it was asked in @p since_us (dispatcher, 2026-12-03). */
bool em_reapply_take(char *out, size_t out_len, int64_t *since_us);
void em_ring_append(const em_event_t *ev, uint16_t fired);
int em_source_count(void);
int em_action_count(void);
int em_value_count(void);
bool em_selector_known(const char *selector);   /* "source.name"        */

/* ---- settings half (event_manager_settings.c): descriptor + the parsed
        boot-applied config. The engine half owns runtime state (rule
        states, timer handles, the stop latch), index-aligned with these. */

/** Register the "event_manager" descriptor with settings_manager. */
esp_err_t em_settings_register(void);

bool em_settings_enabled(void);        /* settings `enabled` (true pre-apply) */
bool em_settings_is_configured(void);  /* boot apply ran (standard §4.3)      */

const em_rule_t *em_settings_rules(void);        /* EM_RULES_MAX slots     */
const em_timer_cfg_t *em_settings_timer_cfg(int idx); /* NULL past end    */
int em_settings_timer_count(void);

/* rule-table introspection (also used by the registry's log builder) */
int em_rule_count(void);
const char *em_rule_name(int idx);

/* JSON builders for the http surface */
cJSON *em_core_sources_json(void);
cJSON *em_core_actions_json(void);
cJSON *em_core_values_json(void);
cJSON *em_core_status_json(void);   /* event_manager_status.c */
cJSON *em_core_log_json(void);      /* stats + the event ring            */
cJSON *em_core_rules_json(void);    /* per-rule runtime: fired, active   */
#endif

#ifdef __cplusplus
}
#endif
