/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene axis tick and domain helpers                                                           */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <locale.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "axis_internal.h"
#include "core/axis_scale_internal.h"
#include "core/units_internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

// Minor candidates per axis and view: at most 16 subs of each of the 64 symlog decades. Linear
// lattices with more positions than this always overflow DVZ_AXIS_MAX_MINOR_TICKS.
#define AXIS_MINOR_CANDIDATES (DVZ_SCENE_MAX_AXIS_TICKS * DVZ_AXIS_MAX_MINOR_SUBS)
_Static_assert(
    AXIS_MINOR_CANDIDATES > DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS + DVZ_SCENE_MAX_AXIS_TICKS + 2,
    "a linear lattice larger than the candidate buffer must overflow the minor capacity");
#define AXIS_TIME_US_PER_MILLISECOND 1000LL
#define AXIS_TIME_US_PER_SECOND      1000000LL
#define AXIS_TIME_US_PER_MINUTE      (60LL * AXIS_TIME_US_PER_SECOND)
#define AXIS_TIME_US_PER_HOUR        (60LL * AXIS_TIME_US_PER_MINUTE)
#define AXIS_TIME_US_PER_DAY         (24LL * AXIS_TIME_US_PER_HOUR)


typedef struct DvzAxisTimeStep
{
    DvzTimeInterval interval;
    DvzTimestamp step_us;
    int32_t calendar_months;
    int32_t calendar_years;
} DvzAxisTimeStep;


static int64_t _axis_floor_div_i64(int64_t value, int64_t divisor)
{
    ASSERT(divisor != 0);
    int64_t q = value / divisor;
    int64_t r = value % divisor;
    if (r != 0 && ((r < 0) != (divisor < 0)))
        q--;
    return q;
}


static DvzTimestamp _axis_timestamp_floor(DvzTimestamp timestamp, DvzTimestamp step_us)
{
    if (step_us <= 0)
        return timestamp;
    return (DvzTimestamp)(_axis_floor_div_i64(timestamp, step_us) * step_us);
}


static int64_t _axis_days_from_civil(int32_t year, uint32_t month, uint32_t day)
{
    year -= month <= 2u ? 1 : 0;
    const int32_t era = (year >= 0 ? year : year - 399) / 400;
    const uint32_t yoe = (uint32_t)(year - era * 400);
    const uint32_t doy =
        (153u * (month + (month > 2u ? (uint32_t)-3 : 9u)) + 2u) / 5u + day - 1u;
    const uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return (int64_t)era * 146097LL + (int64_t)doe - 719468LL;
}


static void _axis_civil_from_days(int64_t days, int32_t* out_year, uint32_t* out_month)
{
    ANN(out_year);
    ANN(out_month);
    days += 719468LL;
    const int64_t era = (days >= 0 ? days : days - 146096LL) / 146097LL;
    const uint32_t doe = (uint32_t)(days - era * 146097LL);
    const uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int32_t year = (int32_t)yoe + (int32_t)era * 400;
    const uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const uint32_t mp = (5u * doy + 2u) / 153u;
    const uint32_t day = doy - (153u * mp + 2u) / 5u + 1u;
    (void)day;
    const uint32_t month = mp + (mp < 10u ? 3u : (uint32_t)-9);
    year += month <= 2u ? 1 : 0;
    *out_year = year;
    *out_month = month;
}


static DvzTimestamp _axis_timestamp_month_floor(DvzTimestamp timestamp, int32_t months)
{
    if (months <= 0)
        return timestamp;
    int64_t days = _axis_floor_div_i64(timestamp, AXIS_TIME_US_PER_DAY);
    int32_t year = 1970;
    uint32_t month = 1;
    _axis_civil_from_days(days, &year, &month);
    int64_t month_index = (int64_t)year * 12LL + (int64_t)month - 1LL;
    month_index = _axis_floor_div_i64(month_index, months) * (int64_t)months;
    year = (int32_t)_axis_floor_div_i64(month_index, 12);
    month = (uint32_t)(month_index - (int64_t)year * 12LL) + 1u;
    return (DvzTimestamp)(_axis_days_from_civil(year, month, 1u) * AXIS_TIME_US_PER_DAY);
}


static DvzTimestamp _axis_timestamp_year_floor(DvzTimestamp timestamp, int32_t years)
{
    if (years <= 0)
        return timestamp;
    int64_t days = _axis_floor_div_i64(timestamp, AXIS_TIME_US_PER_DAY);
    int32_t year = 1970;
    uint32_t month = 1;
    _axis_civil_from_days(days, &year, &month);
    (void)month;
    year = (int32_t)(_axis_floor_div_i64(year, years) * years);
    return (DvzTimestamp)(_axis_days_from_civil(year, 1u, 1u) * AXIS_TIME_US_PER_DAY);
}


static DvzTimestamp _axis_timestamp_add_months(DvzTimestamp timestamp, int32_t months)
{
    int64_t days = _axis_floor_div_i64(timestamp, AXIS_TIME_US_PER_DAY);
    int32_t year = 1970;
    uint32_t month = 1;
    _axis_civil_from_days(days, &year, &month);
    int64_t month_index = (int64_t)year * 12LL + (int64_t)month - 1LL + (int64_t)months;
    year = (int32_t)_axis_floor_div_i64(month_index, 12);
    month = (uint32_t)(month_index - (int64_t)year * 12LL) + 1u;
    return (DvzTimestamp)(_axis_days_from_civil(year, month, 1u) * AXIS_TIME_US_PER_DAY);
}


static DvzTimestamp _axis_timestamp_add_years(DvzTimestamp timestamp, int32_t years)
{
    int64_t days = _axis_floor_div_i64(timestamp, AXIS_TIME_US_PER_DAY);
    int32_t year = 1970;
    uint32_t month = 1;
    _axis_civil_from_days(days, &year, &month);
    (void)month;
    return (DvzTimestamp)(_axis_days_from_civil(year + years, 1u, 1u) * AXIS_TIME_US_PER_DAY);
}


static DvzAxisTimeStep _axis_datetime_choose_step(double raw_step_us)
{
    static const DvzAxisTimeStep steps[] = {
        {DVZ_TIME_INTERVAL_MICROSECOND, 1, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 2, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 5, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 10, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 20, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 50, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 100, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 200, 0, 0},
        {DVZ_TIME_INTERVAL_MICROSECOND, 500, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 1 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 2 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 5 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 10 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 20 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 50 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 100 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 200 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MILLISECOND, 500 * AXIS_TIME_US_PER_MILLISECOND, 0, 0},
        {DVZ_TIME_INTERVAL_SECOND, 1 * AXIS_TIME_US_PER_SECOND, 0, 0},
        {DVZ_TIME_INTERVAL_SECOND, 2 * AXIS_TIME_US_PER_SECOND, 0, 0},
        {DVZ_TIME_INTERVAL_SECOND, 5 * AXIS_TIME_US_PER_SECOND, 0, 0},
        {DVZ_TIME_INTERVAL_SECOND, 10 * AXIS_TIME_US_PER_SECOND, 0, 0},
        {DVZ_TIME_INTERVAL_SECOND, 15 * AXIS_TIME_US_PER_SECOND, 0, 0},
        {DVZ_TIME_INTERVAL_SECOND, 30 * AXIS_TIME_US_PER_SECOND, 0, 0},
        {DVZ_TIME_INTERVAL_MINUTE, 1 * AXIS_TIME_US_PER_MINUTE, 0, 0},
        {DVZ_TIME_INTERVAL_MINUTE, 2 * AXIS_TIME_US_PER_MINUTE, 0, 0},
        {DVZ_TIME_INTERVAL_MINUTE, 5 * AXIS_TIME_US_PER_MINUTE, 0, 0},
        {DVZ_TIME_INTERVAL_MINUTE, 10 * AXIS_TIME_US_PER_MINUTE, 0, 0},
        {DVZ_TIME_INTERVAL_MINUTE, 15 * AXIS_TIME_US_PER_MINUTE, 0, 0},
        {DVZ_TIME_INTERVAL_MINUTE, 30 * AXIS_TIME_US_PER_MINUTE, 0, 0},
        {DVZ_TIME_INTERVAL_HOUR, 1 * AXIS_TIME_US_PER_HOUR, 0, 0},
        {DVZ_TIME_INTERVAL_HOUR, 2 * AXIS_TIME_US_PER_HOUR, 0, 0},
        {DVZ_TIME_INTERVAL_HOUR, 3 * AXIS_TIME_US_PER_HOUR, 0, 0},
        {DVZ_TIME_INTERVAL_HOUR, 6 * AXIS_TIME_US_PER_HOUR, 0, 0},
        {DVZ_TIME_INTERVAL_HOUR, 12 * AXIS_TIME_US_PER_HOUR, 0, 0},
        {DVZ_TIME_INTERVAL_DAY, 1 * AXIS_TIME_US_PER_DAY, 0, 0},
        {DVZ_TIME_INTERVAL_DAY, 2 * AXIS_TIME_US_PER_DAY, 0, 0},
        {DVZ_TIME_INTERVAL_DAY, 7 * AXIS_TIME_US_PER_DAY, 0, 0},
        {DVZ_TIME_INTERVAL_DAY, 14 * AXIS_TIME_US_PER_DAY, 0, 0},
        {DVZ_TIME_INTERVAL_MONTH, 0, 1, 0},
        {DVZ_TIME_INTERVAL_MONTH, 0, 2, 0},
        {DVZ_TIME_INTERVAL_MONTH, 0, 3, 0},
        {DVZ_TIME_INTERVAL_MONTH, 0, 6, 0},
        {DVZ_TIME_INTERVAL_YEAR, 0, 0, 1},
        {DVZ_TIME_INTERVAL_YEAR, 0, 0, 2},
        {DVZ_TIME_INTERVAL_YEAR, 0, 0, 5},
        {DVZ_TIME_INTERVAL_YEAR, 0, 0, 10},
    };
    static const double approx[] = {
        1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0,
        1e3, 2e3, 5e3, 10e3, 20e3, 50e3, 100e3, 200e3, 500e3,
        1e6, 2e6, 5e6, 10e6, 15e6, 30e6,
        60e6, 120e6, 300e6, 600e6, 900e6, 1800e6,
        3600e6, 7200e6, 10800e6, 21600e6, 43200e6,
        86400e6, 172800e6, 604800e6, 1209600e6,
        30.0 * 86400e6, 60.0 * 86400e6, 90.0 * 86400e6, 180.0 * 86400e6,
        365.0 * 86400e6, 2.0 * 365.0 * 86400e6, 5.0 * 365.0 * 86400e6,
        10.0 * 365.0 * 86400e6,
    };
    uint32_t count = sizeof(steps) / sizeof(steps[0]);
    for (uint32_t i = 0; i < count; i++)
    {
        if (raw_step_us <= approx[i])
            return steps[i];
    }
    return steps[count - 1];
}


