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
 * @file mqtt_manager_private.h
 * @brief Internal contract: the PURE topic/url logic (host-testable).
 */
#pragma once

#include <stdbool.h>

/** MQTT-spec filter match: `+` = exactly one level, `#` = rest (last
 *  level only, also matches the parent), `$`-topics never match a
 *  wildcard FIRST level. Malformed filters (`#` not last, `+`/`#`
 *  embedded in a level) match nothing. */
bool mm_topic_matches(const char *filter, const char *topic);

/** "mqtt://host[:port]" or "mqtts://host[:port]" with a non-empty host. */
bool mm_url_valid(const char *url);

/* ---- PURE async-queue item codec (mqtt_manager_item.c) ----------------------
 * One contiguous ring item: header + NUL-terminated topic + payload, so
 * the publisher task hands esp-mqtt the topic string in place. */

#include <stddef.h>
#include <stdint.h>

#define MM_ITEM_TOPIC_MAX 128  /* incl. NUL                              */
#define MM_ITEM_DATA_MAX  4096 /* == the client's out-buffer size        */

typedef struct
{
    uint16_t topic_len; /* incl. NUL                                     */
    uint16_t data_len;
    uint8_t  qos;
    uint8_t  retain;
} mm_item_hdr_t;

/** Bytes a packed item occupies (0 = out of bounds / invalid). */
size_t mm_item_size(size_t topic_strlen, size_t data_len);

/** Pack into @p buf (>= mm_item_size). False on bounds violations. */
bool mm_item_pack(uint8_t *buf, size_t buf_len, const char *topic,
                  const void *data, size_t data_len, int qos, bool retain);

/** Borrow views into a packed item. False on a corrupt/truncated item. */
bool mm_item_unpack(const uint8_t *buf, size_t buf_len,
                    mm_item_hdr_t *hdr, const char **topic,
                    const uint8_t **data);

/* event_manager glue (mqtt_manager_events.c): mqtt.rx source (topics
 * derived from enabled rules at start) + mqtt.publish action. */
void mm_events_register(void);

/** Set the connection flag and announce an edge as the "mqtt" status
 *  (2026-12-15). The one place that writes it. Any task; never blocks. */
void mm_events_connection(volatile bool *flag, bool up);
void mm_events_start(void);

/* ---- settings (mqtt_manager_settings.c) -------------------------------------
 * Boot-applied broker config (standard §4.1). The identity pair
 * (client_id/topic_prefix) lives in mqtt_manager.c instead: start()
 * resolves its device-id defaults in place. */

#include "esp_err.h"

/** Which uplink the client follows (setting `connect_on`, 2026-10-01):
 *  `wifi` = only while the WiFi STATION is connected (the home network,
 *  or the dongle's AP), the fresh default; `any` = any uplink, including
 *  USB Ethernet (the behaviour before v2; migrated documents keep it). */
typedef enum
{
    MM_CONNECT_WIFI = 0,
    MM_CONNECT_ANY,
} mm_connect_on_t;

typedef struct
{
    bool     enabled;
    char     url[128];
    char     username[64];
    char     password[64];
    char     ca_file[128];     /* "" = built-in bundle                    */
    char     cert_set[25];     /* CERT_MANAGER_NAME_MAX + 1 (asserted in
                                  mqtt_manager.c: no cert_manager.h here:
                                  the host suite includes this header)    */
    uint32_t keepalive_s;
    mm_connect_on_t connect_on;
} mm_config_t;

/** PURE link policy: should the client be running right now? The client
 *  is started when this turns true and STOPPED when it turns false, so a
 *  device with no uplink never retries a broker it cannot reach. */
static inline bool mm_link_wanted(mm_connect_on_t on, bool sta_up,
                                  bool eth_up)
{
    return (on == MM_CONNECT_ANY) ? (sta_up || eth_up) : sta_up;
}

/* ---- PURE settings policy (mqtt_manager_policy.c, host-tested) -------------- */

