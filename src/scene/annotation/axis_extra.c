/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 2D extra axes: twin domains and secondary guides (ARCH-AXES-2)                         */
/*************************************************************************************************/

/*
 * A panel has its two primary axes (panel->axes, domain 0 of X and Y) and at most one extra axis
 * per dimension (panel->extra_axes, panel-owned). A TWIN extra axis is domain 1 of its dimension:
 * attachments bind to it and it has its own endpoints and scale (panel->twin_scales). A SECONDARY
 * extra axis has no data; its ticks come from a parent domain through a converter. Each domain is
 * fitted to the same VIEW box (_scene_panel_view2d_resolve_at), so the shared panzoom moves every
 * domain by the same pixels.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "axis_internal.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Internal functions                                                                           */
/*************************************************************************************************/

/**
 * Return the twin axis of one panel dimension, or NULL.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the twin axis
 */
DvzAxis* _scene_panel_twin_axis(const DvzPanel* panel, DvzDim dim)
{
    if (panel == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return NULL;
    DvzAxis* axis = panel->extra_axes[(uint32_t)dim];
    return axis != NULL && axis->role == DVZ_AXIS_ROLE_TWIN ? axis : NULL;
}



/**
 * Return whether a domain index exists on one panel dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param index domain index
 * @return true for 0, and for 1 while the dimension has a twin axis
 */
bool _scene_panel_domain_exists(const DvzPanel* panel, DvzDim dim, uint32_t index)
{
    if (panel == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return false;
    if (index == 0)
        return true;
    return index == 1 && _scene_panel_twin_axis(panel, dim) != NULL;
}



/**
 * Free the extra axes of one panel.
 *
 * @param panel the panel
 */
void _scene_panel_extra_axes_release(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    for (uint32_t d = 0; d < 2; d++)
    {
        if (panel->extra_axes[d] != NULL)
            dvz_free(panel->extra_axes[d]);
        panel->extra_axes[d] = NULL;
        panel->twin_scales[d] = (DvzAxisScaleDesc){0};
    }
}



/**
 * List the initialized 2D axes of one panel: primary X, primary Y, then the extra axes in the
 * order dvz_panel_add_axis() created them (Axes insertion order).
 *
 * @param panel the panel
 * @param out output axes, capacity 4
 * @return the axis count
 */
uint32_t _scene_panel_axis_list(DvzPanel* panel, DvzAxis** out)
{
    ANN(out);
    uint32_t count = 0;
    if (panel == NULL)
        return 0;
    for (uint32_t d = 0; d < 2; d++)
        if (panel->axes[d].panel == panel)
            out[count++] = &panel->axes[d];
    DvzAxis* x = panel->extra_axes[DVZ_DIM_X];
    DvzAxis* y = panel->extra_axes[DVZ_DIM_Y];
    x = x != NULL && x->panel == panel ? x : NULL;
    y = y != NULL && y->panel == panel ? y : NULL;
    if (x != NULL && y != NULL && y->add_order < x->add_order)
    {
        DvzAxis* t = x;
        x = y;
        y = t;
    }
    if (x != NULL)
        out[count++] = x;
    if (y != NULL)
        out[count++] = y;
    return count;
}



/**
 * Return the resolved side of one axis: DEFAULT is the bottom (X) or left (Y).
 *
 * @param axis the axis
 * @return the side
 */
DvzAxisSide _axis_resolved_side(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->side != DVZ_AXIS_SIDE_DEFAULT)
        return axis->side;
    return axis->dim == DVZ_DIM_X ? DVZ_AXIS_SIDE_BOTTOM : DVZ_AXIS_SIDE_LEFT;
}



/**
 * Return whether a side belongs to a dimension (BOTTOM/TOP for X, LEFT/RIGHT for Y).
 *
 * @param dim the dimension
 * @param side the side
 * @return whether the side can carry a guide of that dimension
 */
bool _axis_side_valid(DvzDim dim, DvzAxisSide side)
{
    if (dim == DVZ_DIM_X)
        return side == DVZ_AXIS_SIDE_BOTTOM || side == DVZ_AXIS_SIDE_TOP;
    if (dim == DVZ_DIM_Y)
        return side == DVZ_AXIS_SIDE_LEFT || side == DVZ_AXIS_SIDE_RIGHT;
    return false;
}



/**
 * Return the other side of a dimension.
 *
 * @param side a side
 * @return the opposite side
 */
static DvzAxisSide _axis_side_opposite(DvzAxisSide side)
{
    switch (side)
    {
    case DVZ_AXIS_SIDE_BOTTOM:
        return DVZ_AXIS_SIDE_TOP;
    case DVZ_AXIS_SIDE_TOP:
        return DVZ_AXIS_SIDE_BOTTOM;
    case DVZ_AXIS_SIDE_LEFT:
        return DVZ_AXIS_SIDE_RIGHT;
    case DVZ_AXIS_SIDE_RIGHT:
        return DVZ_AXIS_SIDE_LEFT;
    default:
        return DVZ_AXIS_SIDE_DEFAULT;
    }
}



/**
 * Refuse a step that would make a panel with extra 2D axes projected (ARCH-AXES-2 v1, A-7).
 *
 * dvz_panel_add_axis() refuses extra axes on a projected panel; this is the other order: a 3D
 * view, camera or 3D controller while a twin or secondary axis exists. 3D axes refuse 2D axes on
 * their own.
 *
 * @param panel the panel
 * @param what the refused step, for the diagnostic
 * @return whether the step is refused (the caller leaves the panel unchanged)
 */
bool _scene_panel_refuse_projection(const DvzPanel* panel, const char* what)
{
    if (panel == NULL || (panel->extra_axes[0] == NULL && panel->extra_axes[1] == NULL))
        return false;
    log_error(
        "axis.projected_unsupported: %s is refused on a panel with extra 2D axes",
        what != NULL ? what : "a projection");
    return true;
}



/**
 * Return whether a panel has a 3D view, a DATA box, 3D axes or a coordinate projection such as
 * POLAR (projected for ARCH-AXES-2 v1).
 *
 * @param panel the panel
 * @return whether extra 2D axes are refused
 */
static bool _axis_panel_projected(const DvzPanel* panel)
{
    ANN(panel);
    return panel->camera != NULL || panel->axes3d != NULL || panel->has_data_box3d ||
           panel->arcball != NULL || panel->turntable != NULL || panel->fly != NULL ||
           panel->active_view_kind == DVZ_PANEL_VIEW_KIND_3D || _panel_projected(panel);
}



/**
 * Return the resolved side of the primary axis of one dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the side
 */
static DvzAxisSide _axis_primary_side(const DvzPanel* panel, DvzDim dim)
{
    const DvzAxis* primary = &panel->axes[(uint32_t)dim];
    if (primary->side != DVZ_AXIS_SIDE_DEFAULT)
        return primary->side;
    return dim == DVZ_DIM_X ? DVZ_AXIS_SIDE_BOTTOM : DVZ_AXIS_SIDE_LEFT;
}



/**
 * Validate the SECONDARY part of an extra-axis descriptor.
 *
 * @param panel the panel
 * @param desc the descriptor
 * @return whether a secondary axis can be created
 */
static bool _axis_secondary_desc_valid(const DvzPanel* panel, const DvzAxisDesc* desc)
{
    ANN(panel);
    ANN(desc);
    if (desc->parent_domain > 1 ||
        !_scene_panel_domain_exists(panel, desc->dim, desc->parent_domain))
    {
        log_error(
            "axis.parent_invalid: parent domain %u does not exist on this dimension",
            desc->parent_domain);
        return false;
    }
    if (!_axis_convert_valid(&desc->convert))
    {
        log_error(
            "axis.convert_invalid: a converter has 1 to 4 known steps, nonzero finite factors "
            "and zero reserved fields");
        return false;
    }
    return true;
}



/*************************************************************************************************/
/*  Converters                                                                                   */
/*************************************************************************************************/

/**
 * Return whether a converter descriptor is valid: 1 to 4 known steps, nonzero finite factors.
 *
 * @param desc the converter
 * @return whether it can be applied
 */
bool _axis_convert_valid(const DvzAxisConvertDesc* desc)
{
    if (desc == NULL || desc->struct_size != DVZ_STRUCT_SIZE(DvzAxisConvertDesc) ||
        desc->flags != 0 || desc->_reserved != 0 || desc->step_count < 1 ||
        desc->step_count > 4)
        return false;
    for (uint32_t i = 0; i < desc->step_count; i++)
    {
        const DvzAxisConvertStep* step = &desc->steps[i];
        if (step->_reserved != 0 || !isfinite(step->p[0]) || !isfinite(step->p[1]))
            return false;
        switch (step->kind)
        {
        case DVZ_AXIS_CONVERT_AFFINE:
        case DVZ_AXIS_CONVERT_RECIPROCAL:
            if (step->p[0] == 0.0)
                return false;
            break;
        case DVZ_AXIS_CONVERT_LOG10:
        case DVZ_AXIS_CONVERT_EXP10:
            break;
        default:
            return false;
        }
    }
    return true;
}



/**
 * Apply one converter step, or its inverse; NaN outside the step's domain.
 *
 * @param step the step
 * @param x input value
 * @param inverse whether to apply the inverse
 * @return the output value
 */
static double _axis_convert_step(const DvzAxisConvertStep* step, double x, bool inverse)
{
    ANN(step);
    const double a = step->p[0];
    const double b = step->p[1];
    switch (step->kind)
    {
    case DVZ_AXIS_CONVERT_AFFINE:
        return inverse ? (x - b) / a : a * x + b;
    case DVZ_AXIS_CONVERT_RECIPROCAL:
        // y = a / x is its own inverse: x = a / y.
        return x != 0.0 ? a / x : NAN;
    case DVZ_AXIS_CONVERT_LOG10:
        return inverse ? pow(10.0, x) : (x > 0.0 ? log10(x) : NAN);
    case DVZ_AXIS_CONVERT_EXP10:
        return inverse ? (x > 0.0 ? log10(x) : NAN) : pow(10.0, x);
    default:
        return NAN;
    }
}



/**
 * Apply a valid converter chain forward, or its inverse (the reversed chain of inverses).
 *
 * @param desc a valid converter
 * @param x input value
 * @param inverse whether to apply the inverse
 * @return the output, NaN or infinite outside the chain's domain
 */
double _axis_convert_apply(const DvzAxisConvertDesc* desc, double x, bool inverse)
{
    ANN(desc);
    const uint32_t n = desc->step_count;
    for (uint32_t i = 0; i < n; i++)
        x = _axis_convert_step(&desc->steps[inverse ? n - 1 - i : i], x, inverse);
    return x;
}



/**
 * Map an interval through a converter when the chain is defined and finite on all of it.
 *
 * A reciprocal step whose input interval contains 0, or a log step whose input interval reaches
 * 0 or below, makes the interval invalid: the converted range is unbounded there.
 *
 * @param desc a valid converter
 * @param a first endpoint
 * @param b second endpoint
 * @param out_a output converted first endpoint
 * @param out_b output converted second endpoint
 * @return whether the interval maps to a finite, nonempty interval
 */
static bool _axis_convert_interval(
    const DvzAxisConvertDesc* desc, double a, double b, double* out_a, double* out_b)
{
    ANN(desc);
    double lo = fmin(a, b), hi = fmax(a, b);
    for (uint32_t i = 0; i < desc->step_count; i++)
    {
        const DvzAxisConvertStep* step = &desc->steps[i];
        if (step->kind == DVZ_AXIS_CONVERT_RECIPROCAL && lo <= 0.0 && hi >= 0.0)
            return false;
        if (step->kind == DVZ_AXIS_CONVERT_LOG10 && lo <= 0.0)
            return false;
        // Every step is monotonic on an interval where it is defined.
        double u = _axis_convert_step(step, lo, false);
        double v = _axis_convert_step(step, hi, false);
        lo = fmin(u, v);
        hi = fmax(u, v);
        if (!isfinite(lo) || !isfinite(hi))
            return false;
    }
    *out_a = _axis_convert_apply(desc, a, false);
    *out_b = _axis_convert_apply(desc, b, false);
    return isfinite(*out_a) && isfinite(*out_b) && *out_a != *out_b;
}



/**
 * Return the parent axis of a secondary axis, when it is laid out.
 *
 * @param axis the secondary axis
 * @return the parent primary (or twin) axis, or NULL
 */
static const DvzAxis* _axis_secondary_parent(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->role != DVZ_AXIS_ROLE_SECONDARY || axis->panel == NULL)
        return NULL;
    const DvzAxis* parent = axis->parent_domain == 0
                                ? &axis->panel->axes[(uint32_t)axis->dim]
                                : _scene_panel_twin_axis(axis->panel, axis->dim);
    return parent != NULL && parent->panel == axis->panel ? parent : NULL;
}