static DvzTimestamp _axis_datetime_step_floor(DvzTimestamp timestamp, DvzAxisTimeStep step)
{
    if (step.calendar_years > 0)
        return _axis_timestamp_year_floor(timestamp, step.calendar_years);
    if (step.calendar_months > 0)
        return _axis_timestamp_month_floor(timestamp, step.calendar_months);
    return _axis_timestamp_floor(timestamp, step.step_us);
}


static DvzTimestamp _axis_datetime_step_next(DvzTimestamp timestamp, DvzAxisTimeStep step)
{
    if (step.calendar_years > 0)
        return _axis_timestamp_add_years(timestamp, step.calendar_years);
    if (step.calendar_months > 0)
        return _axis_timestamp_add_months(timestamp, step.calendar_months);
    return timestamp + step.step_us;
}


static void _axis_compute_datetime_ticks(
    DvzAxis* axis, double min, double max, uint32_t target)
{
    ANN(axis);
    if (axis->datetime_format == NULL || !axis->datetime_range_set || !(max > min))
        return;

    DvzTimestamp a = _scene_datetime_data_to_timestamp(axis, min);
    DvzTimestamp b = _scene_datetime_data_to_timestamp(axis, max);
    DvzTimestamp lo = a <= b ? a : b;
    DvzTimestamp hi = a <= b ? b : a;
    if (hi <= lo)
        return;

    double raw_step_us = (double)(hi - lo) / (double)(target > 1 ? target - 1 : 1);
    if (!isfinite(raw_step_us) || raw_step_us <= 0.0)
        return;
    DvzAxisTimeStep step = _axis_datetime_choose_step(raw_step_us);
    axis->datetime_tick_interval = step.interval;

    DvzTimestamp tick = _axis_datetime_step_floor(lo, step);
    while (tick < lo)
    {
        DvzTimestamp next = _axis_datetime_step_next(tick, step);
        if (next <= tick)
            return;
        tick = next;
    }

    axis->tick_count = 0;
    DvzTimestamp previous = tick;
    while (tick <= hi && axis->tick_count < DVZ_SCENE_MAX_AXIS_TICKS)
    {
        double data = _scene_datetime_timestamp_to_data(axis, tick);
        if (isfinite(data))
            axis->ticks[axis->tick_count++] = data;
        DvzTimestamp next = _axis_datetime_step_next(tick, step);
        if (next <= tick)
            break;
        previous = tick;
        tick = next;
    }

    if (axis->tick_count >= 2)
        axis->tick_lstep = fabs(axis->ticks[1] - axis->ticks[0]);
    else if (axis->tick_count == 1)
        axis->tick_lstep =
            fabs(_scene_datetime_timestamp_to_data(axis, _axis_datetime_step_next(previous, step)) -
                 axis->ticks[0]);
    else
        axis->tick_lstep = 0.0;
    axis->tick_lmin = axis->tick_count > 0 ? axis->ticks[0] : min;
    axis->tick_lmax = axis->tick_count > 0 ? axis->ticks[axis->tick_count - 1] : max;
    axis->tick_covered_min = min;
    axis->tick_covered_max = max;
    axis->tick_cache_valid = false;
}


/**
 * Return a nice step size with the v0.3 1/2/5 ladder.
 *
 * @param range raw step size
 * @param round whether to round to the nearest nice value
 * @return nice step size
 */
static double _axis_nice_number(double range, bool round)
{
    if (!(range > 0.0) || !isfinite(range))
        return 1.0;
    double exponent = floor(log10(range));
    double fraction = range / pow(10.0, exponent);
    double nice_fraction = 10.0;
    if (round)
    {
        if (fraction < 1.5)
            nice_fraction = 1.0;
        else if (fraction < 3.0)
            nice_fraction = 2.0;
        else if (fraction < 7.0)
            nice_fraction = 5.0;
    }
    else
    {
        if (fraction <= 1.0)
            nice_fraction = 1.0;
        else if (fraction <= 2.0)
            nice_fraction = 2.0;
        else if (fraction <= 5.0)
            nice_fraction = 5.0;
    }
    return nice_fraction * pow(10.0, exponent);
}


/**
 * Return the approximate pixel span available to one axis.
 *
 * @param axis the axis
 * @return pixel span
 */
static float _axis_pixel_span(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->panel == NULL)
        return 0.0f;
    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float panel_width = 0.0f;
    float panel_height = 0.0f;
    _scene_panel_pixel_rect(axis->panel, &panel_x, &panel_y, &panel_width, &panel_height);
    return axis->dim == DVZ_DIM_X ? panel_width : panel_height;
}


/**
 * Return the visible-domain target tick count for one axis.
 *
 * @param axis the axis
 * @param pixel_span output pixel span used for the target
 * @return target visible tick count
 */
static uint32_t _axis_target_tick_count(const DvzAxis* axis, float* pixel_span)
{
    ANN(axis);
    ANN(pixel_span);
    *pixel_span = _axis_pixel_span(axis);
    uint32_t target = axis->tick_policy.target_count;
    if (*pixel_span > 0.0f && axis->tick_policy.min_pixel_spacing > 0.0f)
    {
        uint32_t pixel_target =
            (uint32_t)floorf(*pixel_span / axis->tick_policy.min_pixel_spacing) + 1;
        if (pixel_target > target)
            target = pixel_target;
    }
    if (target < 2)
        target = 2;
    if (target > DVZ_SCENE_MAX_AXIS_TICKS)
        target = DVZ_SCENE_MAX_AXIS_TICKS;
    return target;
}


/**
 * Return how many tick intervals fit along the solved plot length of one axis.
 *
 * This is Matplotlib's `Axis.get_tick_space()`: the plot length over three tick-label font sizes
 * on X and two on Y, at the rendered (user-scaled) size, at least one. Automatic linear and
 * datetime ticks never use more intervals than this, so tick labels stay legible on short axes.
 *
 * @param axis the axis
 * @return tick space, or 0 when the plot length is not known
 */
static uint32_t _axis_tick_space(const DvzAxis* axis)
{
    ANN(axis);
    DvzRect plot = {0};
    if (axis->panel == NULL || !dvz_panel_plot_rect_px(axis->panel, &plot))
        return 0;
    float length = axis->dim == DVZ_DIM_X ? plot.width : plot.height;
    float font = axis->style.tick_size_px > 0.0f && isfinite(axis->style.tick_size_px)
                     ? axis->style.tick_size_px
                     : AXIS_TEXT_TICK_SIZE;
    float user_scale =
        axis->panel->figure != NULL ? _scene_scale_or_one(axis->panel->figure->user_scale) : 1.0f;
    double size = (double)font * (double)user_scale * (axis->dim == DVZ_DIM_X ? 3.0 : 2.0);
    if (!(length > 0.0f) || !isfinite(length) || !(size > 0.0) || !isfinite(size))
        return 0;
    double space = floor((double)length / size);
    if (space < 1.0)
        return 1;
    return space >= (double)DVZ_SCENE_MAX_AXIS_TICKS ? DVZ_SCENE_MAX_AXIS_TICKS : (uint32_t)space;
}



/**
 * Return whether one linear step fits the tick space of its axis.
 *
 * @param range visible data range
 * @param step tick step
 * @param space tick space from _axis_tick_space(), 0 for no limit
 * @return whether the step spans at most `space` intervals of the range
 */
static bool _axis_step_fits_space(double range, double step, uint32_t space)
{
    if (space == 0)
        return true;
    return step > 0.0 && range / step <= (double)space * (1.0 + 1e-9);
}



/**
 * Return the number of multiples of one step inside a closed interval.
 *
 * @param min interval minimum
 * @param max interval maximum
 * @param step tick step
 * @return visible tick count
 */
static double _axis_step_visible_count(double min, double max, double step)
{
    if (!(step > 0.0) || !isfinite(step))
        return 0.0;
    return floor(max / step + 1e-9) - ceil(min / step - 1e-9) + 1.0;
}



static double _axis_ladder_step(double step, int32_t shift);



/**
 * Return whether one imposed step respects the tick space.
 *
 * Like _axis_space_step(), a denser step is accepted only when the next coarser one would show
 * fewer than two ticks.
 *
 * @param min visible data minimum
 * @param max visible data maximum
 * @param step tick step
 * @param space tick space from _axis_tick_space(), 0 for no limit
 * @return whether the step can be imposed
 */
static bool _axis_step_allowed(double min, double max, double step, uint32_t space)
{
    return _axis_step_fits_space(max - min, step, space) ||
           _axis_step_visible_count(min, max, _axis_ladder_step(step, 1)) < 2.0;
}



/**
 * Return the linear step that fits the tick space, as Matplotlib's `MaxNLocator` picks it.
 *
 * The step is the smallest step of the AutoLocator ladder (1, 2, 2.5, 5, 10 times a power of
 * ten) spanning at most `space` intervals of the range. When fewer than two ticks would show,
 * smaller ladder steps are tried until two do (`min_n_ticks=2`).
 *
 * @param min visible data minimum
 * @param max visible data maximum
 * @param space tick space, at least 1
 * @return capped tick step
 */
static double _axis_space_step(double min, double max, uint32_t space)
{
    static const double ladder[5] = {1.0, 2.0, 2.5, 5.0, 10.0};
    double raw = (max - min) / (double)(space > 0 ? space : 1);
    if (!(raw > 0.0) || !isfinite(raw))
        return raw;
    double unit = pow(10.0, floor(log10(raw)));
    int32_t k = 0;
    while (k < 4 && ladder[k] * unit < raw * (1.0 - 1e-9))
        k++;
    double step = ladder[k] * unit;
    for (uint32_t i = 0; i < 8 && _axis_step_visible_count(min, max, step) < 2.0; i++)
    {
        if (k == 0)
        {
            unit /= 10.0;
            k = 4;
        }
        k--;
        step = ladder[k] * unit;
    }
    return step;
}



/**
 * Fill the visible tick values for the current tick step.
 *
 * @param axis the axis
 * @param min visible domain minimum
 * @param max visible domain maximum
 * @param step major tick step
 */
