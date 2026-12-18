/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene axis label planning                                                                    */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_scene.h"
#include "axis_internal.h"
#include "axis_labels_internal.h"
#include "core/axis_scale_internal.h"
#include "core/units_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define AXIS_OFFSET_THRESHOLD 10000.0



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return the decimals that write the multiples of one step, two digits past its leading one.
 *
 * @param step the tick step
 * @return decimal places in [0, 12], before trailing zeros are trimmed
 */
static uint32_t _axis_decimal_places(double step)
{
    if (!isfinite(step) || step <= 0.0)
        return 6;
    const double decimals = 2.0 - floor(log10(step));
    return (uint32_t)fmin(fmax(decimals, 0.0), 12.0);
}



/**
 * Return the smallest nonzero gap between consecutive ticks.
 *
 * @param ticks tick values
 * @param count number of ticks
 * @param fallback value returned without two distinct finite ticks
 * @return the gap
 */
static double _axis_min_gap(const double* ticks, uint32_t count, double fallback)
{
    ANN(ticks);
    double gap = INFINITY;
    for (uint32_t i = 1; i < count; i++)
    {
        const double next = fabs(ticks[i] - ticks[i - 1]);
        if (next > 0.0 && next < gap)
            gap = next;
    }
    return isfinite(gap) ? gap : fallback;
}


static void _axis_trim_decimal(char* text)
{
    ANN(text);
    char* dot = strchr(text, '.');
    if (dot == NULL)
        return;
    char* end = text + strlen(text);
    while (end > dot + 1 && end[-1] == '0')
    {
        end--;
        *end = '\0';
    }
    if (end > dot && end[-1] == '.')
        end[-1] = '\0';
}


static void _axis_format_compact_number(double value, double step, char* out, uint32_t out_size)
{
    ANN(out);
    if (out_size == 0)
        return;
    if (!isfinite(value))
    {
        dvz_snprintf(out, out_size, "%.6g", value);
        return;
    }
    if (isfinite(step) && step > 0.0 && fabs(value) < 0.5 * step * 1e-9)
        value = 0.0;
    uint32_t decimals = _axis_decimal_places(fabs(step));
    if (decimals == 0)
        dvz_snprintf(out, out_size, "%.0f", value);
    else
    {
        dvz_snprintf(out, out_size, "%.*f", (int)decimals, value);
        _axis_trim_decimal(out);
    }
}


/**
 * Format one tick value with `%.6g`, or with the fewest more digits that keep it within a
 * thousandth of the step.
 *
 * @param value tick value
 * @param step tick step, or 0 when unknown
 * @param out output buffer
 * @param out_size output buffer size
 */
static void _axis_format_numeric_tick(double value, double step, char* out, uint32_t out_size)
{
    ANN(out);
    if (out_size == 0)
        return;
    const bool has_step = isfinite(step) && step > 0.0;
    if (has_step && fabs(value) < 0.5 * step * 1e-9)
        value = 0.0;
    for (int precision = 6; precision <= 15; precision++)
    {
        dvz_snprintf(out, out_size, "%.*g", precision, value);
        if (!has_step || !isfinite(value) || fabs(strtod(out, NULL) - value) <= 1e-3 * step)
            break;
    }
}


static bool _axis_numeric_offset(
    const double* ticks, uint32_t tick_count, double visible_min, double visible_max,
    double* out_offset)
{
    ANN(out_offset);
    if (ticks == NULL || tick_count < 2 || !isfinite(visible_min) || !isfinite(visible_max) ||
        !(visible_max > visible_min))
        return false;
    double range = visible_max - visible_min;
    double center = 0.5 * (visible_min + visible_max);
    if (!isfinite(range) || range <= 0.0 || !isfinite(center) ||
        fabs(center) < AXIS_OFFSET_THRESHOLD * range)
        return false;

    double offset = ticks[0];
    if (!isfinite(offset) || fabs(offset) <= AXIS_EPS)
        return false;
    *out_offset = offset;
    return true;
}


/**
 * Format a decade label like Matplotlib's LogFormatterSciNotation, in Unicode (U-05).
 *
 * The base is written with `%d` when integral, then the exponent `round(log_base|value|)` in
 * superscript digits with U+207B as its minus: `10⁻³`, `10⁰`, `2⁵`, `-10²`. This matches
 * `gsp.protocol.ticks.log_tick_label`, so imported and regenerated labels look the same.
 *
 * @param value tick value (non-zero)
 * @param base log base
 * @param out output buffer
 * @param out_size output buffer size
 */
