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
 * @file translator_slcan.c
 * @brief Registration (the one target-only edge; the codec lives in
 *        translator_slcan_codec.c and is pure/host-tested).
 */
#include "translator_slcan.h"

#include <inttypes.h>

#include "esp_log.h"

#include "bridge_manager.h"
#include "can_manager.h"

#include "translator_slcan_private.h"

static const char *TAG = "translator_slcan";

extern const bridge_translator_t translator_slcan_desc;

/* an slcan client stated the bitrate (S<n> on open): taken by the node
   only when it has no verdict of its own, `auto` on a silent bus
   (2026-10-17); otherwise the command is absorbed as it always was */
static void slcan_state_bitrate(uint16_t kbps)
{
    if (can_manager_adopt_baud(kbps) == ESP_OK)
    {
        ESP_LOGI(TAG, "the client stated %u kbit/s: the bus was silent, "
                      "the node now runs there", (unsigned)kbps);
    }
}

/* an slcan client changed its acceptance filter (M / m / W). Said at I
   once, when a filter comes into force, so that a client that receives
   less than the bus carries can be told why from the log; every later
   change of it is at D (standard §10: the transition at INFO, what may
   repeat at DEBUG: a client writes these commands as often as it likes) */
static void slcan_say_filter(uint32_t code, uint32_t mask, bool single,
                             bool was_open)
{
    const char *mode = single ? "single" : "dual";

    if (was_open && mask != UINT32_MAX)
    {
        ESP_LOGI(TAG, "a client set its acceptance filter: code %08" PRIX32
                      ", mask %08" PRIX32 ", %s filter mode", code, mask,
                 mode);
    }
    else
    {
        ESP_LOGD(TAG, "a client's acceptance filter now: code %08" PRIX32
                      ", mask %08" PRIX32 ", %s filter mode%s", code, mask,
                 mode, (mask == UINT32_MAX) ? " (every frame passes)" : "");
    }
}

esp_err_t translator_slcan_init(void)
{
    esp_err_t err = bridge_manager_register_translator(&translator_slcan_desc);

    if (err == ESP_OK)
    {
        slcan_bitrate_hook = slcan_state_bitrate;
        slcan_filter_hook = slcan_say_filter;
        ESP_LOGI(TAG, "registered 'slcan' codec");
    }
    return err;
}
