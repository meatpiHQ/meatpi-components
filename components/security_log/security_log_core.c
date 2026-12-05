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
 * @file security_log_core.c
 * @brief The security log's pure half (security_log_core.h): the record's
 *        codec, the ring, the fold of a repeat, the merge, the names.
 */
#include "security_log_core.h"

#include <string.h>

/* the stored record (security_log_core.h) */
#define OFF_SEQ    0U
#define OFF_TIME   4U
#define OFF_UPTIME 8U
#define OFF_BOOT   12U
#define OFF_EVENT  14U
#define OFF_VIA    15U
#define OFF_COUNT  16U
#define OFF_SPAN   18U
#define OFF_WHO    20U
#define OFF_DETAIL (OFF_WHO + SECURITY_LOG_WHO_LEN)
#define OFF_CRC    (SL_REC_LEN - 2U)

_Static_assert(OFF_DETAIL + SECURITY_LOG_DETAIL_LEN + 2U == OFF_CRC,
               "the stored record: the texts, two reserved bytes, the CRC");

/* ---- little-endian fields -------------------------------------------------------- */

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)(v >> 24);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/** CRC-16/CCITT-FALSE: polynomial 0x1021, start 0xFFFF, no reflection. */
static uint16_t crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFU;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);

        for (int b = 0; b < 8; b++)
        {
            crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x1021U)
                                  : (uint16_t)(crc << 1);
        }
    }

    return crc;
}

/** A text into a field of @p cap bytes: cut, printable, NUL padded. */
static void put_text(char *dst, size_t cap, const char *src)
{
    size_t n = 0;

    memset(dst, 0, cap);

    if (src == NULL)
    {
        return;
    }

    for (; n + 1 < cap && src[n] != '\0'; n++)
    {
        unsigned char c = (unsigned char)src[n];

        dst[n] = (c < 0x20U || c > 0x7EU) ? '?' : (char)c;
    }
}

/* ---- the record -------------------------------------------------------------------- */

security_log_class_t sl_class_of(uint8_t event)
{
    if (event >= SECURITY_LOG_FIRST_DATA)
    {
        return SECURITY_LOG_DATA;
    }

    return (event >= SECURITY_LOG_FIRST_CHANGE) ? SECURITY_LOG_CHANGE
                                                : SECURITY_LOG_ACCESS;
}

uint32_t sl_write_within_ms(uint8_t event, sl_add_t how)
{
    switch (sl_class_of(event))
    {
        case SECURITY_LOG_CHANGE:
            return 0U;

        case SECURITY_LOG_DATA:
            return (how == SL_ADDED) ? SL_NEW_ACCESS_MS : SL_DATA_FOLD_MS;

        default:
            break;
    }

    return (how == SL_ADDED) ? SL_NEW_ACCESS_MS : SL_FOLD_MS;
}

void sl_make(security_log_entry_t *e, uint8_t event, uint8_t via,
             const char *who, const char *detail, uint32_t time,
             uint32_t uptime_s, uint16_t boot)
{
    memset(e, 0, sizeof(*e));
    e->event = event;
    e->via = via;
    e->time = time;
    e->uptime_s = uptime_s;
    e->boot = boot;
    e->count = 1;
    put_text(e->who, sizeof(e->who), who);
    put_text(e->detail, sizeof(e->detail), detail);
}

void sl_encode(const security_log_entry_t *e, uint8_t out[SL_REC_LEN])
{
    memset(out, 0, SL_REC_LEN);
    put32(&out[OFF_SEQ], e->seq);
    put32(&out[OFF_TIME], e->time);
    put32(&out[OFF_UPTIME], e->uptime_s);
    put16(&out[OFF_BOOT], e->boot);
    out[OFF_EVENT] = e->event;
    out[OFF_VIA] = e->via;
    put16(&out[OFF_COUNT], e->count);
    put16(&out[OFF_SPAN], e->span_s);
    put_text((char *)&out[OFF_WHO], SECURITY_LOG_WHO_LEN, e->who);
    put_text((char *)&out[OFF_DETAIL], SECURITY_LOG_DETAIL_LEN, e->detail);
    put16(&out[OFF_CRC], crc16(out, OFF_CRC));
}

bool sl_decode(const uint8_t in[SL_REC_LEN], security_log_entry_t *e)
{
    if (get16(&in[OFF_CRC]) != crc16(in, OFF_CRC))
    {
        return false;
    }

    memset(e, 0, sizeof(*e));
    e->seq = get32(&in[OFF_SEQ]);
    e->time = get32(&in[OFF_TIME]);
    e->uptime_s = get32(&in[OFF_UPTIME]);
    e->boot = get16(&in[OFF_BOOT]);
    e->event = in[OFF_EVENT];
    e->via = in[OFF_VIA];
    e->count = get16(&in[OFF_COUNT]);
    e->span_s = get16(&in[OFF_SPAN]);
    put_text(e->who, sizeof(e->who), (const char *)&in[OFF_WHO]);
    put_text(e->detail, sizeof(e->detail), (const char *)&in[OFF_DETAIL]);

    /* a record that checks out and says nothing is no record (a file of
       zeros has no valid CRC, so this is a writer's fault, not wear) */
    return e->event != SECURITY_LOG_NONE && e->count != 0;
}

