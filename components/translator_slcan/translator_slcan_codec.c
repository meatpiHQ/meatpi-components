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
 * @file translator_slcan_codec.c
 * @brief PURE slcan (Lawicel) ASCII ↔ CAN-wire codec as a bridge_translator_t.
 *        Ported from legacy/slcan.c, all file-scope state moved into the
 *        per-direction ctx (host-testable, reentrant). See
 *        bridge_manager/DESIGN_translators.md §4.
 *
 *   decode : CAN-wire chunk (from the `can` endpoint) → slcan ASCII line
 *   encode : slcan ASCII stream (from the client) → CAN-wire chunk(s)
 *
 * Bridge config rule: the CAN endpoint is side `a` (a→b = decode). Channel
 * commands (O/C/S/Z/V/N/F…) are ABSORBED: the bus is owned by
 * can_manager settings, and python-can's `slcan` interface needs no replies.
 *
 * The acceptance filter (2026-11-30): `Mxxxxxxxx`, `mxxxxxxxx` and `W0` /
 * `W1` are HONOURED, for this connection alone and in software
 * (translator_slcan_accept.c): decode sends the client the frames its
 * filter takes. Until then they were absorbed with the rest (and the PRO's
 * 4.x firmware read them and accepted every frame). A client's filter ends
 * with the client (peers_gone): the next one starts with the power-on
 * state, every frame. The command arrives on encode and applies on decode,
 * two contexts, so the encode ctx is handed the decode ctx (ctx_pair).
 *
 * What the codec REFUSES is reported (2026-11-18): decode/encode return
 * SLCAN_REFUSED for a chunk that carried input they dropped, and the pump
 * counts that call in the bridge's codec_errors (`/api/bridges`). The
 * refused part alone is dropped: what the same chunk carried before and
 * behind it still goes out. Until that day every refusal returned ESP_OK
 * and the counter stayed 0 whatever arrived.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "bridge_manager.h"
#include "can_frame_wire.h"

#include "translator_slcan_accept.h"
#include "translator_slcan_private.h"

/* what decode/encode return for a chunk that carried input they refused */
#define SLCAN_REFUSED ESP_ERR_INVALID_ARG

/* client command assembly: one '\r'-terminated line at a time. SLCAN_MTU is
 * ~30; 48 gives headroom (the longest line taken is 47 characters). Used
 * by encode; decode ignores it. */
typedef struct slcan_ctx
{
    char    line[48];
    uint8_t len;
    uint8_t skip;   /* the line in hand is too long: dropped up to its CR */

    /* the client's acceptance filter: the one of the DECODE ctx counts
       (decode applies it). The encode ctx, which reads the client's M / m /
       W, writes it through `dec`; NULL in a decode ctx and in an encode
       ctx nobody paired (the commands are then absorbed as before) */
    slcan_acc_t       acc;
    struct slcan_ctx *dec;
} slcan_ctx_t;

/* ---- helpers ----------------------------------------------------------- */

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char up_hex(uint8_t n)
{
    n &= 0xF;
    return (char)(n < 10 ? '0' + n : 'A' + (n - 10));
}

/* parse `id_len` hex chars at p into id; returns bytes consumed or -1 */
static int parse_id(const char *p, int id_len, uint32_t *id)
{
    uint32_t v = 0;

    for (int i = 0; i < id_len; i++)
    {
        int n = hex_nibble(p[i]);
        if (n < 0) return -1;
        v = (v << 4) | (uint32_t)n;
    }
    *id = v;
    return id_len;
}

/* ---- ctx_init ---------------------------------------------------------- */

static esp_err_t slcan_ctx_init(void *ctx)
{
    memset(ctx, 0, sizeof(slcan_ctx_t));
    slcan_acc_reset(&((slcan_ctx_t *)ctx)->acc);
    return ESP_OK;
}

/* ---- the client's acceptance filter (translator_slcan_accept.h) -------- */

void (*slcan_filter_hook)(uint32_t code, uint32_t mask, bool single,
                          bool was_open) = NULL;

static void slcan_ctx_pair(void *ctx_a2b, void *ctx_b2a)
{
    ((slcan_ctx_t *)ctx_b2a)->dec = ctx_a2b;
}

/* the client went away: its filter and a line it left half written end
   with it, the next client starts as after power-on */
static void slcan_peers_gone(void *ctx_a2b, void *ctx_b2a)
{
    slcan_ctx_t *enc = ctx_b2a;

    slcan_acc_reset(&((slcan_ctx_t *)ctx_a2b)->acc);
    enc->len = 0;
    enc->skip = 0;
}

/* eight hex digits at @p p as one number, the first digit on top */
static bool parse_reg(const char *p, uint32_t *out)
{
    uint32_t v = 0;

    for (int i = 0; i < 8; i++)
    {
        int n = hex_nibble(p[i]);

        if (n < 0)
        {
            return false;
        }

        v = (v << 4) | (uint32_t)n;
    }

    *out = v;
    return true;
}