void _axis_format_log_label(double value, double base, char* out, uint32_t out_size)
{
    ANN(out);
    if (out_size == 0)
        return;
    static const char* const superscripts[10] = {
        "⁰", "¹", "²", "³", "⁴",
        "⁵", "⁶", "⁷", "⁸", "⁹",
    };
    double magnitude = fabs(value);
    double exponent_f = base == 10.0  ? log10(magnitude)
                        : base == 2.0 ? log2(magnitude)
                                      : log(magnitude) / log(base);
    if (!isfinite(exponent_f))
    {
        _axis_format_numeric_tick(value, 0.0, out, out_size);
        return;
    }
    long long exponent = llround(exponent_f);
    char base_text[32] = {0};
    if (base == floor(base) && fabs(base) < 1e15)
        (void)snprintf(base_text, sizeof(base_text), "%lld", (long long)base);
    else
    {
        // Shortest round-trip text, like Python's str(float).
        for (int precision = 1; precision <= 17; precision++)
        {
            (void)snprintf(base_text, sizeof(base_text), "%.*g", precision, base);
            if (strtod(base_text, NULL) == base)
                break;
        }
    }
    char digits[32] = {0};
    (void)snprintf(digits, sizeof(digits), "%lld", exponent < 0 ? -exponent : exponent);
    // Sign, base (at most 31 bytes), U+207B and at most 20 three-byte digits fit in 128 bytes.
    char text[128] = {0};
    if (value < 0.0)
        strcat(text, "-");
    strcat(text, base_text);
    if (exponent < 0)
        strcat(text, "\xe2\x81\xbb"); // U+207B in UTF-8, independent of the MSVC code page.
    for (const char* d = digits; *d >= '0' && *d <= '9'; d++)
        strcat(text, superscripts[*d - '0']);
    dvz_strlcpy(out, text, out_size);
}



/**
 * Write the base of a log or symlog scale like Matplotlib: `%d` when integral, else the shortest
 * round-trip text.
 *
 * @param base log base
 * @param out output buffer
 * @param out_size output buffer size
 */
static void _axis_format_log_base(double base, char* out, uint32_t out_size)
{
    ANN(out);
    if (base == floor(base) && fabs(base) < 1e15)
    {
        (void)snprintf(out, out_size, "%lld", (long long)base);
        return;
    }
    for (int precision = 1; precision <= 17; precision++)
    {
        (void)snprintf(out, out_size, "%.*g", precision, base);
        if (strtod(out, NULL) == base)
            break;
    }
}



/**
 * Format a non-decade tick like Matplotlib's LogFormatterSciNotation, in Unicode.
 *
 * The value is written `c×b^e` with `e = floor(log_b |x|)` and `c = b^(log_b |x| - e)`, rounded
 * to an integer when within 1e-10 and otherwise printed with `%g`: `1.5×10⁰`, `-5×10⁻¹`.
 *
 * @param value tick value (non-zero)
 * @param base log base
 * @param out output buffer
 * @param out_size output buffer size
 */
static void _axis_format_log_non_decade(double value, double base, char* out, uint32_t out_size)
{
    ANN(out);
    static const char* const superscripts[10] = {
        "⁰", "¹", "²", "³", "⁴",
        "⁵", "⁶", "⁷", "⁸", "⁹",
    };
    double fx = log(fabs(value)) / log(base);
    if (!isfinite(fx))
    {
        _axis_format_numeric_tick(value, 0.0, out, out_size);
        return;
    }
    double exponent = floor(fx);
    double coeff = pow(base, fx - exponent);
    if (fabs(coeff - round(coeff)) < 1e-10)
        coeff = round(coeff);
    char coeff_text[32] = {0};
    (void)snprintf(coeff_text, sizeof(coeff_text), "%g", coeff);
    char base_text[32] = {0};
    _axis_format_log_base(base, base_text, sizeof(base_text));
    long long e = (long long)exponent;
    char digits[32] = {0};
    (void)snprintf(digits, sizeof(digits), "%lld", e < 0 ? -e : e);
    char text[160] = {0};
    if (value < 0.0)
        strcat(text, "-");
    strcat(text, coeff_text);
    strcat(text, "×");
    strcat(text, base_text);
    if (e < 0)
        strcat(text, "⁻");
    for (const char* d = digits; *d >= '0' && *d <= '9'; d++)
        strcat(text, superscripts[*d - '0']);
    dvz_strlcpy(out, text, out_size);
}



