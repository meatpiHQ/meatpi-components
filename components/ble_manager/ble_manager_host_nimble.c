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
 * @file ble_manager_host_nimble.c
 * @brief The NimBLE host of the GATT backend: what runs once the host and
 *        the controller are in sync (the stored pairings of an old passkey,
 *        the address, the PHY preference, the advertising sets), the host
 *        task on its PSRAM stack, and the stack's bring-up and tear-down.
 *        Out of ble_manager_gatt_nimble.c since 2026-12-05 (the file size
 *        rule), which keeps GAP: the link's events, its security and the
 *        accessors. No statement changed but the two places that clear the
 *        link's flags, now one call (blm_gap_link_lost).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sdkconfig.h"

#include "esp_attr.h"
#include "esp_bt.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "ble_manager_ctrl.h"
#include "ble_manager_private.h"

/* NimBLE's NVS-backed key store: the config store module registers the
   read/write/delete callbacks (no public header in the IDF include path) */
extern void ble_store_config_init(void);

static const char *TAG = "ble_manager";

static const char *s_dev_name;
static uint8_t s_own_addr_type;

/* ---- host sync: address, PHY preference, advertising sets ------------------------------- */

/** Every stored pairing goes: the keys of both sides, the subscriptions and
 *  the address records of every peer (a new passkey, ble_manager_bonds.c).
 *  The device's own identity key stays, which ble_store_clear() would take
 *  too. @p gone = the peers that had a bond; false = the store refused. */
static bool forget_all_bonds(int *gone)
{
    static const uint8_t TYPES[] =
    {
        BLE_STORE_OBJ_TYPE_OUR_SEC, BLE_STORE_OBJ_TYPE_PEER_SEC,
        BLE_STORE_OBJ_TYPE_CCCD, BLE_STORE_OBJ_TYPE_CSFC,
        BLE_STORE_OBJ_TYPE_PEER_ADDR,
    };
    bool clean = true;

    *gone = 0;
    (void)ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, gone);

    for (size_t i = 0; i < sizeof(TYPES) / sizeof(TYPES[0]); i++)
    {
        union ble_store_key key;
        int rc;

        /* a zeroed key names the first entry of the type, whoever's it is */
        memset(&key, 0, sizeof(key));

        do
        {
            rc = ble_store_delete(TYPES[i], &key);
        }
        while (rc == 0);

        if (rc != BLE_HS_ENOENT)
        {
            clean = false;
        }
    }

    return clean;
}

static void on_sync(void)
{
    const blm_config_t *cfg = blm_core_config();

    /* attribute handles are assigned by now (ble_gatts_start ran) */
    blm_svc_publish_handles();

    /* a new passkey ends the pairings made under the old one, before the
       first advertisement of this boot (the store is loaded by now) */
    if (blm_bonds_due())
    {
        int gone = 0;
        bool clean = blm_bonds_to_forget() ? forget_all_bonds(&gone) : true;

        blm_bonds_settle(gone, clean);
    }

    /* the `address` setting (v6, 2026-11-02): public = the fixed hardware
       address, what 4.x advertised (Bluedroid kept BLE_ADDR_TYPE_PUBLIC;
       its config_local_privacy call only resolved the peers' addresses);
       private = the controller's resolvable private address from our IRK,
       a new one at every advertising restart and every
       CONFIG_BT_NIMBLE_RPA_TIMEOUT. Public as the fallback either way. */
    if (ble_hs_util_ensure_addr(0) != 0 ||
        ble_hs_id_infer_auto(cfg->address_private ? 1 : 0, &s_own_addr_type) != 0)
    {
        s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
    }

    /* the `phy` setting as the controller's default preference for new
       links: it is what our LL answers a central's PHY request with, so
       `1m` (mask 0x01) really keeps a 5.0 central on 1M (a PC's Intel
       adapter asked for 2M on its own and got it while the preference was
       unset, 2026-09-21), and `2m`/`coded`/`auto` make the controller
       start the switch itself right after the connection */
    {
        int prc = ble_gap_set_prefered_default_le_phy(cfg->phy_mask,
                                                      cfg->phy_mask);

        if (prc != 0)
        {
            ESP_LOGW(TAG, "default PHY preference 0x%02x refused (%d)",
                     cfg->phy_mask, prc);
        }
    }

    /* the advertising set(s) per the `advertising` setting (the adv file
       owns the on-air bytes; the legacy set is byte-identical to 2026-07) */
    if (blm_adv_configure(s_own_addr_type, s_dev_name, cfg->adv_mode,
                          cfg->phy_mask, blm_gap_event) == ESP_OK)
    {
        blm_adv_start();
    }
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE host reset (%d)", reason);
    blm_gap_link_lost();
}

/* ---- the host task ------------------------------------------------------------------------ */