/* Pixels kept free of secondary ticks on each side of a converter singularity. */
#define AXIS_SECONDARY_SINGULAR_GAP_PX 12.0



/**
 * Return the parent values where a converter step is singular (1/x at 0) or starts to be
 * undefined (log10 at 0), mapped back through the steps before it.
 *
 * @param desc a valid converter
 * @param out output parent values
 * @return the number of finite parent values written (at most the step count)
 */
static uint32_t _axis_convert_breakpoints(const DvzAxisConvertDesc* desc, double* out)
{
    ANN(desc);
    ANN(out);
    uint32_t n = 0;
    for (uint32_t i = 0; i < desc->step_count; i++)
    {
        const DvzAxisConvertKind kind = desc->steps[i].kind;
        if (kind != DVZ_AXIS_CONVERT_RECIPROCAL && kind != DVZ_AXIS_CONVERT_LOG10)
            continue;
        // The step input is 0 there; undo the steps before it.
        double x = 0.0;
        for (uint32_t j = i; j > 0; j--)
            x = _axis_convert_step(&desc->steps[j - 1], x, true);
        if (isfinite(x))
            out[n++] = x;
    }
    return n;
}



/**
 * Return the parent range a secondary axis ticks: the parent's visible range, or, when the
 * converter is undefined somewhere in it, the widest piece on which it is defined, kept
 * AXIS_SECONDARY_SINGULAR_GAP_PX away from each singular point.
 *
 * Pieces are measured in the parent's scaled coordinate, where the plot mapping is linear.
 *
 * @param axis the secondary axis
 * @param out_a output first parent endpoint, ordered like the parent's visible range
 * @param out_b output second parent endpoint
 * @param out_partial output whether the range is a strict piece of the visible range
 * @return whether a valid piece exists
 */
