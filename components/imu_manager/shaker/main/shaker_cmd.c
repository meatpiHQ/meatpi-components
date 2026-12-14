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
 * @file shaker_cmd.c
 * @brief The command line's parser. PURE: no IDF call.
 */
#include "shaker_cmd.h"

#include <stdbool.h>
#include <string.h>

#define MAX_TOKENS 8

typedef struct
{
    char  text[SHAKER_LINE_MAX + 1];
    char *tok[MAX_TOKENS];
    int   count;
} tokens_t;

static bool is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* split into lower-case words; an error: the line is too long or has too
   many words */
static shaker_err_t tokenize(const char *line, tokens_t *t)
{
    size_t len = strlen(line);
    char *p = t->text;

    t->count = 0;

    if (len > SHAKER_LINE_MAX)
    {
        return SHAKER_ERR_TOO_LONG;
    }

    memcpy(t->text, line, len + 1);

    while (*p != '\0')
    {
        while (is_blank(*p))
        {
            p++;
        }

        if (*p == '\0')
        {
            break;
        }

        if (t->count >= MAX_TOKENS)
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        t->tok[t->count++] = p;

        while (*p != '\0' && !is_blank(*p))
        {
            if (*p >= 'A' && *p <= 'Z')
            {
                *p = (char)(*p - 'A' + 'a');
            }

            p++;
        }

        if (*p != '\0')
        {
            *p++ = '\0';
        }
    }

    return SHAKER_OK;
}

/* decimal or 0x hex, the whole word, no sign; false on anything else */
static bool parse_u32(const char *s, uint32_t *out)
{
    uint64_t value = 0;
    unsigned base = 10;

    if (s[0] == '0' && s[1] == 'x' && s[2] != '\0')
    {
        base = 16;
        s += 2;
    }

    if (*s == '\0')
    {
        return false;
    }

    for (; *s != '\0'; s++)
    {
        unsigned digit;

        if (*s >= '0' && *s <= '9')
        {
            digit = (unsigned)(*s - '0');
        }
        else if (base == 16 && *s >= 'a' && *s <= 'f')
        {
            digit = (unsigned)(*s - 'a') + 10u;
        }
        else
        {
            return false;
        }

        value = value * base + digit;

        if (value > UINT32_MAX)
        {
            return false;
        }
    }

    *out = (uint32_t)value;
    return true;
}

/* word `idx` as a number within [min, max]; absent: the default */
static shaker_err_t arg_u32(const tokens_t *t, int idx, uint32_t def, uint32_t min,
                            uint32_t max, uint32_t *out)
{
    if (idx >= t->count)
    {
        *out = def;
        return SHAKER_OK;
    }

    if (!parse_u32(t->tok[idx], out))
    {
        return SHAKER_ERR_BAD_ARGS;
    }

    if (*out < min || *out > max)
    {
        return SHAKER_ERR_OUT_OF_RANGE;
    }

    return SHAKER_OK;
}

/* `<count> <gap>` behind one vibration: the step, a wait, played count times */
static shaker_err_t add_count_gap(const tokens_t *t, int idx, uint32_t gap_default,
                                  shaker_prog_t *prog)
{
    uint32_t count;
    uint32_t gap;
    shaker_err_t err = arg_u32(t, idx, 1, 1, SHAKER_REPEAT_MAX, &count);

    if (err == SHAKER_OK)
    {
        err = arg_u32(t, idx + 1, gap_default, SHAKER_WAIT_MIN_MS, SHAKER_WAIT_MAX_MS, &gap);
    }

    if (err == SHAKER_OK && t->count > idx + 2)
    {
        err = SHAKER_ERR_BAD_ARGS;
    }

    if (err == SHAKER_OK && count > 1)
    {
        err = shaker_prog_add_wait(prog, gap);
    }

    return (err == SHAKER_OK) ? shaker_prog_set_repeat(prog, count) : err;
}

