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
 * @file ha_webhooks_flush.c
 * @brief One push now, asked for by the sleep entry and waited for
 *        (2026-12-01): the request, the poster's answer, and the time the
 *        caller left for it. See ha_webhooks_flush() in ha_webhooks.h.
 *
 * The caller stops the radios when its wait is over. A request they go down
 * under ends in IDF's own E line (`transport_base: tcp_read error`), and a
 * Home Assistant that answers late or not at all is nothing unusual: the
 * device is away from home, the address is a LAN one. So the push that was
 * asked for gets the time that is left of the caller's wait and no more, and
 * ends by itself (a W line and the failure's reason, as for any push that
 * gets no answer).
 */
#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "ha_webhooks.h"
#include "ha_webhooks_private.h"

/* Two semaphores and no task notification: the poster waits on other things
 * in the middle of a push. */
static SemaphoreHandle_t s_req;   /* given by the caller: push now    */
static SemaphoreHandle_t s_done;  /* given by the poster: lap is over */
static StaticSemaphore_t s_req_buf, s_done_buf; /* internal: FreeRTOS */

/* the tick at which the caller's wait is over; written by the caller before
   it gives the request, read by the poster behind it */
static volatile TickType_t s_until;

void hw_flush_init(void)
{
    if (s_req == NULL)
    {
        s_req = xSemaphoreCreateBinaryStatic(&s_req_buf);
        s_done = xSemaphoreCreateBinaryStatic(&s_done_buf);
    }
}

bool hw_flush_asked(uint32_t wait_ms)
{
    return xSemaphoreTake(s_req, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

void hw_flush_answer(void)
{
    xSemaphoreGive(s_done);
}

uint32_t hw_flush_left_ms(void)
{
    int32_t left = (int32_t)(s_until - xTaskGetTickCount());

    if (left <= 0)
    {
        return 0;
    }

    uint32_t ms = pdTICKS_TO_MS((TickType_t)left);

    return ms > HW_FLUSH_MARGIN_MS ? ms - HW_FLUSH_MARGIN_MS : 0;
}

/* One push soon, asked for and not waited for (2026-12-10): set by any
   task, taken by the poster at the lap that pushes. Internal RAM: atomic.
   Which ask a push answers: counted at the ask, noted when a body is built
   (it holds the status of that moment), confirmed when that push was
   taken. A push that was on its way when the ask came does not count. */
static atomic_bool s_soon;
static atomic_uint s_asked;
static atomic_uint s_built;
static atomic_uint s_taken;

uint32_t ha_webhooks_push_soon(void)
{
    uint32_t ticket = (uint32_t)atomic_fetch_add(&s_asked, 1) + 1u;

    atomic_store(&s_soon, true);
    return ticket;
}

bool ha_webhooks_pushed(uint32_t ticket)
{
    return (int32_t)((uint32_t)atomic_load(&s_taken) - ticket) >= 0;
}

bool hw_soon_take(void)
{
    return atomic_exchange(&s_soon, false);
}

void hw_push_built(void)
{
    atomic_store(&s_built, atomic_load(&s_asked));
}

void hw_push_over(bool ok)
{
    if (ok)
    {
        atomic_store(&s_taken, atomic_load(&s_built));
        return;
    }

    /* `changed` mode leaves out what the last body had already: after a
       push that nobody took, the next one is a full one, or what changed
       in the lost one would not reach the receiver until it changes again */
    hw_payload_resync();
}

esp_err_t hw_flush_request(uint32_t timeout_ms)
{
    (void)xSemaphoreTake(s_done, 0); /* an answer nobody waited for */
    s_until = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    xSemaphoreGive(s_req);
    return (xSemaphoreTake(s_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE)
               ? ESP_OK : ESP_ERR_TIMEOUT;
}