static bool _axis_secondary_parent_range(
    const DvzAxis* axis, double* out_a, double* out_b, bool* out_partial)
{
    ANN(out_a);
    ANN(out_b);
    ANN(out_partial);
    *out_partial = false;
    const DvzAxis* parent = _axis_secondary_parent(axis);
    double a = 0.0, b = 0.0, ca = 0.0, cb = 0.0;
    if (parent == NULL || !_axis_visible_domain(parent, &a, &b))
        return false;
    if (_axis_convert_interval(&axis->convert, a, b, &ca, &cb))
    {
        *out_a = a;
        *out_b = b;
        return true;
    }
    *out_partial = true;

    // Scaled endpoints and the pixel size of one scaled unit along the parent dimension.
    const double fa = _axis_domain_forward(parent, a), fb = _axis_domain_forward(parent, b);
    float px = 0.0f, py = 0.0f, pw = 0.0f, ph = 0.0f;
    _scene_panel_plot_pixel_rect(axis->panel, &px, &py, &pw, &ph);
    const double extent_px = axis->dim == DVZ_DIM_X ? (double)pw : (double)ph;
    if (!isfinite(fa) || !isfinite(fb) || fa == fb || !(extent_px > 0.0))
        return false;
    const double gap = AXIS_SECONDARY_SINGULAR_GAP_PX * fabs(fb - fa) / extent_px;
    const double lo = fmin(fa, fb), hi = fmax(fa, fb);

    // Cut [lo, hi] at the singular points, in scaled units.
    double cuts[2 + 4] = {lo};
    uint32_t cut_count = 1;
    double breaks[4] = {0};
    const uint32_t break_count = _axis_convert_breakpoints(&axis->convert, breaks);
    for (uint32_t i = 0; i < break_count; i++)
    {
        const double f = _axis_domain_forward(parent, breaks[i]);
        if (isfinite(f) && f > lo && f < hi)
            cuts[cut_count++] = f;
    }
    cuts[cut_count++] = hi;
    // Insertion sort; at most six values.
    for (uint32_t i = 1; i < cut_count; i++)
        for (uint32_t j = i; j > 0 && cuts[j - 1] > cuts[j]; j--)
        {
            const double t = cuts[j];
            cuts[j] = cuts[j - 1];
            cuts[j - 1] = t;
        }

    // Keep the widest piece on which the converter is defined; ends at a singular point (or at
    // a visible end where the converter starts to be undefined) move inward by the gap.
    double best_lo = 0.0, best_hi = 0.0;
    for (uint32_t i = 0; i + 1 < cut_count; i++)
    {
        for (uint32_t trim = 0; trim < 4; trim++)
        {
            const double u = cuts[i] + ((trim & 1) || i > 0 ? gap : 0.0);
            const double v = cuts[i + 1] - ((trim & 2) || i + 2 < cut_count ? gap : 0.0);
            if (!(v > u) || v - u <= best_hi - best_lo)
                continue;
            const double pa = _axis_domain_inverse(parent, u);
            const double pb = _axis_domain_inverse(parent, v);
            if (_axis_convert_interval(&axis->convert, pa, pb, &ca, &cb))
            {
                best_lo = u;
                best_hi = v;
                break;
            }
        }
    }
    if (!(best_hi > best_lo))
        return false;
    // Keep the parent's orientation.
    const bool flipped = fa > fb;
    *out_a = _axis_domain_inverse(parent, flipped ? best_hi : best_lo);
    *out_b = _axis_domain_inverse(parent, flipped ? best_lo : best_hi);
    return true;
}