static void _axis_fill_visible_ticks(DvzAxis* axis, double min, double max, double step)
{
    ANN(axis);
    axis->tick_count = 0;
    if (!isfinite(min) || !isfinite(max) || !isfinite(step) || !(max > min) || step <= AXIS_EPS)
        return;

    double first = floor(min / step) * step;
    double last = ceil(max / step) * step;
    if (!isfinite(first) || !isfinite(last) || !(last >= first))
        return;
    for (double value = first; value <= last + 0.5 * step; value += step)
    {
        if (axis->tick_count >= DVZ_SCENE_MAX_AXIS_TICKS)
            break;
        axis->ticks[axis->tick_count++] = value;
    }
}


/**
 * Map one fixed panel coordinate through the inverse panzoom extent.
 *
 * @param extent full-panel inverse panzoom extent as xmin, xmax, ymin, ymax
 * @param lo_idx extent minimum index for the axis dimension
 * @param hi_idx extent maximum index for the axis dimension
 * @param value fixed panel coordinate in [-1, +1]
 * @return untransformed visual coordinate
 */
float _axis_inverse_panzoom_coord(
    const float extent[4], uint32_t lo_idx, uint32_t hi_idx, float value)
{
    ANN(extent);
    return 0.5f * (extent[lo_idx] + extent[hi_idx]) +
           0.5f * value * (extent[hi_idx] - extent[lo_idx]);
}


float _axis_forward_panzoom_coord(
    const float extent[4], uint32_t lo_idx, uint32_t hi_idx, float value)
{
    ANN(extent);
    float range = extent[hi_idx] - extent[lo_idx];
    if (fabsf(range) <= 1e-12f || !isfinite(range))
        return value;
    return 2.0f * (value - 0.5f * (extent[lo_idx] + extent[hi_idx])) / range;
}


float _axis_data_to_source_visual(const DvzAxis* axis, double value)
{
    ANN(axis);
    // A secondary value sits where its parent value sits.
    if (axis->role == DVZ_AXIS_ROLE_SECONDARY)
    {
        const DvzAxis* parent = NULL;
        double x = 0.0;
        if (!_axis_secondary_to_parent(axis, value, &parent, &x))
            return NAN;
        return _axis_data_to_source_visual(parent, x);
    }
    if (axis->panel != NULL && axis->panel->view2d_enabled)
    {
        mat4 data_to_view = GLM_MAT4_IDENTITY_INIT;
        if (_scene_axis_data_model(axis, data_to_view))
        {
            uint32_t dim = axis->dim == DVZ_DIM_X ? 0 : 1;
            float scaled = (float)_axis_domain_forward(axis, value);
            return data_to_view[dim][dim] * scaled + data_to_view[3][dim];
        }
    }
    if (!axis->domain_set)
        return (float)value;
    if (_axis_domain_scale(axis) != NULL)
    {
        double a = 0.0, b = 0.0;
        _axis_domain_scale_endpoints(axis, axis->domain.min, axis->domain.max, &a, &b);
        return _axis_data_to_visual(
            _axis_domain_forward(axis, value), a, b, -1.0f, +1.0f);
    }
    return _axis_data_to_visual(value, axis->domain.min, axis->domain.max, -1.0f, +1.0f);
}


/**
 * Map one visual coordinate to data coordinates for an axis.
 *
 * @param axis the axis
 * @param value visual coordinate
 * @return data coordinate
 */
static double _axis_visual_to_data(const DvzAxis* axis, float value)
{
    ANN(axis);
    double denom = 2.0;
    if (fabs(denom) < AXIS_EPS)
        return axis->domain.min;
    double t = ((double)value + 1.0) / denom;
    if (_axis_domain_scale(axis) != NULL)
    {
        double a = 0.0, b = 0.0;
        _axis_domain_scale_endpoints(axis, axis->domain.min, axis->domain.max, &a, &b);
        return _axis_domain_inverse(axis, a + t * (b - a));
    }
    return axis->domain.min + t * (axis->domain.max - axis->domain.min);
}


/**
 * Return the active panzoom scale for one visual dimension.
 *
 * @param extent full-panel inverse panzoom extent as xmin, xmax, ymin, ymax
 * @param dim visual dimension
 * @return controller scale, or 1 when unavailable
 */
float _axis_panzoom_scale(const float extent[4], DvzDim dim)
{
    ANN(extent);
    uint32_t lo_idx = dim == DVZ_DIM_X ? 0 : 2;
    uint32_t hi_idx = dim == DVZ_DIM_X ? 1 : 3;
    float range = fabsf(extent[hi_idx] - extent[lo_idx]);
    if (!(range > 0.0f) || !isfinite(range))
        return 1.0f;
    float scale = 2.0f / range;
    return scale > 0.0f && isfinite(scale) ? scale : 1.0f;
}


/**
 * Return the visible data interval for an axis.
 *
 * @param axis the axis
 * @param out_min output data minimum
 * @param out_max output data maximum
 * @return whether the interval was written
 */
bool _axis_visible_domain(const DvzAxis* axis, double* out_min, double* out_max)
{
    ANN(axis);
    ANN(out_min);
    ANN(out_max);
    if (axis->role == DVZ_AXIS_ROLE_SECONDARY)
        return _axis_secondary_visible(axis, out_min, out_max);
    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    if (axis->panel != NULL)
        (void)_scene_panel_panzoom_extent(axis->panel, extent);
    uint32_t lo_idx = axis->dim == DVZ_DIM_X ? 0 : 2;
    uint32_t hi_idx = axis->dim == DVZ_DIM_X ? 1 : 3;
    float a_view = _axis_inverse_panzoom_coord(extent, lo_idx, hi_idx, -1.0f);
    float b_view = _axis_inverse_panzoom_coord(extent, lo_idx, hi_idx, +1.0f);
    if (axis->panel != NULL && axis->panel->view2d_enabled)
    {
        a_view = extent[lo_idx];
        b_view = extent[hi_idx];
        DvzPanelView2DResolved resolved = {0};
        if (_scene_axis_view2d_resolve(axis, &resolved))
        {
            double data_min =
                axis->dim == DVZ_DIM_X ? resolved.scaled_x[0] : resolved.scaled_y[0];
            double data_max =
                axis->dim == DVZ_DIM_X ? resolved.scaled_x[1] : resolved.scaled_y[1];
            double view_min = (double)resolved.view_extent[lo_idx];
            double view_max = (double)resolved.view_extent[hi_idx];
            double scale = (view_max - view_min) / (data_max - data_min);
            double translate = view_min - scale * data_min;
            if (isfinite(scale) && fabs(scale) >= AXIS_EPS && isfinite(translate))
            {
                double a = _axis_domain_inverse(axis, ((double)a_view - translate) / scale);
                double b = _axis_domain_inverse(axis, ((double)b_view - translate) / scale);
                *out_min = a;
                *out_max = b;
                return isfinite(*out_min) && isfinite(*out_max) &&
                       fabs(*out_max - *out_min) > AXIS_EPS;
            }
        }
    }
    if (!axis->domain_set)
    {
        *out_min = (double)a_view;
        *out_max = (double)b_view;
        return isfinite(*out_min) && isfinite(*out_max) &&
               fabs(*out_max - *out_min) > AXIS_EPS;
    }

    double a = _axis_visual_to_data(axis, a_view);
    double b = _axis_visual_to_data(axis, b_view);
    *out_min = a;
    *out_max = b;
    return isfinite(*out_min) && isfinite(*out_max) &&
           fabs(*out_max - *out_min) > AXIS_EPS;
}


bool _axis_visible_sorted_interval(const DvzAxis* axis, double* out_min, double* out_max)
{
    ANN(axis);
    ANN(out_min);
    ANN(out_max);
    double a = 0.0;
    double b = 0.0;
    if (!_axis_visible_domain(axis, &a, &b))
        return false;
    *out_min = fmin(a, b);
    *out_max = fmax(a, b);
    return isfinite(*out_min) && isfinite(*out_max) && *out_max > *out_min;
}


/**
 * Return the scale that picks an axis's tick locator and label format.
 *
 * Primary and twin axes use their domain scale. A secondary axis follows Matplotlib's
 * secondary_axis: 'functionlog' (a base-10 log locator over the converted values) when its parent
 * domain is LOG and the converted visible range is strictly positive, else 'function' (linear).
 *
 * @param axis the axis
 * @return the tick scale, or NULL for a linear locator
 */
const DvzAxisScaleDesc* _axis_tick_scale(const DvzAxis* axis)
{
    if (axis == NULL || axis->panel == NULL)
        return NULL;
    if (axis->role != DVZ_AXIS_ROLE_SECONDARY)
        return _axis_domain_scale(axis);
    const DvzAxisScaleDesc* parent =
        _panel_axis_scale_at(axis->panel, axis->dim, axis->parent_domain);
    if (parent == NULL || parent->kind != DVZ_AXIS_SCALE_LOG)
        return NULL;
    double min = 0.0, max = 0.0;
    if (!_axis_visible_sorted_interval(axis, &min, &max) || !(min > 0.0))
        return NULL;
    static const DvzAxisScaleDesc function_log = {
        .struct_size = sizeof(DvzAxisScaleDesc),
        .kind = DVZ_AXIS_SCALE_LOG,
        .nonpositive = DVZ_AXIS_SCALE_NONPOSITIVE_MASK,
        .base = 10.0,
    };
    return &function_log;
}



/**
 * Return log_base(value) like Matplotlib's LogLocator._log_b (exact for bases 10 and 2).
 *
 * @param value positive value
 * @param base log base
 * @return the logarithm
 */
static double _axis_log_b(double value, double base)
{
    if (base == 10.0)
        return log10(value);
    if (base == 2.0)
        return log2(value);
    return log(value) / log(base);
}



/**
 * Return whether a value's log position lies in [efmin, efmax] with Matplotlib's tolerance.
 *
 * @param value candidate tick value
 * @param efmin log of the visible minimum
 * @param efmax log of the visible maximum
 * @param base log base
 * @return whether the tick is in view
 */
static bool _axis_log_in_range(double value, double efmin, double efmax, double base)
{
    double tolerance = 1e-10 * fmax(efmax - efmin, 1e-300);
    if (!(value > 0.0) || !isfinite(value))
        return false;
    double e = _axis_log_b(value, base);
    return efmin - tolerance <= e && e <= efmax + tolerance;
}