/* `Mxxxxxxxx`, `mxxxxxxxx`, `W0`, `W1` in exactly that shape set the
   filter of this connection. Any other line that begins with one of the
   three letters is another dialect's command (CANable: `M0` / `M1` are the
   bus mode) and stays absorbed */
static void take_filter_command(slcan_ctx_t *ctx, const char *line, uint8_t n)
{
    slcan_acc_t *acc = (ctx->dec != NULL) ? &ctx->dec->acc : NULL;
    slcan_acc_t was;
    uint32_t reg = 0;

    if (acc == NULL)
    {
        return;
    }

    was = *acc;

    if ((line[0] == 'M' || line[0] == 'm') && n == 9 &&
        parse_reg(&line[1], &reg))
    {
        *((line[0] == 'M') ? &acc->code : &acc->mask) = reg;
    }
    else if (line[0] == 'W' && n == 2 && (line[1] == '0' || line[1] == '1'))
    {
        acc->single = (line[1] == '1');
    }

    if (slcan_filter_hook != NULL &&
        (was.code != acc->code || was.mask != acc->mask ||
         was.single != acc->single))
    {
        slcan_filter_hook(acc->code, acc->mask, acc->single,
                          was.mask == UINT32_MAX);
    }
}

/* ---- decode: CAN-wire chunk → slcan ASCII ------------------------------ */

static size_t slcan_format_line(const can_core_frame_t *fp, char *out);

static esp_err_t slcan_decode(void *ctx, const uint8_t *in, size_t len,
                              bridge_sink_fn_t sink, void *sink_arg)
{
    const slcan_ctx_t *sc = ctx;
    can_core_frame_t f;
    size_t off = 0;
    size_t n;

    /* chunks may be COALESCED (several wire frames per chunk: the can
       endpoint packs them since 2026-07-18); the lines are batched into
       ONE sink call per chunk so frame-bound transports (ws_can: one
       sink call = one WS frame) ride the same lift. Clients must accept
       multiple CR-terminated slcan records per transport frame: that
       is stream-legal slcan. Malformed tail = dropped and reported,
       the frames in front of it go out, the stream keeps going. */
    char batch[512];
    size_t blen = 0;

    while ((n = can_wire_decode_next(in + off, len - off, &f)) > 0)
    {
        off += n;

        /* the client's own acceptance filter: a frame it does not take is
           no line */
        if (!slcan_acc_pass(&sc->acc, &f))
        {
            continue;
        }

        if (blen + 32 > sizeof(batch))
        {
            esp_err_t err = sink(sink_arg, (const uint8_t *)batch, blen);

            if (err != ESP_OK)
            {
                return err;
            }

            blen = 0;
        }

        blen += slcan_format_line(&f, batch + blen);
    }

    if (blen > 0)
    {
        esp_err_t err = sink(sink_arg, (const uint8_t *)batch, blen);

        if (err != ESP_OK)
        {
            return err;
        }
    }

    /* bytes that are no wire frame (a tail cut short, a dlc above 8: a
       bridge row whose side `a` is not the can jack) */
    return (off < len) ? SLCAN_REFUSED : ESP_OK;
}

/* format one frame as an slcan line into @p out (>= 32 bytes); returns
 * the line length */
static size_t slcan_format_line(const can_core_frame_t *fp, char *out)
{
    const can_core_frame_t f = *fp;
    int i = 0;
    int id_len;

    if (f.ext)
    {
        out[i++] = f.rtr ? 'R' : 'T';
        id_len = 8;
    }
    else
    {
        out[i++] = f.rtr ? 'r' : 't';
        id_len = 3;
    }

    for (int s = (id_len - 1) * 4; s >= 0; s -= 4)
    {
        out[i++] = up_hex((uint8_t)(f.id >> s));
    }

    out[i++] = (char)('0' + (f.dlc > 8 ? 8 : f.dlc));

    if (!f.rtr)
    {
        for (int b = 0; b < f.dlc && b < 8; b++)
        {
            out[i++] = up_hex(f.data[b] >> 4);
            out[i++] = up_hex(f.data[b] & 0xF);
        }
    }

    out[i++] = '\r';

    return (size_t)i;
}

/* ---- the stated bitrate (translator_slcan_private.h) ------------------- */

void (*slcan_bitrate_hook)(uint16_t kbps) = NULL;

uint16_t slcan_bitrate_kbps(char code)
{
    static const uint16_t KBPS[] =
        { 10, 20, 50, 100, 125, 250, 500, 800, 1000, 83 }; /* S0 .. S9 */

    if (code < '0' || code > '9')
    {
        return 0;
    }

    return KBPS[code - '0'];
}

/* ---- encode: one completed slcan line → CAN-wire chunk ----------------- */