/* the play commands, from word `at` on; fills `prog` */
static shaker_err_t parse_play(const tokens_t *t, int at, const shaker_prog_t *stored,
                               shaker_prog_t *prog)
{
    const char *word = t->tok[at];
    uint32_t value;
    shaker_err_t err;

    shaker_prog_clear(prog);

    if (strcmp(word, "effect") == 0)
    {
        if (t->count <= at + 1 || !parse_u32(t->tok[at + 1], &value))
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        err = shaker_prog_add_effect(prog, value);
        return (err == SHAKER_OK) ? add_count_gap(t, at + 2, SHAKER_REPEAT_GAP_MS, prog) : err;
    }

    if (strcmp(word, "buzz") == 0)
    {
        if (t->count <= at + 1 || !parse_u32(t->tok[at + 1], &value))
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        err = shaker_prog_add_buzz(prog, value);
        return (err == SHAKER_OK) ? add_count_gap(t, at + 2, SHAKER_REPEAT_GAP_MS, prog) : err;
    }

    if (strcmp(word, "knock") == 0)
    {
        err = shaker_prog_scenario(prog, "knock", false, 0);
        return (err == SHAKER_OK) ? add_count_gap(t, at + 1, SHAKER_KNOCK_GAP_MS, prog) : err;
    }

    if (strcmp(word, "play") == 0)
    {
        bool has_arg = t->count > at + 2;

        if (t->count <= at + 1 || t->count > at + 3)
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        value = 0;

        if (has_arg && !parse_u32(t->tok[at + 2], &value))
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        return shaker_prog_scenario(prog, t->tok[at + 1], has_arg, value);
    }

    if (strcmp(word, "prog") == 0 && t->count > at + 1 && strcmp(t->tok[at + 1], "run") == 0)
    {
        if (t->count > at + 3)
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        err = arg_u32(t, at + 2, 1, 1, SHAKER_REPEAT_MAX, &value);

        if (err != SHAKER_OK)
        {
            return err;
        }

        if (stored == NULL || shaker_prog_active_count(stored) == 0)
        {
            return SHAKER_ERR_PROG_EMPTY;
        }

        *prog = *stored;
        prog->delay_ms = 0;
        return shaker_prog_set_repeat(prog, value);
    }

    return SHAKER_ERR_UNKNOWN_COMMAND;
}

/* `prog clear | show | add effect <n> | add buzz <ms> | add wait <ms>` */
static shaker_err_t parse_prog(const tokens_t *t, shaker_req_t *out)
{
    shaker_prog_t scratch;
    const char *sub = (t->count > 1) ? t->tok[1] : "";
    const char *kind = (t->count > 2) ? t->tok[2] : "";
    uint32_t value;
    shaker_err_t err;

    if (strcmp(sub, "clear") == 0 || strcmp(sub, "show") == 0)
    {
        out->cmd = (sub[0] == 'c') ? SHAKER_CMD_PROG_CLEAR : SHAKER_CMD_PROG_SHOW;
        return (t->count == 2) ? SHAKER_OK : SHAKER_ERR_BAD_ARGS;
    }

    if (strcmp(sub, "add") != 0 || t->count != 4 || !parse_u32(t->tok[3], &value))
    {
        return SHAKER_ERR_BAD_ARGS;
    }

    /* the step's own checks, on a scratch list */
    shaker_prog_clear(&scratch);

    if (strcmp(kind, "effect") == 0 || strcmp(kind, "e") == 0)
    {
        err = shaker_prog_add_effect(&scratch, value);
    }
    else if (strcmp(kind, "buzz") == 0 || strcmp(kind, "b") == 0)
    {
        err = shaker_prog_add_buzz(&scratch, value);
    }
    else if (strcmp(kind, "wait") == 0 || strcmp(kind, "w") == 0)
    {
        err = shaker_prog_add_wait(&scratch, value);
    }
    else
    {
        err = SHAKER_ERR_BAD_ARGS;
    }

    if (err == SHAKER_OK)
    {
        out->cmd = SHAKER_CMD_PROG_ADD;
        out->step = scratch.steps[0];
    }

    return err;
}

