/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */
#include "datoviz/scene/calendar.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define DVZ_CALENDAR_DAY_US INT64_C(86400000000)
typedef struct Civil
{
    int y, m, d, h, n, s, u;
} Civil;
static const int _frequencies[7] = {0, 1, 3, 4, 5, 6, 7};
static const char* _months[] = {"January",   "February", "March",    "April",
                                "May",       "June",     "July",     "August",
                                "September", "October",  "November", "December"};
static const char* _weekdays[] = {"Monday", "Tuesday",  "Wednesday", "Thursday",
                                  "Friday", "Saturday", "Sunday"};
static int _leap(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
static int _month_days(int y, int m)
{
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return days[m - 1] + (m == 2 && _leap(y));
}
static int64_t _ordinal(Civil c)
{
    int64_t y = c.y - 1;
    int64_t d = y * 365 + y / 4 - y / 100 + y / 400 + c.d - 1;
    for (int m = 1; m < c.m; m++)
        d += _month_days(c.y, m);
    return d;
}
static int64_t _stamp(Civil c)
{
    return _ordinal(c) * DVZ_CALENDAR_DAY_US + ((int64_t)c.h * 3600 + c.n * 60 + c.s) * 1000000 +
           c.u;
}
static Civil _civil(int64_t t)
{
    int64_t day = t / DVZ_CALENDAR_DAY_US, rest = t % DVZ_CALENDAR_DAY_US;
    int lo = 1, hi = 10000;
    while (lo + 1 < hi)
    {
        int mid = (lo + hi) / 2;
        Civil c = {mid, 1, 1, 0, 0, 0, 0};
        if (_ordinal(c) <= day)
            lo = mid;
        else
            hi = mid;
    }
    Civil c = {lo, 1, 1, 0, 0, 0, 0};
    day -= _ordinal(c);
    while (day >= _month_days(c.y, c.m))
        day -= _month_days(c.y, c.m++);
    c.d = (int)day + 1;
    c.h = (int)(rest / 3600000000);
    rest %= 3600000000;
    c.n = (int)(rest / 60000000);
    rest %= 60000000;
    c.s = (int)(rest / 1000000);
    c.u = (int)(rest % 1000000);
    return c;
}
static int _valid(Civil c)
{
    return c.y >= 1 && c.y <= 9999 && c.m >= 1 && c.m <= 12 && c.d >= 1 &&
           c.d <= _month_days(c.y, c.m) && c.h >= 0 && c.h < 24 && c.n >= 0 && c.n < 60 &&
           c.s >= 0 && c.s < 60;
}
static int _epoch(const char* text, int64_t* out)
{
    if (!memcmp(text, "0000-12-31T00:00:00", 20))
    {
        *out = -DVZ_CALENDAR_DAY_US;
        return 1;
    }
    if (text[19] || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' ||
        text[16] != ':')
        return 0;
    for (int i = 0; i < 19; i++)
        if (i != 4 && i != 7 && i != 10 && i != 13 && i != 16 && (text[i] < '0' || text[i] > '9'))
            return 0;
    Civil c = {0};
    if (sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d", &c.y, &c.m, &c.d, &c.h, &c.n, &c.s) != 6 ||
        !_valid(c))
        return 0;
    *out = _stamp(c);
    return 1;
}
/* Python's round uses ties-to-even regardless of the process rounding mode. */
static double _round_even(double value)
{
    double lower = floor(value), fraction = value - lower;
    return fraction < .5         ? lower
           : fraction > .5       ? lower + 1
           : fmod(lower, 2) == 0 ? lower
                                 : lower + 1;
}
static int _date(double value, int64_t epoch, int64_t* out)
{
    double us = value * 86400000000.0;
    if (!isfinite(us) || fabs(us) > 4e17)
        return 0;
    int64_t t = epoch + (int64_t)_round_even(us);
    Civil end = {10000, 1, 1, 0, 0, 0, 0};
    if (t < 0 || t >= _stamp(end))
        return 0;
    if (fabs(value) > 70 * 365)
    {
        Civil c = _civil(t);
        t -= c.u;
        t += (int64_t)_round_even(c.u / 20.0) * 20;
    }
    if (t < 0 || t >= _stamp(end))
        return 0;
    *out = t;
    return 1;
}
/* Strict bounded UTF-8 and the qualified literal directive vocabulary. */
static int _literal(const char* p)
{
    size_t n = 0;
    while (n < 128 && p[n])
        n++;
    if (n == 128)
        return 0;
    for (size_t i = 0; i < n; i++)
    {
        unsigned char c = (unsigned char)p[i];
        if (c == '%')
        {
            if (++i == n || !strchr("%YymdHMSfbBaAjwzZ", p[i]))
                return 0;
        }
        else if (c >= 128)
        {
            int k = c >= 0xc2 && c <= 0xdf   ? 1
                    : c >= 0xe0 && c <= 0xef ? 2
                    : c >= 0xf0 && c <= 0xf4 ? 3
                                             : -1;
            if (k < 0 || i + (size_t)k >= n)
                return 0;
            unsigned char b = (unsigned char)p[i + 1];
            if ((c == 0xe0 && b < 0xa0) || (c == 0xed && b >= 0xa0) || (c == 0xf0 && b < 0x90) ||
                (c == 0xf4 && b >= 0x90))
                return 0;
            while (k--)
                if (((unsigned char)p[++i] & 0xc0) != 0x80)
                    return 0;
        }
    }
    return 1;
}
static int _format(Civil c, const char* fmt, char out[128])
{
    size_t n = 0;
    for (size_t i = 0; fmt[i]; i++)
    {
        char tmp[64] = {0};
        const char* text = tmp;
        if (fmt[i] != '%')
        {
            tmp[0] = fmt[i];
        }
        else
        {
            int day = (int)_ordinal(c), wd = day % 7;
            switch (fmt[++i])
            {
            case '%':
                strcpy(tmp, "%");
                break;
            case 'Y':
                snprintf(tmp, 64, "%d", c.y);
                break;
            case 'y':
                snprintf(tmp, 64, "%02d", c.y % 100);
                break;
            case 'm':
                snprintf(tmp, 64, "%02d", c.m);
                break;
            case 'd':
                snprintf(tmp, 64, "%02d", c.d);
                break;
            case 'H':
                snprintf(tmp, 64, "%02d", c.h);
                break;
            case 'M':
                snprintf(tmp, 64, "%02d", c.n);
                break;
            case 'S':
                snprintf(tmp, 64, "%02d", c.s);
                break;
            case 'f':
                snprintf(tmp, 64, "%06d", c.u);
                break;
            case 'B':
                text = _months[c.m - 1];
                break;
            case 'b':
                memcpy(tmp, _months[c.m - 1], 3);
                break;
            case 'A':
                text = _weekdays[wd];
                break;
            case 'a':
                memcpy(tmp, _weekdays[wd], 3);
                break;
            case 'j':
            {
                Civil jan = {c.y, 1, 1, 0, 0, 0, 0};
                snprintf(tmp, 64, "%03d", day - (int)_ordinal(jan) + 1);
                break;
            }
            case 'w':
                snprintf(tmp, 64, "%d", (wd + 1) % 7);
                break;
            case 'z':
                strcpy(tmp, "+0000");
                break;
            case 'Z':
                strcpy(tmp, "UTC");
                break;
            default:
                return 0;
            }
        }
        size_t k = strlen(text);
        if (n + k >= 128)
            return 0;
        memcpy(out + n, text, k);
        n += k;
    }
    out[n] = 0;
    return 1;
}
DvzCalendarTickSpec dvz_calendar_tick_spec(void)
{
    DvzCalendarTickSpec s = {0};
    strcpy(s.epoch, "1970-01-01T00:00:00");
    s.minticks = 5;
    s.max_ticks = 64;
    s.interval_multiples = 1;
    s.show_offset = 1;
    uint32_t maximums[] = {11, 12, 11, 12, 11, 11, 8};
    uint32_t counts[] = {17, 5, 5, 6, 5, 5, 19};
    uint32_t intervals[7][64] = {
        {1, 2, 4, 5, 10, 20, 40, 50, 100, 200, 400, 500, 1000, 2000, 4000, 5000, 10000},
        {1, 2, 3, 4, 6},
        {1, 2, 4, 7, 14},
        {1, 2, 3, 4, 6, 12},
        {1, 5, 10, 15, 30},
        {1, 5, 10, 15, 30},
        {1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000,
         500000, 1000000}};
    memcpy(s.maxticks, maximums, sizeof(maximums));
    memcpy(s.interval_counts, counts, sizeof(counts));
    memcpy(s.intervals, intervals, sizeof(intervals));
    strcpy(s.format, "%Y-%m-%d");
    const char* f[] = {"%Y", "%b", "%d", "%H:%M", "%H:%M", "%S.%f"};
    const char* z[] = {"", "%Y", "%b", "%b-%d", "%H:%M", "%H:%M"};
    const char* o[] = {"", "%Y", "%Y-%b", "%Y-%b-%d", "%Y-%b-%d", "%Y-%b-%d %H:%M"};
    for (int i = 0; i < 6; i++)
    {
        strcpy(s.formats[i], f[i]);
        strcpy(s.zero_formats[i], z[i]);
        strcpy(s.offset_formats[i], o[i]);
    }
    return s;
}
DvzResult dvz_calendar_tick_spec_default(DvzCalendarTickSpec* spec)
{
    if (!spec)
        return DVZ_CALENDAR_INVALID;
    *spec = dvz_calendar_tick_spec();
    return DVZ_OK;
}
static DvzResult _emit(int64_t t, int64_t values[64], uint32_t* count, uint32_t cap)
{
    if (*count >= cap)
        return DVZ_CALENDAR_OVERFLOW;
    values[(*count)++] = t;
    return DVZ_OK;
}
DvzResult dvz_calendar_resolve(
    const DvzCalendarTickSpec* s, const DvzCalendarResolverInput* in, DvzCalendarReadings* out)
{
    if (!s || !in || !out)
        return DVZ_CALENDAR_INVALID;
    int64_t epoch = 0;
    if (!_epoch(s->epoch, &epoch))
        return DVZ_CALENDAR_INVALID;
    if (s->minticks < 1 || s->minticks > 64 || s->max_ticks < 2 || s->max_ticks > 64 ||
        s->interval_multiples > 1 || s->show_offset > 1 || s->formatter > DVZ_CALENDAR_AUTO_DATE ||
        s->formatter < 0)
        return DVZ_CALENDAR_INVALID;
    if (!s->interval_multiples)
        return DVZ_CALENDAR_UNSUPPORTED;
    if (!_literal(s->format))
        return DVZ_CALENDAR_UNSUPPORTED;
    for (int i = 0; i < 6; i++)
        if (!_literal(s->formats[i]) || !_literal(s->zero_formats[i]) ||
            !_literal(s->offset_formats[i]))
            return DVZ_CALENDAR_UNSUPPORTED;
    for (int i = 0; i < 7; i++)
    {
        if (s->maxticks[i] < 2 || s->maxticks[i] > 64 || s->interval_counts[i] < 1 ||
            s->interval_counts[i] > 64)
            return DVZ_CALENDAR_INVALID;
        for (uint32_t j = 0; j < s->interval_counts[i]; j++)
            if (s->intervals[i][j] < 1 || s->intervals[i][j] > 1000000 ||
                (j && s->intervals[i][j] <= s->intervals[i][j - 1]))
                return DVZ_CALENDAR_INVALID;
    }
    if (!isfinite(in->pixel_extent) || in->pixel_extent <= 0 || !isfinite(in->dpi) ||
        in->dpi <= 0 || !isfinite(in->coordinate_origin) || in->revision > INT64_MAX)
        return DVZ_CALENDAR_INVALID;
    for (int i = 0; i < 2; i++)
        if (!isfinite(in->data_limits[i]) || !isfinite(in->view_limits[i]))
            return DVZ_CALENDAR_INVALID;
    if (in->data_limits[0] == in->data_limits[1] || in->view_limits[0] == in->view_limits[1])
        return DVZ_CALENDAR_INVALID;
    int64_t a, b;
    if (!_date(in->view_limits[0], epoch, &a) || !_date(in->view_limits[1], epoch, &b))
        return DVZ_CALENDAR_UNSUPPORTED;
    int reverse = a > b;
    if (reverse)
    {
        int64_t tmp = a;
        a = b;
        b = tmp;
    }
    if (a == b)
        return DVZ_CALENDAR_UNSUPPORTED;
    Civil low = _civil(a), high = _civil(b), shifted = low;
    int months = (high.y - low.y) * 12 + high.m - low.m;
    shifted.y = high.y;
    shifted.m = high.m;
    if (shifted.d > _month_days(shifted.y, shifted.m))
        shifted.d = _month_days(shifted.y, shifted.m);
    if (_stamp(shifted) > b)
    {
        months--;
        int m = low.y * 12 + low.m - 1 + months;
        shifted.y = m / 12;
        shifted.m = m % 12 + 1;
        shifted.d = low.d;
        if (shifted.d > _month_days(shifted.y, shifted.m))
            shifted.d = _month_days(shifted.y, shifted.m);
    }
    /* Qualified AutoDateLocator uses full elapsed days and civil-month remainder. */
    int64_t rem = (b - _stamp(shifted)) / 1000000, days = (b - a) / DVZ_CALENDAR_DAY_US;
    int64_t hours = days * 24 + (rem % 86400) / 3600, minutes = hours * 60 + (rem / 60) % 60;
    int64_t counts[] = {months / 12, months, days, hours, minutes, (b - a) / 1000000, b - a};
    int slot = 6;
    uint32_t interval = 1;
    for (int i = 0; i < 7; i++)
        if (counts[i] >= s->minticks)
        {
            slot = i;
            interval = s->intervals[i][s->interval_counts[i] - 1];
            for (uint32_t j = 0; j < s->interval_counts[i]; j++)
                if (counts[i] <= (int64_t)s->intervals[i][j] * (s->maxticks[i] - 1))
                {
                    interval = s->intervals[i][j];
                    break;
                }
            break;
        }
    int freq = _frequencies[slot];
    if (freq == 7 || (s->formatter == DVZ_CALENDAR_AUTO_DATE && (slot < 0 || slot >= 6)))
        return DVZ_CALENDAR_UNSUPPORTED;
    int64_t values[64];
    uint32_t count = 0;
    DvzResult status = DVZ_OK;
    int steps = 0;
    if (freq == 0)
    {
        int first = (low.y / (int)interval) * (int)interval;
        if (first < 1)
            first = 1;
        int last = ((high.y + (int)interval - 1) / (int)interval) * (int)interval;
        if (last > 9999)
            last = 9999;
        for (int y = first; y <= last; y += (int)interval)
        {
            /* YearLocator retains lower-bound microseconds in its recurrence search. */
            if (y == first && low.u)
                continue;
            Civil c = {y, 1, 1, 0, 0, 0, 0};
            status = _emit(_stamp(c), values, &count, s->max_ticks);
            if (status)
                return status;
        }
    }
    else if (freq == 1 || freq == 3)
    {
        for (int y = low.y, m = low.m; y < high.y || (y == high.y && m <= high.m);)
        {
            if (++steps > 10000)
                return DVZ_CALENDAR_OVERFLOW;
            for (int d = 1; d <= _month_days(y, m); d++)
            {
                int select = freq == 1        ? d == 1 && (m - 1) % (int)interval == 0
                             : interval == 14 ? d == 1 || d == 15
                             : interval == 7  ? d == 1 || d == 8 || d == 15 || d == 22
                                              : (d - 1) % (int)interval == 0;
                Civil c = {y, m, d, 0, 0, 0, 0};
                int64_t t = _stamp(c);
                if (select && t >= a && t <= b)
                {
                    status = _emit(t, values, &count, s->max_ticks);
                    if (status)
                        return status;
                }
            }
            if (++m == 13)
            {
                m = 1;
                y++;
            }
        }
    }
    else
    {
        int64_t unit = freq == 4   ? INT64_C(3600000000)
                       : freq == 5 ? INT64_C(60000000)
                                   : INT64_C(1000000);
        for (int64_t t = a - a % unit; t <= b; t += unit)
        {
            if (++steps > 10000)
                return DVZ_CALENDAR_OVERFLOW;
            Civil c = _civil(t);
            int component = freq == 4 ? c.h : freq == 5 ? c.n : c.s;
            if (component % (int)interval == 0 && t >= a)
            {
                status = _emit(t, values, &count, s->max_ticks);
                if (status)
                    return status;
            }
        }
    }
    if (!count)
    {
        status = _emit(a, values, &count, s->max_ticks);
        if (status)
            return status;
        status = _emit(b, values, &count, s->max_ticks);
        if (status)
            return status;
    }
    DvzCalendarReadings result = {0};
    Civil dates[64];
    result.count = count;
    result.revision = in->revision;
    result.coordinate_origin = in->coordinate_origin;
    memcpy(result.epoch, s->epoch, 20);
    result.selected_frequency = (uint32_t)freq;
    result.selected_interval = interval;
    for (uint32_t i = 0; i < count; i++)
    {
        int64_t delta = values[i] - epoch, whole = delta / 1000000, micro = delta % 1000000;
        if (micro < 0)
        {
            whole--;
            micro += 1000000;
        }
        result.positions[i] = ((double)whole + micro / 1e6) / 86400;
        if (i && result.positions[i] <= result.positions[i - 1])
            return DVZ_CALENDAR_UNSUPPORTED;
        int64_t rounded;
        if (!_date(result.positions[i], epoch, &rounded))
            return DVZ_CALENDAR_UNSUPPORTED;
        dates[i] = _civil(rounded);
    }
    int level = 5, show = s->show_offset;
    if (s->formatter == DVZ_CALENDAR_CONCISE_DATE)
    {
        for (int candidate = 5; candidate >= 0; candidate--)
        {
            int different = 0, has_one = 0;
            for (uint32_t i = 0; i < count; i++)
            {
                int p[] = {dates[i].y, dates[i].m, dates[i].d, dates[i].h, dates[i].n, dates[i].s};
                int first[] = {dates[0].y, dates[0].m, dates[0].d,
                               dates[0].h, dates[0].n, dates[0].s};
                if (p[candidate] != first[candidate])
                    different = 1;
                if (p[candidate] == 1)
                    has_one = 1;
            }
            if (different)
            {
                level = candidate;
                if (level < 2 && has_one)
                    show = 0;
                break;
            }
        }
    }
    for (uint32_t i = 0; i < count; i++)
    {
        int p[] = {dates[i].y, dates[i].m, dates[i].d, dates[i].h, dates[i].n, dates[i].s},
            zero[] = {0, 1, 1, 0, 0, 0};
        int is_zero = level == 5 ? dates[i].s == 0 && dates[i].u == 0 : p[level] == zero[level];
        // AUTO_DATE literals were compiled by the caller for each qualified frequency.
        // Selection follows the locator frequency, never the chosen interval or tick gap.
        const char* fmt = s->formatter == DVZ_CALENDAR_DATE_FORMAT ? s->format
                          : s->formatter == DVZ_CALENDAR_AUTO_DATE ? s->formats[slot]
                          : is_zero                                ? s->zero_formats[level]
                                                                   : s->formats[level];
        if (!_format(dates[i], fmt, result.labels[i]))
            return DVZ_CALENDAR_OVERFLOW;
    }
    if (s->formatter == DVZ_CALENDAR_CONCISE_DATE)
    {
        if (level == 5)
        {
            size_t trim = 128;
            for (uint32_t i = 0; i < count; i++)
                if (strchr(result.labels[i], '.'))
                {
                    size_t n = strlen(result.labels[i]), k = 0;
                    while (k < n && result.labels[i][n - k - 1] == '0')
                        k++;
                    if (k < trim)
                        trim = k;
                }
            if (trim && trim < 128)
                for (uint32_t i = 0; i < count; i++)
                    if (strchr(result.labels[i], '.'))
                    {
                        size_t n = strlen(result.labels[i]) - trim;
                        result.labels[i][n] = 0;
                        while (n && result.labels[i][n - 1] == '.')
                            result.labels[i][--n] = 0;
                    }
        }
        if (show &&
            !_format(dates[reverse ? 0 : count - 1], s->offset_formats[level], result.offset))
            return DVZ_CALENDAR_OVERFLOW;
    }
    *out = result;
    return DVZ_OK;
}
