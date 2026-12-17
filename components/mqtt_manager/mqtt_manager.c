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
 * @file mqtt_manager.c
 * @brief Lifecycle, the esp-mqtt client glue (events, LWT, TLS), the
 *        handler registry, and the link-following task that starts the
 *        client when the chosen uplink comes up and STOPS it when the
 *        uplink goes (see include/mqtt_manager.h for the model). Settings
 *        live in mqtt_manager_settings.c (standard §4.1).
 */
#include "mqtt_manager.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"

#include "cert_manager.h" /* CERT_MANAGER_NAME_MAX: the cert_set static assert */
#include "dev_status_manager.h"
#include "log_manager.h"

#include "mqtt_manager_private.h"
#include "restart_tracker.h"

static const char *TAG = "mqtt_manager";

/* the settings buffer must fit any cert_manager set name */
_Static_assert(sizeof(((mm_config_t *)0)->cert_set) ==
               CERT_MANAGER_NAME_MAX + 1, "mm_config_t.cert_set size");

#define MM_RX_BUF      4096
#define MM_OUT_BUF     4096
#define MM_RECONNECT_MS 5000       /* esp-mqtt retry while the uplink is up */
#define MM_LINK_POLL_MS 5000       /* link task safety-net wake             */
#define MM_RING_BYTES  (32 * 1024) /* async publish elasticity (PSRAM)  */

typedef struct
{
    const char           *filter;
    mqtt_manager_msg_cb_t cb;
    void                 *arg;
} mm_handler_t;

static esp_mqtt_client_handle_t s_client;
static mm_handler_t s_handlers[MQTT_MANAGER_MAX_HANDLERS] EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf; /* internal: FreeRTOS object */
static volatile bool s_connected;
static uint32_t s_frag_drops;
static volatile bool s_started;
static bool s_outage_logged; /* one W per broker outage, not per retry  */
static bool s_subscribed;    /* dev_status change hook, registered once */
static bool s_restart_hooked; /* the pre-restart hook, registered once */

/* link task (PSRAM stack: network only, no flash writes): starts the
   client when the chosen uplink is up, stops it when the uplink goes.
   4 KB since 2026-12-08: with 3072 the stack audit read 1,020 bytes of
   headroom (1,084 two days before), under its 1,024 line */
static TaskHandle_t s_task;
static StaticTask_t s_tcb;                            /* internal: FreeRTOS */
static StackType_t s_stack[4096] EXT_RAM_BSS_ATTR;

/* async publish path: bounded PSRAM ring drained by the publisher task,
 * ALL socket blocking lives here, never in a producer */
static RingbufHandle_t s_ring;
static TaskHandle_t s_pub_task;
static StaticTask_t s_pub_tcb;                        /* internal: FreeRTOS */
static StackType_t s_pub_stack[4096] EXT_RAM_BSS_ATTR;
static mqtt_manager_stats_t s_stats;

/* runtime identity: on_apply seeds these (mm_core_set_identity); start()
 * resolves the device-id defaults in place. The rest of the boot-applied
 * config lives in mqtt_manager_settings.c (mm_settings_config()); the
 * status topic built on the prefix in mqtt_manager_status.c. */
static char s_client_id[64];
static char s_prefix[64];

/* ---- settings glue (descriptor in mqtt_manager_settings.c) ----------------- */

void mm_core_set_identity(const char *client_id, const char *prefix)
{
    snprintf(s_client_id, sizeof(s_client_id), "%s", client_id);
    snprintf(s_prefix, sizeof(s_prefix), "%s", prefix);
}

/* ---- event handling ----------------------------------------------------------- */

static void dispatch(const char *topic, size_t topic_len,
                     const uint8_t *data, size_t len)
{
    /* NUL-bounded copy so handlers get a normal C-string topic */
    char tbuf[128];

    if (topic_len >= sizeof(tbuf))
    {
        return;
    }

    memcpy(tbuf, topic, topic_len);
    tbuf[topic_len] = '\0';

    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (int i = 0; i < MQTT_MANAGER_MAX_HANDLERS; i++)
    {
        if (s_handlers[i].cb != NULL &&
            mm_topic_matches(s_handlers[i].filter, tbuf))
        {
            s_handlers[i].cb(tbuf, data, len, s_handlers[i].arg);
        }
    }

    xSemaphoreGive(s_lock);
}

