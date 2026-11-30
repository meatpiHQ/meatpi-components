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
 * @file mqtt_manager_status.c
 * @brief The device's status contract on `<prefix>/status`: the retained
 *        "online" of every connect, the session's last will, and the
 *        "offline" the manager says itself before it ends a session on
 *        purpose.
 *
 * A broker publishes a last will only for a session that DIED. A session
 * the client ends with a DISCONNECT packet has its will thrown away (MQTT
 * 3.1.1, 3.14.4), and esp_mqtt_client_stop() sends that packet. So the
 * retained "online" stood for as long as the device slept, and across every
 * planned restart since the pre-restart hook of 2026-10-27 (GitHub issue
 * 1111; the 4.x firmware never said DISCONNECT: WiFi went down under its
 * client and the broker published the will 1.5 keepalives later). The
 * manager therefore says the will's own words itself first, retained, at
 * QoS 1, and waits for the broker's PUBACK: the DISCONNECT and the socket's
 * close follow at once, and nothing else tells that the broker has it.
 */
#include "mqtt_manager.h"

#include <stdio.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "mqtt_client.h"

#include "mqtt_manager_private.h"

static const char *TAG = "mqtt_manager";

#define MM_BYE_ACK_MS 2000 /* the wait for the PUBACK of "offline"        */
#define MM_BYE_ACKS   8    /* acknowledgements held for the waiting task  */

static char s_topic[80] EXT_RAM_BSS_ATTR; /* "<prefix>/status" */

/* what the MQTT task saw while a goodbye waits: the id of every PUBACK,
   or MM_BYE_LOST_WORD. A queue, so the waiter needs no id before the
   publish has returned one. */
static QueueHandle_t s_acks;
static StaticQueue_t s_acks_buf; /* internal: FreeRTOS object */
static uint8_t s_acks_store[MM_BYE_ACKS * sizeof(int)] EXT_RAM_BSS_ATTR;
static volatile bool s_waiting;

void mm_status_init(void)
{
    if (s_acks == NULL)
    {
        s_acks = xQueueCreateStatic(MM_BYE_ACKS, sizeof(int), s_acks_store,
                                    &s_acks_buf);
    }
}

void mm_status_set_prefix(const char *prefix)
{
    snprintf(s_topic, sizeof(s_topic), "%s/status", prefix);
}

void mm_status_fill_will(struct esp_mqtt_client_config_t *cfg)
{
    cfg->session.last_will.topic = s_topic;
    cfg->session.last_will.msg = MM_STATUS_OFFLINE;
    cfg->session.last_will.retain = 1;
}

void mm_status_online(struct esp_mqtt_client *client)
{
    esp_mqtt_client_publish(client, s_topic, MM_STATUS_ONLINE, 0, 0, 1);
}

static void note(int word)
{
    if (s_waiting && s_acks != NULL)
    {
        (void)xQueueSend(s_acks, &word, 0); /* full: the waiter times out */
    }
}

void mm_status_acked(int msg_id)
{
    note(msg_id);
}

void mm_status_session_lost(void)
{
    note(MM_BYE_LOST_WORD);
}

bool mm_status_offline(struct esp_mqtt_client *client)
{
    if (s_acks == NULL)
    {
        return false;
    }

    xQueueReset(s_acks);
    s_waiting = true;

    const TickType_t start = xTaskGetTickCount();
    const TickType_t budget = pdMS_TO_TICKS(MM_BYE_ACK_MS);
    int id = esp_mqtt_client_publish(client, s_topic, MM_STATUS_OFFLINE, 0,
                                     1, 1);

    if (id <= 0)
    {
        /* not queued (no memory), or not written: the library then drops
           the link and the broker's will says it. Nothing to wait for. */
        s_waiting = false;
        ESP_LOGW(TAG, "\"offline\" could not be sent (publish %d): the status "
                      "topic may keep \"online\"", id);
        return false;
    }

    mm_bye_t st = MM_BYE_WAIT;

    while (st == MM_BYE_WAIT)
    {
        TickType_t used = xTaskGetTickCount() - start;
        int word = MM_BYE_LOST_WORD;

        if (used >= budget ||
            xQueueReceive(s_acks, &word, budget - used) != pdTRUE)
        {
            break; /* still MM_BYE_WAIT: the broker did not answer in time */
        }

        st = mm_bye_step(id, word);
    }

    s_waiting = false;

    if (st == MM_BYE_ACKED)
    {
        ESP_LOGI(TAG, "status offline (acknowledged by the broker in %lu ms)",
                 (unsigned long)pdTICKS_TO_MS(xTaskGetTickCount() - start));
    }
    else if (st == MM_BYE_LOST)
    {
        /* no DISCONNECT reaches the broker on a dead link: it publishes
           the will itself, as for any session that died */
        ESP_LOGW(TAG, "the session went away before \"offline\" was "
                      "acknowledged: the broker's last will says it");
    }
    else
    {
        ESP_LOGW(TAG, "the broker did not acknowledge \"offline\" in %d ms: "
                      "the status topic may keep \"online\"", MM_BYE_ACK_MS);
    }

    return st == MM_BYE_ACKED;
}