/* The NimBLE host task on a PSRAM stack (2026-11-01, lever 3 of
   internal/TASK_ble_tailscale_margin.md). IDF's esp_nimble_enable() would
   create it with a 4 KB stack from the internal heap, and it had to be
   internal because the bond store writes NVS from this task; those writes
   run on the flash_jobs worker now (ble_manager_store_nvs.c wraps the
   persist functions and the store's load, which the host also calls from
   this task at startup), and nothing else the task runs touches the flash
   (HCI, ATT, the security manager's ECDH, the GATT callbacks, which the
   channel owners keep to flag-and-wake). The size is the port's 4 KB
   (CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE) plus 2 KB: blesec measured
   1028 B of headroom on 4 KB right after a pairing (the ECDH of LE Secure
   Connections is the deepest path the task runs), the standard's line,
   and a PSRAM stack's overflow is silent (section 2) while its bytes cost
   nothing internal. The task's watermark is on the task monitor whenever
   it exists, blesec reads it after the pairing and stackaudit asserts the
   placement.

   One task for the firmware's life: created at the first bring-up, it runs
   nimble_port_run() until nimble_port_stop() returns it, then parks on a
   notification until the next bring-up. Nothing is ever deleted or freed
   (the TCB is a static, the stack a PSRAM static), so the restart path
   (interface_manager stops and starts the stack around an access-point
   station, the config mode, the sleep path) has no task lifetime to
   race: the stopper waits for the park before it tears the port down,
   which is also one step cleaner than the port's own order (the host
   task deleting itself while nimble_port_deinit() ran beside it). */
/* the port's NIMBLE_HS_STACK_SIZE is this Kconfig value; named here so the
   static stack audit (tools/stack_audit.py) resolves the size from
   sdkconfig.h */
#define BLM_HOST_STACK_BYTES (CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE + 2048)

static StaticTask_t s_host_tcb; /* internal: FreeRTOS TCB */
static StackType_t  s_host_stack[BLM_HOST_STACK_BYTES] EXT_RAM_BSS_ATTR;
static TaskHandle_t s_host_task;
static SemaphoreHandle_t s_host_parked;     /* the task -> the stopper */
static StaticSemaphore_t s_host_parked_buf; /* internal: FreeRTOS object */

static void host_task(void *arg)
{
    (void)arg;

    for (;;)
    {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY); /* a bring-up */
        nimble_port_run();                             /* until nimble_port_stop() */
        ESP_LOGD(TAG, "host task parked: stack_hw=%u",
                 (unsigned)uxTaskGetStackHighWaterMark(NULL));
        xSemaphoreGive(s_host_parked);
    }
}

/* The task's first creation (nothing on later bring-ups). The values are
   esp_nimble_enable()'s (nimble_port_freertos.c) but the stack size: the
   priority configMAX_PRIORITIES - 4, pinned to NIMBLE_CORE. The task
   waits for host_task_wake(); created and woken apart so the bring-up's
   per-step line measures the creation alone (the host's startup, which
   runs at once after the wake, loads the bond store through the flash
   worker, whose 4.4 KB internal stack lives for 5 s after that job). */
static esp_err_t host_task_create(void)
{
    if (s_host_parked == NULL)
    {
        s_host_parked = xSemaphoreCreateBinaryStatic(&s_host_parked_buf);
    }

    if (s_host_task == NULL)
    {
        s_host_task = xTaskCreateStaticPinnedToCore(
            host_task, "nimble_host",
            sizeof(s_host_stack) / sizeof(s_host_stack[0]), NULL,
            configMAX_PRIORITIES - 4, s_host_stack, &s_host_tcb, NIMBLE_CORE);
    }

    return s_host_task != NULL ? ESP_OK : ESP_FAIL;
}

static void host_task_wake(void)
{
    (void)xSemaphoreTake(s_host_parked, 0); /* a stale park, if any */
    xTaskNotifyGive(s_host_task);
}

/* After nimble_port_stop(): the task is past nimble_port_run()'s last
   NimBLE call once it parks, and only then may the port be torn down.
   Bounded: the stop procedure already waited for the host task's own
   acknowledgement of the stop event, so the park follows at once. */
static void host_task_join(void)
{
    if (s_host_task == NULL)
    {
        return;
    }

    if (xSemaphoreTake(s_host_parked, pdMS_TO_TICKS(2000)) != pdTRUE)
    {
        ESP_LOGW(TAG, "host task did not park after the stop");
    }
}

/* ---- stack lifecycle ---------------------------------------------------------------------- */