static void _axis_format_tick_label(
    const DvzAxis* axis, double value, double step, double visible_min, double visible_max,
    char* out, uint32_t out_size)
{
    ANN(axis);
    ANN(out);
    if (out_size == 0)
        return;
    if (axis->datetime_format != NULL && axis->datetime_range_set)
    {
        DvzTimestamp timestamp = _scene_datetime_data_to_timestamp(axis, value);
        if (_scene_datetime_format(
                axis->datetime_format, timestamp, axis->datetime_tick_interval, out, out_size))
            return;
    }
    if (axis->units != NULL)
    {
        DvzUnitFormatContext context = {
            .mode = DVZ_UNIT_DISPLAY_AXIS_STABLE,
            .has_axis_range = true,
            .axis_data_min = visible_min,
            .axis_data_max = visible_max,
        };
        if (_scene_units_format(axis->units, value, &context, out, out_size))
            return;
    }
    const DvzAxisScaleDesc* scale = _axis_tick_scale(axis);
    if (scale != NULL && value != 0.0 && isfinite(value))
    {
        // Decades get the superscript label of GSP log_tick_label; any other value, such as
        // an explicit tick at 2 or 50, is a plain number like GSP's explicit tick labels.
        double e = log(fabs(value)) / log(scale->base);
        if (fabs(e - round(e)) < 1e-9)
        {
            _axis_format_log_label(value, scale->base, out, out_size);
            return;
        }
        // Automatic symlog majors that are not decades (vmin and vmax of a linear-only view)
        // get LogFormatterSciNotation's non-decade form.
        if (scale->kind == DVZ_AXIS_SCALE_SYMLOG && !axis->explicit_ticks_enabled)
        {
            _axis_format_log_non_decade(value, scale->base, out, out_size);
            return;
        }
    }
    _axis_format_numeric_tick(value, step, out, out_size);
}


static bool _axis_label_plan_datetime(
    const DvzAxis* axis, const double* ticks, uint32_t tick_count, double visible_min,
    double visible_max, DvzAxisLabelPlan* out)
{
    ANN(axis);
    ANN(ticks);
    ANN(out);
    if (axis->datetime_format == NULL || !axis->datetime_range_set ||
        axis->datetime_tick_interval >= DVZ_TIME_INTERVAL_DAY || tick_count < 2)
        return false;

    for (uint32_t i = 0; i < tick_count; i++)
    {
        DvzTimestamp timestamp = _scene_datetime_data_to_timestamp(axis, ticks[i]);
        if (!_scene_datetime_format(
                axis->datetime_format, timestamp, axis->datetime_tick_interval,
                out->tick_labels[i], sizeof(out->tick_labels[i])))
            return false;
    }

    DvzTimestamp t0 = _scene_datetime_data_to_timestamp(axis, visible_min);
    DvzTimestamp t1 = _scene_datetime_data_to_timestamp(axis, visible_max);
    if (t1 < t0)
    {
        DvzTimestamp tmp = t0;
        t0 = t1;
        t1 = tmp;
    }
    char context0[DVZ_SCENE_LABEL_SIZE] = {0};
    char context1[DVZ_SCENE_LABEL_SIZE] = {0};
    if (!_scene_datetime_format(
            axis->datetime_format, t0, DVZ_TIME_INTERVAL_DAY, context0, sizeof(context0)) ||
        !_scene_datetime_format(
            axis->datetime_format, t1, DVZ_TIME_INTERVAL_DAY, context1, sizeof(context1)))
        return false;

    out->has_offset_label = true;
    if (strcmp(context0, context1) == 0)
        dvz_strlcpy(out->offset_label, context0, sizeof(out->offset_label));
    else
        dvz_snprintf(
            out->offset_label, sizeof(out->offset_label), "%s - %s", context0, context1);
    return true;
}