/**
 * Return the visible range of a secondary axis: its parent range (see
 * _axis_secondary_parent_range()), converted.
 *
 * @param axis the secondary axis
 * @param out_min output converted image of the first parent endpoint
 * @param out_max output converted image of the second parent endpoint
 * @param out_partial optional output whether the converter is undefined on part of the visible
 * parent range, so the ticks cover only a piece of it
 * @return false when the parent has no range or the converter is defined on no piece of it
 */
bool _axis_secondary_visible_ex(
    const DvzAxis* axis, double* out_min, double* out_max, bool* out_partial)
{
    ANN(out_min);
    ANN(out_max);
    bool partial = false;
    double a = 0.0, b = 0.0;
    const bool ok = _axis_secondary_parent_range(axis, &a, &b, &partial) &&
                    _axis_convert_interval(&axis->convert, a, b, out_min, out_max);
    if (out_partial != NULL)
        *out_partial = partial;
    return ok;
}



/**
 * Return the visible range of a secondary axis: the converted parent range it ticks.
 *
 * @param axis the secondary axis
 * @param out_min output converted image of the first parent endpoint
 * @param out_max output converted image of the second parent endpoint
 * @return false when the parent has no range or the converter is defined on no piece of it
 */
bool _axis_secondary_visible(const DvzAxis* axis, double* out_min, double* out_max)
{
    return _axis_secondary_visible_ex(axis, out_min, out_max, NULL);
}



