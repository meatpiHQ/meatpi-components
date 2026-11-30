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
 * @file bridge_manager_select.h
 * @brief Private: a bridge row's `can_ids` and the endpoint that takes it
 *        (bridge_manager_select.c, host-tested), and what a bridge does
 *        for its codec besides feeding it (bridge_manager_codec.c,
 *        host-tested).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "cJSON.h"

#include "bridge_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- the row's selection (bridge_manager_select.c) --------------------------- */

/** An endpoint by name, NULL when none of that name is registered. */
typedef const bridge_endpoint_t *(*bm_select_lookup_fn)(const char *name);

/**
 * The `can_ids` of every row of @p bridges (a settings array) at a runtime
 * PUT, when the registry is final: a row that carries a text needs an end
 * that takes one (bridge_endpoint_t.select_check), and that end has to
 * understand it. A row without a text is not looked at. On a refusal @p err
 * names the row and says why.
 */
esp_err_t bm_select_validate(const cJSON *bridges, bm_select_lookup_fn lookup,
                             char *err, size_t err_len);

/**
 * Subscribe both ends of a bridge: an end that takes a selection gets the
 * row's @p spec with its subscribe (subscribe_sel), every other end and
 * every end of a row without a text a plain subscribe. When end `b`
 * refuses, end `a` is unsubscribed again and the refusal returned.
 * *@p unused = the row carries a text and neither end takes one.
 */
esp_err_t bm_select_subscribe(const bridge_endpoint_t *a, QueueHandle_t qa,
                              const bridge_endpoint_t *b, QueueHandle_t qb,
                              const char *spec, bool *unused);

/* ---- the codec's contexts (bridge_manager_codec.c) --------------------------- */

/**
 * Prepare the two contexts of a translated bridge: ctx_init for both, the
 * reply header of a wants_reply codec (filled AFTER ctx_init, which zeroed
 * it: the encode ctx answers end `b`, the decode ctx end `a`), then
 * ctx_pair. ESP_FAIL when a ctx_init refuses.
 */
esp_err_t bm_codec_ctx_setup(const bridge_translator_t *tr, void *ctx_a2b,
                             void *ctx_b2a, const bridge_endpoint_t *a,
                             const bridge_endpoint_t *b);

/** Tell the codec that end `b` has no peers left. @p gone is what
 *  bm_peers_poll() returned; @p tr may be NULL (a raw bridge). */
void bm_codec_peers_gone(const bridge_translator_t *tr, unsigned gone,
                         void *ctx_a2b, void *ctx_b2a);

#ifdef __cplusplus
}
#endif
