/*
 * This file is part of the MeatPi components project.
 * Copyright (C) 2022-2026 MeatPi Electronics.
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

/* obd_gate's bus lock (2026-11-27): while a script engine ECU flash holds
 * it, the chip's request and raw-send paths refuse and nothing reaches the
 * wire; released, they work again. Since 2026-11-30 the request path
 * refuses what would reach the bus and lets the chip's own words through
 * (obd_parse_bus_lock_refuses()); the raw-send path, an app's bytes, still
 * refuses everything. */
#include "obd_chip.h"

#include <string.h>

#include "unity.h"
#include "freertos/FreeRTOS.h"

#include "obd_chip_private.h"

#define T_AT pdMS_TO_TICKS(500)

void rq_engine_up(void);
void rq_wire_clear(void);
const char *rq_wire(void);

extern bool test_obd_bus_locked;
extern unsigned test_obd_bus_refusals;

void test_bus_lock_refuses_request_and_send(void)
{
    char resp[64] = "untouched";
    static const uint8_t ATI[] = "ATI\r";

    rq_engine_up();
    rq_wire_clear();
    test_obd_bus_refusals = 0;
    test_obd_bus_locked = true;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      obd_chip_request("0100", resp, sizeof(resp), T_AT));
    TEST_ASSERT_EQUAL_STRING("", resp);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, obd_chip_send(ATI, 4));
    TEST_ASSERT_EQUAL_STRING("", rq_wire());
    TEST_ASSERT_EQUAL_UINT(2, test_obd_bus_refusals);

    test_obd_bus_locked = false;
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_request("0100", resp, sizeof(resp), T_AT));
    TEST_ASSERT_EQUAL_STRING("0100\r", rq_wire());
}

/* A lock can outlive its run for days (a flash that failed, a restart in
   the middle), and the sleep entry puts the chip to sleep with `STSLEEP0`
   through this very path, the nap's re-sleep asks `ATI` and `ATWS`. With
   every word refused the sleep bench read `chip did not take STSLEEP0
   (ESP_ERR_INVALID_STATE '')` under a held lock (2026-11-28). The chip's own
   words go out; a protocol switch does not, neither its ATM0 nor the word. */
void test_bus_lock_lets_the_chips_own_words_through(void)
{
    char resp[64];

    rq_engine_up();
    rq_wire_clear();
    test_obd_bus_refusals = 0;
    test_obd_bus_locked = true;

    (void)obd_chip_request("STSLEEP0", resp, sizeof(resp), T_AT);
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_request("ATI", resp, sizeof(resp), T_AT));
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_request("ATRV", resp, sizeof(resp), T_AT));
    TEST_ASSERT_EQUAL_STRING("STSLEEP0\rATI\rATRV\r", rq_wire());
    TEST_ASSERT_EQUAL_UINT(0, test_obd_bus_refusals);

    rq_wire_clear();
    strcpy(resp, "untouched");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      obd_chip_request("ATTP6", resp, sizeof(resp), T_AT));
    TEST_ASSERT_EQUAL_STRING("", resp);
    TEST_ASSERT_EQUAL_STRING("", rq_wire());
    TEST_ASSERT_EQUAL_UINT(1, test_obd_bus_refusals);

    test_obd_bus_locked = false;
}

void test_bus_lock_word_classes(void)
{
    static const char *const REFUSED[] =
    {
        "0100", "22F190", "", "ATFI", "at si", "ATRTR", "STPX d:0100",
        "ATTP6", "ATSP0", "at sp a6", "STP33",
        "ATWM8110F13E", "ATW1", "at wd 01 02", "ATWH7DF",
        "VTCAN_WM 1,33,7DF,3E 00,64,1", "vt iso_wm 1,103,C133F1,3E,64,1",
    };
    static const char *const PASSES[] =
    {
        "STSLEEP0", "ATI", "ATWS", "at ws", "ATZ", "ATD", "ATRV", "ATDPN",
        "ATPPS", "STSLCS", "VTVERS", "VTPPSWS", "ATPC", "ATE0", "ATM0",
        "ATSW00", "ATSH7E0", "ATCS",
    };

    for (size_t i = 0; i < sizeof(REFUSED) / sizeof(REFUSED[0]); i++)
    {
        TEST_ASSERT_TRUE_MESSAGE(obd_parse_bus_lock_refuses(REFUSED[i]),
                                 REFUSED[i]);
    }

    for (size_t i = 0; i < sizeof(PASSES) / sizeof(PASSES[0]); i++)
    {
        TEST_ASSERT_FALSE_MESSAGE(obd_parse_bus_lock_refuses(PASSES[i]),
                                  PASSES[i]);
    }
}
