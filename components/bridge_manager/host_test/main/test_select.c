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
 * @file test_select.c
 * @brief Host tests of bridge_manager_select.c (a row's `can_ids` and the
 *        end that takes it) and bridge_manager_codec.c (the two contexts
 *        of a codec made ready, the word that the client went away).
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "bridge_manager.h"
#include "bridge_manager_peers.h"
#include "bridge_manager_select.h"

/* ---- stub endpoints ---------------------------------------------------------- */

#define QA ((QueueHandle_t)0x10)
#define QB ((QueueHandle_t)0x20)

static int s_plain_subs;
static int s_sel_subs;
static int s_unsubs;
static QueueHandle_t s_sel_q;
static char s_sel_spec[32];
static esp_err_t s_srv_sub_result;

static esp_err_t any_send(const uint8_t *d, size_t l)
{
    (void)d;
    (void)l;
    return ESP_OK;
}

static esp_err_t plain_sub(QueueHandle_t q)
{
    (void)q;
    s_plain_subs++;
    return ESP_OK;
}

static esp_err_t srv_sub(QueueHandle_t q)
{
    (void)q;
    s_plain_subs++;
    return s_srv_sub_result;
}

static esp_err_t any_unsub(QueueHandle_t q)
{
    (void)q;
    s_unsubs++;
    return ESP_OK;
}

/* the bus end reads "ok..." and refuses anything else, with a sentence */
static esp_err_t bus_check(const char *spec, char *err, size_t err_len)
{
    if (strncmp(spec, "ok", 2) == 0)
    {
        return ESP_OK;
    }

    snprintf(err, err_len, "CAN IDs: '%s' is not a CAN ID", spec);
    return ESP_ERR_INVALID_ARG;
}

static esp_err_t bus_sub_sel(QueueHandle_t q, const char *spec)
{
    s_sel_subs++;
    s_sel_q = q;
    snprintf(s_sel_spec, sizeof(s_sel_spec), "%s", spec);
    return ESP_OK;
}

static const bridge_endpoint_t BUS =
{
    .name = "can", .send = any_send, .subscribe = plain_sub,
    .unsubscribe = any_unsub, .select_check = bus_check,
    .subscribe_sel = bus_sub_sel,
};
static const bridge_endpoint_t SRV =
{
    .name = "slcan0", .send = any_send, .subscribe = srv_sub,
    .unsubscribe = any_unsub,
};
static const bridge_endpoint_t CHIP =
{
    .name = "obd", .send = any_send, .subscribe = plain_sub,
    .unsubscribe = any_unsub,
};

static const bridge_endpoint_t *lookup(const char *name)
{
    if (strcmp(name, "can") == 0)
    {
        return &BUS;
    }

    if (strcmp(name, "slcan0") == 0)
    {
        return &SRV;
    }

    return (strcmp(name, "obd") == 0) ? &CHIP : NULL;
}

static void fresh(void)
{
    s_plain_subs = 0;
    s_sel_subs = 0;
    s_unsubs = 0;
    s_sel_q = NULL;
    s_sel_spec[0] = '\0';
    s_srv_sub_result = ESP_OK;
}

static esp_err_t validate(const char *json, char *err, size_t err_len)
{
    cJSON *arr = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL(arr);
    err[0] = '\0';

    esp_err_t r = bm_select_validate(arr, lookup, err, err_len);

    cJSON_Delete(arr);
    return r;
}

/* ---- the validator ------------------------------------------------------------ */

static void test_rows_without_a_text_are_not_looked_at(void)
{
    char err[96];

    TEST_ASSERT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"br0\",\"a\":\"obd\",\"b\":\"slcan0\"},"
         "{\"name\":\"br1\",\"a\":\"can\",\"b\":\"slcan0\",\"can_ids\":\"\"},"
         "{\"name\":\"br2\",\"a\":\"nowhere\",\"b\":\"nobody\"}]",
        err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("", err);
}

static void test_a_text_the_bus_end_reads_is_accepted(void)
{
    char err[96];

    TEST_ASSERT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"br1\",\"a\":\"can\",\"b\":\"slcan0\","
          "\"can_ids\":\"ok 280\"}]", err, sizeof(err)));

    /* either way round, and with a server that registers at the next boot */
    TEST_ASSERT_EQUAL(ESP_OK, validate(
        "[{\"name\":\"br1\",\"a\":\"tcp4000\",\"b\":\"can\","
          "\"can_ids\":\"ok\"}]", err, sizeof(err)));
}