esp_err_t blm_gatt_stack_up(const char *dev_name)
{
    const blm_config_t *cfg = blm_core_config();

    s_dev_name = dev_name;

    blm_tx_init(); /* the indication semaphores, once */

    /* the controller sized by the memory profile (v5): nimble_port_init()
       builds BT_CONTROLLER_INIT_CONFIG_DEFAULT() itself and refuses a
       controller that is already up, so its three steps run here
       (nimble_port.c: init, enable, then the host) with the same unwinding */
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();

    blm_ctrl_configure(&bt_cfg);

    /* the internal heap at each step of the bring-up: the memory profile
       moves the first number, the rest is the stack's structure (the
       controller task's stack is internal by IDF's design; the host task
       reads 0 since 2026-11-01, its stack a PSRAM static and its TCB a
       static of this file, and 4.4 KB before that) */
    size_t ram[6];

    ram[0] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    esp_err_t err = esp_bt_controller_init(&bt_cfg);

    ram[1] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    if (err == ESP_OK)
    {
        err = esp_bt_controller_enable(ESP_BT_MODE_BLE);

        if (err != ESP_OK)
        {
            (void)esp_bt_controller_deinit();
        }
    }

    ram[2] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    if (err == ESP_OK)
    {
        err = esp_nimble_init(); /* the host; nimble_port_deinit() undoes all three */

        if (err != ESP_OK)
        {
            (void)esp_bt_controller_disable();
            (void)esp_bt_controller_deinit();
        }
    }

    ram[3] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "NimBLE bring-up failed: %s", esp_err_to_name(err));
        return err;
    }

    /* security block: LE Secure Connections + MITM (static passkey via
       DisplayOnly). Bonding (long-term key exchange/retention) is a
       setting - OFF still encrypts+authenticates per session but keeps no
       reusable key, so every reconnect re-pairs. */
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding = cfg->bonding ? 1 : 0;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    /* refuse the legacy-pairing downgrade unless a pre-4.2 accessory
       needs it (v3, default on) */
    ble_hs_cfg.sm_sc_only = cfg->sc_only ? 1 : 0;
    /* only exchange the long-term enc + identity keys when bonding; with
       bonding off there is nothing reusable to distribute or store */
    ble_hs_cfg.sm_our_key_dist = cfg->bonding
        ? (BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID) : 0;
    ble_hs_cfg.sm_their_key_dist = cfg->bonding
        ? (BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID) : 0;

    /* persistent bond store (CONFIG_BT_NIMBLE_NVS_PERSIST): keeps the
       long-term keys in NVS so a bonded phone reconnects WITHOUT a fresh
       passkey, across reboots/power-cycles. Round-robin overflow evicts
       the oldest bond once MAX_BONDS (3) is reached instead of failing. */
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
#if !CONFIG_BT_NIMBLE_STATIC_TO_DYNAMIC
    /* the load reads every table from NVS and sets the store callbacks: it
       lands in the wrapper of ble_manager_store_nvs.c (a flash job). With
       CONFIG_BT_NIMBLE_STATIC_TO_DYNAMIC (this build) the host does the
       same call itself from its own task at every startup
       (ble_hs_pvcy_set_default_irk), before any pairing can need the
       store, so the call here would only load the tables twice */
    ble_store_config_init();
#endif

    ble_svc_gap_init();
    ble_svc_gatt_init();

    err = blm_svc_register(dev_name);

    if (err != ESP_OK)
    {
        return err;
    }

    ble_att_set_preferred_mtu(517); /* legacy */

    /* TX power (settings, clamped) - controller API, stack-agnostic */
    esp_power_level_t lvl;

    switch (cfg->tx_power_dbm)
    {
        case -12: lvl = ESP_PWR_LVL_N12; break;
        case -9:  lvl = ESP_PWR_LVL_N9;  break;
        case -6:  lvl = ESP_PWR_LVL_N6;  break;
        case -3:  lvl = ESP_PWR_LVL_N3;  break;
        case 0:   lvl = ESP_PWR_LVL_N0;  break;
        case 3:   lvl = ESP_PWR_LVL_P3;  break;
        case 6:   lvl = ESP_PWR_LVL_P6;  break;
        default:  lvl = ESP_PWR_LVL_P9;  break;
    }

    esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, lvl);

    ram[4] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    err = host_task_create();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "NimBLE host task not created");
        nimble_port_deinit();
        return err;
    }

    ram[5] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "internal RAM per step: controller init %d, enable %d, host init %d, "
             "services %d, host task %d B (%u free before)",
             (int)ram[0] - (int)ram[1], (int)ram[1] - (int)ram[2],
             (int)ram[2] - (int)ram[3], (int)ram[3] - (int)ram[4],
             (int)ram[4] - (int)ram[5], (unsigned)ram[0]);
    host_task_wake();
    return ESP_OK;
}

void blm_gatt_stack_down(void)
{
    if (nimble_port_stop() == 0)
    {
        host_task_join(); /* the host task parked: past its last port call */
        nimble_port_deinit();
    }

    blm_gap_link_lost();
}