static void subscribe_all(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (int i = 0; i < MQTT_MANAGER_MAX_HANDLERS; i++)
    {
        if (s_handlers[i].cb != NULL)
        {
            esp_mqtt_client_subscribe(s_client, s_handlers[i].filter, 0);
        }
    }

    xSemaphoreGive(s_lock);
}

static void mqtt_event(void *arg, esp_event_base_t base, int32_t id,
                       void *event_data)
{
    esp_mqtt_event_handle_t evt = event_data;

    (void)arg;
    (void)base;

    switch ((esp_mqtt_event_id_t)id)
    {
        case MQTT_EVENT_CONNECTED:
            mm_events_connection(&s_connected, true);
            s_outage_logged = false;
            dev_status_manager_set(DEV_STATUS_BIT_MQTT_CONNECTED);
            mm_status_online(s_client);
            subscribe_all();
            ESP_LOGI(TAG, "connected (%s)", mm_settings_config()->url);
            break;

        case MQTT_EVENT_DISCONNECTED:
            mm_events_connection(&s_connected, false);
            dev_status_manager_clear(DEV_STATUS_BIT_MQTT_CONNECTED);
            mm_status_session_lost();
            ESP_LOGI(TAG, "disconnected");
            break;

        case MQTT_EVENT_PUBLISHED:
            mm_status_acked(evt->msg_id); /* a goodbye may wait for it */
            break;

        case MQTT_EVENT_DATA:
            if (evt->current_data_offset == 0 &&
                evt->data_len == evt->total_data_len)
            {
                dispatch(evt->topic, (size_t)evt->topic_len,
                         (const uint8_t *)evt->data,
                         (size_t)evt->data_len);
            }
            else
            {
                s_frag_drops++; /* > RX buffer: v1 drops fragments */

                if ((s_frag_drops % 100) == 1)
                {
                    ESP_LOGW(TAG, "oversized payload dropped (%lu total)",
                             (unsigned long)s_frag_drops);
                }
            }
            break;

        case MQTT_EVENT_ERROR:
            /* one W per outage (standard §10: handled failures at W, no
               per-retry chatter): the broker is unreachable while the
               uplink is up, e.g. a LAN broker while the station sits on
               the dongle's AP. esp-mqtt keeps retrying and prints its own
               E line per attempt (bench whitelist). */
            if (!s_outage_logged && evt->error_handle != NULL &&
                evt->error_handle->error_type ==
                    MQTT_ERROR_TYPE_TCP_TRANSPORT)
            {
                /* the broker answered and its certificate was refused
                   (2026-12-08: the dates are checked): say which "no" */
                const char *refused =
                    mm_tls_refusal(evt->error_handle->esp_tls_stack_err);

                s_outage_logged = true;

                if (refused != NULL)
                {
                    ESP_LOGW(TAG, "the broker's certificate %s (%s): "
                                  "retrying every %d s while the uplink is "
                                  "up", refused, mm_settings_config()->url,
                             MM_RECONNECT_MS / 1000);
                }
                else
                {
                    ESP_LOGW(TAG, "broker unreachable (%s, errno %d): "
                                  "retrying every %d s while the uplink is "
                                  "up", mm_settings_config()->url,
                             evt->error_handle->esp_transport_sock_errno,
                             MM_RECONNECT_MS / 1000);
                }
            }
            else
            {
                ESP_LOGD(TAG, "transport error (reconnect pending)");
            }
            break;

        default:
            break;
    }
}

/* ---- link-following starter ------------------------------------------------- */