/* commands of one word (and `log clear`, `echo on|off`, `raw r v`) */
static shaker_err_t parse_simple(const tokens_t *t, shaker_req_t *out)
{
    static const struct
    {
        const char  *word;
        shaker_cmd_t cmd;
    } WORDS[] =
    {
        { "help", SHAKER_CMD_HELP }, { "?", SHAKER_CMD_HELP }, { "id", SHAKER_CMD_ID },
        { "status", SHAKER_CMD_STATUS }, { "time", SHAKER_CMD_TIME },
        { "scan", SHAKER_CMD_SCAN }, { "effects", SHAKER_CMD_EFFECTS },
        { "scenarios", SHAKER_CMD_SCENARIOS }, { "stop", SHAKER_CMD_STOP },
        { "sleep", SHAKER_CMD_SLEEP }, { "wake", SHAKER_CMD_WAKE },
        { "reboot", SHAKER_CMD_REBOOT },
    };
    const char *word = t->tok[0];

    for (size_t i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); i++)
    {
        if (strcmp(word, WORDS[i].word) == 0)
        {
            out->cmd = WORDS[i].cmd;
            return (t->count == 1) ? SHAKER_OK : SHAKER_ERR_BAD_ARGS;
        }
    }

    if (strcmp(word, "log") == 0)
    {
        if (t->count == 2 && strcmp(t->tok[1], "clear") == 0)
        {
            out->cmd = SHAKER_CMD_LOG_CLEAR;
            return SHAKER_OK;
        }

        out->cmd = SHAKER_CMD_LOG;
        return (t->count <= 2) ? arg_u32(t, 1, 0, 0, UINT32_MAX, &out->arg[0])
                               : SHAKER_ERR_BAD_ARGS;
    }

    if (strcmp(word, "echo") == 0)
    {
        if (t->count != 2 || (strcmp(t->tok[1], "on") != 0 && strcmp(t->tok[1], "off") != 0))
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        out->cmd = SHAKER_CMD_ECHO;
        out->arg[0] = (t->tok[1][1] == 'n') ? 1u : 0u;
        return SHAKER_OK;
    }

    if (strcmp(word, "raw") == 0)
    {
        shaker_err_t err;

        if (t->count != 3)
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        out->cmd = SHAKER_CMD_RAW;
        err = arg_u32(t, 1, 0, 0, 0xFF, &out->arg[0]);
        return (err == SHAKER_OK) ? arg_u32(t, 2, 0, 0, 0xFF, &out->arg[1]) : err;
    }

    return SHAKER_ERR_UNKNOWN_COMMAND;
}

shaker_err_t shaker_cmd_parse(const char *line, const shaker_prog_t *stored,
                              shaker_req_t *out)
{
    tokens_t t;
    uint32_t delay_ms = 0;
    int at = 0;
    shaker_err_t err = tokenize(line, &t);

    out->cmd = SHAKER_CMD_NONE;
    out->arg[0] = 0;
    out->arg[1] = 0;

    if (err != SHAKER_OK || t.count == 0)
    {
        return err;
    }

    /* `after <ms> <a play command>` */
    if (strcmp(t.tok[0], "after") == 0)
    {
        if (t.count < 3 || !parse_u32(t.tok[1], &delay_ms))
        {
            return SHAKER_ERR_BAD_ARGS;
        }

        if (delay_ms > SHAKER_DELAY_MAX_MS)
        {
            return SHAKER_ERR_OUT_OF_RANGE;
        }

        at = 2;
    }

    err = parse_play(&t, at, stored, &out->prog);

    if (err == SHAKER_OK)
    {
        out->cmd = SHAKER_CMD_PLAY;
        return shaker_prog_set_delay(&out->prog, delay_ms);
    }

    if (err != SHAKER_ERR_UNKNOWN_COMMAND)
    {
        return err;
    }

    if (at != 0)
    {
        return SHAKER_ERR_BAD_ARGS; /* `after` takes a play command only */
    }

    if (strcmp(t.tok[0], "prog") == 0)
    {
        return parse_prog(&t, out);
    }

    return parse_simple(&t, out);
}
