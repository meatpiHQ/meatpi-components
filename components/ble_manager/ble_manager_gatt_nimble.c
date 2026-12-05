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
 * @file ble_manager_gatt_nimble.c
 * @brief The NimBLE GATT backend - the SAME on-air contract as
 *        ble_manager_gatt.c (Bluedroid), selected by the sdkconfig BT
 *        host choice (CONFIG_BT_NIMBLE_ENABLED) for the memory/perf
 *        A/B meatpi asked for (2026-07-05). Same UUIDs, Device Info
 *        strings, security level (SC+MITM+BOND, static passkey),
 *        MTU 517, adv layout and conn-window request. The service
 *        table + access callbacks live in ble_manager_gatt_svc.c, the
 *        notify path in ble_manager_gatt_tx.c, the advertising sets in
 *        ble_manager_gatt_adv.c, the host's sync, its task and the
 *        stack's bring-up in ble_manager_host_nimble.c (the file size
 *        rule, 2026-12-05); this file owns GAP: the link's events, its
 *        security and the accessors.
 *
 *        Stack-mapping notes:
 *         - free-packets pacing: NimBLE exposes no controller-credit
 *           count; notify_* do a bounded ENOMEM retry instead and feed
 *           a SELF-EXPIRING congestion window (ble_manager_gatt_tx.c), which the IO layer's
 *           pacing tolerates. (The 2026-09-21 slcan bench found the
 *           former latch never cleared once the TX task stopped
 *           notifying while it was set: BLE TX dead for the boot.)
 *         - CCCD security: NimBLE has no per-CCCD permission flags;
 *           notify_* additionally refuse until the link is secured
 *           (same effective policy as legacy's ENC_MITM CCCDs).
 *         - long CLI writes: NimBLE reassembles queued writes and
 *           delivers ONE access call - newline-split as usual.
 *         - the host task (2026-11-01): created by
 *           ble_manager_host_nimble.c on a PSRAM stack
 *           instead of by nimble_port_freertos_init(), which takes 4 KB
 *           of the internal heap; the bond store's NVS writes that made
 *           the stack internal run on the flash_jobs worker
 *           (ble_manager_store_nvs.c wraps them and the store's load).
 */
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include "host/ble_hs.h"

#include "ble_manager.h"
#include "ble_manager_private.h"

static const char *TAG = "ble_manager";

/* ---- state ---------------------------------------------------------------------- */

static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_mtu = 23;
static uint16_t s_max_data = 20;
static volatile bool s_connected;
static volatile bool s_secured;

/* the live link's PHYs (BLE_HCI_LE_PHY_1M/2M/CODED = 1/2/3), 0 = none */
static volatile uint8_t s_phy_tx;
static volatile uint8_t s_phy_rx;

static bool s_phy_requested;           /* one PHY request per link */

/* the `phy` setting: ask for the preferred PHY(s); the central decides (a
   4.2 peer keeps 1M), the result comes back as PHY_UPDATE_COMPLETE */
static void phy_request(void)
{
    uint8_t mask = blm_core_config()->phy_mask;

    if (mask == BLM_PHY_1M || s_phy_requested || !s_connected)
    {
        return;
    }

    if ((mask == BLM_PHY_2M && s_phy_tx == BLE_HCI_LE_PHY_2M) ||
        (mask == BLM_PHY_CODED && s_phy_tx == BLE_HCI_LE_PHY_CODED))
    {
        s_phy_requested = true; /* the controller's default preference already did it */
        return;
    }

    s_phy_requested = true;

    int prc = ble_gap_set_prefered_le_phy(s_conn_handle, mask, mask,
                                          BLE_GAP_LE_PHY_CODED_ANY);

    if (prc != 0)
    {
        ESP_LOGW(TAG, "PHY preference 0x%02x refused (%d)", mask, prc);
    }
}

/* ---- the Security Request at connect (v6, 2026-11-02) ------------------------------------ */

/* one second: a bonded central that encrypts on its own at the connect (Android,
   the simulator's bench central) is secured well inside it and no request goes
   out at all; at a quarter second the request went out while the central's LL
   encryption (no SMP procedure on our side to answer EALREADY) was still in
   flight, and a NimBLE central answered it with a second encryption that
   restarted its discovery (blethru 2M, 2026-11-02, twice) */
#define BLM_SECREQ_DELAY_US (1000 * 1000)

static esp_timer_handle_t s_secreq_timer;

/* esp_timer's task: the host API takes its own lock, any task may call it */
static bool link_is_secured(void); /* below: the link's live security state */

/** The central on the link holds a pairing of this device (a bond): it
 *  encrypts with its key and needs no pairing. */
static bool peer_is_paired(uint16_t conn_handle)
{
    struct ble_gap_conn_desc desc;
    struct ble_store_key_sec key = { 0 };
    struct ble_store_value_sec val;

    if (ble_gap_conn_find(conn_handle, &desc) != 0)
    {
        return false;
    }

    key.peer_addr = desc.peer_id_addr;
    return ble_store_read_our_sec(&key, &val) == 0;
}

static void secreq_fire(void *arg)
{
    (void)arg;

    if (!s_connected || s_secured || link_is_secured())
    {
        return;
    }

    if (!blm_core_pairing_allowed() && !peer_is_paired(s_conn_handle))
    {
        /* pairing is closed: only a phone that is paired is asked (it
           answers with its key). A new one would be sent into a pairing
           that is turned away */
        return;
    }

    if (blm_pair_waiting(NULL))
    {
        /* failed pairings in a row: no phone is asked to pair meanwhile */
        return;
    }

    int rc = ble_gap_security_initiate(s_conn_handle);

    if (rc == 0)
    {
        ESP_LOGI(TAG, "security request sent (the link was still plain)");
    }
    else if (rc != BLE_HS_EALREADY)
    {
        ESP_LOGW(TAG, "security request not sent (%d)", rc);
    }
}

/* The link's security state as NimBLE holds it: what its ATT server gates
   every read, write and CCCD on. The s_secured flag follows the ENC_CHANGE
   event, and with this NimBLE (IDF 6.1) that event can come BEFORE the
   CONNECT event: for the peripheral role ble_gap_rx_conn_complete() only
   starts a Read Remote Version exchange and CONNECT is reported when it
   completes (ble_gap_event_connect_call), about three connection intervals
   later; a bonded iPhone encrypts within one. On 2026-11-08 the iPad's
   reconnect logged `pairing success` 92 ms before `client connected`, the
   CONNECT handler then cleared the flag, the app's writes were refused as
   unpaired although the link was encrypted, and the security request sent
   on that encrypted link made iOS pair again (a second PIN prompt); the app
   gave up. The flag is set from this state at the connect and re-synced
   whenever it reads false. */
static bool link_is_secured(void)
{
    struct ble_gap_conn_desc desc;

    if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE ||
        ble_gap_conn_find(s_conn_handle, &desc) != 0)
    {
        return false;
    }

    return desc.sec_state.encrypted && desc.sec_state.authenticated;
}

/* the link's peer and window for the session log lines (ble_manager.c) */
static bool link_info(uint16_t conn_handle, blm_link_info_t *li)
{
    struct ble_gap_conn_desc desc;

    if (ble_gap_conn_find(conn_handle, &desc) != 0)
    {
        return false;
    }

    memcpy(li->peer, desc.peer_ota_addr.val, sizeof(li->peer));
    li->peer_type = desc.peer_ota_addr.type;
    li->itvl_units = desc.conn_itvl;
    li->latency = desc.conn_latency;
    li->timeout_units = desc.supervision_timeout;
    return true;
}

static void secreq_arm(void)
{
    if (s_secreq_timer == NULL)
    {
        const esp_timer_create_args_t args =
        {
            .callback = secreq_fire, .name = "ble_secreq",
        };

        if (esp_timer_create(&args, &s_secreq_timer) != ESP_OK)
        {
            ESP_LOGW(TAG, "security request timer not created");
            return;
        }
    }

    (void)esp_timer_stop(s_secreq_timer);
    (void)esp_timer_start_once(s_secreq_timer, BLM_SECREQ_DELAY_US);
}

static void secreq_disarm(void)
{
    if (s_secreq_timer != NULL)
    {
        (void)esp_timer_stop(s_secreq_timer);
    }
}

/* ---- GAP ------------------------------------------------------------------------------ */

int blm_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;

    switch (event->type)
    {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status != 0)
            {
                blm_adv_start();
                break;
            }

            s_conn_handle = event->connect.conn_handle;
            s_connected = true;
            /* already encrypted with its bond? (a bonded iPhone gets there
               before this event is reported, see link_is_secured) */
            s_secured = link_is_secured();
            s_phy_tx = BLE_HCI_LE_PHY_1M; /* every link starts on 1M */
            s_phy_rx = BLE_HCI_LE_PHY_1M;
            blm_tx_on_link_reset();
            blm_svc_reset_rx();
            blm_adv_stop(); /* one central: the other advertising set too */

            {
                /* the configured connection window (conn_profile) */
                struct ble_gap_upd_params params =
                {
                    .itvl_min = blm_core_config()->conn_min_units,
                    .itvl_max = blm_core_config()->conn_max_units,
                    .latency = 0,
                    .supervision_timeout = 400, /* 4 s (legacy) */
                };

                ble_gap_update_params(s_conn_handle, &params);
            }

            /* the `phy` setting is requested in CONN_UPDATE / ENC_CHANGE
               (phy_request), once the 4 s supervision timeout above is in
               force: asked here, at connect, the 2M switch happened under
               the central's default 420 ms timeout and the link dropped
               with reason 0x08 every time (UB500/BlueZ, 2026-09-21) */
            s_phy_requested = false;

            /* NOTE: do NOT request Data Length Extension here. Tried
               2026-07-05 (the esp-idf ble_throughput demo's lever):
               with WiFi coex active the 251-byte/2.1 ms LL packets
               collide with WiFi airtime and TX COLLAPSED 28 -> 2 KB/s,
               plus connect instability. The demo's numbers assume a
               radio without WiFi. Controllers may still negotiate DLE
               on their own - just don't force long TX packets. */

            /* The Security Request at connect, as 4.x sent it
               (esp_ble_set_encryption at ESP_GATTS_CONNECT_EVT while pairing
               was allowed): the phone pairs now, or encrypts with its bond,
               and the app's first write lands on a secured link. It had been
               removed on 2026-09-21 because a peripheral-driven start makes
               Windows begin a system pairing that an app's own ceremony
               cannot join (WinRT custom pairing "Failed"); that is what the
               `security_request` setting is for (off for such an app). Back
               on 2026-11-02 (Ali: the removal was a mistake; apps built
               against 4.x never pair otherwise, their write-without-response
               is dropped silently). Sent one second in, not from this event,
               and only if the link is still plain by then: a central that
               pairs or encrypts on its own at connect (a bonded Android, the
               simulator's bench central) is secured first and gets no
               request at all (see BLM_SECREQ_DELAY_US). */
            if (!s_secured && blm_core_config()->security_request &&
                !blm_pair_waiting(NULL))
            {
                /* whether pairing is open, or the phone is a paired one, is
                   asked when the timer fires (secreq_fire) */
                secreq_arm();
            }

            {
                blm_link_info_t li;

                blm_core_on_connect(link_info(s_conn_handle, &li) ? &li : NULL);
            }

            blm_channel_on_link(BLE_MANAGER_CH_CONNECTED);

            if (s_secured)
            {
                ESP_LOGI(TAG, "link already encrypted with the bond at the connect");
                blm_core_on_secured();
                blm_channel_on_link(BLE_MANAGER_CH_SECURED);
            }
            break;

        case BLE_GAP_EVENT_DISCONNECT:
            secreq_disarm();
            blm_pair_on_link_down(); /* a pairing left open is a failed one */
            s_connected = false;
            s_secured = false;
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_phy_tx = 0;
            s_phy_rx = 0;
            blm_tx_on_link_reset(); /* + wakes an indication waiter */
            blm_svc_reset_rx();
            blm_core_on_disconnect(event->disconnect.reason);
            blm_channel_on_link(BLE_MANAGER_CH_DISCONNECTED);
            blm_adv_start(); /* re-advertise the configured set(s) */
            break;

        case BLE_GAP_EVENT_CONN_UPDATE:
            if (event->conn_update.status == 0)
            {
                blm_link_info_t li;

                if (link_info(event->conn_update.conn_handle, &li))
                {
                    blm_core_on_conn_update(&li);
                }

                phy_request(); /* our 4 s supervision timeout is live now */
            }
            break;

        case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
            if (event->phy_updated.status == 0)
            {
                s_phy_tx = event->phy_updated.tx_phy;
                s_phy_rx = event->phy_updated.rx_phy;
                ESP_LOGI(TAG, "PHY now tx %s rx %s",
                         s_phy_tx == BLE_HCI_LE_PHY_2M ? "2M" :
                         s_phy_tx == BLE_HCI_LE_PHY_CODED ? "coded" : "1M",
                         s_phy_rx == BLE_HCI_LE_PHY_2M ? "2M" :
                         s_phy_rx == BLE_HCI_LE_PHY_CODED ? "coded" : "1M");
            }
            else
            {
                ESP_LOGW(TAG, "PHY update failed (%d); staying on the current PHY",
                         event->phy_updated.status);
            }
            break;

        case BLE_GAP_EVENT_ADV_COMPLETE:
            /* an advertising instance stopped (the one that produced the
               connection, or our own stop); DISCONNECT restarts the set(s) */
            break;

        case BLE_GAP_EVENT_SUBSCRIBE:
            /* the central wrote a CCCD (or a bonded one's was restored):
               a stream channel's OUT mode follows it; the data pipe's is a
               session milestone (the ELM apps' first step) */
            if (event->subscribe.attr_handle == blm_svc_data_out_handle())
            {
                blm_core_on_data_subscribe(event->subscribe.cur_notify,
                                           event->subscribe.cur_indicate,
                                           event->subscribe.reason ==
                                               BLE_GAP_SUBSCRIBE_REASON_RESTORE);
            }

            blm_channel_on_subscribe(event->subscribe.attr_handle,
                                     event->subscribe.cur_notify,
                                     event->subscribe.cur_indicate);
            break;

        case BLE_GAP_EVENT_NOTIFY_TX:
            /* status 0 = the PDU went to the controller; for an indication
               EDONE = the central confirmed it, ETIMEOUT = it did not */
            if (event->notify_tx.indication &&
                event->notify_tx.status != 0)
            {
                blm_tx_on_indicate_done(event->notify_tx.status);
            }
            break;

        case BLE_GAP_EVENT_ENC_CHANGE:
            phy_request(); /* fallback when the central kept its own parameters */
        {
            struct ble_gap_conn_desc desc;

            if (event->enc_change.status == 0 &&
                ble_gap_conn_find(event->enc_change.conn_handle,
                                  &desc) == 0)
            {
                s_secured = desc.sec_state.encrypted &&
                            desc.sec_state.authenticated;
                ESP_LOGD(TAG, "sec: enc=%d authen=%d bonded=%d keysz=%d",
                         desc.sec_state.encrypted,
                         desc.sec_state.authenticated,
                         desc.sec_state.bonded, desc.sec_state.key_size);
            }

            if (s_secured)
            {
                ESP_LOGI(TAG, "pairing success (bonded %d)", desc.sec_state.bonded);
                blm_core_on_secured();
            }
            else
            {
                /* NimBLE status: BLE_HS_SM_US_ERR(x) = 0x500+x our side,
                   BLE_HS_SM_PEER_ERR(x) = 0x600+x the peer's SMP reason */
                ESP_LOGW(TAG, "pairing failed (status 0x%03x)", event->enc_change.status);
            }

            /* the guard counts it only when the passkey was in play: a
               bonded phone that encrypts with its key started no pairing */
            blm_pair_on_result(s_secured);

            if (s_secured)
            {
                blm_channel_on_link(BLE_MANAGER_CH_SECURED);
            }
            break;
        }

        case BLE_GAP_EVENT_PASSKEY_ACTION:
            if (!blm_core_pairing_allowed())
            {
                /* the pairing window is closed: the passkey does not go
                   into play. The link is ended as under the guard's wait
                   below, for the same reason */
                blm_pair_on_closed();
                ble_gap_terminate(event->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
                return BLE_HS_EREJECT;
            }

            if (blm_pair_waiting(NULL))
            {
                /* failed pairings in a row (the pairing guard): the passkey
                   does not go into play, so this attempt tells nothing
                   about it. The link is ended rather than left to the
                   30 s of the pairing's own timeout: the device serves
                   one central, and the owner's paired phone is waiting
                   for the advertising to come back. */
                blm_pair_on_refused();
                ble_gap_terminate(event->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
                return BLE_HS_EREJECT;
            }

            if (event->passkey.params.action == BLE_SM_IOACT_DISP)
            {
                blm_pair_on_started();
                /* the static passkey is "displayed" (never logged) */
                struct ble_sm_io io =
                {
                    .action = BLE_SM_IOACT_DISP,
                    .passkey = blm_core_config()->passkey,
                };

                ble_sm_inject_io(event->passkey.conn_handle, &io);
            }
            break;

        case BLE_GAP_EVENT_MTU:
            s_mtu = event->mtu.value;
            s_max_data = (BLM_SEND_BUF_SIZE <= s_mtu - 3)
                             ? BLM_SEND_BUF_SIZE : (uint16_t)(s_mtu - 3);
            ESP_LOGI(TAG, "MTU %u (payload %u)", s_mtu, s_max_data);
            break;

        case BLE_GAP_EVENT_REPEAT_PAIRING:
        {
            /* peer lost its bond: delete ours and re-pair (bench-friendly;
               the stale-bond disconnect gotcha from the Pi bench) */
            struct ble_gap_conn_desc desc;

            if (!blm_core_pairing_allowed())
            {
                /* the pairing window is closed: the bond this address holds
                   stays (a stranger who wears a paired phone's address must
                   not end the owner's pairing) */
                blm_pair_on_closed();
                return BLE_GAP_REPEAT_PAIRING_IGNORE;
            }

            if (blm_pair_waiting(NULL))
            {
                /* the pairing guard: no new pairing is heard, so the bond
                   this address holds stays where it is */
                blm_pair_on_refused();
                return BLE_GAP_REPEAT_PAIRING_IGNORE;
            }

            if (ble_gap_conn_find(event->repeat_pairing.conn_handle,
                                  &desc) == 0)
            {
                ble_store_util_delete_peer(&desc.peer_id_addr);
            }

            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }

        default:
            break;
    }

    return 0;
}

/* The link is gone without a DISCONNECT event (the host reset itself,
   the stack went down): the flags and the TX state follow.
   (ble_manager_host_nimble.c) */
void blm_gap_link_lost(void)
{
    s_connected = false;
    s_secured = false;
    blm_tx_on_link_reset();
}

/* ---- accessors for the IO layer -------------------------------------------------------------- */

bool blm_gatt_connected(void)
{
    return s_connected;
}

bool blm_gatt_secured(void)
{
    if (!s_secured && s_connected && link_is_secured())
    {
        s_secured = true; /* the ENC_CHANGE came before the CONNECT */
    }

    return s_secured;
}

uint16_t blm_gatt_conn_handle(void)
{
    return s_conn_handle;
}

uint16_t blm_gatt_max_data(void)
{
    return s_max_data;
}

uint16_t blm_gatt_channel_out_handle(int idx)
{
    return blm_svc_channel_out_handle(idx);
}

void blm_gatt_phy(uint8_t *tx, uint8_t *rx)
{
    uint8_t t = 0;
    uint8_t r = 0;

    if (s_connected)
    {
        /* the controller's answer wins over the cached event values */
        if (ble_gap_read_le_phy(s_conn_handle, &t, &r) != 0)
        {
            t = s_phy_tx;
            r = s_phy_rx;
        }
    }

    if (tx != NULL) *tx = t;
    if (rx != NULL) *rx = r;
}

void blm_gatt_allow_pairing(bool allow)
{
    /* legacy: enabling pairing mid-connection kicks off encryption */
    if (allow && s_connected && !s_secured)
    {
        ble_gap_security_initiate(s_conn_handle);
    }
}

esp_err_t blm_gatt_address(char *buf, size_t len)
{
    /* the controller's public address is the chip's Bluetooth MAC from the
       efuse (the base MAC + 2), read without the host: ble_hs_id_copy_addr
       needs the host up and hung /api/ble with Bluetooth off (2026-11-02) */
    uint8_t mac[6];

    if (buf == NULL || len < 18)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (esp_read_mac(mac, ESP_MAC_BT) != ESP_OK)
    {
        buf[0] = '\0';
        return ESP_ERR_INVALID_STATE;
    }

    snprintf(buf, len, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return ESP_OK;
}