/**
 * Map a secondary value to its parent axis value through the inverse converter.
 *
 * @param axis the secondary axis
 * @param value secondary value
 * @param out_parent output parent axis
 * @param out_value output parent value
 * @return whether the value maps to a finite parent value
 */
bool _axis_secondary_to_parent(
    const DvzAxis* axis, double value, const DvzAxis** out_parent, double* out_value)
{
    ANN(out_parent);
    ANN(out_value);
    const DvzAxis* parent = _axis_secondary_parent(axis);
    if (parent == NULL)
        return false;
    *out_parent = parent;
    *out_value = _axis_convert_apply(&axis->convert, value, true);
    return isfinite(*out_value);
}



/**
 * Create the guide visuals of a new extra axis.
 *
 * @param axis the extra axis
 * @return whether the guides exist
 */
static bool _axis_extra_create_guides(DvzAxis* axis)
{
    ANN(axis);
    ANN(axis->panel);
    // Same guide visuals as a primary axis (dvz_panel_axis()). Twin and secondary grids are off
    // by default, as in Matplotlib; the caller can turn them on with dvz_axis_set_grid().
    axis->style.show_grid = false;
    axis->visual = _axis_guide_path(axis->panel, DVZ_GENERATED_VISUAL_AXIS_MARKS);
    if (axis->visual != NULL)
        axis->grid_visual = _axis_guide_path(axis->panel, DVZ_GENERATED_VISUAL_AXIS_GRID);
    if (axis->visual == NULL || axis->grid_visual == NULL || !_axis_ensure_mark_visuals(axis))
    {
        // Visuals created so far are scene-owned; they stay attached and hidden.
        _axis_hide_guides(axis);
        return false;
    }
    axis->enabled = true;
    return true;
}