/* what one completed line was */
typedef enum
{
    SLCAN_LINE_FRAME,   /* t/T/r/R, well formed: the frame goes to the bus */
    SLCAN_LINE_COMMAND, /* a channel command: absorbed                     */
    SLCAN_LINE_REFUSED, /* a frame line that does not parse, or no slcan   */
} slcan_line_t;

static bool is_letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static slcan_line_t parse_line(const char *line, uint8_t n,
                               can_core_frame_t *f)
{
    char type = line[0];
    int id_len;
    int pos = 1;
    int dlc;

    memset(f, 0, sizeof(*f));

    if (type == 't' || type == 'r')
    {
        id_len = 3;
    }
    else if (type == 'T' || type == 'R')
    {
        f->ext = true;
        id_len = 8;
    }
    else
    {
        if (type == 'S' && n == 2)
        {
            /* the client states the bus bitrate (python-can: S6 on open);
               the hook takes it when the node has no verdict of its own */
            uint16_t kbps = slcan_bitrate_kbps(line[1]);

            if (kbps != 0 && slcan_bitrate_hook != NULL)
            {
                slcan_bitrate_hook(kbps);
            }
        }

        /* every Lawicel command is a letter and what belongs to it:
           absorbed, whatever the letter (dialects differ). A line that
           begins with anything else is no slcan at all */
        return is_letter(type) ? SLCAN_LINE_COMMAND : SLCAN_LINE_REFUSED;
    }

    f->rtr = (type == 'r' || type == 'R');

    if (n < (uint8_t)(1 + id_len + 1))
    {
        return SLCAN_LINE_REFUSED;      /* too short */
    }

    if (parse_id(&line[pos], id_len, &f->id) < 0)
    {
        return SLCAN_LINE_REFUSED;      /* the id is not hex */
    }

    pos += id_len;
    dlc = hex_nibble(line[pos++]);

    if (dlc < 0 || dlc > 8)
    {
        return SLCAN_LINE_REFUSED;
    }

    f->dlc = (uint8_t)dlc;

    if (!f->rtr)
    {
        if (n < (uint8_t)(pos + dlc * 2))
        {
            return SLCAN_LINE_REFUSED;  /* short data */
        }

        for (int b = 0; b < dlc; b++)
        {
            int hi = hex_nibble(line[pos++]);
            int lo = hex_nibble(line[pos++]);

            if (hi < 0 || lo < 0)
            {
                return SLCAN_LINE_REFUSED;
            }

            f->data[b] = (uint8_t)((hi << 4) | lo);
        }
    }

    return SLCAN_LINE_FRAME;
}

static esp_err_t slcan_encode(void *vctx, const uint8_t *in, size_t len,
                              bridge_sink_fn_t sink, void *sink_arg)
{
    slcan_ctx_t *ctx = vctx;
    esp_err_t ret = ESP_OK;

    for (size_t i = 0; i < len; i++)
    {
        char c = (char)in[i];

        if (c == '\r')
        {
            can_core_frame_t f;
            uint8_t n = ctx->skip ? 0 : ctx->len;
            slcan_line_t what;

            ctx->len = 0;
            ctx->skip = 0;

            if (n == 0)
            {
                continue;   /* an empty line, the end of an over-long one */
            }

            what = parse_line(ctx->line, n, &f);

            if (what == SLCAN_LINE_COMMAND)
            {
                take_filter_command(ctx, ctx->line, n);
            }

            if (what == SLCAN_LINE_FRAME)
            {
                uint8_t wire[CAN_WIRE_MAX];
                size_t wlen = can_wire_encode(&f, wire);
                esp_err_t err = sink(sink_arg, wire, wlen);

                if (err != ESP_OK)
                {
                    return err;
                }
            }
            else if (what == SLCAN_LINE_REFUSED)
            {
                ret = SLCAN_REFUSED;    /* this line alone is dropped */
            }

            continue;
        }

        if (c == '\n')
        {
            continue; /* tolerate CRLF */
        }

        if (ctx->skip)
        {
            ret = SLCAN_REFUSED;        /* more of the over-long line */
        }
        else if (ctx->len < sizeof(ctx->line) - 1)
        {
            ctx->line[ctx->len++] = c;
        }
        else
        {
            /* longer than any slcan line: dropped WHOLE, up to its CR.
               Until 2026-11-18 the line was forgotten here and what
               followed was read as a line of its own: 48 characters and
               then `t1001AA` put a frame on the bus that the client never
               wrote as a line */
            ctx->len = 0;
            ctx->skip = 1;
            ret = SLCAN_REFUSED;
        }
    }

    return ret;
}

/* ---- the translator descriptor (referenced by init + host tests) ------- */

const bridge_translator_t translator_slcan_desc =
{
    .name     = "slcan",
    .ctx_size = sizeof(slcan_ctx_t),
    .ctx_init = slcan_ctx_init,
    .decode   = slcan_decode,
    .encode   = slcan_encode,
    .ctx_pair   = slcan_ctx_pair,
    .peers_gone = slcan_peers_gone,
};
