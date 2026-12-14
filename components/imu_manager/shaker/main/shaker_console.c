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
 * @file shaker_console.c
 * @brief Lines in from the USB Serial/JTAG driver and lines out to it,
 *        each line whole or not at all.
 *
 * Not through stdio: with the driver installed, ESP-IDF's stdout writes
 * one character at a time and drops the characters a host did not take
 * within 50 ms (usb_serial_jtag_vfs.c, made for a port nobody listens
 * on). On 2026-12-15 that cut about 1150 bytes out of the middle of a
 * 9 kB `log` reply, which still ended in `OK`. A reply line now waits
 * for the host; a log line never waits; both go into the driver's buffer
 * in one piece, so neither lands inside the other.
 */
#include "shaker_console.h"

#include <stdarg.h>
#include <stdio.h>

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define OUT_LINE_MAX  256
#define TX_BUFFER     2048 /* eight lines of the longest reply            */
#define REPLY_WAIT_MS 2000 /* a host slower than this lost its reply      */

static const char *TAG = "shaker";

static bool s_echo;
static bool s_host_stalled;   /* the last reply line was not taken        */
static uint32_t s_dropped;    /* lines the host did not take, both kinds  */
static SemaphoreHandle_t s_log_lock;
static StaticSemaphore_t s_log_lock_buf;
static char s_log_text[OUT_LINE_MAX];

/* one piece into the driver's buffer, whole or not at all */
static bool put(const char *bytes, size_t len, uint32_t wait_ms)
{
    return usb_serial_jtag_write_bytes(bytes, len, pdMS_TO_TICKS(wait_ms)) == (int)len;
}

/* text + CR LF as one piece; `text` has room for the two */
static bool put_line(char *text, size_t len, uint32_t wait_ms)
{
    text[len++] = '\r';
    text[len++] = '\n';

    if (put(text, len, wait_ms))
    {
        return true;
    }

    s_dropped++;
    return false;
}

/* the log's lines (any task): the same path as the replies, never a wait */
static int log_vprintf(const char *format, va_list args)
{
    int len;

    if (xSemaphoreTake(s_log_lock, pdMS_TO_TICKS(20)) != pdTRUE)
    {
        return 0;
    }

    len = vsnprintf(s_log_text, sizeof(s_log_text) - 2, format, args);

    if (len > (int)sizeof(s_log_text) - 3)
    {
        len = (int)sizeof(s_log_text) - 3;
    }

    while (len > 0 && (s_log_text[len - 1] == '\n' || s_log_text[len - 1] == '\r'))
    {
        len--;
    }

    if (len > 0)
    {
        put_line(s_log_text, (size_t)len, 0);
    }

    xSemaphoreGive(s_log_lock);
    return len;
}

esp_err_t shaker_console_init(void)
{
    usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    esp_err_t err;

    config.rx_buffer_size = 512;
    config.tx_buffer_size = TX_BUFFER;
    err = usb_serial_jtag_driver_install(&config);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "no USB serial driver: %s", esp_err_to_name(err));
        return err;
    }

    /* what still prints through stdio goes through the driver too */
    usb_serial_jtag_vfs_use_driver();
    s_log_lock = xSemaphoreCreateMutexStatic(&s_log_lock_buf);
    esp_log_set_vprintf(log_vprintf);
    return ESP_OK;
}

uint32_t shaker_console_dropped(void)
{
    return s_dropped;
}

void shaker_console_set_echo(bool on)
{
    s_echo = on;
}

bool shaker_console_echo(void)
{
    return s_echo;
}

static void echo_bytes(const char *bytes, size_t len)
{
    if (s_echo)
    {
        (void)put(bytes, len, 50);
    }
}

shaker_err_t shaker_console_read_line(char *line, size_t size)
{
    size_t len = 0;
    bool overflow = false;
    char last = 0;

    if (s_echo)
    {
        echo_bytes("shaker> ", 8);
    }

    for (;;)
    {
        char c;

        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1)
        {
            continue;
        }

        if (c == '\n' && last == '\r')
        {
            last = c; /* the second half of CR LF */
            continue;
        }

        last = c;

        if (c == '\r' || c == '\n')
        {
            echo_bytes("\r\n", 2);
            line[len] = '\0';
            return overflow ? SHAKER_ERR_TOO_LONG : SHAKER_OK;
        }

        if (c == 0x08 || c == 0x7F)
        {
            if (len > 0)
            {
                len--;
                echo_bytes("\b \b", 3);
            }

            continue;
        }

        if (c < 0x20)
        {
            continue;
        }

        if (len + 1 >= size)
        {
            overflow = true;
            continue;
        }

        line[len++] = c;
        echo_bytes(&c, 1);
    }
}

void shaker_out(const char *format, ...)
{
    char text[OUT_LINE_MAX];
    va_list args;
    int len;

    va_start(args, format);
    len = vsnprintf(text, sizeof(text) - 2, format, args);
    va_end(args);

    if (len < 0)
    {
        return;
    }

    if (len > (int)sizeof(text) - 3)
    {
        len = (int)sizeof(text) - 3;
    }

    /* a host that took nothing for two seconds is gone: the rest of what
     * it asked for is dropped at once, until a line gets through again */
    s_host_stalled = !put_line(text, (size_t)len, s_host_stalled ? 0 : REPLY_WAIT_MS);
}