/**
 * Return the requested major log tick count (Matplotlib `numticks`).
 *
 * `log_numticks` when set, otherwise `clip(tick_space, 2, 9)` with Matplotlib's tick space:
 * the plot axis length over 3 (X) or 2 (Y) tick label font sizes.
 *
 * @param axis the axis
 * @return the requested count
 */
static int64_t _axis_log_numticks(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->tick_policy.log_numticks > 0)
        return (int64_t)axis->tick_policy.log_numticks;
    DvzRect plot = {0};
    float length = 0.0f;
    if (axis->panel != NULL && dvz_panel_plot_rect_px(axis->panel, &plot))
        length = axis->dim == DVZ_DIM_X ? plot.width : plot.height;
    float font = axis->style.tick_size_px > 0.0f ? axis->style.tick_size_px : AXIS_TEXT_TICK_SIZE;
    double size = (double)font * (axis->dim == DVZ_DIM_X ? 3.0 : 2.0);
    int64_t space = (isfinite(length) && length > 0.0f && size > 0.0)
                        ? (int64_t)floor((double)length / size)
                        : 9;
    return space < 2 ? 2 : (space > 9 ? 9 : space);
}



/**
 * Append one tick value to an axis tick array.
 *
 * @param values tick array
 * @param count current count, incremented
 * @param capacity array capacity
 * @param value tick value
 */
static void _axis_tick_push(double* values, uint32_t* count, uint32_t capacity, double value)
{
    ANN(values);
    ANN(count);
    if (*count < capacity)
        values[(*count)++] = value;
}



/**
 * Compute the ticks of a log axis: GSP-SCENE-030 auto-log-v1, i.e. Matplotlib 3.11
 * `LogLocator.tick_values` (non-classic mode) for majors and `subs='auto'` minors.
 *
 * Majors sit at decades `base**k` thinned by Matplotlib's stride and offset rule, only in view.
 * Minor ticks (2..ceil(base)-1 per decade) exist when the stride is one decade, fewer than ten
 * decades are available and base >= 3, and not where Matplotlib switches to AutoLocator minors.
 *
 * @param axis the axis
 * @param vmin sorted visible DATA minimum
 * @param vmax sorted visible DATA maximum
 * @param base the log base
 */
void _axis_compute_log_ticks(DvzAxis* axis, double vmin, double vmax, double base)
{
    ANN(axis);
    axis->tick_count = 0;
    axis->minor_tick_count = 0;
    axis->tick_lstep = 0.0;
    axis->tick_cache_valid = false;
    // A view panned past the clip value underflows to 0: keep the smallest positive double.
    if (!(vmin > 0.0))
        vmin = DBL_MIN;
    if (!(vmax > vmin) || !isfinite(vmax) || !(base > 1.0))
        return;

    int64_t n_request = _axis_log_numticks(axis);
    const double efmin = _axis_log_b(vmin, base);
    const double efmax = _axis_log_b(vmax, base);
    const int64_t emin = (int64_t)ceil(efmin);
    const int64_t emax = (int64_t)floor(efmax);
    const int64_t n_avail = emax - emin + 1;
    int64_t stride = n_avail / (n_request + 1) + 1;
    int64_t nr = (n_avail + stride - 1) / stride;
    if (n_avail <= 0)
        nr = 0;
    if (nr <= n_request)
        n_request = nr;

    double decades[DVZ_SCENE_MAX_AXIS_TICKS + 4] = {0};
    uint32_t decade_count = 0;
    const uint32_t decade_capacity = (uint32_t)(sizeof(decades) / sizeof(decades[0]));
    if (n_request == 0)
    {
        _axis_tick_push(decades, &decade_count, decade_capacity, (double)(emin - 1));
        _axis_tick_push(decades, &decade_count, decade_capacity, (double)(emax + 1));
        stride = (emax + 1) - (emin - 1);
    }
    else if (n_request == 1)
    {
        int64_t mid = (int64_t)llround(0.5 * (efmin + efmax));
        int64_t lo = mid - (emin - 1);
        int64_t hi = (emax + 1) - mid;
        stride = lo > hi ? lo : hi;
        _axis_tick_push(decades, &decade_count, decade_capacity, (double)(mid - stride));
        _axis_tick_push(decades, &decade_count, decade_capacity, (double)mid);
        _axis_tick_push(decades, &decade_count, decade_capacity, (double)(mid + stride));
    }
    else
    {
        stride = (n_avail - 1) / (n_request - 1);
        if ((double)stride < (double)n_avail / (double)n_request)
            stride = n_avail / n_request;
        if (stride < 1)
            stride = 1;
        int64_t olo = n_avail - stride * n_request;
        olo = olo > 0 ? olo : 0;
        int64_t ohi = n_avail - stride * (n_request - 1);
        ohi = ohi < stride ? ohi : stride;
        int64_t offset = ((-emin) % stride + stride) % stride;
        if (!(olo <= offset && offset < ohi))
            offset = olo;
        for (int64_t d = emin + offset - stride; d < emax + stride + 1; d += stride)
            _axis_tick_push(decades, &decade_count, decade_capacity, (double)d);
    }

    for (uint32_t i = 0; i < decade_count; i++)
    {
        double value = pow(base, decades[i]);
        if (_axis_log_in_range(value, efmin, efmax, base))
            _axis_tick_push(axis->ticks, &axis->tick_count, DVZ_SCENE_MAX_AXIS_TICKS, value);
    }

    uint32_t requested = 0;
    if (n_avail < 10 && base >= 3.0 && (stride == 1 || n_avail <= 1))
    {
        const int64_t sub_end = (int64_t)ceil(base);
        for (int64_t d = emin - 1; d < emax + 1; d++)
        {
            double decade = pow(base, (double)d);
            for (int64_t sub = 2; sub < sub_end; sub++)
            {
                double value = (double)sub * decade;
                if (!_axis_log_in_range(value, efmin, efmax, base))
                    continue;
                // Count every visible minor; the caller drops all of them on overflow.
                if (requested < UINT32_MAX)
                    requested++;
                _axis_tick_push(
                    axis->minor_ticks, &axis->minor_tick_count,
                    DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS, value);
            }
        }
        // Matplotlib switches to AutoLocator minors here; version 1 draws none.
        if ((int64_t)decade_count - 2 + (int64_t)requested <= 1)
        {
            axis->minor_tick_count = 0;
            requested = 0;
        }
    }
    axis->minor_requested = requested;
}



/**
 * Return the locations of Matplotlib 3.11 `SymmetricalLogLocator.tick_values` with `subs=[1]`
 * and `numticks=15`, before any view filtering: 0 and signed decades outside the linear
 * threshold, or vmin, 0 and vmax when only the linear range is in view.
 *
 * @param vmin sorted visible DATA minimum
 * @param vmax sorted visible DATA maximum
 * @param scale the symlog scale
 * @param values output locations, ascending
 * @param capacity output capacity
 * @param out_linear_only set when only the linear range is in view
 * @return number of locations
 */
static uint32_t _axis_symlog_locator_values(
    double vmin, double vmax, const DvzAxisScaleDesc* scale, double* values, uint32_t capacity,
    bool* out_linear_only)
{
    ANN(scale);
    ANN(values);
    ANN(out_linear_only);
    const double t = scale->linthresh;
    const double base = scale->base;
    const int64_t numticks = 15;
    uint32_t count = 0;
    *out_linear_only = -t <= vmin && vmin < vmax && vmax <= t;
    if (*out_linear_only)
    {
        // Only the linear range is in view: Matplotlib shows vmin, 0 and vmax.
        _axis_tick_push(values, &count, capacity, vmin);
        if (vmin < 0.0 && vmax > 0.0)
            _axis_tick_push(values, &count, capacity, 0.0);
        _axis_tick_push(values, &count, capacity, vmax);
    }
    else
    {
        const bool has_a = vmin < -t;
        const bool has_c = vmax > t;
        const bool has_b = (has_a && vmax > -t) || (has_c && vmin < t);
        const double log_base = log(base);
        double a_lo = 0.0, a_hi = 0.0, c_lo = 0.0, c_hi = 0.0;
        if (has_a)
        {
            double upper = fmin(-t, vmax);
            a_lo = floor(log(fabs(upper)) / log_base);
            a_hi = ceil(log(fabs(vmin) + 1.0) / log_base);
        }
        if (has_c)
        {
            double lower = fmax(t, vmin);
            c_lo = floor(log(lower) / log_base);
            c_hi = ceil(log(vmax + 1.0) / log_base);
        }
        double total = (a_hi - a_lo) + (c_hi - c_lo) + (has_b ? 1.0 : 0.0);
        double stride = floor(total / (double)(numticks - 1));
        stride = stride > 1.0 ? stride : 1.0;
        if (has_a)
        {
            uint32_t n = (uint32_t)fmax(0.0, ceil((a_hi - a_lo) / stride));
            for (uint32_t i = n; i-- > 0;)
                _axis_tick_push(values, &count, capacity, -pow(base, a_lo + i * stride));
        }
        if (has_b)
            _axis_tick_push(values, &count, capacity, 0.0);
        if (has_c)
        {
            uint32_t n = (uint32_t)fmax(0.0, ceil((c_hi - c_lo) / stride));
            for (uint32_t i = 0; i < n; i++)
                _axis_tick_push(values, &count, capacity, pow(base, c_lo + i * stride));
        }
    }
    return count;
}



/**
 * Compute the major ticks of a symlog axis: Matplotlib 3.11 `SymmetricalLogLocator`
 * (`subs=[1]`, `numticks=15`): 0 and signed decades outside the linear threshold.
 *
 * @param axis the axis
 * @param vmin sorted visible DATA minimum
 * @param vmax sorted visible DATA maximum
 * @param scale the symlog scale
 */
