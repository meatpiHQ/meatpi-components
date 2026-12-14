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
 * @file shaker_cmd.h
 * @brief The command line's grammar: one line in, one request out.
 *        PURE (no IDF call): the host suite compiles it as it is.
 *
 * The grammar (README, "Commands"): words separated by blanks, letters
 * in either case, numbers decimal or 0x hex. Every play command is
 * turned into a program here, so a line is either refused whole or fully
 * understood before anything moves.
 */
#pragma once

#include <stdint.h>

#include "shaker_prog.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHAKER_LINE_MAX        120   /* characters in a line, without its end */
#define SHAKER_KNOCK_GAP_MS    700u  /* `knock <n>`: above a 500 ms gate      */
#define SHAKER_REPEAT_GAP_MS   100u  /* `effect n <count>`, `buzz ms <count>` */

typedef enum
{
    SHAKER_CMD_NONE = 0,       /* an empty line: no reply                    */
    SHAKER_CMD_HELP,
    SHAKER_CMD_ID,
    SHAKER_CMD_STATUS,
    SHAKER_CMD_TIME,
    SHAKER_CMD_SCAN,
    SHAKER_CMD_EFFECTS,
    SHAKER_CMD_SCENARIOS,
    SHAKER_CMD_PLAY,           /* `prog` of the request is to be started     */
    SHAKER_CMD_PROG_CLEAR,
    SHAKER_CMD_PROG_ADD,       /* `step` of the request is to be appended    */
    SHAKER_CMD_PROG_SHOW,
    SHAKER_CMD_STOP,
    SHAKER_CMD_LOG,            /* arg[0]: the first segment wanted           */
    SHAKER_CMD_LOG_CLEAR,
    SHAKER_CMD_SLEEP,
    SHAKER_CMD_WAKE,
    SHAKER_CMD_RAW,            /* arg[0]: the register, arg[1]: the value    */
    SHAKER_CMD_ECHO,           /* arg[0]: 1 on, 0 off                        */
    SHAKER_CMD_REBOOT,
} shaker_cmd_t;

typedef struct
{
    shaker_cmd_t  cmd;
    shaker_prog_t prog;
    shaker_step_t step;
    uint32_t      arg[2];
} shaker_req_t;

/**
 * Parse one line (no line end in it). @p stored is the list built with
 * `prog add`, which `prog run` plays. On an error @p out is not to be
 * used.
 */
shaker_err_t shaker_cmd_parse(const char *line, const shaker_prog_t *stored,
                              shaker_req_t *out);

#ifdef __cplusplus
}
#endif
