/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */
#include "_assertions.h"
#include "axis_internal.h"
#include <string.h>

/* Resolve actual primary data limits, preserving the immutable source descriptor/epoch.
 * Layout supplies its frame range; public reads resolve the current controller directly. */
static DvzResult _axis_calendar_resolve(
    const DvzAxis* axis, const DvzCalendarTickSpec* spec, const DvzCalendarResolverInput* source,
    bool measured, DvzCalendarReadings* out)
{
    if (!axis || axis->role != 0 || !axis->panel || _axis_tick_scale(axis) != NULL ||
        axis->datetime_format || axis->units || axis->explicit_ticks_enabled ||
        axis->explicit_minor_enabled)
        return DVZ_CALENDAR_UNSUPPORTED;
    DvzCalendarResolverInput input = *source;
    double a = 0, b = 0;
    if (measured && axis->measure_visible_valid)
    {
        a = axis->measure_visible[0];
        b = axis->measure_visible[1];
    }
    else if (!_axis_visible_domain(axis, &a, &b))
        return DVZ_CALENDAR_UNSUPPORTED;
    input.view_limits[0] = a + source->coordinate_origin;
    input.view_limits[1] = b + source->coordinate_origin;
    DvzRect plot = {0};
    if (!dvz_panel_plot_rect_px(axis->panel, &plot))
        return DVZ_CALENDAR_UNSUPPORTED;
    input.pixel_extent = axis->dim == DVZ_DIM_X ? plot.width : plot.height;
    /* User scale is the scene's source-DPI scale; device scale changes physical pixels only. */
    if (axis->panel->figure)
        input.dpi = source->dpi * _scene_scale_or_one(axis->panel->figure->user_scale);
    DvzCalendarReadings candidate = {0};
    DvzResult status = dvz_calendar_resolve(spec, &input, &candidate);
    if (status != DVZ_OK)
        return status;
    double previous = 0;
    for (uint32_t i = 0; i < candidate.count; i++)
    {
        double tick = candidate.positions[i] - source->coordinate_origin;
        if (!isfinite(tick) || (i && tick <= previous) ||
            tick + source->coordinate_origin != candidate.positions[i])
            return DVZ_CALENDAR_UNSUPPORTED;
        previous = tick;
    }
    *out = candidate;
    return DVZ_OK;
}

DvzResult dvz_axis_set_calendar(
    DvzAxis* axis, const DvzCalendarTickSpec* spec, const DvzCalendarResolverInput* input)
{
    if (!axis)
        return DVZ_CALENDAR_INVALID;
    if (!spec)
    {
        axis->calendar_enabled = axis->calendar_valid = false;
        memset(&axis->calendar_spec, 0, sizeof(axis->calendar_spec));
        memset(&axis->calendar_input, 0, sizeof(axis->calendar_input));
        memset(&axis->calendar_readings, 0, sizeof(axis->calendar_readings));
        axis->calendar_status = DVZ_CALENDAR_UNSUPPORTED;
        axis->tick_cache_valid = false;
        _axis_mark_dirty(axis);
        return DVZ_OK;
    }
    if (!input)
        return DVZ_CALENDAR_INVALID;
    if (axis->calendar_enabled && (input->revision < axis->calendar_input.revision ||
                                   (input->revision == axis->calendar_input.revision &&
                                    (memcmp(spec, &axis->calendar_spec, sizeof(*spec)) ||
                                     memcmp(input, &axis->calendar_input, sizeof(*input))))))
        return DVZ_CALENDAR_INVALID;
    DvzCalendarReadings candidate = {0};
    /* Validate the entire source request before replacing its view with the current one. */
    DvzResult status = dvz_calendar_resolve(spec, input, &candidate);
    if (status != DVZ_OK)
        return status;
    status = _axis_calendar_resolve(axis, spec, input, false, &candidate);
    if (status != DVZ_OK)
        return status;
    /* All fallible work precedes this allocation-free commit. */
    axis->calendar_spec = *spec;
    axis->calendar_input = *input;
    axis->calendar_readings = candidate;
    axis->calendar_status = DVZ_OK;
    axis->calendar_enabled = axis->calendar_valid = true;
    axis->tick_cache_valid = false;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}

DvzResult dvz_axis_calendar_readings(const DvzAxis* axis, DvzCalendarReadings* out)
{
    if (!axis || !out)
        return DVZ_CALENDAR_INVALID;
    if (!axis->calendar_enabled)
        return DVZ_CALENDAR_UNSUPPORTED;
    return _axis_calendar_resolve(axis, &axis->calendar_spec, &axis->calendar_input, false, out);
}

void _axis_calendar_compute(DvzAxis* axis)
{
    DvzCalendarReadings readings = {0};
    DvzResult status =
        _axis_calendar_resolve(axis, &axis->calendar_spec, &axis->calendar_input, true, &readings);
    axis->calendar_status = status;
    axis->calendar_valid = status == DVZ_OK;
    axis->tick_cache_valid = false;
    axis->tick_count = 0;
    axis->tick_lstep = 0;
    if (status != DVZ_OK)
        return;
    /* Check the actual mapping before exposing guide coordinates. Geometry rebasing is
     * owned by the caller; this local check certifies distinct reversible tick positions. */
    double ticks[64] = {0};
    for (uint32_t i = 0; i < readings.count; i++)
    {
        ticks[i] = readings.positions[i] - axis->calendar_input.coordinate_origin;
        if (!isfinite(ticks[i]) || (i && ticks[i] <= ticks[i - 1]) ||
            ticks[i] + axis->calendar_input.coordinate_origin != readings.positions[i])
        {
            axis->calendar_valid = false;
            axis->calendar_status = DVZ_CALENDAR_UNSUPPORTED;
            return;
        }
    }
    axis->calendar_readings = readings;
    axis->tick_count = readings.count;
    memcpy(axis->ticks, ticks, readings.count * sizeof(double));
    if (readings.count > 1)
        axis->tick_lstep = ticks[1] - ticks[0];
}