/* ---- the ring ---------------------------------------------------------------------- */

/** Drop the oldest record. */
static void ring_shift(sl_ring_t *r)
{
    if (r->n == 0)
    {
        return;
    }

    memmove(&r->e[0], &r->e[1], (r->n - 1) * sizeof(r->e[0]));
    r->n--;
}

static void ring_push(sl_ring_t *r, const security_log_entry_t *e)
{
    if (r->n >= SECURITY_LOG_CAPACITY)
    {
        ring_shift(r);
    }

    r->e[r->n++] = *e;
}

size_t sl_ring_load(sl_ring_t *r, const uint8_t *image, size_t len,
                    size_t *bad)
{
    size_t skipped = 0;

    r->n = 0;

    if (image == NULL)
    {
        len = 0;
    }

    for (size_t off = 0; off + SL_REC_LEN <= len; off += SL_REC_LEN)
    {
        security_log_entry_t e;

        if (sl_decode(&image[off], &e))
        {
            ring_push(r, &e); /* a longer file than the ring: the newest stay */
        }
        else
        {
            skipped++;
        }
    }

    if (len % SL_REC_LEN != 0)
    {
        skipped++; /* a cut tail */
    }

    if (bad != NULL)
    {
        *bad = skipped;
    }

    return r->n;
}

size_t sl_ring_image(const sl_ring_t *r, uint8_t *out, size_t cap)
{
    if (out == NULL || cap < r->n * SL_REC_LEN)
    {
        return 0;
    }

    for (size_t i = 0; i < r->n; i++)
    {
        sl_encode(&r->e[i], &out[i * SL_REC_LEN]);
    }

    return r->n * SL_REC_LEN;
}

bool sl_start_fact(uint8_t event)
{
    return event == SECURITY_LOG_DEVELOPER_MODE;
}

/** Whether @p ev repeats @p last closely enough to be the same record. */
static bool folds(const security_log_entry_t *last,
                  const security_log_entry_t *ev)
{
    if (last->event != ev->event || last->via != ev->via ||
        strncmp(last->who, ev->who, sizeof(last->who)) != 0 ||
        strncmp(last->detail, ev->detail, sizeof(last->detail)) != 0 ||
        last->count >= 0xFFFFU)
    {
        return false;
    }

    if (sl_start_fact(ev->event))
    {
        /* said once at every start: the starts are counted, however far
           apart, or a device that wakes a hundred times a day would push
           every other change out of its ring */
        return true;
    }

    if (last->boot != ev->boot || ev->uptime_s < last->uptime_s)
    {
        return false; /* another start, or a clock that ran backwards */
    }

    uint32_t since_first = ev->uptime_s - last->uptime_s;
    uint32_t last_seen = last->span_s;

    /* the gap to the LAST occurrence decides; the span and the count have
       to fit their fields */
    return since_first >= last_seen &&
           since_first - last_seen <= SL_FOLD_WINDOW_S &&
           since_first <= 0xFFFFU;
}

sl_add_t sl_ring_add(sl_ring_t *r, const security_log_entry_t *ev,
                     uint32_t seq)
{
    if (r->n > 0 && folds(&r->e[r->n - 1], ev))
    {
        security_log_entry_t *last = &r->e[r->n - 1];

        last->count++;

        if (!sl_start_fact(ev->event))
        {
            last->span_s = (uint16_t)(ev->uptime_s - last->uptime_s);
        }

        return SL_FOLDED;
    }

    security_log_entry_t e = *ev;

    e.seq = seq;
    e.span_s = 0;

    if (e.count == 0)
    {
        e.count = 1;
    }

    ring_push(r, &e);
    return SL_ADDED;
}

size_t sl_ring_set_times(sl_ring_t *r, uint16_t boot, uint32_t now,
                         uint32_t uptime_s)
{
    size_t changed = 0;

    for (size_t i = 0; i < r->n; i++)
    {
        security_log_entry_t *e = &r->e[i];

        if (e->time != 0 || e->boot != boot || e->uptime_s > uptime_s)
        {
            continue; /* it has one, another start, or filed after "now" */
        }

        uint32_t ago = uptime_s - e->uptime_s;

        if (ago >= now)
        {
            continue; /* a clock that reads less than the start is long */
        }

        e->time = now - ago;
        changed++;
    }

    return changed;
}