/**
 * Return whether an axis draws on the far side of its dimension (top for X, right for Y).
 *
 * @param axis the axis
 * @return whether the guide mirrors the default bottom/left placement
 */
bool _axis_far_side(const DvzAxis* axis)
{
    ANN(axis);
    DvzAxisSide side = _axis_resolved_side(axis);
    return side == DVZ_AXIS_SIDE_TOP || side == DVZ_AXIS_SIDE_RIGHT;
}



/**
 * Return the side opposite to the resolved side of an axis.
 *
 * @param axis the axis
 * @return TOP for BOTTOM, BOTTOM for TOP, RIGHT for LEFT and LEFT for RIGHT
 */
DvzAxisSide _axis_opposite_side(const DvzAxis* axis)
{
    ANN(axis);
    switch (_axis_resolved_side(axis))
    {
    case DVZ_AXIS_SIDE_TOP:
        return DVZ_AXIS_SIDE_BOTTOM;
    case DVZ_AXIS_SIDE_LEFT:
        return DVZ_AXIS_SIDE_RIGHT;
    case DVZ_AXIS_SIDE_RIGHT:
        return DVZ_AXIS_SIDE_LEFT;
    default:
        return DVZ_AXIS_SIDE_TOP;
    }
}



/**
 * Return the initialized, enabled axis of a panel drawn on one side, if any.
 *
 * @param panel the panel
 * @param side a resolved side
 * @return the axis, or NULL
 */
const DvzAxis* _scene_panel_axis_on_side(const DvzPanel* panel, DvzAxisSide side)
{
    if (panel == NULL)
        return NULL;
    const DvzAxis* axes[4] = {&panel->axes[DVZ_DIM_X], &panel->axes[DVZ_DIM_Y],
                              panel->extra_axes[DVZ_DIM_X], panel->extra_axes[DVZ_DIM_Y]};
    for (uint32_t i = 0; i < 4; i++)
        if (axes[i] != NULL && axes[i]->panel == panel && axes[i]->enabled &&
            _axis_resolved_side(axes[i]) == side)
            return axes[i];
    return NULL;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzAxisConvertDesc dvz_axis_convert_desc(void)
{
    return (DvzAxisConvertDesc){DVZ_STRUCT_INIT_FIELDS(DvzAxisConvertDesc), .step_count = 0};
}



DvzAxisDesc dvz_axis_desc(void)
{
    return (DvzAxisDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzAxisDesc),
        .dim = DVZ_DIM_X,
        .role = DVZ_AXIS_ROLE_TWIN,
        .side = DVZ_AXIS_SIDE_DEFAULT,
        .parent_domain = 0,
        .convert = dvz_axis_convert_desc(),
    };
}



static DvzResult _axis_convert_many(
    const DvzAxisConvertDesc* desc, uint64_t count, const double* in, double* out, bool inverse)
{
    if (!_axis_convert_valid(desc) || (count > 0 && (in == NULL || out == NULL)))
    {
        log_error("axis.convert_invalid: invalid converter or buffers");
        return DVZ_ERROR;
    }
    for (uint64_t i = 0; i < count; i++)
        out[i] = _axis_convert_apply(desc, in[i], inverse);
    return DVZ_OK;
}



DvzResult dvz_axis_convert_forward(
    const DvzAxisConvertDesc* desc, uint64_t count, const double* in, double* out)
{
    return _axis_convert_many(desc, count, in, out, false);
}



DvzResult dvz_axis_convert_inverse(
    const DvzAxisConvertDesc* desc, uint64_t count, const double* in, double* out)
{
    return _axis_convert_many(desc, count, in, out, true);
}



