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
 * @file test_setup.c
 * @brief The access point of the setup window (wifi_manager_setup.c).
 */
#include <string.h>

#include "unity.h"

#include "wifi_manager_private.h"

static wm_config_t s_cfg;

static void in_use(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.mode = WM_MODE_APSTA;
    s_cfg.sta_count = 3;
    s_cfg.ap_auth = WM_AP_AUTH_AUTO;
    s_cfg.ap_max_connections = 4;
    s_cfg.ap_hidden = true;
    s_cfg.ap_channel = 6;
    s_cfg.ap_ip = 0xC0A8040Au;
    s_cfg.ap_ht40 = true;
    strcpy(s_cfg.ap.ssid, "WiCAN_0123456789ab");
    strcpy(s_cfg.ap.password, "@meatpi#");
}

void test_setup_shape(void)
{
    in_use();
    wm_setup_shape(&s_cfg);

    TEST_ASSERT_EQUAL(WM_MODE_AP, s_cfg.mode);
    TEST_ASSERT_EQUAL(0, s_cfg.sta_count);
    TEST_ASSERT_EQUAL(WM_AP_AUTH_WPA3, s_cfg.ap_auth);
    TEST_ASSERT_EQUAL(1, s_cfg.ap_max_connections);
    TEST_ASSERT_FALSE(s_cfg.ap_hidden);

    /* whatever the stored mode was: a device that had its radio off, or was
       a station only, opens the access point for the window */
    in_use();
    s_cfg.mode = WM_MODE_OFF;
    wm_setup_shape(&s_cfg);
    TEST_ASSERT_EQUAL(WM_MODE_AP, s_cfg.mode);

    in_use();
    s_cfg.mode = WM_MODE_STA;
    s_cfg.ap_auth = WM_AP_AUTH_WPA2;
    wm_setup_shape(&s_cfg);
    TEST_ASSERT_EQUAL(WM_MODE_AP, s_cfg.mode);
    TEST_ASSERT_EQUAL(WM_AP_AUTH_WPA3, s_cfg.ap_auth);

    wm_setup_shape(NULL); /* no crash */
}

void test_setup_shape_keeps_the_rest(void)
{
    in_use();
    wm_setup_shape(&s_cfg);

    TEST_ASSERT_EQUAL_STRING("WiCAN_0123456789ab", s_cfg.ap.ssid);
    TEST_ASSERT_EQUAL_STRING("@meatpi#", s_cfg.ap.password);
    TEST_ASSERT_EQUAL(6, s_cfg.ap_channel);
    TEST_ASSERT_EQUAL_HEX32(0xC0A8040Au, s_cfg.ap_ip);
    TEST_ASSERT_TRUE(s_cfg.ap_ht40);
}