uint32_t sl_next_seq(const sl_ring_t *rings, size_t n)
{
    uint32_t top = 0;

    for (size_t k = 0; rings != NULL && k < n; k++)
    {
        for (size_t i = 0; i < rings[k].n; i++)
        {
            if (rings[k].e[i].seq > top)
            {
                top = rings[k].e[i].seq;
            }
        }
    }

    /* a counter at its end starts over: the readers order by it only
       inside one log, and 4 billion events are not reached */
    return (top == 0xFFFFFFFFU) ? 1U : top + 1U;
}

uint16_t sl_next_boot(const sl_ring_t *rings, size_t n)
{
    uint32_t top = 0;
    uint16_t boot = 0;

    for (size_t k = 0; rings != NULL && k < n; k++)
    {
        for (size_t i = 0; i < rings[k].n; i++)
        {
            if (rings[k].e[i].seq >= top)
            {
                top = rings[k].e[i].seq;
                boot = rings[k].e[i].boot;
            }
        }
    }

    /* the readers compare it for equality only: its end starts over */
    return (boot == 0xFFFFU) ? 1U : (uint16_t)(boot + 1U);
}

size_t sl_merge(const sl_ring_t *rings, size_t n, security_log_entry_t *out,
                size_t max)
{
    /* every ring is oldest first: walk them from their ends, and take the
       highest number that is left each time */
    size_t left[SECURITY_LOG_CLASSES] = { 0 };
    size_t count = 0;

    if (rings == NULL || n > SECURITY_LOG_CLASSES)
    {
        return 0;
    }

    for (size_t k = 0; k < n; k++)
    {
        left[k] = rings[k].n;
    }

    while (count < max)
    {
        size_t best = n; /* none */

        for (size_t k = 0; k < n; k++)
        {
            if (left[k] > 0 &&
                (best == n ||
                 rings[k].e[left[k] - 1].seq > rings[best].e[left[best] - 1].seq))
            {
                best = k;
            }
        }

        if (best == n)
        {
            break;
        }

        out[count++] = rings[best].e[--left[best]];
    }

    return count;
}

/* ---- the names ---------------------------------------------------------------------- */

const char *security_log_event_name(uint8_t event)
{
    switch (event)
    {
        case SECURITY_LOG_LOGIN:          return "login";
        case SECURITY_LOG_LOGIN_FAILED:   return "login_failed";
        case SECURITY_LOG_LOGOUT:         return "logout";
        case SECURITY_LOG_TOKEN_REFUSED:  return "token_refused";
        case SECURITY_LOG_CROSS_SITE:     return "cross_site_refused";
        case SECURITY_LOG_BLE_PAIRED:     return "ble_paired";
        case SECURITY_LOG_BLE_PAIR_FAILED: return "ble_pair_failed";
        case SECURITY_LOG_PASSWORD:       return "password";
        case SECURITY_LOG_TOKEN_CREATED:  return "token_created";
        case SECURITY_LOG_TOKEN_REVOKED:  return "token_revoked";
        case SECURITY_LOG_SETTINGS:       return "settings";
        case SECURITY_LOG_FW_INSTALLED:   return "firmware_installed";
        case SECURITY_LOG_FW_REFUSED:     return "firmware_refused";
        case SECURITY_LOG_FACTORY_RESET:  return "factory_reset";
        case SECURITY_LOG_BACKUP_EXPORT:  return "backup_export";
        case SECURITY_LOG_BACKUP_RESTORE: return "backup_restore";
        case SECURITY_LOG_BLE_PASSKEY:    return "ble_passkey";
        case SECURITY_LOG_DEVELOPER_MODE: return "developer_mode";
        case SECURITY_LOG_SETUP:          return "setup";
        case SECURITY_LOG_FW_ROLLBACK:    return "firmware_rollback";
        case SECURITY_LOG_DATA_DELETED:   return "data_deleted";
        case SECURITY_LOG_CARD_FORMAT:    return "card_format";
        case SECURITY_LOG_BLE_PAIRING:    return "ble_pairing";
        case SECURITY_LOG_DATA_READ:      return "data_read";
        case SECURITY_LOG_DATA_EXPIRED:   return "data_expired";
        default:                          return "unknown";
    }
}

const char *security_log_via_name(uint8_t via)
{
    switch (via)
    {
        case SECURITY_LOG_VIA_DEVICE:  return "device";
        case SECURITY_LOG_VIA_HTTP:    return "http";
        case SECURITY_LOG_VIA_BLE:     return "ble";
        case SECURITY_LOG_VIA_CONSOLE: return "console";
        case SECURITY_LOG_VIA_BUTTON:  return "button";
        default:                       return "unknown";
    }
}

const char *security_log_class_name(security_log_class_t cls)
{
    switch (cls)
    {
        case SECURITY_LOG_CHANGE: return "change";
        case SECURITY_LOG_DATA:   return "data";
        default:                  return "access";
    }
}
