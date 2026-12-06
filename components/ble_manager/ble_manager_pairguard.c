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
 * @file ble_manager_pairguard.c
 * @brief The pairing guard, the pure half (host-tested; 2026-12-04, the EU
 *        cybersecurity list's item A7): the passkey rule and the wait that
 *        grows with every failed pairing.
 *
 *        Why the wait is steep. The passkey is a fixed number, and with
 *        passkey entry of LE Secure Connections the two sides commit to it
 *        one bit per round. A stranger who guesses a bit wrong ends the
 *        pairing with a failure and knows that bit from then on, so a
 *        6-digit passkey (20 bits) is found with 20 failed pairings at
 *        most, 10 on average: every failure is worth far more than a wrong
 *        password. A failure in a row beyond the second therefore costs a
 *        wait that grows fourfold, and the count is kept across restarts
 *        (the run-time half keeps the record in RTC memory).
 *
 *        A phone that holds a bond does not pair again when it reconnects,
 *        so the wait never keeps the owner's own phone out.
 *
 *        The pairing window (2026-12-05) is the second half of the answer.
 *        The wait slows a stranger down, the window takes the tries away:
 *        a new pairing is heard only for some minutes after the owner did
 *        something that calls for one (switched Bluetooth on, chose a new
 *        passkey, asked on the page or with the device's button). A
 *        stranger gets a try only if he stands by at that moment, and the
 *        first pairing that succeeds closes the window.
 */
#include "ble_manager_private.h"

#include <string.h>

const char *blm_ident_passkey_check(bool enabled, uint32_t passkey)
{
    if (enabled && passkey == BLM_FACTORY_PASSKEY)
    {
        return "Bluetooth needs a passkey of your own: 123456 is the factory "
               "passkey, choose another 6-digit number";
    }

    return NULL;
}

uint16_t blm_pg_key_tag(uint32_t passkey)
{
    /* which passkey a count belongs to, not the passkey: a multiplicative
       fold, so the record tells nothing a reader of it could type */
    uint32_t h = (passkey + 0x9E3779B9u) * 2654435761u;

    return (uint16_t)((h >> 16) ^ (h & 0xFFFFu));
}

static uint32_t record_check(const blm_pg_record_t *rec)
{
    return (rec->magic ^ ((uint32_t)rec->fails << 16) ^ rec->key_tag) +
           0x5A17C0DEu;
}

bool blm_pg_record_valid(const blm_pg_record_t *rec)
{
    return rec != NULL && rec->magic == BLM_PG_MAGIC &&
           rec->fails <= BLM_PG_FAILS_MAX && rec->check == record_check(rec);
}

static void record_set(blm_pg_record_t *rec, uint16_t fails, uint16_t key_tag)
{
    rec->magic = BLM_PG_MAGIC;
    rec->fails = fails;
    rec->key_tag = key_tag;
    rec->check = record_check(rec);
}

uint32_t blm_pg_wait_of(uint16_t fails)
{
    if (fails <= BLM_PG_FREE)
    {
        return 0;
    }

    uint32_t wait = BLM_PG_BASE_S;

    for (uint16_t i = BLM_PG_FREE + 1; i < fails; i++)
    {
        wait *= BLM_PG_FACTOR;

        if (wait >= BLM_PG_CAP_S)
        {
            return BLM_PG_CAP_S;
        }
    }

    return wait;
}

void blm_pg_init(blm_pg_t *pg, blm_pg_record_t *rec, uint32_t passkey,
                 uint32_t now_s)
{
    uint16_t tag = blm_pg_key_tag(passkey);

    pg->rec = rec;
    pg->until_s = 0;
    pg->last_fail_s = now_s;

    /* RTC memory holds anything after a power-on, and a count against a
       passkey that is no longer the passkey says nothing about the new one */
    if (!blm_pg_record_valid(rec) || rec->key_tag != tag)
    {
        record_set(rec, 0, tag);
        return;
    }

    /* a restart never shortens a wait: the one the kept count stands for
       starts again with this boot */
    uint32_t wait = blm_pg_wait_of(rec->fails);

    if (wait > 0)
    {
        pg->until_s = now_s + wait;
    }
}

uint32_t blm_pg_left(blm_pg_t *pg, uint32_t now_s)
{
    if (pg->until_s != 0 && now_s < pg->until_s)
    {
        return pg->until_s - now_s;
    }

    pg->until_s = 0;

    /* a long quiet time ends the row (a unit that never restarts) */
    if (pg->rec->fails > 0 && now_s - pg->last_fail_s >= BLM_PG_FORGET_S)
    {
        record_set(pg->rec, 0, pg->rec->key_tag);
    }

    return 0;
}

uint32_t blm_pg_fail(blm_pg_t *pg, uint32_t now_s)
{
    uint16_t fails = pg->rec->fails;

    if (fails < BLM_PG_FAILS_MAX)
    {
        fails++;
    }

    record_set(pg->rec, fails, pg->rec->key_tag);
    pg->last_fail_s = now_s;

    uint32_t wait = blm_pg_wait_of(fails);

    pg->until_s = wait > 0 ? now_s + wait : 0;
    return wait;
}

void blm_pg_ok(blm_pg_t *pg)
{
    record_set(pg->rec, 0, pg->rec->key_tag);
    pg->until_s = 0;
}

uint16_t blm_pg_fails(const blm_pg_t *pg)
{
    return pg->rec->fails;
}

/* ---- the pairing window ---------------------------------------------------- */

uint32_t blm_pw_window_s(uint32_t window_min, bool bonding)
{
    if (!bonding)
    {
        /* no pairing is kept: every connection pairs anew */
        return 0;
    }

    if (window_min > BLM_PW_MIN_MAX)
    {
        window_min = BLM_PW_MIN_MAX;
    }

    return window_min * 60u;
}

bool blm_pw_opens_at_start(bool at_boot, uint32_t window_s, bool first_on,
                           bool new_key)
{
    if (!at_boot)
    {
        return false;
    }

    return window_s == 0 || first_on || new_key;
}

void blm_pw_init(blm_pw_t *pw, uint32_t window_s)
{
    pw->window_s = window_s;
    pw->until_s = 0;
    pw->open = false;
}

uint32_t blm_pw_open(blm_pw_t *pw, uint32_t now_s)
{
    pw->open = true;
    pw->until_s = now_s + pw->window_s;
    return pw->window_s;
}

void blm_pw_close(blm_pw_t *pw)
{
    pw->open = false;
    pw->until_s = 0;
}

bool blm_pw_is_open(blm_pw_t *pw, uint32_t now_s)
{
    if (pw->open && pw->window_s != 0 && now_s >= pw->until_s)
    {
        blm_pw_close(pw);
    }

    return pw->open;
}

uint32_t blm_pw_left(blm_pw_t *pw, uint32_t now_s)
{
    if (!blm_pw_is_open(pw, now_s) || pw->window_s == 0)
    {
        return 0;
    }

    return pw->until_s - now_s;
}

bool blm_pw_on_paired(blm_pw_t *pw)
{
    if (!pw->open || pw->window_s == 0)
    {
        return false;
    }

    blm_pw_close(pw);
    return true;
}

uint32_t blm_bond_key_tag(uint32_t passkey)
{
    /* an odd multiplier is one to one over 32 bits: two passkeys never
       share a tag, so a new passkey is always seen as one */
    return (passkey + 0x9E3779B9u) * 2654435761u;
}

bool blm_bonds_stale(bool have_tag, uint32_t tag, uint32_t passkey)
{
    return have_tag && tag != blm_bond_key_tag(passkey);
}