void _axis_compute_symlog_ticks(
    DvzAxis* axis, double vmin, double vmax, const DvzAxisScaleDesc* scale)
{
    ANN(axis);
    ANN(scale);
    axis->tick_count = 0;
    axis->minor_tick_count = 0;
    axis->tick_lstep = 0.0;
    axis->tick_cache_valid = false;
    double values[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    bool linear_only = false;
    uint32_t count = _axis_symlog_locator_values(
        vmin, vmax, scale, values, DVZ_SCENE_MAX_AXIS_TICKS, &linear_only);
    // Keep ticks within 1e-10 of the view in scaled space, like Matplotlib's
    // _interval_contained_close: the visible range comes back through the view and the symlog
    // inverse, so an edge decade such as 1000 can arrive as 999.999999999999.
    const double fmin_s = _axis_scale_forward(scale, vmin);
    const double fmax_s = _axis_scale_forward(scale, vmax);
    const double tolerance = 1e-10 * fmax(fabs(fmax_s - fmin_s), 1e-300);
    for (uint32_t i = 0; i < count; i++)
    {
        if (!isfinite(values[i]))
            continue;
        const double f = _axis_scale_forward(scale, values[i]);
        if (f >= fmin_s - tolerance && f <= fmax_s + tolerance)
            _axis_tick_push(axis->ticks, &axis->tick_count, DVZ_SCENE_MAX_AXIS_TICKS, values[i]);
    }
}



/*************************************************************************************************/
/*  MaxNLocator(nbins=9, steps=[1, 2, 5, 10], integer=True)                                      */
/*************************************************************************************************/

#define AXIS_MAXN_LIMIT  32768.0
#define AXIS_MAXN_SPAN   1.e-4
#define AXIS_MAXN_CENTER 100.0

/* Matplotlib's _Edge_integer.closeto/le/ge quotient: floor division with a rounding rule. */
static double _axis_maxn_lower_quotient(double value, double step, double* rem)
{
    double r = fmod(value, step);
    double q = (value - r) / step;
    if (r < 0)
    {
        r += step;
        q -= 1;
    }
    *rem = r;
    double nearest = floor(q);
    return nearest + (q - nearest > .5);
}



/* ScalarFormatter labels without offset or scientific notation; false refuses the view. */
static bool _axis_maxn_label(
    double start, double end, const double* x, uint32_t count,
    char labels[][DVZ_AXIS_MAJOR_LABEL_SIZE], uint32_t* reason)
{
    double lo = fmin(start, end), hi = fmax(start, end);
    double largest = 0.0, first = INFINITY, last = -INFINITY;
    for (uint32_t i = 0; i < count; i++)
    {
        if (!isfinite(x[i]))
        {
            *reason = DVZ_AXIS_MAJOR_REASON_LABEL;
            return false;
        }
        if (x[i] >= lo && x[i] <= hi)
        {
            first = fmin(first, x[i]);
            last = fmax(last, x[i]);
            largest = fmax(largest, fabs(x[i]));
        }
    }
    if (largest < 1.e-4 || largest >= 1.e6 || !(last > first) ||
        (first * last > 0 && largest >= 1000 * (last - first)))
    {
        *reason = DVZ_AXIS_MAJOR_REASON_LABEL;
        return false;
    }
    const struct lconv* lc = localeconv();
    if (lc == NULL || strcmp(lc->decimal_point, ".") != 0)
    {
        *reason = DVZ_AXIS_MAJOR_REASON_LOCALE;
        return false;
    }
    int places = 0;
    for (; places < 8; places++)
    {
        const double scale = pow(10., places);
        uint32_t i = 0;
        for (; i < count; i++)
            if (fabs(round(x[i] * scale) / scale - x[i]) >= 1.e-10)
                break;
        if (i == count)
            break;
    }
    if (places >= 8)
    {
        *reason = DVZ_AXIS_MAJOR_REASON_LABEL;
        return false;
    }
    for (uint32_t i = 0; i < count; i++)
    {
        const double val = fabs(x[i]) < 1.e-8 ? 0. : x[i];
        int n = snprintf(
            labels[i], DVZ_AXIS_MAJOR_LABEL_SIZE, "%s%.*f", val < 0 ? "\xE2\x88\x92" : "", places,
            fabs(val));
        if (n <= 0 || n >= (int)DVZ_AXIS_MAJOR_LABEL_SIZE)
        {
            *reason = DVZ_AXIS_MAJOR_REASON_LABEL;
            return false;
        }
    }
    return true;
}



/**
 * Resolve and commit the MAXN_INTEGER_V1 readings of one view.
 *
 * Previous readings are cleared first; on refusal the axis commits no tick at all.
 *
 * @param axis the axis
 * @param start view start in DATA units
 * @param end view end in DATA units
 * @return whether readings were committed
 */
bool _axis_maxn_resolve(DvzAxis* axis, double start, double end)
{
    ANN(axis);
    axis->maxn_generation++;
    axis->maxn_count = 0;
    memset(axis->maxn_values, 0, sizeof(axis->maxn_values));
    memset(axis->maxn_labels, 0, sizeof(axis->maxn_labels));
    axis->maxn_status = DVZ_AXIS_MAJOR_STATUS_REFUSED;
    axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_NONE;
    uint32_t* reason = &axis->maxn_reason;
    if (!_axis_maxn_axis_supported(axis) || axis->style.show_minor_ticks ||
        axis->style.show_minor_grid)
    {
        *reason = DVZ_AXIS_MAJOR_REASON_PARAMETERS;
        return false;
    }
    if (!isfinite(start) || !isfinite(end) || fabs(start) > AXIS_MAXN_LIMIT ||
        fabs(end) > AXIS_MAXN_LIMIT)
    {
        *reason = DVZ_AXIS_MAJOR_REASON_DOMAIN;
        return false;
    }
    const double lo = fmin(start, end), hi = fmax(start, end), span = hi - lo;
    if (span < AXIS_MAXN_SPAN)
    {
        *reason = DVZ_AXIS_MAJOR_REASON_SPAN;
        return false;
    }
    if (fabs((lo + hi) * .5) >= AXIS_MAXN_CENTER * span)
    {
        *reason = DVZ_AXIS_MAJOR_REASON_CENTER;
        return false;
    }
    const double raw = span / 9.;
    const double scale = pow(10., floor(log10(raw)));
    const double ratios[] = {.1, .2, .5, 1., 2., 5., 10., 20.};
    double steps[8];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 8; i++)
    {
        const double x = ratios[i] * scale;
        if (x >= 1. && x != floor(x))
            continue;
        steps[n++] = x;
        if (x >= raw)
            break;
    }
    while (n)
    {
        double step = steps[--n];
        if (floor(hi) - ceil(lo) >= 1.)
            step = fmax(1., step);
        double r = 0;
        const double origin = _axis_maxn_lower_quotient(lo, step, &r) * step;
        double lower = _axis_maxn_lower_quotient(lo - origin, step, &r);
        if (fabs(1. - r / step) < 1.e-10)
            lower++;
        double upper = _axis_maxn_lower_quotient(hi - origin, step, &r);
        if (r / step >= 1.e-10)
            upper++;
        if (upper < lower || upper - lower >= DVZ_AXIS_MAX_MAJOR_STATE)
        {
            *reason = DVZ_AXIS_MAJOR_REASON_COUNT;
            return false;
        }
        double values[DVZ_AXIS_MAX_MAJOR_STATE] = {0};
        uint32_t count = 0;
        uint32_t inside = 0;
        for (double i = lower; i <= upper; i++)
        {
            const double x = origin + i * step;
            if (count && !(values[count - 1] < x))
            {
                *reason = DVZ_AXIS_MAJOR_REASON_COUNT;
                return false;
            }
            values[count++] = x;
            if (lo <= x && x <= hi)
                inside++;
        }
        if (inside < 2)
            continue;
        char labels[DVZ_AXIS_MAX_MAJOR_STATE][DVZ_AXIS_MAJOR_LABEL_SIZE] = {{0}};
        if (!_axis_maxn_label(start, end, values, count, labels, reason))
            return false;
        memcpy(axis->maxn_values, values, sizeof(values));
        memcpy(axis->maxn_labels, labels, sizeof(labels));
        axis->maxn_count = count;
        axis->maxn_status = DVZ_AXIS_MAJOR_STATUS_OK;
        axis->tick_lstep = step;
        return true;
    }
    *reason = DVZ_AXIS_MAJOR_REASON_COUNT;
    return false;
}



/*************************************************************************************************/
/*  MultipleLocator(base, offset) and the FIXED_V1 / PERCENT_V1 label formats                    */
/*************************************************************************************************/

/* Python's float divmod(x, step) quotient for step > 0 (Objects/floatobject.c). */
static double _axis_py_divmod(double x, double step, double* out_mod)
{
    double mod = fmod(x, step);
    double div = (x - mod) / step;
    if (mod != 0.0)
    {
        if (mod < 0.0)
        {
            mod += step;
            div -= 1.0;
        }
    }
    else
    {
        mod = 0.0;
    }
    double floordiv = 0.0;
    if (div != 0.0)
    {
        floordiv = floor(div);
        if (div - floordiv > 0.5)
            floordiv += 1.0;
    }
    else
    {
        floordiv = copysign(0.0, x / step);
    }
    *out_mod = mod;
    return floordiv;
}



/**
 * Return Matplotlib 3.11 `MultipleLocator(base, offset).tick_values(vmin, vmax)`.
 *
 * `_Edge_integer(base, 0).ge` with its 1e-10 closeness tolerance, then
 * `vmin - step + arange(n + 3) * step + offset` evaluated in numpy's order.
 *
 * @param base the step (> 0)
 * @param offset the offset
 * @param vmin view minimum
 * @param vmax view maximum
 * @param out output values
 * @param capacity output capacity
 * @param[out] out_total number of locator values (may exceed `capacity`)
 * @return number of values written, 0 when the total exceeds `capacity` or is not finite
 */
static uint32_t _axis_multiple_tick_values(
    double base, double offset, double vmin, double vmax, double* out, uint32_t capacity,
    double* out_total)
{
    *out_total = 0.0;
    if (vmax < vmin)
    {
        double tmp = vmin;
        vmin = vmax;
        vmax = tmp;
    }
    const double step = base;
    vmin -= offset;
    vmax -= offset;
    double m = 0.0;
    double d = _axis_py_divmod(vmin, step, &m);
    if (!(fabs(m / step - 0.0) < 1e-10))
        d += 1.0;
    vmin = d * step;
    double r = 0.0;
    const double n = _axis_py_divmod(vmax - vmin + 0.001 * step, step, &r);
    if (!isfinite(vmin) || !isfinite(n) || n + 3.0 < 1.0)
        return 0;
    *out_total = n + 3.0;
    if (*out_total > (double)capacity)
        return 0;
    const uint32_t total = (uint32_t)*out_total;
    for (uint32_t i = 0; i < total; i++)
    {
        // NumPy rounds arange * step before adding the start. Prevent fused multiply-add
        // on targets such as Apple Silicon so the drawn ticks match the reference exactly.
        const volatile double delta = (double)i * step;
        out[i] = ((vmin - step) + delta) + offset;
    }
    return total;
}