/** The policy input: is the uplink the setting names up right now? */
static bool link_up(void)
{
    EventBits_t bits = dev_status_manager_get();

    return mm_link_wanted(mm_settings_config()->connect_on,
                          (bits & DEV_STATUS_BIT_STA_CONNECTED) != 0,
                          (bits & DEV_STATUS_BIT_ETH_CONNECTED) != 0);
}

/** dev_status hook (the SETTER's context: a notify, nothing else). */
static void on_status_change(EventBits_t changed, EventBits_t now)
{
    (void)now;

    if ((changed & DEV_STATUS_NETWORK_CONNECTED_MASK) != 0 &&
        s_task != NULL)
    {
        xTaskNotifyGive(s_task);
    }
}

/** Starts the client when the uplink comes up and stops it when the
 *  uplink goes, so a device with no link never retries a broker it
 *  cannot reach (the pre-2026-10-01 one-shot starter left esp-mqtt
 *  retrying every few seconds after the station left the network, one
 *  E line per attempt). Woken by on_status_change(); the timed wait is
 *  the safety net for a missed edge. Exits with the manager. */
static void link_task(void *arg)
{
    bool running = false;

    (void)arg;

    while (s_started)
    {
        bool want = link_up();

        if (want && !running)
        {
            if (esp_mqtt_client_start(s_client) == ESP_OK)
            {
                running = true;
                ESP_LOGI(TAG, "uplink up: connecting to %s",
                         mm_settings_config()->url);
            }
        }
        else if (!want && running)
        {
            esp_mqtt_client_stop(s_client);
            running = false;
            mm_events_connection(&s_connected, false);
            s_outage_logged = false;
            dev_status_manager_clear(DEV_STATUS_BIT_MQTT_CONNECTED);
            ESP_LOGI(TAG, "uplink down: client stopped until it returns");
        }

        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(MM_LINK_POLL_MS));
    }

    s_task = NULL;
    vTaskDelete(NULL);
}

/* ---- async publisher ----------------------------------------------------------- */

static void publisher_task(void *arg)
{
    (void)arg;

    while (true)
    {
        size_t item_len = 0;
        uint8_t *item = xRingbufferReceive(s_ring, &item_len,
                                           portMAX_DELAY);

        if (item == NULL)
        {
            continue;
        }

        mm_item_hdr_t hdr;
        const char *topic;
        const uint8_t *data;

        if (mm_item_unpack(item, item_len, &hdr, &topic, &data))
        {
            if (s_connected &&
                esp_mqtt_client_publish(s_client, topic,
                                        (const char *)data, hdr.data_len,
                                        hdr.qos, hdr.retain) >= 0)
            {
                s_stats.published++;
            }
            else
            {
                s_stats.dropped_offline++; /* keep draining during
                                              outages: newest data wins */
            }
        }

        vRingbufferReturnItem(s_ring, item);
    }
}

/* ---- lifecycle -------------------------------------------------------------- */

esp_err_t mqtt_manager_init(void)
{
    static const log_descriptor_t LOG_DESC =
        { "mqtt_manager", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC);

    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    mm_status_init();
    mm_events_register(); /* mqtt.rx source + mqtt.publish action */
    return mm_settings_register();
}

/* A planned restart stops the WiFi stack under esp_restart() while the
   broker socket is open: esp-mqtt's task then reads an aborted socket and
   prints two E lines (errno 113) the health net had to whitelist (the Quick
   Setup's Finish, 2026-10-27). Stopping first says "offline" on the status
   topic, sends the DISCONNECT packet, closes the socket and stops the task,
   so the broker sees a clean end and the ring stays quiet. Only while a
   session is up: a stop during an outage waits on the library's reconnect
   timer, and a client cannot be stopped from its own task (the library
   refuses that, loudly). */
static void mm_on_pre_restart(restart_tracker_planned_reason_t reason,
                              restart_tracker_source_t source, uint32_t flags)
{
    (void)reason;
    (void)source;
    (void)flags;

    if (!s_started || s_client == NULL || !s_connected)
    {
        return;
    }

    if (strcmp(pcTaskGetName(NULL), "mqtt_task") == 0)
    {
        return;
    }

    (void)mqtt_manager_stop();
    ESP_LOGI(TAG, "stopped before the restart");
}

