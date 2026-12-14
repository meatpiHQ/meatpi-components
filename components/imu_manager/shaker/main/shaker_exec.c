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
 * @file shaker_exec.c
 * @brief The command line's replies (README, "Commands").
 */
#include "shaker_exec.h"

#include <stdio.h>
#include <string.h>

#include "esp_mac.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "shaker_cmd.h"
#include "shaker_console.h"
#include "shaker_player.h"
#include "tm6605.h"
#include "tm6605_effects.h"

#define LOG_CHUNK 8

static shaker_prog_t s_stored;   /* the list built with `prog add` */
static shaker_req_t s_req;
static bool s_stored_ready;

static const char *const HELP[] =
{
    "id | status | time | scan | effects | scenarios | help",
    "effect <n> [count] [gap_ms]   one of the chip's effects (see `effects`)",
    "buzz <ms> [count] [gap_ms]    continuous vibration, 10 to 600000 ms",
    "knock [count] [gap_ms]        a sharp click; the gap defaults to 700 ms",
    "play <scenario> [number]      a named scenario (see `scenarios`)",
    "prog clear | show | add effect <n> | add buzz <ms> | add wait <ms>",
    "prog run [passes]             play the list built with `prog add`",
    "after <ms> <a play command>   arm now, start later (up to 24 h)",
    "stop                          stop what is armed or playing",
    "log [first] | log clear       what was played: number, time, length",
    "sleep | wake                  the chip's sleep mode",
    "raw <reg> <value>             one register write, for bring-up",
    "echo on|off | reboot",
};

static void reply_err(shaker_err_t err, const char *text)
{
    shaker_out("ERR %s %s", shaker_err_word(err), text);
}

static const char *state_word(shaker_state_t state)
{
    static const char *const WORDS[] = { "idle", "armed", "playing" };

    return WORDS[state];
}

static const char *kind_word(uint8_t kind)
{
    static const char *const WORDS[] = { "effect", "buzz", "wait" };

    return (kind <= SHAKER_STEP_WAIT) ? WORDS[kind] : "?";
}