DvzAxis* dvz_panel_add_axis(DvzPanel* panel, const DvzAxisDesc* desc)
{
    if (panel == NULL || desc == NULL || panel->figure == NULL || panel->figure->scene == NULL)
    {
        log_error("dvz_panel_add_axis: invalid panel or descriptor");
        return NULL;
    }
    if (desc->struct_size != DVZ_STRUCT_SIZE(DvzAxisDesc) || desc->flags != 0)
    {
        log_error("dvz_panel_add_axis: descriptor size or flags not supported");
        return NULL;
    }
    if (desc->dim != DVZ_DIM_X && desc->dim != DVZ_DIM_Y)
    {
        log_error("dvz_panel_add_axis: only X and Y axes can be added");
        return NULL;
    }
    if (desc->role != DVZ_AXIS_ROLE_TWIN && desc->role != DVZ_AXIS_ROLE_SECONDARY)
    {
        log_error("dvz_panel_add_axis: unknown axis role %d", (int)desc->role);
        return NULL;
    }
    if (_axis_panel_projected(panel))
    {
        log_error("axis.projected_unsupported: extra 2D axes are refused on a 3D or projected panel");
        return NULL;
    }
    const DvzDim dim = desc->dim;
    const char* dname = dim == DVZ_DIM_X ? "X" : "Y";
    const DvzAxisSide primary_side = _axis_primary_side(panel, dim);
    DvzAxisSide side = desc->side;
    if (side == DVZ_AXIS_SIDE_DEFAULT)
        side = _axis_side_opposite(primary_side);
    if (!_axis_side_valid(dim, side))
    {
        log_error("axis.side_invalid: side %d cannot carry an %s axis", (int)desc->side, dname);
        return NULL;
    }
    if (panel->extra_axes[(uint32_t)dim] != NULL)
    {
        log_error(
            "axis.%s: the panel already has an extra %s axis (one per dimension in v1)",
            desc->role == DVZ_AXIS_ROLE_TWIN &&
                    panel->extra_axes[(uint32_t)dim]->role == DVZ_AXIS_ROLE_TWIN
                ? "twin_limit"
                : "side_duplicate",
            dname);
        return NULL;
    }
    if (side == primary_side)
    {
        log_error("axis.side_duplicate: the primary %s axis already uses that side", dname);
        return NULL;
    }
    if (desc->role == DVZ_AXIS_ROLE_TWIN)
    {
        if (panel->view2d_enabled && panel->view2d.aspect == DVZ_PANEL_VIEW2D_ASPECT_EQUAL)
        {
            log_error("axis.twin_aspect: a twin %s domain is refused under equal aspect", dname);
            return NULL;
        }
    }
    else
    {
        if (!_axis_secondary_desc_valid(panel, desc))
            return NULL;
    }

    DvzAxis* axis = (DvzAxis*)dvz_calloc(1, sizeof(DvzAxis));
    if (axis == NULL)
        return NULL;
    _axis_init(axis, panel, dim);
    axis->role = desc->role;
    axis->domain_index = desc->role == DVZ_AXIS_ROLE_TWIN ? 1u : UINT32_MAX;
    axis->side = side;
    axis->parent_domain = desc->role == DVZ_AXIS_ROLE_SECONDARY ? desc->parent_domain : 0;
    if (desc->role == DVZ_AXIS_ROLE_SECONDARY)
        axis->convert = desc->convert;
    panel->extra_axes[(uint32_t)dim] = axis;
    axis->add_order = panel->extra_axis_adds + 1;
    if (desc->role == DVZ_AXIS_ROLE_TWIN)
        panel->twin_scales[(uint32_t)dim] = dvz_axis_scale_desc();
    if (!_axis_extra_create_guides(axis))
    {
        log_error("dvz_panel_add_axis: guide allocation failed");
        panel->extra_axes[(uint32_t)dim] = NULL;
        panel->twin_scales[(uint32_t)dim] = (DvzAxisScaleDesc){0};
        dvz_free(axis);
        return NULL;
    }
    panel->extra_axis_adds++;
    _scene_panel_view_dirty(panel);
    _scene_notify_query_input_changed(panel->figure);
    _axis_mark_dirty(axis);
    return axis;
}