esp_err_t mqtt_manager_start(void)
{
    if (!mm_settings_is_configured())
    {
        ESP_LOGE(TAG, "unconfigured; not starting");
        return ESP_ERR_INVALID_STATE; /* standard §4.3 step 5 */
    }

    if (s_started)
    {
        return ESP_OK;
    }

    const mm_config_t *mc = mm_settings_config();

    /* resolve the derived defaults now (device id is available) */
    if (s_client_id[0] == '\0')
    {
        snprintf(s_client_id, sizeof(s_client_id), "wican_%s",
                 dev_status_manager_device_id());
    }

    if (s_prefix[0] == '\0')
    {
        snprintf(s_prefix, sizeof(s_prefix), "wican/%s",
                 dev_status_manager_device_id());
    }

    mm_status_set_prefix(s_prefix);

    if (!mc->enabled)
    {
        ESP_LOGI(TAG, "disabled in settings");
        return ESP_OK;
    }

    esp_mqtt_client_config_t cfg =
    {
        .broker.address.uri = mc->url,
        .credentials.client_id = s_client_id,
        .network.reconnect_timeout_ms = MM_RECONNECT_MS,
        .session.keepalive = (int)mc->keepalive_s,
        .buffer.size = MM_RX_BUF,
        .buffer.out_size = MM_OUT_BUF,
    };

    mm_status_fill_will(&cfg); /* a retained "offline" for a session that dies */

    if (mc->username[0] != '\0')
    {
        cfg.credentials.username = mc->username;
        cfg.credentials.authentication.password = mc->password;
    }

    if (strncmp(mc->url, "mqtts://", 8) == 0)
    {
        mm_configure_tls(&cfg);
    }

    s_client = esp_mqtt_client_init(&cfg);

    if (s_client == NULL)
    {
        ESP_LOGE(TAG, "client init failed");
        return ESP_FAIL;
    }

    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event,
                                   NULL);

    /* the async path: PSRAM ring + the one publisher task */
    if (s_ring == NULL)
    {
        s_ring = xRingbufferCreateWithCaps(MM_RING_BYTES,
                                           RINGBUF_TYPE_NOSPLIT,
                                           MALLOC_CAP_SPIRAM);
    }

    if (s_ring == NULL)
    {
        ESP_LOGE(TAG, "publish ring alloc failed");
        return ESP_ERR_NO_MEM;
    }

    /* esp-mqtt prints its own E line per failed connect (a library log
       level cannot demote an ERROR); the manager adds ONE W per outage
       (MQTT_EVENT_ERROR) and the link task stops the client when there is
       no uplink, so those lines only appear while a reachable-looking
       broker refuses, and the benches whitelist them like esp-tls's */
    if (!s_subscribed)
    {
        s_subscribed = dev_status_manager_subscribe_changes(
                           on_status_change) == ESP_OK;

        if (!s_subscribed)
        {
            ESP_LOGW(TAG, "no status hook: the link task polls every %d s",
                     MM_LINK_POLL_MS / 1000);
        }
    }

    s_pub_task = xTaskCreateStatic(publisher_task, "mqtt_pub",
                                   sizeof(s_pub_stack) /
                                       sizeof(s_pub_stack[0]),
                                   NULL, 5, s_pub_stack, &s_pub_tcb);
    s_started = true; /* before the link task runs: its loop condition */
    s_task = xTaskCreateStatic(link_task, "mqtt_link",
                               sizeof(s_stack) / sizeof(s_stack[0]),
                               NULL, 4, s_stack, &s_tcb);

    if (s_task == NULL || s_pub_task == NULL)
    {
        s_started = false;
        return ESP_FAIL;
    }
    mm_events_start(); /* subscribe the rules' mqtt.rx topics */

    if (!s_restart_hooked)
    {
        esp_err_t herr = restart_tracker_add_pre_restart_hook(mm_on_pre_restart);

        if (herr == ESP_OK)
        {
            s_restart_hooked = true;
        }
        else
        {
            ESP_LOGW(TAG, "no pre-restart hook (%s): a planned restart cuts "
                          "the broker socket and the library logs it",
                     esp_err_to_name(herr));
        }
    }
    ESP_LOGI(TAG, "started (%s, id %s, prefix %s, keepalive %lus)",
             mc->url, s_client_id, s_prefix,
             (unsigned long)mc->keepalive_s);
    return ESP_OK;
}