static void exec_id(void)
{
    uint8_t mac[6] = { 0 };

    esp_efuse_mac_get_default(mac);
    shaker_out("imu_shaker fw=%s chip=tm6605 addr=0x%02X present=%d sda=%d scl=%d "
               "mac=%02x%02x%02x%02x%02x%02x",
               SHAKER_FW_VERSION, CONFIG_SHAKER_TM6605_ADDR, tm6605_present() ? 1 : 0,
               CONFIG_SHAKER_I2C_SDA_GPIO, CONFIG_SHAKER_I2C_SCL_GPIO,
               mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    shaker_out("OK");
}

static void exec_status(void)
{
    shaker_player_status_t st;

    shaker_player_status(&st);
    shaker_out("state=%s run=%u step=%u/%u pass=%u/%u left_ms=%llu chip=%d asleep=%d "
               "i2c_err=%u segments=%u prog_steps=%u echo=%d out_dropped=%u uptime_ms=%lld "
               "stack_free=%u/%u",
               state_word(st.state), (unsigned)st.run, (unsigned)st.step,
               (unsigned)st.steps, (unsigned)st.pass, (unsigned)st.passes,
               (unsigned long long)st.left_ms, tm6605_present() ? 1 : 0,
               tm6605_asleep() ? 1 : 0, (unsigned)tm6605_i2c_errors(),
               (unsigned)st.segments, (unsigned)s_stored.count,
               shaker_console_echo() ? 1 : 0, (unsigned)shaker_console_dropped(),
               (long long)shaker_player_now_ms(),
               (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)st.stack_free);
    shaker_out("OK");
}

static void exec_scan(void)
{
    uint8_t found[16];
    char text[16 * 5 + 8] = "none";
    size_t count = 0;
    size_t used = 0;

    if (tm6605_scan(found, sizeof(found), &count) != ESP_OK)
    {
        reply_err(SHAKER_ERR_I2C, "no I2C bus");
        return;
    }

    for (size_t i = 0; i < count && i < sizeof(found); i++)
    {
        used += (size_t)snprintf(text + used, sizeof(text) - used, "%s0x%02X",
                                 (i > 0) ? "," : "", found[i]);
    }

    shaker_out("found=%s count=%u chip=%d", text, (unsigned)count, tm6605_present() ? 1 : 0);
    shaker_out("OK");
}

static void exec_lists(shaker_cmd_t cmd)
{
    if (cmd == SHAKER_CMD_HELP)
    {
        for (size_t i = 0; i < sizeof(HELP) / sizeof(HELP[0]); i++)
        {
            shaker_out("%s", HELP[i]);
        }
    }
    else if (cmd == SHAKER_CMD_EFFECTS)
    {
        for (size_t i = 0; i < tm6605_effect_count(); i++)
        {
            const tm6605_effect_t *effect = tm6605_effect_at(i);

            shaker_out("effect=%u ms=%u name=%s", (unsigned)effect->id,
                       (unsigned)effect->nominal_ms, effect->name);
        }
    }
    else
    {
        for (size_t i = 0; i < shaker_scenario_count(); i++)
        {
            const shaker_scenario_t *sc = shaker_scenario_at(i);

            shaker_out("scenario=%s arg=%s default=%u min=%u max=%u what=%s", sc->name,
                       (sc->arg != NULL) ? sc->arg : "-", (unsigned)sc->arg_default,
                       (unsigned)sc->arg_min, (unsigned)sc->arg_max, sc->what);
        }
    }

    shaker_out("OK");
}

static void exec_play(const shaker_prog_t *prog)
{
    shaker_run_info_t info;
    shaker_err_t err;

    if (!tm6605_present() && tm6605_probe() != ESP_OK)
    {
        reply_err(SHAKER_ERR_NO_CHIP, "the TM6605 does not answer (see `scan`)");
        return;
    }

    err = shaker_player_start(prog, &info);

    if (err != SHAKER_OK)
    {
        reply_err(err, (err == SHAKER_ERR_BUSY) ? "a program is armed or playing (see `stop`)"
                                               : "nothing in it that vibrates");
        return;
    }

    shaker_out("run=%u steps=%u passes=%u active=%u delay_ms=%u total_ms=%llu start_ms=%lld",
               (unsigned)info.run, (unsigned)prog->count, (unsigned)prog->repeat,
               (unsigned)info.active, (unsigned)prog->delay_ms,
               (unsigned long long)info.total_ms, (long long)info.start_ms);
    shaker_out("OK");
}

static void exec_prog(const shaker_req_t *req)
{
    if (req->cmd == SHAKER_CMD_PROG_CLEAR)
    {
        shaker_prog_clear(&s_stored);
    }
    else if (req->cmd == SHAKER_CMD_PROG_ADD)
    {
        if (s_stored.count >= SHAKER_PROG_MAX_STEPS)
        {
            reply_err(SHAKER_ERR_PROG_FULL, "the list holds 64 steps");
            return;
        }

        s_stored.steps[s_stored.count++] = req->step;
    }
    else
    {
        for (uint16_t i = 0; i < s_stored.count; i++)
        {
            const shaker_step_t *step = &s_stored.steps[i];

            shaker_out("step=%u kind=%s effect=%u ms=%u", (unsigned)(i + 1u),
                       kind_word(step->kind), (unsigned)step->effect, (unsigned)step->ms);
        }
    }

    shaker_out("steps=%u active=%u total_ms=%llu", (unsigned)s_stored.count,
               (unsigned)shaker_prog_active_count(&s_stored),
               (unsigned long long)shaker_prog_total_ms(&s_stored));
    shaker_out("OK");
}

static void exec_log(uint32_t from)
{
    shaker_segment_t seg[LOG_CHUNK];
    uint32_t next = from;
    size_t count;

    do
    {
        count = shaker_player_log_read(next, seg, LOG_CHUNK, &next);

        for (size_t i = 0; i < count; i++)
        {
            shaker_out("seg=%u run=%u kind=%s effect=%u t_ms=%lld ms=%u measured=%u ok=%u",
                       (unsigned)seg[i].seg, (unsigned)seg[i].run, kind_word(seg[i].kind),
                       (unsigned)seg[i].effect, (long long)seg[i].t_ms, (unsigned)seg[i].ms,
                       (unsigned)seg[i].measured, (unsigned)seg[i].ok);
        }
    } while (count == LOG_CHUNK);

    shaker_out("next=%u", (unsigned)next);
    shaker_out("OK");
}

static void exec_chip(const shaker_req_t *req)
{
    shaker_player_status_t st;
    esp_err_t err;

    shaker_player_status(&st);

    if (req->cmd != SHAKER_CMD_RAW && st.state != SHAKER_STATE_IDLE)
    {
        reply_err(SHAKER_ERR_BUSY, "a program is armed or playing (see `stop`)");
        return;
    }

    if (req->cmd == SHAKER_CMD_SLEEP)
    {
        err = tm6605_sleep();
    }
    else if (req->cmd == SHAKER_CMD_WAKE)
    {
        err = tm6605_wake();
    }
    else
    {
        err = tm6605_write((uint8_t)req->arg[0], (uint8_t)req->arg[1]);
    }

    if (err != ESP_OK)
    {
        reply_err(SHAKER_ERR_I2C, esp_err_to_name(err));
        return;
    }

    shaker_out("OK");
}

static void exec_request(const shaker_req_t *req)
{
    switch (req->cmd)
    {
        case SHAKER_CMD_NONE:
            break;

        case SHAKER_CMD_ID:
            exec_id();
            break;

        case SHAKER_CMD_STATUS:
            exec_status();
            break;

        case SHAKER_CMD_TIME:
            shaker_out("t_ms=%lld", (long long)shaker_player_now_ms());
            shaker_out("OK");
            break;

        case SHAKER_CMD_SCAN:
            exec_scan();
            break;

        case SHAKER_CMD_HELP:
        case SHAKER_CMD_EFFECTS:
        case SHAKER_CMD_SCENARIOS:
            exec_lists(req->cmd);
            break;

        case SHAKER_CMD_PLAY:
            exec_play(&req->prog);
            break;

        case SHAKER_CMD_PROG_CLEAR:
        case SHAKER_CMD_PROG_ADD:
        case SHAKER_CMD_PROG_SHOW:
            exec_prog(req);
            break;

        case SHAKER_CMD_STOP:
        {
            bool was_running = shaker_player_stop();
            shaker_player_status_t st;

            shaker_player_status(&st);
            shaker_out("stopped=%d run=%u", was_running ? 1 : 0, (unsigned)st.run);
            shaker_out("OK");
            break;
        }

        case SHAKER_CMD_LOG:
            exec_log(req->arg[0]);
            break;

        case SHAKER_CMD_LOG_CLEAR:
            shaker_player_log_clear();
            shaker_out("OK");
            break;

        case SHAKER_CMD_SLEEP:
        case SHAKER_CMD_WAKE:
        case SHAKER_CMD_RAW:
            exec_chip(req);
            break;

        case SHAKER_CMD_ECHO:
            shaker_console_set_echo(req->arg[0] != 0);
            shaker_out("OK");
            break;

        case SHAKER_CMD_REBOOT:
            shaker_player_stop();
            shaker_out("OK");
            vTaskDelay(pdMS_TO_TICKS(200)); /* the reply leaves first */
            esp_restart();
            break;

        default:
            reply_err(SHAKER_ERR_UNKNOWN_COMMAND, "see `help`");
            break;
    }
}

void shaker_exec_line(const char *line, shaker_err_t read_err)
{
    shaker_err_t err = read_err;

    if (!s_stored_ready)
    {
        shaker_prog_clear(&s_stored);
        s_stored_ready = true;
    }

    if (err == SHAKER_OK)
    {
        err = shaker_cmd_parse(line, &s_stored, &s_req);
    }

    if (err == SHAKER_OK)
    {
        exec_request(&s_req);
        return;
    }

    switch (err)
    {
        case SHAKER_ERR_UNKNOWN_COMMAND:
            reply_err(err, "see `help`");
            break;

        case SHAKER_ERR_BAD_EFFECT:
            reply_err(err, "the chip has no effect of that number (see `effects`)");
            break;

        case SHAKER_ERR_BAD_SCENARIO:
            reply_err(err, "no scenario of that name (see `scenarios`)");
            break;

        case SHAKER_ERR_PROG_EMPTY:
            reply_err(err, "nothing in the list that vibrates (see `prog add`)");
            break;

        case SHAKER_ERR_TOO_LONG:
            reply_err(err, "a line holds 120 characters");
            break;

        case SHAKER_ERR_OUT_OF_RANGE:
            reply_err(err, "a number is outside its range (see `help`)");
            break;

        default:
            reply_err(err, "a word is missing, extra or not a number (see `help`)");
            break;
    }
}