/* Matplotlib `transforms._interval_contains_close(view, x)` on a linear axis. */
static bool _axis_in_view_close(double lo, double hi, double x)
{
    const double rtol = (hi - lo) * 1e-10;
    return lo - rtol <= x && x <= hi + rtol;
}



/**
 * Format one value as Python's `format(value, f".{decimals}f")` with the axis minus choice.
 *
 * glibc's `%.*f` rounds the exact binary value half-to-even, as Python's float formatting does,
 * and keeps the sign of negative zero and of values that round to zero ("-0").
 *
 * @param value the value (finite)
 * @param decimals decimal places
 * @param ascii_minus whether to keep '-' instead of U+2212
 * @param suffix appended string, or NULL
 * @param out output label
 * @return whether the label fits DVZ_AXIS_MAJOR_LABEL_SIZE
 */
static bool _axis_format_fixed(
    double value, int decimals, bool ascii_minus, const char* suffix,
    char out[DVZ_AXIS_MAJOR_LABEL_SIZE])
{
    char tmp[DVZ_AXIS_MAJOR_LABEL_SIZE * 2] = {0};
    int n = snprintf(tmp, sizeof(tmp), "%.*f%s", decimals, value, suffix != NULL ? suffix : "");
    if (n <= 0 || n >= (int)sizeof(tmp))
        return false;
    // Matplotlib's fix_minus replaces every '-' of the formatted string, suffix included.
    uint32_t k = 0;
    for (int i = 0; i < n; i++)
    {
        const bool minus = tmp[i] == '-' && !ascii_minus;
        const uint32_t need = minus ? 3u : 1u;
        if (k + need >= DVZ_AXIS_MAJOR_LABEL_SIZE)
            return false;
        if (minus)
        {
            out[k++] = (char)0xE2;
            out[k++] = (char)0x88;
            out[k++] = (char)0x92;
        }
        else
        {
            out[k++] = tmp[i];
        }
    }
    out[k] = '\0';
    return true;
}



/**
 * Return Matplotlib 3.11 `PercentFormatter(xmax, decimals=None)` decimals for a view.
 *
 * @param xmax the value shown as 100 percent
 * @param vmin view start
 * @param vmax view end
 * @return decimal places in [0, 5]
 */
int _axis_percent_auto_decimals(double xmax, double vmin, double vmax)
{
    const double display_range = fabs(vmax - vmin);
    const double scaled_range = 100.0 * (display_range / xmax);
    if (scaled_range <= 0)
        return 0;
    double decimals = ceil(2.0 - log10(2.0 * scaled_range));
    if (decimals > 5)
        decimals = 5;
    else if (decimals < 0)
        decimals = 0;
    return (int)decimals;
}



/**
 * Label one committed major tick with the axis label format.
 *
 * @param policy the tick policy (FIXED_V1 or PERCENT_V1)
 * @param value the tick value
 * @param vmin view start
 * @param vmax view end
 * @param out output label
 * @return whether the label is finite and fits
 */
bool _axis_format_label(
    const DvzAxisTickPolicy* policy, double value, double vmin, double vmax,
    char out[DVZ_AXIS_MAJOR_LABEL_SIZE])
{
    ANN(policy);
    const bool ascii_minus = policy->label_ascii_minus != 0;
    if (policy->label_format == DVZ_AXIS_LABEL_FORMAT_FIXED_V1)
        return isfinite(value) &&
               _axis_format_fixed(value, policy->label_decimals, ascii_minus, NULL, out);
    if (policy->label_format != DVZ_AXIS_LABEL_FORMAT_PERCENT_V1)
        return false;
    const double pct = 100.0 * (value / policy->label_xmax);
    if (!isfinite(pct))
        return false;
    const int decimals = policy->label_decimals >= 0
                             ? policy->label_decimals
                             : _axis_percent_auto_decimals(policy->label_xmax, vmin, vmax);
    return _axis_format_fixed(pct, decimals, ascii_minus, policy->label_symbol, out);
}



/**
 * Commit the current major ticks of a FIXED_V1 / PERCENT_V1 axis with their labels.
 *
 * The committed values are `axis->ticks` as they are drawn. A tick count above
 * DVZ_AXIS_MAX_MAJOR_STATE or a label that is not finite or does not fit refuses the view:
 * the axis then draws no major tick.
 *
 * @param axis the axis
 * @param vmin view start
 * @param vmax view end
 */
static void _axis_format_commit_view(DvzAxis* axis, double vmin, double vmax)
{
    ANN(axis);
    axis->maxn_generation++;
    axis->maxn_count = 0;
    memset(axis->maxn_values, 0, sizeof(axis->maxn_values));
    memset(axis->maxn_labels, 0, sizeof(axis->maxn_labels));
    axis->maxn_status = DVZ_AXIS_MAJOR_STATUS_REFUSED;
    axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_NONE;
    if (!_axis_maxn_axis_supported(axis))
    {
        axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_PARAMETERS;
        axis->tick_count = 0;
        return;
    }
    if (axis->tick_count > DVZ_AXIS_MAX_MAJOR_STATE)
    {
        axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_COUNT;
        axis->tick_count = 0;
        return;
    }
    for (uint32_t i = 0; i < axis->tick_count; i++)
    {
        if (!_axis_format_label(
                &axis->tick_policy, axis->ticks[i], vmin, vmax, axis->maxn_labels[i]))
        {
            axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_FORMAT;
            memset(axis->maxn_labels, 0, sizeof(axis->maxn_labels));
            axis->tick_count = 0;
            return;
        }
        axis->maxn_values[i] = axis->ticks[i];
    }
    axis->maxn_count = axis->tick_count;
    axis->maxn_status = DVZ_AXIS_MAJOR_STATUS_OK;
}



/**
 * Compute the MULTIPLE_V1 major ticks Matplotlib draws for the view and commit their labels.
 *
 * @param axis the axis
 * @param vmin sorted view minimum
 * @param vmax sorted view maximum
 */