esp_err_t mqtt_manager_stop(void)
{
    if (s_started && s_client != NULL)
    {
        s_started = false; /* the link task exits on its next wake */

        if (s_task != NULL)
        {
            xTaskNotifyGive(s_task);
        }

        /* the session ends on purpose (a sleep, a planned restart): the
           DISCONNECT below makes the broker throw the last will away, so
           the manager says "offline" itself first (GitHub issue 1111) */
        if (s_connected)
        {
            (void)mm_status_offline(s_client);
        }

        esp_mqtt_client_stop(s_client);
        mm_events_connection(&s_connected, false);
        dev_status_manager_clear(DEV_STATUS_BIT_MQTT_CONNECTED);
    }

    return ESP_OK;
}

/* ---- public API --------------------------------------------------------------- */

bool mqtt_manager_connected(void)
{
    return s_connected;
}

bool mqtt_manager_enabled(void)
{
    return mm_settings_is_configured() && mm_settings_config()->enabled;
}

const char *mqtt_manager_topic_prefix(void)
{
    return s_prefix;
}

esp_err_t mqtt_manager_publish(const char *topic, const void *data,
                               size_t len, int qos, bool retain)
{
    if (topic == NULL || (data == NULL && len > 0))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_connected)
    {
        return ESP_ERR_INVALID_STATE;
    }

    int id = esp_mqtt_client_publish(s_client, topic, data, (int)len, qos,
                                     retain ? 1 : 0);

    if (id >= 0)
    {
        s_stats.published++;
        return ESP_OK;
    }

    return ESP_FAIL;
}

esp_err_t mqtt_manager_publish_async(const char *topic, const void *data,
                                     size_t len, int qos, bool retain)
{
    if (topic == NULL || (data == NULL && len > 0))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_ring == NULL || !s_connected)
    {
        s_stats.dropped_offline++;
        return ESP_ERR_INVALID_STATE;
    }

    size_t need = mm_item_size(strlen(topic), len);

    if (need == 0)
    {
        return ESP_ERR_INVALID_ARG; /* topic/payload out of bounds */
    }

    /* acquire-pack-complete: one copy straight into the ring */
    void *slot = NULL;

    if (xRingbufferSendAcquire(s_ring, &slot, need, 0) != pdTRUE)
    {
        s_stats.dropped_full++;
        return ESP_ERR_NO_MEM; /* never block the producer */
    }

    mm_item_pack(slot, need, topic, data, len, qos, retain);
    xRingbufferSendComplete(s_ring, slot);
    return ESP_OK;
}

esp_err_t mqtt_manager_stats(mqtt_manager_stats_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *out = s_stats;
    return ESP_OK;
}

esp_err_t mqtt_manager_register_handler(const char *filter,
                                        mqtt_manager_msg_cb_t cb,
                                        void *arg)
{
    if (filter == NULL || filter[0] == '\0' || cb == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = ESP_ERR_NO_MEM;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (int i = 0; i < MQTT_MANAGER_MAX_HANDLERS; i++)
    {
        if (s_handlers[i].cb == NULL)
        {
            s_handlers[i] = (mm_handler_t)
                { .filter = filter, .cb = cb, .arg = arg };
            err = ESP_OK;
            break;
        }
    }

    xSemaphoreGive(s_lock);

    if (err == ESP_OK && s_connected)
    {
        esp_mqtt_client_subscribe(s_client, filter, 0);
    }

    return err;
}
