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
 * @file ble_manager_private.h
 * @brief Internal API between ble_manager translation units, incl. the pure
 *        layer (host-testable: no BT stack deps).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "ble_manager.h" /* channel descriptor / event types */

#ifdef __cplusplus
extern "C" {
#endif

#define BLM_SEND_BUF_SIZE  490  /* legacy BLE_SEND_BUF_SIZE               */
#define BLM_CLI_MAX        1024 /* legacy BLE_CMDLINE_MAX                 */
#define BLM_NAME_MAX       32
/* the pipe's tx queue, in chunks of 128 bytes: 16 KB in external RAM. A
   unit from the bridge (up to 1 KB) needs 8, and it goes in whole or not
   at all (blm_io_queue_tx) */
#define BLM_TX_QUEUE_DEPTH 128

/* ---- pure helpers (ble_manager_pack.c: host-tested) ------------------------ */

/** Packets needed to flush `pending` buffered bytes plus `add` new ones at
 *  `max_data` bytes per packet (legacy round-up math). */
int blm_pack_packets_needed(size_t pending, size_t add, size_t max_data);

/**
 * Legacy fill step: append from in[consumed..] into buf (current fill
 * *buf_len, capacity max_data). Advances *consumed and *buf_len.
 * Returns true when buf is full and must be flushed.
 */
bool blm_pack_fill(uint8_t *buf, size_t *buf_len, size_t max_data,
                   const uint8_t *in, size_t in_len, size_t *consumed);

/** Queue slots (chunks of BLE_MANAGER_CHUNK_SIZE) that `len` bytes need. */
size_t blm_pack_chunks(size_t len);

/** Device name from the device id: "WiC_<id>" (legacy ble_uid). */
void blm_ident_name(const char *device_id, char *name, size_t name_len);

/** Serial number from the device name: legacy rule verbatim:
 *  serial = dev_name + 7 (the on-air value existing tools see). */
void blm_ident_serial(const char *dev_name, char *serial, size_t serial_len);

/** Map a dBm setting to the nearest supported ESP32-S3 level (-12..+9 in
 *  3 dB steps, legacy switch). Returns the clamped dBm actually used. */
int blm_ident_clamp_tx_power(int dbm);

/** Map the conn_profile setting to the connection window the peripheral
 *  REQUESTS on connect (units of 1.25 ms): "ios" (default, legacy
 *  20–40 ms) or "android_fast" (7.5–15 ms, max performance). The central
 *  decides whether to honor the request. */
void blm_ident_conn_window(const char *profile, uint16_t *min_units,
                           uint16_t *max_units);

/* BLE 5 as settings (2026-09-21): the PHY the device PREFERS and the
   advertising set(s) it runs. Masks/modes are stack-agnostic. */
#define BLM_PHY_1M    0x01u
#define BLM_PHY_2M    0x02u
#define BLM_PHY_CODED 0x04u

#define BLM_ADV_LEGACY   0u   /* the 4.2-visible set only (today's bytes)   */
#define BLM_ADV_EXTENDED 1u   /* the 5.0 extended set only                  */
#define BLM_ADV_BOTH     2u   /* both sets at once                          */

/** `phy` setting -> preferred PHY mask ("1m"/unknown = 1M, "2m" = 2M,
 *  "coded" = coded, "auto" = 1M|2M). */
uint8_t blm_ident_phy_mask(const char *phy);

/** `advertising` setting -> BLM_ADV_* ("legacy"/unknown = legacy). */
uint8_t blm_ident_adv_mode(const char *mode);

/* ---- Bluetooth memory profile (v5, 2026-10-31) --------------------------------
   The ESP32-S3 controller's sizing is RUNTIME (esp_bt_controller_config_t,
   read once at esp_bt_controller_init), so a setting trades internal RAM
   for Bluetooth features at the next boot, the way wifi_ram_profile does
   for the WiFi driver. The mapping below is pure (host-tested); the two
   GATT backends apply it through blm_ctrl_configure() (ble_manager_ctrl.h). */

typedef enum
{
    BLM_RAM_FULL = 0,   /* the build's Kconfig values: today's behaviour     */
    BLM_RAM_LEAN,       /* one phone, legacy advertising on 1M, no scanning  */
    BLM_RAM_CUSTOM,     /* the three knobs                                   */
} blm_ram_profile_t;

typedef struct
{
    uint8_t  max_act;      /* controller activities = connections + advertising
                              instances, 828 B each; 2..10                    */
    uint8_t  acl_tx_bufs;  /* static ACL TX buffers, about 270 B each; 0..12  */
    uint16_t scan_cache;   /* scan duplicate cache entries, 10..1000; 0 = the
                              scan feature and its caches off                 */
    bool     ble5;         /* the controller's BLE 5 feature set: ALWAYS the
                              build's (the NimBLE host is compiled with it and
                              esp_bt.h ties the two; a controller without it
                              crashed the device at the stack bring-up, three
                              times, into the park brake, 2026-10-31). Reported
                              on /api/ble, never a knob                       */
} blm_ram_cfg_t;

/* the Lean set (measured on the bench unit: README, "Bluetooth memory
   profile") */
#define BLM_RAM_LEAN_MAX_ACT     2
#define BLM_RAM_LEAN_ACL_TX_BUFS 12
#define BLM_RAM_LEAN_SCAN_CACHE  0

/** `ble_ram_profile` word -> profile ("lean" and anything unknown = lean,
 *  the default). */
blm_ram_profile_t blm_ident_ram_profile(const char *word);
const char *blm_ident_ram_profile_word(blm_ram_profile_t profile);

/** The controller sizing for @p profile: full = @p full (the build's
 *  defaults as BT_CONTROLLER_INIT_CONFIG_DEFAULT() carries them), lean =
 *  the BLM_RAM_LEAN_* set, custom = @p custom clamped to the controller's
 *  ranges. */
void blm_ident_ram_config(blm_ram_profile_t profile, const blm_ram_cfg_t *full,
                          const blm_ram_cfg_t *custom, blm_ram_cfg_t *out);

/** on_validate: why a combination is refused (lean with extended
 *  advertising or a PHY other than 1M, a custom scan cache of 1..9),
 *  NULL when it is fine. */
const char *blm_ident_ram_check(blm_ram_profile_t profile, uint8_t adv_mode,
                                uint8_t phy_mask, int scan_cache);

/** on_migrate (v4 -> v5): the profile a stored v4 object gets: "full" when
 *  it chose a BLE 5 option (kept), NULL = the schema default otherwise. */
const char *blm_ident_ram_migrated(uint8_t adv_mode, uint8_t phy_mask);

/** `address` word -> the private (rotating) address? "private" = true,
 *  "public", NULL and anything unknown = false (the default, 4.x parity). */
bool blm_ident_address_private(const char *word);
const char *blm_ident_address_word(bool private_address);

/* ---- the pairing guard, the pure half (ble_manager_pairguard.c: host-tested;
   2026-12-04, the EU cybersecurity list's item A7) ------------------------------
   Bluetooth runs only with a passkey of the owner's own, and failed pairings
   in a row cost a growing wait. The reasons and the numbers are in the file's
   head and in README "The pairing guard". */

#define BLM_FACTORY_PASSKEY 123456u

/** on_validate: Bluetooth switched on with the factory passkey is refused
 *  (the reason for the API and the page), NULL when it is fine. */
const char *blm_ident_passkey_check(bool enabled, uint32_t passkey);

#define BLM_PG_MAGIC     0x42504731u    /* the record is this guard's        */
#define BLM_PG_FREE      2u             /* failures in a row that cost nothing */
#define BLM_PG_BASE_S    60u            /* the wait behind the third          */
#define BLM_PG_FACTOR    4u             /* ... times this for each further one */
#define BLM_PG_CAP_S     86400u         /* ... up to a day                    */
#define BLM_PG_FORGET_S  (7u * 86400u)  /* this long without a failure, in one
                                           boot: the row is over              */
#define BLM_PG_FAILS_MAX 1000u          /* the count's ceiling                */

/** What outlives a restart (RTC memory on the unit). */
typedef struct
{
    uint32_t magic;
    uint16_t fails;      /* failed pairings in a row                       */
    uint16_t key_tag;    /* blm_pg_key_tag of the passkey they were against */
    uint32_t check;      /* over the three: RTC memory holds anything at
                            power-on                                        */
} blm_pg_record_t;

typedef struct
{
    blm_pg_record_t *rec;
    uint32_t until_s;      /* uptime second a pairing is heard again; 0 = now */
    uint32_t last_fail_s;  /* uptime second of the last failure (or the boot) */
} blm_pg_t;

uint16_t blm_pg_key_tag(uint32_t passkey);
bool     blm_pg_record_valid(const blm_pg_record_t *rec);
/** The wait that follows the @p fails th failure in a row, seconds. */
uint32_t blm_pg_wait_of(uint16_t fails);
/** At boot: a record that is not valid, or that counted against another
 *  passkey, starts empty; a kept count starts its wait again from @p now_s. */
void     blm_pg_init(blm_pg_t *pg, blm_pg_record_t *rec, uint32_t passkey,
                     uint32_t now_s);
/** Seconds a new pairing must still wait, 0 = it is heard. */
uint32_t blm_pg_left(blm_pg_t *pg, uint32_t now_s);
/** A pairing in which the passkey was in play did not succeed. Returns the
 *  wait that follows. */
uint32_t blm_pg_fail(blm_pg_t *pg, uint32_t now_s);
/** A pairing succeeded, or the owner lifted the wait: the row is over. */
void     blm_pg_ok(blm_pg_t *pg);
uint16_t blm_pg_fails(const blm_pg_t *pg);

/* ---- the pairing guard at run time (ble_manager_pairing.c) -------------------- */

/** At the stack bring-up, before the first connection: reads the kept
 *  record against the passkey of this boot. */
void     blm_pair_boot(uint32_t passkey);
/** A new pairing is not heard yet; @p left_s (may be NULL) gets the rest. */
bool     blm_pair_waiting(uint32_t *left_s);
/** The backend put the passkey into play for a pairing on the link. */
void     blm_pair_on_started(void);
/** That pairing ended: with a secured link, or not. Without a pairing in
 *  play it does nothing (a bonded phone whose key no longer fits is no
 *  guess at the passkey). */
void     blm_pair_on_result(bool secured);
/** The link ended; a pairing still in play counts as failed. */
void     blm_pair_on_link_down(void);
/** A pairing was turned away because of the wait: one W line, paced. */
void     blm_pair_on_refused(void);
/** The owner lifts the wait and ends the row (the page, the console). */
void     blm_pair_reset(void);
void     blm_pair_status(uint16_t *fails, uint32_t *left_s);

/* ---- the pairing window, the pure half (ble_manager_pairguard.c: host-tested;
   2026-12-05, the EU cybersecurity list) ----------------------------------------
   The passkey is a fixed number and every failed pairing tells a stranger
   a little of it (the guard's file head). The window takes the stranger's
   tries away: a new pairing is heard only for some minutes after the owner
   did something that calls for one. Rules and numbers: README "The pairing
   window". */

#define BLM_PW_MIN_DEFAULT 5u   /* the setting's default, minutes */
#define BLM_PW_MIN_MAX     60u

typedef struct
{
    uint32_t window_s;   /* how long an opening lasts; 0 = it has no end      */
    uint32_t until_s;    /* uptime second the opening ends (while it has one) */
    bool     open;
} blm_pw_t;

/** How long an opening lasts, seconds: the setting's minutes; 0 (no end)
 *  for 0 minutes and for a device that keeps no pairings (`bonding` off:
 *  every connection pairs anew, a window would end Bluetooth there). */
uint32_t blm_pw_window_s(uint32_t window_min, bool bonding);
/** Whether a start opens pairing by itself. `pairing_at_boot` off: never.
 *  Without a window: always (the behaviour before the window). With one:
 *  at the first start with Bluetooth on (@p first_on) and at the first
 *  start with a new passkey (@p new_key). */
bool     blm_pw_opens_at_start(bool at_boot, uint32_t window_s, bool first_on,
                               bool new_key);
void     blm_pw_init(blm_pw_t *pw, uint32_t window_s);
/** Opens pairing at @p now_s; an opening that is on starts its time again.
 *  Returns the seconds it lasts, 0 = no end. */
uint32_t blm_pw_open(blm_pw_t *pw, uint32_t now_s);
void     blm_pw_close(blm_pw_t *pw);
/** Pairing is open at @p now_s (an opening whose time is over ends here). */
bool     blm_pw_is_open(blm_pw_t *pw, uint32_t now_s);
/** Seconds the opening still lasts; 0 = closed, or open without an end. */
uint32_t blm_pw_left(blm_pw_t *pw, uint32_t now_s);
/** A pairing succeeded: an opening with an end is used up (one phone an
 *  opening), one without an end stays. Returns whether pairing closed. */
bool     blm_pw_on_paired(blm_pw_t *pw);

/* ---- the pairing window at run time (ble_manager_pairing.c) -------------------- */

/** At the stack bring-up: the window of this boot, and whether this start
 *  opens it (@p why for the log: what the owner did). A stop and a start
 *  of the stack within one boot leave the window as it is. */
void     blm_pair_window_boot(uint32_t window_s, bool open, const char *why);
/** The owner opens pairing. Returns the seconds it lasts, 0 = no end. */
uint32_t blm_pair_window_open(ble_manager_pairing_by_t by, const char *who);
void     blm_pair_window_close(void);
/** Pairing is open; @p left_s (may be NULL) gets the rest, 0 = no end. */
bool     blm_pair_window_is_open(uint32_t *left_s);
/** How long an opening lasts on this boot, 0 = no end. */
uint32_t blm_pair_window_s(void);
/** A pairing was turned away because pairing is closed: one W line, paced,
 *  and the security log. */
void     blm_pair_on_closed(void);

/* ---- a new passkey ends the stored pairings (2026-12-04, item A7) -------------
   A pairing proves that its phone knew the passkey of that day. With a new
   passkey the stored pairings (the bonds) are of the old one, and a phone
   that was paired with the factory passkey must not stay a paired phone,
   least of all one whose requests count as logged in. The unit keeps a tag
   of the passkey its bonds belong to (NVS) and forgets every bond when the
   passkey of a boot is another one. Pure: ble_manager_pairguard.c; the NVS
   note and the log lines: ble_manager_bonds.c; the store: the backend. */

/** One tag per passkey (one to one over 32 bits). No secret beyond what the
 *  settings hold: the passkey itself is stored there. */
uint32_t blm_bond_key_tag(uint32_t passkey);
/** The stored pairings are of another passkey than @p passkey. A unit that
 *  holds no tag yet (the first start with this rule) keeps what it has. */
bool     blm_bonds_stale(bool have_tag, uint32_t tag, uint32_t passkey);

/** At the stack bring-up: reads the tag against the passkey of this boot,
 *  and notes that Bluetooth is on. */
void     blm_bonds_boot(uint32_t passkey);
/** This start is the first with Bluetooth on (asked after blm_bonds_boot():
 *  the note of the last start said off, or there was none). */
bool     blm_bonds_first_on(void);
/** A start with Bluetooth off: noted, so that the start that follows the
 *  owner switching it on is known as one (the pairing window opens then).
 *  Writes only when the note says on. */
void     blm_bonds_off(void);
/** The backend has something to do once its store is up: bonds to forget,
 *  or only the tag to write. */
bool     blm_bonds_due(void);
/** The stored pairings are to be forgotten (asked while blm_bonds_due()). */
bool     blm_bonds_to_forget(void);
/** The backend is done: @p forgotten pairings went, @p clean = the store
 *  refused nothing. Writes the tag of this boot's passkey when clean. */
void     blm_bonds_settle(int forgotten, bool clean);

/* ---- link diagnostics, the pure half (ble_manager_diag.c: host-tested) -------
   The session log lines of 2026-11-08: who connected, the connection
   window, when the link was secured, when the app first wrote, how much
   flowed each way, why the link ended. ble_manager.c keeps the live
   session and writes the lines; this layer only makes the words. */

#define BLM_DIAG_NEVER 0xFFFFFFFFu /* a moment that did not happen */

typedef struct
{
    uint8_t  peer[6];        /* the peer's address, NimBLE byte order     */
    uint8_t  peer_type;      /* NimBLE BLE_ADDR_* (0 public, 1 random..)  */
    uint16_t itvl_units;     /* connection interval, 1.25 ms units        */
    uint16_t latency;        /* peripheral latency, events                */
    uint16_t timeout_units;  /* supervision timeout, 10 ms units          */
} blm_link_info_t;

typedef struct
{
    uint32_t duration_ms;
    uint32_t secured_at_ms;     /* since the connect; BLM_DIAG_NEVER       */
    uint32_t first_write_at_ms; /* the app's first FFF2 write; NEVER      */
    uint32_t last_write_at_ms;  /* its last one; NEVER                    */
    uint32_t rx_writes;         /* FFF2 writes and their bytes             */
    uint32_t rx_bytes;
    uint32_t tx_notifications;  /* FFF1 notifications and their bytes      */
    uint32_t tx_bytes;
    uint32_t sub_drops;         /* subscriber queue full (bridge side)     */
    uint32_t tx_drops;          /* tx queue full (bridge -> radio)         */
    bool     subscribed;        /* the central subscribed FFF1             */
} blm_diag_session_t;

/** The Core spec's name for a NimBLE disconnect reason (0x200 + HCI code;
 *  0 = none given, anything else = a host-side reason). */
const char *blm_diag_reason_name(int reason);
/** NimBLE BLE_ADDR_* -> "public" / "random" / "public identity" / ... */
const char *blm_diag_addr_type_name(uint8_t type);
/** "AA:BB:CC:DD:EE:FF" from NimBLE's little-endian bytes ("unknown" for NULL). */
int blm_diag_format_addr(const uint8_t addr[6], char *out, size_t len);
/** "interval 30.00 ms latency 0 timeout 720 ms" from the link's units. */
int blm_diag_format_window(uint16_t itvl_units, uint16_t latency,
                           uint16_t timeout_units, char *out, size_t len);
/** The one-line session summary the disconnect log line carries. */
int blm_diag_format_summary(const blm_diag_session_t *s, char *out, size_t len);

/* ---- settings (ble_manager_settings.c) --------------------------------------- */

typedef struct
{
    bool     enabled;
    bool     pairing_at_boot;
    uint16_t pairing_window_min; /* v7: minutes pairing stays open once it
                                    was opened; 0 = no end                */
    bool     bonding;          /* v2: keep long-term keys (reconnect w/o
                                  re-pairing); false = per-session only */
    bool     sc_only;          /* v3: require LE Secure Connections;
                                  refuses the legacy-pairing downgrade */
    bool     address_private;  /* v6: advertise with a rotating resolvable
                                  private address; false = the public
                                  hardware address (4.x, the default)  */
    bool     security_request; /* v6: ask the central to pair at connect
                                  (4.x); false = wait for its first secured
                                  access (a Windows app's own ceremony)  */
    uint32_t passkey;
    int      tx_power_dbm;
    uint16_t conn_min_units;   /* requested connection window, 1.25 ms units */
    uint16_t conn_max_units;
    uint8_t  phy_mask;         /* v4: BLM_PHY_* preferred on a link          */
    uint8_t  adv_mode;         /* v4: BLM_ADV_* advertising set(s)            */
    blm_ram_profile_t ram_profile; /* v5: the Bluetooth memory profile        */
    blm_ram_cfg_t     ram_custom;  /* v5: the custom profile's knobs          */
} blm_config_t;

/** Register the "ble_manager" descriptor with settings_manager. */
esp_err_t blm_settings_register(void);

/** Boot-applied config (filled by on_apply). */
const blm_config_t *blm_core_config(void);

bool blm_settings_is_configured(void); /* boot apply ran (standard §4.3) */

/* ---- core bridges (ble_manager.c) ------------------------------------------- */

void blm_core_on_rx(const uint8_t *data, size_t len); /* FFF2 -> subscriber */
void blm_core_on_cli_line(const char *line);          /* CLI IN -> handler  */
/** A central connected (link = its address and the window it opened with;
 *  NULL from a backend that has none) / its window changed / the link was
 *  secured / it wrote the FFF1 CCCD / it is gone (reason as the backend
 *  reports it, 0 = unknown). Each writes one session log line. */
void blm_core_on_connect(const blm_link_info_t *link);
void blm_core_on_conn_update(const blm_link_info_t *link);
void blm_core_on_secured(void);
void blm_core_on_data_subscribe(bool notify, bool indicate, bool restored);
void blm_core_on_disconnect(int reason);
/** FFF1 bytes that went to the radio (the IO task, per notification). */
void blm_core_on_tx(size_t len);
bool blm_core_pairing_allowed(void);

/* ---- GATT layer (ble_manager_gatt_nimble.c + ble_manager_host_nimble.c /
        ble_manager_gatt.c) ---------------------------------------------- */

esp_err_t blm_gatt_stack_up(const char *dev_name);    /* controller..adv    */
void      blm_gatt_stack_down(void);
bool      blm_gatt_connected(void);
bool      blm_gatt_secured(void);
uint16_t  blm_gatt_max_data(void);                    /* min(490, MTU-3)    */
bool      blm_gatt_congested(void);
int       blm_gatt_free_packets(void);
esp_err_t blm_gatt_notify_data(const uint8_t *buf, uint16_t len); /* FFF1   */
esp_err_t blm_gatt_notify_cli(const uint8_t *buf, uint16_t len);  /* CLIOUT */
void      blm_gatt_allow_pairing(bool allow);         /* + late encryption  */

/** Notify any value handle, retrying ENOMEM (mbuf/credit exhaustion) up
 *  to max_wait_ms. ESP_ERR_INVALID_STATE without a secured link,
 *  ESP_ERR_TIMEOUT when the credits never came back, ESP_FAIL otherwise.
 *  The congestion window it feeds is self-expiring (no latch). Bluedroid
 *  backend: ESP_ERR_NOT_SUPPORTED (channels are NimBLE-only). */
esp_err_t blm_gatt_notify_handle(uint16_t val_handle, const uint8_t *buf,
                                 uint16_t len, uint32_t max_wait_ms);

/** INDICATE any value handle and wait for the central's confirmation
 *  (one indication in flight per link). ESP_ERR_INVALID_STATE without a
 *  secured link or when the link drops mid-wait, ESP_ERR_TIMEOUT when
 *  neither the send credits nor the confirmation came within max_wait_ms
 *  (the PDU may still be delivered later), ESP_FAIL otherwise. The stream
 *  channels use this: a confirmed PDU is never silently lost. */
esp_err_t blm_gatt_indicate_handle(uint16_t val_handle, const uint8_t *buf,
                                   uint16_t len, uint32_t max_wait_ms);

/** OUT value handle of channel idx (0 when unknown / not NimBLE). */
uint16_t  blm_gatt_channel_out_handle(int idx);

/* ---- TX primitives (ble_manager_gatt_tx.c, NimBLE only) ------------------------ */

uint16_t  blm_gatt_conn_handle(void);      /* BLE_HS_CONN_HANDLE_NONE when down */
void      blm_tx_init(void);               /* indication semaphores, once      */
void      blm_tx_on_link_reset(void);      /* connect / disconnect / host reset */
void      blm_tx_on_indicate_done(int status); /* GAP NOTIFY_TX, indication     */

/** The live link's PHYs (1 = 1M, 2 = 2M, 3 = coded; 0 = not connected /
 *  not NimBLE). */
void      blm_gatt_phy(uint8_t *tx, uint8_t *rx);
/** The device's public Bluetooth address as "AA:BB:CC:DD:EE:FF" (the one it
 *  advertises with under `address` = public, and the identity a bonded phone
 *  resolves the private address to). ESP_ERR_INVALID_STATE before the stack
 *  is up. */
esp_err_t blm_gatt_address(char *buf, size_t len);

/* ---- advertising sets (ble_manager_gatt_adv.c, NimBLE only) ------------------- */

struct ble_gap_event; /* NimBLE; opaque here so the host build compiles */

/** Configure the legacy / extended advertising instances for @p adv_mode
 *  with the FFF0 UUID, @p name and the secondary PHY from @p phy_mask.
 *  Once per stack bring-up, from the host's sync callback. */
esp_err_t blm_adv_configure(uint8_t own_addr_type, const char *name,
                            uint8_t adv_mode, uint8_t phy_mask,
                            int (*gap_cb)(struct ble_gap_event *, void *));
void      blm_adv_start(void);   /* the configured set(s)                  */
void      blm_adv_stop(void);    /* every instance (a central connected)   */

/* ---- GAP for the host file (ble_manager_gatt_nimble.c, NimBLE only) ----------- */

/** The GAP event handler of the link and of every advertising set. */
int       blm_gap_event(struct ble_gap_event *event, void *arg);
/** The link is gone without a DISCONNECT event (a host reset, the stack
 *  going down): the link's flags and the TX state follow. */
void      blm_gap_link_lost(void);

/* ---- GATT service table (ble_manager_gatt_svc.c, NimBLE only) ----------------- */

esp_err_t blm_svc_register(const char *dev_name);   /* DIS + FFF0 (+channels) */
void      blm_svc_reset_rx(void);                   /* CLI reassembly buffer  */
uint16_t  blm_svc_data_out_handle(void);            /* FFF1                   */
uint16_t  blm_svc_cli_out_handle(void);             /* CLI OUT                */
uint16_t  blm_svc_channel_out_handle(int idx);
void      blm_svc_publish_handles(void);            /* after ble_gatts_start  */

/* ---- stream channel registry (ble_manager_channel.c) --------------------------- */

/* one indication's budget (send credits + the central's confirmation).
   The ATT indication timeout is 30 s; a phone confirms only after the
   writes it has already queued went out (a 16 KB upload window at the
   coex-limited 2 KB/s is ~9 s), so 2 s was too short (bench 2026-09-21). */
#define BLM_CHANNEL_TX_WAIT_MS 30000

int         blm_channel_count(void);
const ble_manager_channel_desc_t *blm_channel_desc(int idx);
void        blm_channel_set_in_handle(int idx, uint16_t attr_handle);
void        blm_channel_set_out_handle(int idx, uint16_t attr_handle);
int         blm_channel_find_in_handle(uint16_t attr_handle); /* -1 = none */
/** The OUT modes the owner allows (BLE_MANAGER_CH_OUT_* mask; a 0 in the
 *  descriptor reads as INDICATE only). Drives the GATT properties. */
uint8_t     blm_channel_out_modes(int idx);
/** Host-task: the central wrote a CCCD (GAP SUBSCRIBE); routed by the OUT
 *  value handle, ignored for handles that are not a channel's. */
void        blm_channel_on_subscribe(uint16_t attr_handle, bool notify,
                                     bool indicate);
/** Pure (ble_manager_pack.c, host-tested): the live OUT mode from what the
 *  owner allows and what the central subscribed to. Notify wins when both
 *  are subscribed and allowed; INDICATE when nothing usable is subscribed
 *  (indications need no CCCD on this stack: the pre-2026-09-22 contract). */
uint8_t     blm_channel_pick_out(uint8_t allowed, bool sub_notify,
                                 bool sub_indicate);
/** Pure (ble_manager_pack.c, host-tested): where channel @p idx of the
 *  @p n registered ones goes in the GATT table: by its OUT UUID, whatever
 *  the order its owner started in. */
int         blm_channel_place(const uint16_t *uuid_out, int n, int idx);
/** Host-task RX: true when every byte was accepted. */
bool        blm_channel_on_rx(int idx, const uint8_t *data, size_t len);
/** Host-task link events, fanned to every channel. */
void        blm_channel_on_link(ble_manager_channel_event_t evt);
void        blm_channel_lock(void);                 /* freeze at start        */

/* ---- IO layer (ble_manager_io.c) ---------------------------------------------- */

esp_err_t blm_io_start(void);
void      blm_io_stop(void);
esp_err_t blm_io_queue_tx(const uint8_t *data, size_t len);
esp_err_t blm_io_cli_write(const char *data, size_t len);
uint32_t  blm_io_tx_drops(void);   /* units the tx queue refused, since boot */

/** What the data pipe lost, since boot (GET /api/ble, "pipe"). */
typedef struct
{
    uint32_t tx_drops;          /* units refused whole: no room in the tx queue */
    uint32_t tx_drop_bytes;
    uint32_t tx_holds;          /* a packet the link did not take in time: kept */
    uint32_t notify_drops;      /* packets the stack refused for another reason */
    uint32_t notify_drop_bytes;
} blm_pipe_stats_t;

void blm_io_pipe_stats(blm_pipe_stats_t *out);   /* the tx fields */
/** NimBLE backend: notify tries that found every block of the notify pool
 *  in the host already and waited (ble_manager_gatt_tx.c). */
uint32_t blm_gatt_buffer_waits(void);

#ifdef __cplusplus
}
#endif