static bool _axis_label_plan_numeric_offset(
    const DvzAxis* axis, const double* ticks, uint32_t tick_count, double visible_min,
    double visible_max, DvzAxisLabelPlan* out)
{
    ANN(axis);
    ANN(ticks);
    ANN(out);
    // Log ticks span decades: an additive offset label never applies.
    if (_axis_tick_scale(axis) != NULL)
        return false;
    double offset = 0.0;
    if (!_axis_numeric_offset(ticks, tick_count, visible_min, visible_max, &offset))
        return false;

    const double step = _axis_min_gap(ticks, tick_count, axis->tick_lstep);
    if (axis->units != NULL)
    {
        DvzUnitFormatContext offset_context = {
            .mode = DVZ_UNIT_DISPLAY_AXIS_STABLE,
            .has_axis_range = true,
            .axis_data_min = visible_min,
            .axis_data_max = visible_max,
        };
        char offset_units[DVZ_SCENE_LABEL_SIZE] = {0};
        if (!_scene_units_format(
                axis->units, offset, &offset_context, offset_units, sizeof(offset_units)))
            return false;
        // Matplotlib prefixes "+" only to a positive offset; a negative one keeps its own sign.
        dvz_snprintf(
            out->offset_label, sizeof(out->offset_label), offset < 0.0 ? "%s" : "+%s",
            offset_units);

        double residual_min = visible_min - offset;
        double residual_max = visible_max - offset;
        DvzUnitFormatContext residual_context = {
            .mode = DVZ_UNIT_DISPLAY_AXIS_STABLE,
            .has_axis_range = true,
            .axis_data_min = residual_min,
            .axis_data_max = residual_max,
        };
        for (uint32_t i = 0; i < tick_count; i++)
        {
            if (!_scene_units_format(
                    axis->units, ticks[i] - offset, &residual_context, out->tick_labels[i],
                    sizeof(out->tick_labels[i])))
                return false;
        }
    }
    else
    {
        char offset_text[DVZ_SCENE_LABEL_SIZE] = {0};
        _axis_format_compact_number(offset, step, offset_text, sizeof(offset_text));
        dvz_snprintf(
            out->offset_label, sizeof(out->offset_label), offset < 0.0 ? "%s" : "+%s",
            offset_text);
        for (uint32_t i = 0; i < tick_count; i++)
            _axis_format_compact_number(
                ticks[i] - offset, step, out->tick_labels[i], sizeof(out->tick_labels[i]));
    }
    out->has_offset_label = true;
    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _axis_label_plan(
    const DvzAxis* axis, const double* ticks, uint32_t tick_count, double visible_min,
    double visible_max, DvzAxisLabelPlan* out)
{
    if (axis == NULL || ticks == NULL || out == NULL || tick_count > DVZ_SCENE_MAX_AXIS_TICKS)
        return false;
    memset(out, 0, sizeof(*out));
    out->tick_count = tick_count;
    if (tick_count == 0)
        return true;

    if (axis->calendar_enabled)
    {
        if (!axis->calendar_valid)
            return false;
        const DvzCalendarReadings* readings = &axis->calendar_readings;
        for (uint32_t i = 0; i < tick_count; i++)
        {
            bool found = false;
            for (uint32_t j = 0; j < readings->count; j++)
                if (ticks[i] == readings->positions[j] - axis->calendar_input.coordinate_origin)
                {
                    memcpy(out->tick_labels[i], readings->labels[j], DVZ_CALENDAR_TEXT_SIZE);
                    found = true;
                    break;
                }
            if (!found)
                return false;
        }
        memcpy(out->offset_label, readings->offset, DVZ_CALENDAR_TEXT_SIZE);
        out->has_offset_label = readings->offset[0] != 0;
        return true;
    }
    if (_axis_committed_mode(axis))
    {
        // Labels come only from the committed readings (MAXN_INTEGER_V1, MULTIPLE_V1 or a
        // label format), by exact location; no offset text.
        if (axis->maxn_status != DVZ_AXIS_MAJOR_STATUS_OK)
            return false;
        for (uint32_t i = 0; i < tick_count; i++)
        {
            bool found = false;
            for (uint32_t j = 0; j < axis->maxn_count; j++)
                if (ticks[i] == axis->maxn_values[j])
                {
                    _Static_assert(
                        DVZ_AXIS_MAJOR_LABEL_SIZE <= sizeof(out->tick_labels[0]),
                        "MAXN labels fit the label plan");
                    memcpy(out->tick_labels[i], axis->maxn_labels[j], DVZ_AXIS_MAJOR_LABEL_SIZE);
                    found = true;
                    break;
                }
            if (!found)
                return false;
        }
        return true;
    }
    double range_min = fmin(visible_min, visible_max);
    double range_max = fmax(visible_min, visible_max);
    if (_axis_label_plan_datetime(axis, ticks, tick_count, range_min, range_max, out))
        return true;
    if (_axis_label_plan_numeric_offset(axis, ticks, tick_count, range_min, range_max, out))
        return true;

    const double step = _axis_min_gap(ticks, tick_count, axis->tick_lstep);
    for (uint32_t i = 0; i < tick_count; i++)
    {
        _axis_format_tick_label(
            axis, ticks[i], step, range_min, range_max, out->tick_labels[i],
            sizeof(out->tick_labels[i]));
    }
    return true;
}