/** "any" -> MM_CONNECT_ANY; anything else (incl. NULL) -> MM_CONNECT_WIFI. */
mm_connect_on_t mm_parse_connect_on(const char *value);

/** The v1 -> v2 migration rule for `connect_on`: the value to ADD to a
 *  stored document (from_version < 2 without the key keeps the v1
 *  behaviour, "any"), or NULL when the document is left as it is. */
const char *mm_migrated_connect_on(uint32_t from_version, bool present);

/** Register the "mqtt_manager" descriptor with settings_manager. */
esp_err_t mm_settings_register(void);

/** Boot-applied config; valid once mm_settings_is_configured() (§4.3). */
const mm_config_t *mm_settings_config(void);
bool mm_settings_is_configured(void);

/** on_apply -> the runtime identity buffers (mqtt_manager.c). */
void mm_core_set_identity(const char *client_id, const char *prefix);

/* ---- mqtt_manager_status.c: the status topic (device only) ------------------
 * The legacy on-wire contract: byte-identical payloads (dashboards and
 * availability templates match on them; pinned by the host suite). */
#define MM_STATUS_ONLINE  "{\"status\": \"online\"}"
#define MM_STATUS_OFFLINE "{\"status\": \"offline\"}"

struct esp_mqtt_client;
struct esp_mqtt_client_config_t;

/** Once, from mqtt_manager_init(): the queue a goodbye waits on. */
void mm_status_init(void);

/** The status topic is "<prefix>/status". */
void mm_status_set_prefix(const char *prefix);

/** The session's last will: a retained "offline" on the status topic. */
void mm_status_fill_will(struct esp_mqtt_client_config_t *cfg);

/** At every connect: a retained "online". */
void mm_status_online(struct esp_mqtt_client *client);

/** Before a connected client is stopped on purpose (a sleep, a planned
 *  restart): a retained "offline" at QoS 1, then a bounded wait for the
 *  broker's PUBACK. The DISCONNECT that follows makes the broker throw
 *  the will away, so nothing else would say it. True = acknowledged.
 *  Never from the MQTT task: the acknowledgement arrives there. */
bool mm_status_offline(struct esp_mqtt_client *client);

/** From the MQTT task's events, for a goodbye that waits: a PUBACK came,
 *  the session went away. */
void mm_status_acked(int msg_id);
void mm_status_session_lost(void);

/* PURE: a goodbye's wait, word by word (host-tested) */
#define MM_BYE_LOST_WORD 0 /* the session went away (never a QoS 1 id) */

typedef enum
{
    MM_BYE_WAIT = 0, /* another message's acknowledgement: keep waiting */
    MM_BYE_ACKED,    /* the broker has "offline"                         */
    MM_BYE_LOST,     /* no session left: the broker's will says it       */
} mm_bye_t;

/** What a word from the MQTT task (the message id of a PUBACK, or
 *  MM_BYE_LOST_WORD) means to a goodbye that waits for the PUBACK of
 *  message @p id. A publish that gave no id (<= 0: the write failed and
 *  the library dropped the link) is lost whatever the word. */
static inline mm_bye_t mm_bye_step(int id, int word)
{
    if (id <= 0 || word == MM_BYE_LOST_WORD)
    {
        return MM_BYE_LOST;
    }

    return (word == id) ? MM_BYE_ACKED : MM_BYE_WAIT;
}

/* ---- mqtt_manager_tls.c: the mqtts:// material (device only) ---------------- */
/** Fill the client configuration's verification (and, with a cert set that
 *  carries a client cert + key, authentication) fields: a cert_manager set,
 *  else a raw ca_file into a PSRAM buffer, else the built-in bundle. */
void mm_configure_tls(struct esp_mqtt_client_config_t *cfg);

/** Why the broker's certificate was refused, as the end of a sentence
 *  ("has expired"), from the TLS library's code of a failed connect
 *  (positive: 0x2700) and what the certificate check found. NULL when the
 *  connect did not fail at the certificate. Call it on esp-mqtt's task
 *  (the error event). */
const char *mm_tls_refusal(int tls_code);
