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
 * @file cert_manager_dates.c
 * @brief PURE: what a certificate's dates come down to on a unit whose
 *        clock is not set (2026-12-08, the EU cybersecurity list's C6).
 *        Numbers in, numbers out: no TLS library, no clock, host tested.
 *
 * With CONFIG_MBEDTLS_HAVE_TIME_DATE on, the TLS library compares every
 * certificate of a chain with the system clock. A unit that does not know
 * the time (a new one before its first sync, a drained clock backup, a
 * network that blocks the time service) reads 1970 plus its uptime, so
 * every certificate says "not valid yet" and no https connection opens.
 * The rule for such a unit (Ali, 2026-12-08): the one date it does know is
 * the day its firmware was built. A certificate that had run out before
 * that day is refused; the other dates are not judged until the clock is
 * set.
 *
 * With the clock set the dates are judged here as well, from the one
 * reading of the clock that also said "set" (cm_dates_with_clock): the
 * library took its own reading before it checked the chain's signatures,
 * and a boot's first time sync may fall in between.
 */
#include <stdio.h>
#include <string.h>

#include "cert_manager_private.h"

int32_t cm_day_number(int year, int month, int day)
{
    /* days from the civil date, proleptic Gregorian (H. Hinnant's
       days_from_civil): exact for every date a certificate can carry */
    int y = (month <= 2) ? year - 1 : year;
    int era = ((y >= 0) ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned mp = (unsigned)((month > 2) ? month - 3 : month + 9);
    unsigned doy = (153u * mp + 2u) / 5u + (unsigned)day - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;

    return (int32_t)(era * 146097) + (int32_t)doe - 719468;
}

void cm_day_text(int32_t day, char *out, size_t cap)
{
    if (out == NULL || cap == 0)
    {
        return;
    }

    /* the way back (civil_from_days) */
    int32_t z = day + 719468;
    int32_t era = ((z >= 0) ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    unsigned mp = (5u * doy + 2u) / 153u;
    unsigned d = doy - (153u * mp + 2u) / 5u + 1u;
    unsigned m = (mp < 10u) ? mp + 3u : mp - 9u;
    int y = (int)yoe + (int)era * 400 + ((m <= 2u) ? 1 : 0);

    snprintf(out, cap, "%04d-%02u-%02u", y, m, d);
}

int32_t cm_build_day(const char *date)
{
    static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = { 0 };
    int day = 0;
    int year = 0;

    /* the compiler's __DATE__: "Dec  8 2026" */
    if (date == NULL || sscanf(date, "%3s %d %d", mon, &day, &year) != 3)
    {
        return 0;
    }

    const char *at = strstr(MONTHS, mon);

    if (strlen(mon) != 3 || at == NULL || (at - MONTHS) % 3 != 0 ||
        day < 1 || day > 31 || year < 2024 || year > 2099)
    {
        return 0;
    }

    /* the date is the build PC's local one, which can be a day ahead of
       UTC: one day off, so that the floor never lies in the future */
    return cm_day_number(year, (int)(at - MONTHS) / 3 + 1, day) - 1;
}

bool cm_clock_usable(bool set, int32_t today, int32_t floor_day)
{
    /* a clock that reads a day before this firmware existed was set
       wrong, or lost its time: no better than none */
    return set && (floor_day <= 0 || today >= floor_day);
}

int64_t cm_time_seconds(int year, int month, int day, int hour, int minute,
                        int second)
{
    return (int64_t)cm_day_number(year, month, day) * 86400 +
           (int64_t)hour * 3600 + (int64_t)minute * 60 + (int64_t)second;
}

uint32_t cm_dates_with_clock(uint32_t flags, int64_t now, int64_t not_before,
                             int64_t not_after)
{
    /* the library's word on the dates is replaced, not kept: it was
       measured against an earlier reading of the clock */
    flags &= ~(CM_FLAG_EXPIRED | CM_FLAG_FUTURE);

    if (now > not_after)
    {
        flags |= CM_FLAG_EXPIRED;
    }

    if (now < not_before)
    {
        flags |= CM_FLAG_FUTURE;
    }

    return flags;
}

uint32_t cm_dates_without_clock(uint32_t flags, int32_t not_after_day,
                                int32_t floor_day)
{
    /* what the library said about the dates was measured against a clock
       that is not set: it does not count */
    flags &= ~(CM_FLAG_EXPIRED | CM_FLAG_FUTURE);

    if (floor_day > 0 && not_after_day < floor_day)
    {
        flags |= CM_FLAG_EXPIRED;
    }

    return flags;
}