static void _axis_compute_multiple_ticks(DvzAxis* axis, double vmin, double vmax)
{
    ANN(axis);
    double raw[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    double total = 0.0;
    const uint32_t count = _axis_multiple_tick_values(
        axis->tick_policy.major_base, axis->tick_policy.major_offset, vmin, vmax, raw,
        DVZ_SCENE_MAX_AXIS_TICKS, &total);
    axis->tick_count = 0;
    if (count == 0)
    {
        // More locator values than the axis holds: refuse rather than clip.
        axis->tick_count = DVZ_AXIS_MAX_MAJOR_STATE + 1;
        _axis_format_commit_view(axis, vmin, vmax);
        return;
    }
    for (uint32_t i = 0; i < count; i++)
        if (_axis_in_view_close(vmin, vmax, raw[i]))
            axis->ticks[axis->tick_count++] = raw[i];
    _axis_format_commit_view(axis, vmin, vmax);
    if (axis->tick_count > 0)
    {
        axis->tick_lmin = axis->ticks[0];
        axis->tick_lmax = axis->ticks[axis->tick_count - 1];
        axis->tick_lstep = axis->tick_policy.major_base;
    }
}



/**
 * Compute major tick values for one axis (and the LogLocator minors of a log axis).
 *
 * @param axis the axis
 */
static void _axis_compute_major_ticks(DvzAxis* axis)
{
    ANN(axis);
    axis->tick_count = 0;
    axis->minor_tick_count = 0;
    if (axis->explicit_ticks_enabled)
    {
        axis->tick_count = axis->explicit_tick_count;
        for (uint32_t i = 0; i < axis->explicit_tick_count; i++)
            axis->ticks[i] = axis->explicit_ticks[i];
        axis->tick_lstep =
            axis->explicit_tick_count >= 2 ? fabs(axis->ticks[1] - axis->ticks[0]) : 0.0;
        axis->tick_cache_valid = false;
        return;
    }

    double min = 0.0;
    double max = 0.0;
    if (axis->tick_policy.major_locator == DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1)
    {
        // The committed readings are the only tick array; a refused view draws no tick.
        axis->tick_cache_valid = false;
        if (!_axis_visible_sorted_interval(axis, &min, &max))
        {
            (void)_axis_maxn_resolve(axis, NAN, NAN);
            return;
        }
        if (_axis_maxn_resolve(axis, min, max))
        {
            axis->tick_count = axis->maxn_count;
            for (uint32_t i = 0; i < axis->maxn_count; i++)
                axis->ticks[i] = axis->maxn_values[i];
            axis->tick_lmin = axis->ticks[0];
            axis->tick_lmax = axis->ticks[axis->tick_count - 1];
        }
        return;
    }
    if (axis->tick_policy.major_locator == DVZ_AXIS_MAJOR_LOCATOR_MULTIPLE_V1)
    {
        axis->tick_cache_valid = false;
        if (!_axis_visible_sorted_interval(axis, &min, &max))
        {
            _axis_format_commit_view(axis, NAN, NAN);
            axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_DOMAIN;
            axis->maxn_status = DVZ_AXIS_MAJOR_STATUS_REFUSED;
            axis->maxn_count = 0;
            axis->tick_count = 0;
            return;
        }
        _axis_compute_multiple_ticks(axis, min, max);
        return;
    }
    if (!_axis_visible_sorted_interval(axis, &min, &max))
    {
        if (axis->tick_policy.label_format != DVZ_AXIS_LABEL_FORMAT_DEFAULT)
        {
            _axis_format_commit_view(axis, NAN, NAN);
            axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_DOMAIN;
            axis->maxn_status = DVZ_AXIS_MAJOR_STATUS_REFUSED;
        }
        return;
    }

    float pixel_span = 0.0f;
    uint32_t target = _axis_target_tick_count(axis, &pixel_span);
    // Automatic ticks never use more intervals than fit the solved plot length.
    const uint32_t space = _axis_tick_space(axis);
    if (axis->datetime_format != NULL && axis->datetime_range_set)
    {
        if (space > 0 && target > space + 1)
            target = space + 1;
        _axis_compute_datetime_ticks(axis, min, max, target);
        return;
    }
    const DvzAxisScaleDesc* scale = _axis_tick_scale(axis);
    if (scale != NULL && scale->kind == DVZ_AXIS_SCALE_LOG)
    {
        _axis_compute_log_ticks(axis, min, max, scale->base);
        return;
    }
    if (scale != NULL && scale->kind == DVZ_AXIS_SCALE_SYMLOG)
    {
        _axis_compute_symlog_ticks(axis, min, max, scale);
        return;
    }

    // A cached step is kept while its density stays near the target and it fits the tick
    // space. A step raised by the tick space is recomputed instead, so it follows the plot length.
    const bool imposed = axis->tick_step_override > 0.0;
    const bool keep_lstep = !imposed && axis->tick_lstep > 0.0 && isfinite(axis->tick_lstep) &&
                            !axis->tick_step_capped &&
                            _axis_step_fits_space(max - min, axis->tick_lstep, space);
    double current_density = keep_lstep ? (max - min) / axis->tick_lstep + 1.0 : 0.0;
    if (!axis->dirty && axis->tick_cache_valid && keep_lstep && min >= axis->tick_covered_min &&
        max <= axis->tick_covered_max && current_density >= 0.5 * (double)target &&
        current_density <= 1.5 * (double)target)
    {
        _axis_fill_visible_ticks(axis, min, max, axis->tick_lstep);
        return;
    }

    double range = max - min;
    if (!isfinite(range) || range <= AXIS_EPS)
        return;
    double raw_step = range / (double)(target - 1);
    double step = _axis_nice_number(raw_step, true);
    if (keep_lstep)
    {
        current_density = range / axis->tick_lstep + 1.0;
        if (current_density >= 0.5 * (double)target && current_density <= 1.5 * (double)target)
            step = axis->tick_lstep;
    }
    // Like a capped step, an imposed one is chosen again for the next view.
    bool capped = imposed;
    if (imposed)
        step = axis->tick_step_override;
    else if (!_axis_step_fits_space(range, step, space))
    {
        step = _axis_space_step(min, max, space);
        capped = true;
    }
    if (!isfinite(step) || step <= AXIS_EPS)
        return;

    const double margin_steps = 4.0;
    double visible_lmin = floor(min / step) * step;
    double visible_lmax = ceil(max / step) * step;
    double lmin = visible_lmin - margin_steps * step;
    double lmax = visible_lmax + margin_steps * step;
    if (!isfinite(lmin) || !isfinite(lmax) || !(lmax >= lmin))
        return;
    axis->tick_lmin = lmin;
    axis->tick_lmax = lmax;
    axis->tick_lstep = step;
    axis->tick_step_capped = capped;
    axis->tick_covered_min = lmin;
    axis->tick_covered_max = lmax;
    axis->tick_cache_valid = true;
    _axis_fill_visible_ticks(axis, min, max, step);
}



/**
 * Sort a small array of doubles in place, ascending.
 *
 * @param values the values
 * @param count number of values
 */
static void _axis_sort_values(double* values, uint32_t count)
{
    ANN(values);
    for (uint32_t i = 1; i < count; i++)
    {
        double v = values[i];
        uint32_t j = i;
        for (; j > 0 && values[j - 1] > v; j--)
            values[j] = values[j - 1];
        values[j] = v;
    }
}



/**
 * Return the axis scale forward transform of a value (identity on linear axes).
 *
 * @param scale the axis scale, or NULL for linear
 * @param value data value
 * @return scaled value, NaN when outside the scale's domain
 */
static double _axis_minor_forward(const DvzAxisScaleDesc* scale, double value)
{
    return scale != NULL ? _axis_scale_forward(scale, value) : value;
}



/**
 * Keep the visible minor candidates that do not coincide with a major tick, ascending, up to the
 * axis capacity (Matplotlib `Axis.get_minorticklocs` and `_interval_contains_close`).
 *
 * @param axis the axis
 * @param scale the axis scale, or NULL for linear
 * @param vmin sorted visible minimum
 * @param vmax sorted visible maximum
 * @param candidates minor candidates, sorted in place
 * @param count number of candidates
 * @param majors major locator output
 * @param major_count number of majors
 */
static uint32_t _axis_push_minor_ticks(
    DvzAxis* axis, const DvzAxisScaleDesc* scale, double vmin, double vmax, double* candidates,
    uint32_t count, const double* majors, uint32_t major_count)
{
    ANN(axis);
    _axis_sort_values(candidates, count);
    double lo = _axis_minor_forward(scale, vmin);
    double hi = _axis_minor_forward(scale, vmax);
    if (!isfinite(lo) || !isfinite(hi))
        return 0;
    if (hi < lo)
    {
        double tmp = lo;
        lo = hi;
        hi = tmp;
    }
    const double overlap = (hi - lo) * 1e-5;
    const double inside = (hi - lo) * 1e-10;
    uint32_t requested = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        // Matplotlib draws coincident minors on top of each other: one tick per location.
        if (i > 0 && candidates[i] == candidates[i - 1])
            continue;
        double f = _axis_minor_forward(scale, candidates[i]);
        if (!isfinite(f) || f < lo - inside || f > hi + inside)
            continue;
        bool coincident = false;
        for (uint32_t j = 0; j < major_count && !coincident; j++)
        {
            double fm = _axis_minor_forward(scale, majors[j]);
            coincident = isfinite(fm) && fabs(f - fm) <= overlap;
        }
        if (coincident)
            continue;
        requested++;
        _axis_tick_push(
            axis->minor_ticks, &axis->minor_tick_count, DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS,
            candidates[i]);
    }
    return requested;
}



/**
 * Record the minor tick status: all visible minors are drawn, or none on overflow.
 *
 * Matplotlib has no minor tick cap, so a view that needs more than the axis capacity is
 * unsupported: drawing a partial (one-sided) subset would misrepresent the source, and thinning
 * would change its density. The overflow is logged once each time the axis enters it.
 *
 * @param axis the axis
 * @param requested distinct visible minors the locator places in the view
 */
static void _axis_minor_finish(DvzAxis* axis, uint32_t requested)
{
    ANN(axis);
    axis->minor_requested = requested;
    if (requested <= DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS)
    {
        axis->minor_status = DVZ_AXIS_MINOR_STATUS_OK;
        axis->minor_overflow_logged = false;
        return;
    }
    axis->minor_status = DVZ_AXIS_MINOR_STATUS_OVERFLOW;
    axis->minor_tick_count = 0;
    if (!axis->minor_overflow_logged)
    {
        log_warn(
            "axis minor ticks: the view needs %u minor ticks, more than the %u supported; no "
            "minor ticks are drawn on this axis for this view",
            requested, (uint32_t)DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS);
        axis->minor_overflow_logged = true;
    }
}



/**
 * Return whether a value is within numpy.isclose's default tolerance of a reference.
 *
 * @param value the value
 * @param reference the reference
 * @return whether |value - reference| <= 1e-8 + 1e-5 |reference|
 */
static bool _axis_np_isclose(double value, double reference)
{
    return fabs(value - reference) <= 1e-8 + 1e-5 * fabs(reference);
}



/**
 * Compute Matplotlib 3.11 `AutoMinorLocator` candidates on a linear axis.
 *
 * Majors are sorted and deduplicated; the step between the first two sets the minor step, and
 * minors run from the first major across the whole visible range. The lattice follows
 * `numpy.arange(tmin, tmax)` on the integers returned by Python's `round()`, as exact int64
 * indices. Indices beyond int64, where Matplotlib's own locator raises or exceeds its MAXTICKS
 * warning, are reported as an overflow.
 *
 * @param axis the axis
 * @param vmin sorted visible minimum
 * @param vmax sorted visible maximum
 * @param out output candidates
 * @param capacity output capacity
 * @param[out] out_lattice lattice positions in the view when they exceed `capacity` or int64
 *     (saturated at UINT32_MAX), 0 otherwise
 * @return number of candidates, 0 when the lattice exceeds `capacity`
 */