static void test_a_text_the_bus_end_cannot_read_names_the_row(void)
{
    char err[96];

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, validate(
        "[{\"name\":\"br_slcan\",\"a\":\"can\",\"b\":\"slcan0\","
          "\"can_ids\":\"XYZ\"}]", err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("br_slcan: CAN IDs: 'XYZ' is not a CAN ID", err);
}

static void test_a_text_on_a_row_without_the_bus_is_refused(void)
{
    char err[96];

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, validate(
        "[{\"name\":\"br_tcp_obd\",\"a\":\"slcan0\",\"b\":\"obd\","
          "\"can_ids\":\"ok\"}]", err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("br_tcp_obd: a list of CAN IDs needs the CAN "
                             "bus at one end", err);
}

static void test_the_boot_pass_asks_nobody(void)
{
    cJSON *arr = cJSON_Parse("[{\"name\":\"br1\",\"a\":\"can\","
                             "\"b\":\"slcan0\",\"can_ids\":\"XYZ\"}]");
    char err[96] = "";

    TEST_ASSERT_EQUAL(ESP_OK, bm_select_validate(arr, NULL, err, sizeof(err)));
    cJSON_Delete(arr);
}

/* ---- the subscribe ------------------------------------------------------------ */

static void test_the_end_that_takes_the_text_gets_it(void)
{
    bool unused = true;

    fresh();
    TEST_ASSERT_EQUAL(ESP_OK, bm_select_subscribe(&BUS, QA, &SRV, QB,
                                                  "ok 280", &unused));
    TEST_ASSERT_EQUAL(1, s_sel_subs);
    TEST_ASSERT_EQUAL(1, s_plain_subs);          /* the server's own */
    TEST_ASSERT_EQUAL_PTR(QA, s_sel_q);
    TEST_ASSERT_EQUAL_STRING("ok 280", s_sel_spec);
    TEST_ASSERT_FALSE(unused);

    /* the bus written as end b */
    fresh();
    TEST_ASSERT_EQUAL(ESP_OK, bm_select_subscribe(&SRV, QA, &BUS, QB, "ok",
                                                  &unused));
    TEST_ASSERT_EQUAL(1, s_sel_subs);
    TEST_ASSERT_EQUAL_PTR(QB, s_sel_q);
    TEST_ASSERT_FALSE(unused);
}

static void test_a_row_without_a_text_subscribes_as_before(void)
{
    bool unused = true;

    fresh();
    TEST_ASSERT_EQUAL(ESP_OK, bm_select_subscribe(&BUS, QA, &SRV, QB, "",
                                                  &unused));
    TEST_ASSERT_EQUAL(0, s_sel_subs);
    TEST_ASSERT_EQUAL(2, s_plain_subs);
    TEST_ASSERT_FALSE(unused);

    fresh();
    TEST_ASSERT_EQUAL(ESP_OK, bm_select_subscribe(&BUS, QA, &SRV, QB, NULL,
                                                  &unused));
    TEST_ASSERT_EQUAL(0, s_sel_subs);
    TEST_ASSERT_EQUAL(2, s_plain_subs);
}

static void test_a_text_no_end_takes_is_reported_unused(void)
{
    bool unused = false;

    fresh();
    TEST_ASSERT_EQUAL(ESP_OK, bm_select_subscribe(&CHIP, QA, &SRV, QB, "ok",
                                                  &unused));
    TEST_ASSERT_TRUE(unused);
    TEST_ASSERT_EQUAL(0, s_sel_subs);
    TEST_ASSERT_EQUAL(2, s_plain_subs);
}

static void test_a_refusal_of_end_b_takes_end_a_off_again(void)
{
    bool unused = false;

    fresh();
    s_srv_sub_result = ESP_ERR_INVALID_STATE; /* a single-stream provider */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      bm_select_subscribe(&BUS, QA, &SRV, QB, "ok", &unused));
    TEST_ASSERT_EQUAL(1, s_sel_subs);
    TEST_ASSERT_EQUAL(1, s_unsubs);
}

/* ---- the codec's contexts ----------------------------------------------------- */

typedef struct
{
    bridge_reply_hdr_t hdr;
    int   inited;
    void *other;
    int   gone;
} tctx_t;

static esp_err_t t_ctx_init(void *ctx)
{
    memset(ctx, 0, sizeof(tctx_t));
    ((tctx_t *)ctx)->inited = 1;
    return ESP_OK;
}

static esp_err_t t_ctx_init_fails(void *ctx)
{
    (void)ctx;
    return ESP_FAIL;
}

static esp_err_t t_code(void *ctx, const uint8_t *in, size_t len,
                        bridge_sink_fn_t sink, void *sink_arg)
{
    (void)ctx;
    (void)in;
    (void)len;
    (void)sink;
    (void)sink_arg;
    return ESP_OK;
}

static void t_pair(void *ctx_a2b, void *ctx_b2a)
{
    ((tctx_t *)ctx_a2b)->other = ctx_b2a;
    ((tctx_t *)ctx_b2a)->other = ctx_a2b;
}

static void t_gone(void *ctx_a2b, void *ctx_b2a)
{
    ((tctx_t *)ctx_a2b)->gone++;
    ((tctx_t *)ctx_b2a)->gone++;
}

static void test_contexts_are_inited_given_the_reply_and_paired(void)
{
    const bridge_translator_t tr =
    {
        .name = "t", .ctx_size = sizeof(tctx_t), .wants_reply = true,
        .ctx_init = t_ctx_init, .decode = t_code, .encode = t_code,
        .ctx_pair = t_pair,
    };
    tctx_t dec = { .inited = 7 };
    tctx_t enc = { .inited = 7 };

    TEST_ASSERT_EQUAL(ESP_OK, bm_codec_ctx_setup(&tr, &dec, &enc, &BUS, &SRV));
    TEST_ASSERT_EQUAL(1, dec.inited);
    TEST_ASSERT_EQUAL(1, enc.inited);

    /* filled AFTER ctx_init zeroed it: the encode ctx answers end b */
    TEST_ASSERT_NOT_NULL(enc.hdr.reply);
    TEST_ASSERT_EQUAL_PTR(&SRV, enc.hdr.reply_arg);
    TEST_ASSERT_EQUAL_PTR(&BUS, dec.hdr.reply_arg);

    TEST_ASSERT_EQUAL_PTR(&enc, dec.other);
    TEST_ASSERT_EQUAL_PTR(&dec, enc.other);
}

static void test_a_codec_without_the_new_members_is_as_before(void)
{
    const bridge_translator_t tr =
    {
        .name = "t", .ctx_size = sizeof(tctx_t), .ctx_init = t_ctx_init,
        .decode = t_code, .encode = t_code,
    };
    const bridge_translator_t bad =
    {
        .name = "t", .ctx_size = sizeof(tctx_t),
        .ctx_init = t_ctx_init_fails, .decode = t_code, .encode = t_code,
    };
    tctx_t dec;
    tctx_t enc;

    TEST_ASSERT_EQUAL(ESP_OK, bm_codec_ctx_setup(&tr, &dec, &enc, &BUS, &SRV));
    TEST_ASSERT_NULL(dec.hdr.reply);      /* no wants_reply: left zeroed */
    TEST_ASSERT_NULL(dec.other);

    TEST_ASSERT_EQUAL(ESP_FAIL,
                      bm_codec_ctx_setup(&bad, &dec, &enc, &BUS, &SRV));

    /* nobody to tell: a raw bridge, a codec without the member */
    bm_codec_peers_gone(NULL, BM_PEERS_B_GONE, &dec, &enc);
    bm_codec_peers_gone(&tr, BM_PEERS_B_GONE, &dec, &enc);
    TEST_ASSERT_EQUAL(0, dec.gone);
}

static void test_the_codec_hears_of_end_b_only(void)
{
    const bridge_translator_t tr =
    {
        .name = "t", .ctx_size = sizeof(tctx_t), .ctx_init = t_ctx_init,
        .decode = t_code, .encode = t_code, .peers_gone = t_gone,
    };
    tctx_t dec;
    tctx_t enc;

    TEST_ASSERT_EQUAL(ESP_OK, bm_codec_ctx_setup(&tr, &dec, &enc, &BUS, &SRV));

    bm_codec_peers_gone(&tr, 0, &dec, &enc);
    bm_codec_peers_gone(&tr, BM_PEERS_A_GONE, &dec, &enc);
    TEST_ASSERT_EQUAL(0, dec.gone);

    bm_codec_peers_gone(&tr, BM_PEERS_B_GONE, &dec, &enc);
    bm_codec_peers_gone(&tr, BM_PEERS_A_GONE | BM_PEERS_B_GONE, &dec, &enc);
    TEST_ASSERT_EQUAL(2, dec.gone);
    TEST_ASSERT_EQUAL(2, enc.gone);
}

void run_select_tests(void)
{
    RUN_TEST(test_rows_without_a_text_are_not_looked_at);
    RUN_TEST(test_a_text_the_bus_end_reads_is_accepted);
    RUN_TEST(test_a_text_the_bus_end_cannot_read_names_the_row);
    RUN_TEST(test_a_text_on_a_row_without_the_bus_is_refused);
    RUN_TEST(test_the_boot_pass_asks_nobody);
    RUN_TEST(test_the_end_that_takes_the_text_gets_it);
    RUN_TEST(test_a_row_without_a_text_subscribes_as_before);
    RUN_TEST(test_a_text_no_end_takes_is_reported_unused);
    RUN_TEST(test_a_refusal_of_end_b_takes_end_a_off_again);
    RUN_TEST(test_contexts_are_inited_given_the_reply_and_paired);
    RUN_TEST(test_a_codec_without_the_new_members_is_as_before);
    RUN_TEST(test_the_codec_hears_of_end_b_only);
}