DvzResult dvz_axis_set_side(DvzAxis* axis, DvzAxisSide side)
{
    if (axis == NULL || axis->panel == NULL)
    {
        log_error("dvz_axis_set_side: invalid axis");
        return DVZ_ERROR;
    }
    DvzPanel* panel = axis->panel;
    const bool primary = axis == &panel->axes[(uint32_t)axis->dim];
    const char* dname = axis->dim == DVZ_DIM_X ? "X" : "Y";
    if (_axis_panel_projected(panel))
    {
        log_error("axis.projected_unsupported: 2D axis sides are refused on a 3D or projected panel");
        return DVZ_ERROR;
    }
    DvzAxisSide resolved = side;
    if (side == DVZ_AXIS_SIDE_DEFAULT)
        resolved = primary ? (axis->dim == DVZ_DIM_X ? DVZ_AXIS_SIDE_BOTTOM : DVZ_AXIS_SIDE_LEFT)
                           : _axis_side_opposite(_axis_primary_side(panel, axis->dim));
    if (!_axis_side_valid(axis->dim, resolved))
    {
        log_error("axis.side_invalid: side %d cannot carry an %s axis", (int)side, dname);
        return DVZ_ERROR;
    }
    // One axis per side: the other axis of this dimension keeps its side.
    const DvzAxis* other = primary ? panel->extra_axes[(uint32_t)axis->dim] : NULL;
    DvzAxisSide other_side = other != NULL ? _axis_resolved_side(other)
                                           : (primary ? DVZ_AXIS_SIDE_DEFAULT
                                                      : _axis_primary_side(panel, axis->dim));
    if (other_side == resolved)
    {
        log_error("axis.side_duplicate: another %s axis of the panel already uses that side", dname);
        return DVZ_ERROR;
    }
    DvzAxisSide stored = primary ? side : resolved;
    if (axis->side == stored)
        return DVZ_OK;
    axis->side = stored;
    // Spine corners and reserves of every guide of the panel depend on the sides.
    DvzAxis* axes[4] = {0};
    uint32_t count = _scene_panel_axis_list(panel, axes);
    for (uint32_t i = 0; i < count; i++)
        _axis_mark_dirty(axes[i]);
    return DVZ_OK;
}



uint32_t dvz_axis_domain_index(const DvzAxis* axis)
{
    if (axis == NULL || axis->role == DVZ_AXIS_ROLE_SECONDARY)
        return UINT32_MAX;
    return axis->role == DVZ_AXIS_ROLE_TWIN ? axis->domain_index : 0u;
}



DvzResult
dvz_panel_set_domain_at(DvzPanel* panel, DvzDim dim, uint32_t index, double min, double max)
{
    if (index == 0)
        return dvz_panel_set_domain(panel, dim, min, max);
    DvzAxis* twin = _scene_panel_twin_axis(panel, dim);
    if (index != 1 || twin == NULL)
    {
        log_error("attach.domain_unavailable: domain %u does not exist on this panel", index);
        return DVZ_ERROR;
    }
    if (!isfinite(min) || !isfinite(max) || fabs(max - min) <= AXIS_EPS)
        return DVZ_ERROR;
    const DvzAxisScaleDesc* scale = _panel_axis_scale_at(panel, dim, 1);
    if (scale != NULL && scale->kind == DVZ_AXIS_SCALE_LOG && !(min > 0.0 && max > 0.0))
    {
        log_error("a log axis domain needs positive endpoints");
        return DVZ_ERROR;
    }
    twin->domain = (DvzDataDomain){.min = min, .max = max};
    twin->domain_set = true;
    twin->tick_lstep = 0.0;
    twin->tick_cache_valid = false;
    twin->dirty = true;
    twin->version++;
    panel->pan_reserve = (DvzPanReserve){0};
    _scene_grid_align_domain_edited(panel);
    _scene_panel_view_dirty(panel);
    return DVZ_OK;
}



bool dvz_panel_visible_domain_at(
    DvzPanel* panel, DvzDim dim, uint32_t index, double* out_min, double* out_max)
{
    if (index == 0)
        return dvz_panel_visible_domain(panel, dim, out_min, out_max);
    DvzAxis* twin = _scene_panel_twin_axis(panel, dim);
    if (index != 1 || twin == NULL || out_min == NULL || out_max == NULL)
        return false;
    return _axis_visible_domain(twin, out_min, out_max);
}



bool dvz_panel_visual_domains(const DvzPanel* panel, const DvzVisual* visual, uint32_t out[2])
{
    if (panel == NULL || visual == NULL || out == NULL)
        return false;
    const DvzPanelAttach* attach = _panel_visual_attach(panel, visual);
    if (attach == NULL)
        return false;
    out[0] = attach->domain_x;
    out[1] = attach->domain_y;
    return true;
}