static uint32_t _axis_auto_minor_linear(
    const DvzAxis* axis, double vmin, double vmax, double* out, uint32_t capacity,
    uint32_t* out_lattice)
{
    ANN(axis);
    ANN(out);
    ANN(out_lattice);
    *out_lattice = 0;
    double majors[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    uint32_t n = 0;
    for (uint32_t i = 0; i < axis->tick_count; i++)
        if (isfinite(axis->ticks[i]))
            majors[n++] = axis->ticks[i];
    _axis_sort_values(majors, n);
    uint32_t unique = 0;
    for (uint32_t i = 0; i < n; i++)
        if (unique == 0 || majors[i] != majors[unique - 1])
            majors[unique++] = majors[i];
    if (unique < 2)
        return 0;
    const double major_step = majors[1] - majors[0];
    uint32_t ndivs = axis->tick_policy.minor_ndivs;
    if (ndivs == 0)
    {
        // Python's `x % 1` is in [0, 1) for negative logarithms too.
        double r = fmod(log10(major_step), 1.0);
        if (r < 0.0)
            r += 1.0;
        double mantissa = pow(10.0, r);
        ndivs = (_axis_np_isclose(mantissa, 1.0) || _axis_np_isclose(mantissa, 2.5) ||
                 _axis_np_isclose(mantissa, 5.0) || _axis_np_isclose(mantissa, 10.0))
                    ? 5
                    : 4;
    }
    const double minor_step = major_step / (double)ndivs;
    const double t0 = majors[0];
    if (!(minor_step > 0.0) || !isfinite(minor_step))
        return 0;
    // Python's round() rounds half to even, like rint() in the default rounding mode.
    double kmin = rint((vmin - t0) / minor_step);
    double kmax = rint((vmax - t0) / minor_step) + 1.0;
    if (!isfinite(kmin) || !isfinite(kmax) || !(kmax > kmin))
        return 0;
    // int64 holds every integer in [-2^63, 2^63).
    const double int64_limit = 9223372036854775808.0;
    const double positions = kmax - kmin;
    if (!(kmin >= -int64_limit && kmax < int64_limit))
    {
        *out_lattice = UINT32_MAX;
        return 0;
    }
    if (positions > (double)capacity)
    {
        *out_lattice = positions >= (double)UINT32_MAX ? UINT32_MAX : (uint32_t)positions;
        return 0;
    }
    const uint32_t count = (uint32_t)positions;
    const int64_t k0 = (int64_t)kmin;
    for (uint32_t i = 0; i < count; i++)
        out[i] = (double)(k0 + (int64_t)i) * minor_step + t0;
    return count;
}



/**
 * Compute `MultipleLocator(minor_base)` minors on a MULTIPLE_V1 axis, as Matplotlib draws them.
 *
 * Minors coinciding with a major locator value (unfiltered `tick_values`, as
 * `Axis.get_minorticklocs` uses) within 1e-5 of the view span are removed, then the rest are
 * kept inside the view. A refused major view draws no minor either.
 *
 * @param axis the axis
 */
static void _axis_compute_multiple_minor_ticks(DvzAxis* axis)
{
    ANN(axis);
    axis->minor_ticks_resolved = true;
    axis->minor_tick_count = 0;
    axis->minor_status = DVZ_AXIS_MINOR_STATUS_OK;
    axis->minor_requested = 0;
    double vmin = 0.0, vmax = 0.0;
    if (axis->maxn_status != DVZ_AXIS_MAJOR_STATUS_OK ||
        !_axis_visible_sorted_interval(axis, &vmin, &vmax))
        return;
    double majors[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    double total = 0.0;
    const uint32_t major_count = _axis_multiple_tick_values(
        axis->tick_policy.major_base, axis->tick_policy.major_offset, vmin, vmax, majors,
        DVZ_SCENE_MAX_AXIS_TICKS, &total);
    double candidates[AXIS_MINOR_CANDIDATES] = {0};
    const uint32_t capacity = (uint32_t)(sizeof(candidates) / sizeof(candidates[0]));
    const uint32_t count = _axis_multiple_tick_values(
        axis->tick_policy.minor_base, 0.0, vmin, vmax, candidates, capacity, &total);
    if (count == 0)
    {
        _axis_minor_finish(
            axis, total >= (double)UINT32_MAX ? UINT32_MAX : (uint32_t)fmax(total, 0.0));
        return;
    }
    _axis_minor_finish(
        axis,
        _axis_push_minor_ticks(axis, NULL, vmin, vmax, candidates, count, majors, major_count));
}



/**
 * Resolve the minor ticks of one axis after its majors.
 *
 * Fixed minors win on every scale. The AUTO locator gives `AutoMinorLocator` minors on linear
 * axes and `SymmetricalLogLocator(subs)` minors on symlog axes; log axes keep the `LogLocator`
 * minors computed with their majors. SUBDIVIDE leaves linear axes to subdivide at draw time.
 *
 * @param axis the axis
 */
static void _axis_compute_minor_ticks(DvzAxis* axis)
{
    ANN(axis);
    const DvzAxisScaleDesc* scale = _axis_tick_scale(axis);
    const bool datetime = axis->datetime_format != NULL && axis->datetime_range_set;
    const bool fixed = axis->explicit_minor_enabled;
    const bool use_auto =
        axis->tick_policy.minor_locator == DVZ_AXIS_MINOR_LOCATOR_AUTO && !datetime;
    if (axis->tick_policy.minor_locator == DVZ_AXIS_MINOR_LOCATOR_MULTIPLE && !fixed)
    {
        _axis_compute_multiple_minor_ticks(axis);
        return;
    }
    const bool is_log = scale != NULL && scale->kind == DVZ_AXIS_SCALE_LOG;
    const bool is_symlog = scale != NULL && scale->kind == DVZ_AXIS_SCALE_SYMLOG;
    if (!fixed && (!use_auto || is_log))
    {
        // Log axes keep their LogLocator minors, symlog axes draw none, and linear axes
        // subdivide their major intervals when drawn.
        axis->minor_ticks_resolved = scale != NULL;
        _axis_minor_finish(axis, is_log ? axis->minor_requested : 0);
        return;
    }
    axis->minor_ticks_resolved = true;
    axis->minor_tick_count = 0;
    axis->minor_status = DVZ_AXIS_MINOR_STATUS_OK;
    axis->minor_requested = 0;
    double vmin = 0.0, vmax = 0.0;
    if (!_axis_visible_sorted_interval(axis, &vmin, &vmax))
        return;

    double candidates[AXIS_MINOR_CANDIDATES] = {0};
    const uint32_t capacity = (uint32_t)(sizeof(candidates) / sizeof(candidates[0]));
    uint32_t count = 0;
    const double* majors = axis->ticks;
    uint32_t major_count = axis->tick_count;
    double decades[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    if (fixed)
    {
        for (uint32_t i = 0; i < axis->explicit_minor_count; i++)
            candidates[count++] = axis->explicit_minor_ticks[i];
    }
    else if (is_symlog)
    {
        bool linear_only = false;
        uint32_t decade_count = _axis_symlog_locator_values(
            vmin, vmax, scale, decades, DVZ_SCENE_MAX_AXIS_TICKS, &linear_only);
        // Automatic majors come from the same locator before view filtering.
        if (!axis->explicit_ticks_enabled)
        {
            majors = decades;
            major_count = decade_count;
        }
        const double default_subs[1] = {1.0};
        const double* subs =
            axis->tick_policy.minor_sub_count > 0 ? axis->tick_policy.minor_subs : default_subs;
        const uint32_t sub_count =
            axis->tick_policy.minor_sub_count > 0 ? axis->tick_policy.minor_sub_count : 1;
        // Matplotlib applies subs to decades only; the linear-only view keeps vmin, 0, vmax.
        const bool use_subs = !linear_only && !(sub_count == 1 && subs[0] == 1.0);
        for (uint32_t i = 0; i < decade_count; i++)
        {
            if (!use_subs || decades[i] == 0.0)
            {
                _axis_tick_push(candidates, &count, capacity, decades[i]);
                continue;
            }
            for (uint32_t j = 0; j < sub_count; j++)
                _axis_tick_push(candidates, &count, capacity, subs[j] * decades[i]);
        }
    }
    else if (scale == NULL)
    {
        uint32_t lattice = 0;
        count = _axis_auto_minor_linear(axis, vmin, vmax, candidates, capacity, &lattice);
        if (lattice > 0)
        {
            // More lattice positions than candidates: at most the majors and the two edge
            // positions are not minors, so the view overflows the visible minor capacity.
            _axis_minor_finish(axis, lattice);
            return;
        }
    }
    _axis_minor_finish(
        axis,
        _axis_push_minor_ticks(axis, scale, vmin, vmax, candidates, count, majors, major_count));
}



/**
 * Compute major and minor tick values for one axis, with its default or imposed step.
 *
 * @param axis the axis
 */
static void _axis_compute_ticks_once(DvzAxis* axis)
{
    ANN(axis);
    axis->minor_ticks_resolved = false;
    axis->minor_requested = 0;
    if (axis->calendar_enabled)
    {
        _axis_calendar_compute(axis);
        // Calendar authority disables minors, including any previous overflow episode.
        axis->minor_status = DVZ_AXIS_MINOR_STATUS_OK;
        axis->minor_overflow_logged = false;
        axis->minor_ticks_resolved = true;
        axis->minor_tick_count = 0;
        return;
    }
    _axis_compute_major_ticks(axis);
    if (axis->tick_policy.major_locator == DVZ_AXIS_MAJOR_LOCATOR_NICE &&
        axis->tick_policy.label_format != DVZ_AXIS_LABEL_FORMAT_DEFAULT &&
        !axis->explicit_ticks_enabled)
    {
        // Formatted NICE ticks: commit the ticks drawn in the view, as Matplotlib draws them.
        double vmin = 0.0, vmax = 0.0;
        if (_axis_visible_sorted_interval(axis, &vmin, &vmax))
        {
            uint32_t kept = 0;
            for (uint32_t i = 0; i < axis->tick_count; i++)
                if (_axis_in_view_close(vmin, vmax, axis->ticks[i]))
                    axis->ticks[kept++] = axis->ticks[i];
            axis->tick_count = kept;
            _axis_format_commit_view(axis, vmin, vmax);
        }
    }
    _axis_compute_minor_ticks(axis);
}



/**
 * Return a neighbour of one tick step in the ladder 1, 2, 2.5, 5 times a power of ten.
 *
 * @param step the tick step, positive and finite
 * @param shift ladder positions to move, positive for coarser steps
 * @return the neighbouring step
 */
static double _axis_ladder_step(double step, int32_t shift)
{
    static const double ladder[4] = {1.0, 2.0, 2.5, 5.0};
    double exponent = floor(log10(step) + 1e-9);
    const double mantissa = step / pow(10.0, exponent);
    int32_t k = 0;
    for (int32_t i = 1; i < 4; i++)
        if (fabs(ladder[i] - mantissa) < fabs(ladder[k] - mantissa))
            k = i;
    k += shift;
    for (; k < 0; k += 4)
        exponent -= 1.0;
    for (; k >= 4; k -= 4)
        exponent += 1.0;
    return ladder[k] * pow(10.0, exponent);
}



/**
 * Compute major and minor tick values for one axis.
 *
 * While navigation holds the bands of an aligned grid, automatic linear ticks whose labels
 * outgrow them take the nearest ladder step that fits: one step finer (0.2 for 0.25), then
 * coarser ones, within the tick space of the plot. Labels keep their full precision. If no step
 * with two visible ticks fits, the default ticks stay and the bands grow.
 *
 * @param axis the axis
 */
void _axis_compute_ticks(DvzAxis* axis)
{
    ANN(axis);
    _axis_compute_ticks_once(axis);
    double min = 0.0;
    double max = 0.0;
    if (axis->panel == NULL || !axis->panel->align_budget_valid || axis->explicit_ticks_enabled ||
        axis->calendar_enabled || axis->secondary_invalid ||
        axis->tick_policy.major_locator != DVZ_AXIS_MAJOR_LOCATOR_NICE ||
        (axis->datetime_format != NULL && axis->datetime_range_set) ||
        _axis_tick_scale(axis) != NULL || axis->tick_count == 0 || !(axis->tick_lstep > 0.0) ||
        !_axis_visible_sorted_interval(axis, &min, &max) ||
        _axis_tick_labels_fit(axis, false))
        return;

    const double step = axis->tick_lstep;
    const uint32_t space = _axis_tick_space(axis);
    const bool capped = axis->tick_step_capped;
    bool fits = false;
    for (int32_t shift = -1; !fits; shift += shift < 0 ? 2 : 1)
    {
        const double next = _axis_ladder_step(step, shift);
        if (shift > 0 && _axis_step_visible_count(min, max, next) < 2.0)
            break;
        if (!_axis_step_allowed(min, max, next, space))
            continue;
        axis->tick_step_override = next;
        _axis_compute_ticks_once(axis);
        fits = _axis_tick_labels_fit(axis, true);
    }
    if (!fits)
    {
        axis->tick_step_override = step;
        _axis_compute_ticks_once(axis);
        axis->tick_step_capped = capped;
    }
    axis->tick_step_override = 0.0;
}
