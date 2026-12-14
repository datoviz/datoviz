/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene polar axes                                                                             */
/*************************************************************************************************/

/*
 * Panel-owned polar axes (ARCH-POLAR-1 stage P2). Each prepared frame resolves the polar frame
 * of the panel (the projected plane to pixels map and the drawn annular sector), then:
 *
 * - rebuilds the grid rays and rings and the spine, DATA paths with DATA interpolation, only
 *   when the drawn region or the tick values change. The coordinate chain tessellates them on
 *   the CPU in float64 like any DATA path; dashes are the GPU path dashes;
 * - rebuilds the angle labels, angle tick marks and radius labels in panel pixels when the frame,
 *   the panel rectangle or the scales change. Labels are measured with the drawing font;
 * - grows the panel reserve until the measured labels fit around the plot box.
 *
 * Guides are not queryable: generated roles are skipped by query execution.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scale_ticks.h"
#include "_scene.h"
#include "annotation/text_internal.h"
#include "annotation/text_visual_bridge.h"
#include "axis_internal.h"
#include "axis_labels_internal.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "core/generated_visual_policy.h"
#include "core/panel_layout_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "polar_axes_internal.h"
#include "prepare_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define POLAR_PI        3.14159265358979323846
#define POLAR_TWO_PI    6.28318530717958647692
#define POLAR_FULL_TURN (POLAR_TWO_PI * (1.0 - 1e-12))
#define POLAR_DEG       (180.0 / POLAR_PI)

/* Text items: angle and radius labels. Segments: angle tick marks. */
#define POLAR_TEXT_MAX    (2u * DVZ_POLAR_MAX_TICKS)
#define POLAR_SEGMENT_MAX DVZ_POLAR_MAX_TICKS

/* Rings and arcs are authored as DATA vertices at most a quarter turn apart; the chain
 * tessellation then follows the projection between them. */
#define POLAR_ARC_STEP (0.5 * POLAR_PI)
#define POLAR_ARC_MAX  5u /* points of one arc: up to four quarter turns */
#define DVZ_POLAR_SPINE_SAMPLES 256u /* spine outline samples for the reserve bounds */

/* Fallback advance / size when the drawing font cannot measure a label (flagged in the state). */
#define POLAR_CHAR_WIDTH 0.58f

#define POLAR_STYLE_GRID_MAX (2u * DVZ_POLAR_MAX_TICKS * POLAR_ARC_MAX)



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

/* Pixel overlay of one frame: text items, tick marks and their navigation-free bounds (figure
 * pixels). */
typedef struct
{
    uint32_t text_count;
    const char* strings[POLAR_TEXT_MAX];
    float positions[POLAR_TEXT_MAX][3];
    float anchors[POLAR_TEXT_MAX][2];
    float sizes[POLAR_TEXT_MAX];
    DvzColor colors[POLAR_TEXT_MAX];
    float angles[POLAR_TEXT_MAX];

    uint32_t seg_count;
    vec3 starts[POLAR_SEGMENT_MAX];
    vec3 ends[POLAR_SEGMENT_MAX];
    DvzColor seg_colors[POLAR_SEGMENT_MAX];
    float seg_widths[POLAR_SEGMENT_MAX];

    bool has_bounds;
    double bounds[4]; /* x0, y0, x1, y1, each item placed at its anchor's rest position */
    bool estimated;
} DvzPolarOverlay;



/*************************************************************************************************/
/*  Defaults                                                                                     */
/*************************************************************************************************/

/**
 * Return the default polar guide style: the 2D axis style without tick marks (Matplotlib draws
 * no polar tick marks by default).
 *
 * @return the default style
 */
static DvzAxisStyle _polar_default_style(void)
{
    DvzAxisStyle style = _axis_default_style();
    style.show_major_ticks = false;
    style.show_minor_ticks = false;
    style.show_grid = true;
    return style;
}



/*************************************************************************************************/
/*  Utils                                                                                        */
/*************************************************************************************************/

void _polar_format_theta(double theta, double span_deg, char* out, uint32_t size)
{
    ANN(out);
    // Matplotlib ThetaFormatter: digits = max(-int(log10(d) - 1.5), 0), d the view span.
    int digits = 0;
    if (span_deg > 0.0 && isfinite(span_deg))
    {
        digits = -(int)(log10(span_deg) - 1.5);
        digits = digits > 0 ? (digits > 9 ? 9 : digits) : 0;
    }
    double deg = theta * POLAR_DEG;
    if (fabs(deg) < 0.5 * pow(10.0, -digits))
        deg = 0.0; // no "-0°"
    dvz_snprintf(out, size, "%.*f\xc2\xb0", digits, deg);
}



double _polar_screen_angle(const double pole_px[2], const double px[2])
{
    ANN(pole_px);
    ANN(px);
    // Figure pixels are y down; screen angles are counterclockwise (y up).
    return atan2(-(px[1] - pole_px[1]), px[0] - pole_px[0]);
}



/**
 * Map a DATA (theta, r) point to figure pixels through the frame.
 *
 * @return whether the point is defined (r above r_origin, finite)
 */
static bool _polar_data_px(const DvzPolarFrame* frame, double theta, double r, double px[2])
{
    ANN(frame);
    const double in[2] = {theta, r};
    double uv[2] = {0};
    _coord_chain_forward(&frame->chain, in, uv);
    if (!isfinite(uv[0]) || !isfinite(uv[1]))
        return false;
    _polar_frame_uv_to_px(frame, uv, px);
    return isfinite(px[0]) && isfinite(px[1]);
}



/**
 * Return the DATA angle-domain span drawn, radians.
 */
static double _polar_span(const DvzPolarFrame* frame)
{
    return frame->full ? POLAR_TWO_PI : frame->theta[1] - frame->theta[0];
}



/**
 * Place a measured w x h box beyond an anchor point along a unit outward direction.
 *
 * The box center moves along the direction until the ray from the center back toward the anchor
 * leaves the box exactly at the anchor: the box touches the anchor point on the outward normal.
 *
 * @param anchor the anchor point
 * @param n the unit outward direction (figure pixels)
 * @param w the box width
 * @param h the box height
 * @param center output box center
 */
static void
_polar_box_beyond(const double anchor[2], const double n[2], double w, double h, double center[2])
{
    const double ax = fabs(n[0]), ay = fabs(n[1]);
    double t = INFINITY;
    if (ax > 1e-12)
        t = fmin(t, 0.5 * w / ax);
    if (ay > 1e-12)
        t = fmin(t, 0.5 * h / ay);
    if (!isfinite(t))
        t = 0.0;
    center[0] = anchor[0] + n[0] * t;
    center[1] = anchor[1] + n[1] * t;
}



/*
 * Grow the overlay bounds by one item box anchored at a figure pixel. The box keeps its offset
 * from the anchor and moves with the anchor to its navigation-free position, so the reserve
 * measured from the bounds does not follow pan or zoom.
 */
static void _polar_bounds_add(
    DvzPolarOverlay* ov, const DvzPolarFrame* frame, const double anchor[2], double x0, double y0,
    double x1, double y1)
{
    if (frame->navigated)
    {
        const double(*a)[3] = frame->px_to_rest;
        const double dx = a[0][0] * anchor[0] + a[0][1] * anchor[1] + a[0][2] - anchor[0];
        const double dy = a[1][0] * anchor[0] + a[1][1] * anchor[1] + a[1][2] - anchor[1];
        x0 += dx;
        x1 += dx;
        y0 += dy;
        y1 += dy;
    }
    if (!ov->has_bounds)
    {
        ov->bounds[0] = x0;
        ov->bounds[1] = y0;
        ov->bounds[2] = x1;
        ov->bounds[3] = y1;
        ov->has_bounds = true;
        return;
    }
    ov->bounds[0] = fmin(ov->bounds[0], x0);
    ov->bounds[1] = fmin(ov->bounds[1], y0);
    ov->bounds[2] = fmax(ov->bounds[2], x1);
    ov->bounds[3] = fmax(ov->bounds[3], y1);
}



/*************************************************************************************************/
/*  Visuals                                                                                      */
/*************************************************************************************************/

static DvzVisual* _polar_attach(DvzPanel* panel, DvzVisual* visual, DvzGeneratedVisualRole role)
{
    ANN(panel);
    if (visual == NULL)
        return NULL;
    DvzGeneratedVisualPolicy policy = _scene_generated_visual_policy(role);
    if (_scene_generated_visual_apply_defaults(visual, &policy, 255) != 0)
        return NULL;
    visual->visible = false;
    if (_scene_panel_add_generated_visual(panel, visual, role, 0) != 0)
        return NULL;
    // The DATA guides follow the projection between their vertices, like DATA paths.
    if (policy.coord_space == DVZ_VISUAL_COORD_DATA)
    {
        for (uint32_t i = 0; i < panel->visual_count; i++)
        {
            if (panel->visuals[i].visual == visual)
                panel->visuals[i].interpolation = DVZ_COORD_INTERPOLATION_DATA;
        }
    }
    return visual;
}



static DvzVisual* _polar_path(DvzScene* scene)
{
    DvzVisual* path = dvz_path(scene, 0);
    if (path == NULL || dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) != DVZ_OK ||
        dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) != DVZ_OK)
        return NULL;
    return path;
}



static bool _polar_create_visuals(DvzPolarAxes* axes)
{
    ANN(axes);
    DvzPanel* panel = axes->panel;
    DvzScene* scene = panel->figure->scene;

    axes->rays = _polar_attach(panel, _polar_path(scene), DVZ_GENERATED_VISUAL_POLAR_GRID);
    if (axes->rays == NULL)
        return false;
    axes->rings = _polar_attach(panel, _polar_path(scene), DVZ_GENERATED_VISUAL_POLAR_GRID);
    if (axes->rings == NULL)
        return false;
    axes->spine = _polar_attach(panel, _polar_path(scene), DVZ_GENERATED_VISUAL_POLAR_SPINE);
    if (axes->spine == NULL)
        return false;

    DvzVisual* marks = dvz_segment(scene, 0);
    if (marks == NULL ||
        dvz_segment_set_caps(marks, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) != DVZ_OK)
        return false;
    axes->marks = _polar_attach(panel, marks, DVZ_GENERATED_VISUAL_POLAR_MARKS);
    if (axes->marks == NULL)
        return false;

    axes->text = _polar_attach(
        panel, _scene_adornment_text_visual(scene, DVZ_TEXT_RENDERER_MSDF_ATLAS),
        DVZ_GENERATED_VISUAL_POLAR_TEXT);
    return axes->text != NULL;
}



static void _polar_show(DvzVisual* visual, bool visible)
{
    if (visual != NULL && visual->visible != visible)
        dvz_visual_set_visible(visual, visible);
}



/** Hide or show the text visual; hiding also hides its realized glyph visual, as 2D axes do. */
static void _polar_show_text(DvzPolarAxes* axes, bool visible)
{
    ANN(axes);
    _polar_show(axes->text, visible);
    if (!visible && axes->text != NULL)
        _polar_show(_visual_family_state(axes->text)->text.glyph_visual, false);
}



static void _polar_hide_all(DvzPolarAxes* axes)
{
    ANN(axes);
    _polar_show(axes->rays, false);
    _polar_show(axes->rings, false);
    _polar_show(axes->spine, false);
    _polar_show(axes->marks, false);
    _polar_show_text(axes, false);
    axes->geometry_valid = false;
    axes->overlay_valid = false;
}



static void _polar_mark_dirty(DvzPolarAxes* axes)
{
    ANN(axes);
    axes->dirty = true;
    if (axes->panel != NULL)
        _scene_notify_request_frame(axes->panel->figure);
}



/* Lay out the labels and the reserve again without touching the DATA grid geometry. */
void _scene_polar_mark_relayout(DvzPolarAxes* axes)
{
    ANN(axes);
    axes->overlay_valid = false;
    if (axes->panel != NULL)
        _scene_notify_request_frame(axes->panel->figure);
}



/*************************************************************************************************/
/*  Panel lifecycle                                                                              */
/*************************************************************************************************/

/**
 * Release the polar axes of a panel being reset.
 *
 * The generated visuals are scene-owned and stay with the scene, as for 2D and 3D axes.
 *
 * @param panel the panel
 */
void _scene_panel_polar_axes_release(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    if (panel->polar_axes != NULL)
    {
        dvz_free(panel->polar_axes->label_axis);
        dvz_free(panel->polar_axes);
        panel->polar_axes = NULL;
    }
    panel->polar_fit_frozen = false;
    memset(panel->polar_frozen_box, 0, sizeof(panel->polar_frozen_box));
}



bool _scene_panel_polar_reserve_add(const DvzPanel* panel, DvzPanelReserve* reserve)
{
    ANN(reserve);
    if (panel == NULL || panel->polar_axes == NULL || !panel->polar_axes->has_reserve)
        return false;
    const DvzPanelReserve* r = &panel->polar_axes->reserve;
    reserve->left_px += r->left_px;
    reserve->right_px += r->right_px;
    reserve->top_px += r->top_px;
    reserve->bottom_px += r->bottom_px;
    return true;
}



DvzPolarAxes* dvz_panel_polar_axes(DvzPanel* panel)
{
    if (panel == NULL || panel->figure == NULL || panel->figure->scene == NULL)
    {
        log_error("dvz_panel_polar_axes: invalid panel");
        return NULL;
    }
    if (panel->polar_axes != NULL)
        return panel->polar_axes;
    if (panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR)
    {
        log_error("guide.polar.view: polar axes need a POLAR coordinate projection on the panel");
        return NULL;
    }

    DvzPolarAxes* axes = (DvzPolarAxes*)dvz_calloc(1, sizeof(DvzPolarAxes));
    if (axes == NULL)
        return NULL;
    axes->label_axis = (DvzAxis*)dvz_calloc(1, sizeof(DvzAxis));
    if (axes->label_axis == NULL)
    {
        dvz_free(axes);
        return NULL;
    }
    // The radius formatter reads the panel radius scale (log decades, symlog) through its panel;
    // it is never attached, so it draws nothing and contributes no reserve.
    _axis_init(axes->label_axis, panel, DVZ_DIM_Y);
    axes->panel = panel;
    axes->visible = true;
    for (uint32_t d = 0; d < 2; d++)
    {
        axes->style[d] = _polar_default_style();
        axes->tick_policy[d] = _axis_default_tick_policy();
        axes->grid[d] = true;
    }
    axes->label_axis->style = axes->style[1];
    axes->rlabel_angle = DVZ_POLAR_RLABEL_DEFAULT_DEG / POLAR_DEG;
    axes->navigation = DVZ_POLAR_NAV_ALL;
    axes->dirty = true;

    // Attach the visuals; on failure detach what was attached and leave the panel unchanged.
    uint32_t visual_count = panel->visual_count;
    if (!_polar_create_visuals(axes))
    {
        while (panel->visual_count > visual_count)
            _scene_panel_remove_attach(panel, panel->visual_count - 1);
        dvz_free(axes->label_axis);
        dvz_free(axes);
        log_error("dvz_panel_polar_axes: cannot create the polar axes visuals");
        return NULL;
    }
    panel->polar_axes = axes;
    _scene_notify_request_frame(panel->figure);
    return axes;
}



/*************************************************************************************************/
/*  Setters                                                                                      */
/*************************************************************************************************/

static bool _polar_dim_valid(const DvzPolarAxes* axes, DvzDim dim, const char* where)
{
    if (axes == NULL)
    {
        log_error("%s: NULL polar axes", where);
        return false;
    }
    if (dim != DVZ_DIM_X && dim != DVZ_DIM_Y)
    {
        log_error("%s: invalid dimension %d (angle X or radius Y)", where, (int)dim);
        return false;
    }
    return true;
}



DvzResult dvz_polar_axes_set_visible(DvzPolarAxes* axes, bool visible)
{
    if (axes == NULL)
        return DVZ_ERROR;
    if (axes->visible != visible)
    {
        axes->visible = visible;
        _polar_mark_dirty(axes);
    }
    return DVZ_OK;
}



DvzResult
dvz_polar_axes_set_tick_policy(DvzPolarAxes* axes, DvzDim dim, const DvzAxisTickPolicy* policy)
{
    if (!_polar_dim_valid(axes, dim, "dvz_polar_axes_set_tick_policy"))
        return DVZ_ERROR;
    // Polar axes take the NICE major locator only; the full-size check guards the field read.
    if (policy != NULL && policy->struct_size == DVZ_STRUCT_SIZE(DvzAxisTickPolicy) &&
        policy->major_locator != DVZ_AXIS_MAJOR_LOCATOR_NICE)
    {
        log_error("axis.maxn_unsupported: polar axes take the NICE major locator only");
        return DVZ_ERROR;
    }
    // Validate through the 2D resolver (previous ABI sizes, flags, minor fields).
    DvzAxis* helper = axes->label_axis;
    DvzAxisTickPolicy saved = helper->tick_policy;
    if (dvz_axis_set_tick_policy(helper, policy) != DVZ_OK)
    {
        helper->tick_policy = saved;
        return DVZ_ERROR;
    }
    DvzAxisTickPolicy resolved = helper->tick_policy;
    helper->tick_policy = saved;
    _axis_maxn_reset(helper);
    if (resolved.major_locator != DVZ_AXIS_MAJOR_LOCATOR_NICE ||
        resolved.label_format != DVZ_AXIS_LABEL_FORMAT_DEFAULT ||
        resolved.minor_locator == DVZ_AXIS_MINOR_LOCATOR_MULTIPLE)
    {
        log_error("axis.maxn_unsupported: polar axes take the NICE major locator and default "
                  "labels only");
        return DVZ_ERROR;
    }
    if (resolved.target_count < 2 || resolved.target_count > DVZ_POLAR_MAX_TICKS ||
        !isfinite(resolved.min_pixel_spacing) || resolved.min_pixel_spacing < 0.0f)
    {
        log_error("dvz_polar_axes_set_tick_policy: invalid policy (target_count in [2, 64], "
                  "non-negative min_pixel_spacing)");
        return DVZ_ERROR;
    }
    axes->tick_policy[dim] = resolved;
    _polar_mark_dirty(axes);
    return DVZ_OK;
}



DvzResult dvz_polar_axes_set_ticks(DvzPolarAxes* axes, DvzDim dim, const DvzAxisTicks* ticks)
{
    if (!_polar_dim_valid(axes, dim, "dvz_polar_axes_set_ticks"))
        return DVZ_ERROR;
    if (ticks == NULL)
    {
        axes->explicit_ticks[dim] = false;
        axes->explicit_labels[dim] = false;
        axes->explicit_count[dim] = 0;
        _polar_mark_dirty(axes);
        return DVZ_OK;
    }
    if (!DVZ_STRUCT_VALID(ticks, DvzAxisTicks, 0u) || ticks->count > DVZ_POLAR_MAX_TICKS ||
        (ticks->count > 0 && ticks->values == NULL))
    {
        log_error("dvz_polar_axes_set_ticks: invalid ticks (at most 64 values)");
        return DVZ_ERROR;
    }
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        if (!isfinite(ticks->values[i]))
        {
            log_error("dvz_polar_axes_set_ticks: non-finite tick value");
            return DVZ_ERROR;
        }
    }
    axes->explicit_ticks[dim] = true;
    axes->explicit_labels[dim] = ticks->labels != NULL;
    axes->explicit_count[dim] = ticks->count;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        axes->explicit_values[dim][i] = ticks->values[i];
        const char* label = ticks->labels != NULL ? ticks->labels[i] : NULL;
        dvz_strlcpy(axes->explicit_text[dim][i], label != NULL ? label : "", DVZ_POLAR_LABEL_SIZE);
    }
    _polar_mark_dirty(axes);
    return DVZ_OK;
}



DvzResult dvz_polar_axes_set_grid(DvzPolarAxes* axes, DvzDim dim, bool visible)
{
    if (!_polar_dim_valid(axes, dim, "dvz_polar_axes_set_grid"))
        return DVZ_ERROR;
    if (axes->grid[dim] != visible)
    {
        axes->grid[dim] = visible;
        _polar_mark_dirty(axes);
    }
    return DVZ_OK;
}



DvzResult dvz_polar_axes_set_style(DvzPolarAxes* axes, DvzDim dim, const DvzAxisStyle* style)
{
    if (!_polar_dim_valid(axes, dim, "dvz_polar_axes_set_style"))
        return DVZ_ERROR;
    DvzAxisStyle resolved = _polar_default_style();
    if (style != NULL)
    {
        // Validate through the 2D resolver (previous ABI sizes, dashes, enums) on the private
        // formatter axis, then restore it.
        DvzAxis* helper = axes->label_axis;
        DvzAxisStyle saved = helper->style;
        DvzDim saved_dim = helper->dim;
        helper->dim = dim;
        DvzResult res = dvz_axis_set_style(helper, style);
        resolved = helper->style;
        helper->style = saved;
        helper->dim = saved_dim;
        if (res != DVZ_OK)
            return DVZ_ERROR;
    }
    const float lengths[] = {
        resolved.spine_width,       resolved.grid_width,  resolved.major_tick_width,
        resolved.major_tick_length, resolved.tick_gap_px, resolved.tick_size_px,
    };
    for (uint32_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++)
    {
        if (!isfinite(lengths[i]) || lengths[i] < 0.0f)
        {
            log_error("dvz_polar_axes_set_style: negative or non-finite length");
            return DVZ_ERROR;
        }
    }
    // Validate the dashes on the guide paths first so a refused dash keeps the previous style.
    DvzVisual* grid = dim == DVZ_DIM_X ? axes->rays : axes->rings;
    if (grid != NULL && dvz_path_set_dash(grid, &resolved.grid_dash) != DVZ_OK)
    {
        (void)dvz_path_set_dash(grid, &axes->style[dim].grid_dash);
        log_error("dvz_polar_axes_set_style: invalid grid dash");
        return DVZ_ERROR;
    }
    if (dim == DVZ_DIM_X && axes->spine != NULL &&
        dvz_path_set_dash(axes->spine, &resolved.spine_dash) != DVZ_OK)
    {
        (void)dvz_path_set_dash(grid, &axes->style[dim].grid_dash);
        (void)dvz_path_set_dash(axes->spine, &axes->style[dim].spine_dash);
        log_error("dvz_polar_axes_set_style: invalid spine dash");
        return DVZ_ERROR;
    }
    axes->style[dim] = resolved;
    if (dim == DVZ_DIM_Y)
        axes->label_axis->style = resolved;
    _polar_mark_dirty(axes);
    return DVZ_OK;
}



DvzResult dvz_polar_axes_set_rlabel_angle(DvzPolarAxes* axes, double theta)
{
    if (axes == NULL || !isfinite(theta))
    {
        log_error("dvz_polar_axes_set_rlabel_angle: NULL axes or non-finite angle");
        return DVZ_ERROR;
    }
    if (axes->rlabel_angle != theta)
    {
        axes->rlabel_angle = theta;
        // The radius-label ray moves labels only: the grid paths are not re-tessellated.
        _scene_polar_mark_relayout(axes);
    }
    return DVZ_OK;
}



DvzResult dvz_polar_axes_set_navigation(DvzPolarAxes* axes, uint32_t gestures)
{
    if (axes == NULL || (gestures & ~(uint32_t)DVZ_POLAR_NAV_ALL) != 0)
    {
        log_error("dvz_polar_axes_set_navigation: NULL axes or unknown gesture bits");
        return DVZ_ERROR;
    }
    axes->navigation = gestures;
    return DVZ_OK;
}



bool dvz_polar_axes_state(const DvzPolarAxes* axes, DvzPolarAxesState* out)
{
    if (axes == NULL || out == NULL || !DVZ_STRUCT_VALID_SIZE(out, DvzPolarAxesState))
        return false;
    *out = (DvzPolarAxesState){
        DVZ_STRUCT_INIT_FIELDS(DvzPolarAxesState),
        .rlabel_angle = axes->rlabel_angle,
        .r_view = axes->r_view,
        .theta_tick_count = axes->ticks[0].count,
        .r_tick_count = axes->ticks[1].count,
        .navigation = axes->navigation,
        .status = axes->status,
        .revision = axes->revision,
    };
    out->flags = axes->flags;
    return true;
}



/*************************************************************************************************/
/*  Ticks                                                                                        */
/*************************************************************************************************/

/**
 * Return the 2D automatic tick target for a pixel length (`_axis_target_tick_count`).
 */
static uint32_t _polar_tick_target(const DvzAxisTickPolicy* policy, double length_px)
{
    uint32_t target = policy->target_count;
    if (length_px > 0.0 && isfinite(length_px) && policy->min_pixel_spacing > 0.0f)
    {
        double pixel_target = floor(length_px / (double)policy->min_pixel_spacing) + 1.0;
        if (pixel_target > (double)target)
            target = pixel_target > (double)DVZ_POLAR_MAX_TICKS ? DVZ_POLAR_MAX_TICKS
                                                                : (uint32_t)pixel_target;
    }
    return target < 2 ? 2 : (target > DVZ_POLAR_MAX_TICKS ? DVZ_POLAR_MAX_TICKS : target);
}



/**
 * Fill nice-step linear ticks in [lo, hi]: the 2D step rule `nice(range / (target - 1))`.
 */
static void _polar_linear_ticks(double lo, double hi, uint32_t target, DvzPolarTicks* out)
{
    out->count = 0;
    const double range = hi - lo;
    if (!(range > 0.0) || !isfinite(range) || target < 2)
        return;
    // A rounded step can leave fewer than two multiples inside the range; raise the target.
    for (uint32_t t = target; t <= DVZ_POLAR_MAX_TICKS; t++)
    {
        const double step = _scene_nice_number(range / (double)(t - 1), true);
        if (!(step > 0.0) || !isfinite(step))
            return;
        const double first = ceil(lo / step - 1e-9) * step;
        out->count = 0;
        for (uint32_t k = 0; k < DVZ_POLAR_MAX_TICKS; k++)
        {
            double value = first + (double)k * step;
            if (value > hi + 1e-9 * step)
                break;
            if (fabs(value) < 1e-9 * step)
                value = 0.0;
            out->values[out->count++] = value;
        }
        if (out->count >= 2)
            return;
    }
}



/**
 * Resolve the radius ticks over the drawn radius range [r_in, r_view].
 */
static void _polar_radius_ticks(DvzPolarAxes* axes, const DvzPolarFrame* frame)
{
    ANN(axes);
    DvzPolarTicks* ticks = &axes->ticks[1];
    ticks->count = 0;
    const double lo = fmin(frame->r_in, frame->r_view);
    const double hi = fmax(frame->r_in, frame->r_view);
    const double tol = 1e-9 * fmax(fabs(hi - lo), DBL_MIN);
    const DvzAxisScaleDesc* scale = &frame->chain.scales[1];
    double values[DVZ_POLAR_MAX_TICKS];
    uint32_t count = 0;

    if (axes->explicit_ticks[1])
    {
        for (uint32_t i = 0; i < axes->explicit_count[1]; i++)
            values[count++] = axes->explicit_values[1][i];
    }
    else if (scale->kind == DVZ_AXIS_SCALE_LOG || scale->kind == DVZ_AXIS_SCALE_SYMLOG)
    {
        // The 2D log/symlog locators, with the Matplotlib tick space of the radial axis.
        DvzAxis* helper = axes->label_axis;
        helper->tick_policy = axes->tick_policy[1];
        helper->style = axes->style[1];
        if (scale->kind == DVZ_AXIS_SCALE_LOG)
            _axis_compute_log_ticks(helper, lo, hi, scale->base);
        else
            _axis_compute_symlog_ticks(helper, lo, hi, scale);
        for (uint32_t i = 0; i < helper->tick_count && count < DVZ_POLAR_MAX_TICKS; i++)
            values[count++] = helper->ticks[i];
    }
    else
    {
        const double length_px = (frame->rho_view - frame->rho_in) * frame->px_per_unit;
        DvzPolarTicks auto_ticks = {0};
        _polar_linear_ticks(
            lo, hi, _polar_tick_target(&axes->tick_policy[1], length_px), &auto_ticks);
        for (uint32_t i = 0; i < auto_ticks.count; i++)
            values[count++] = auto_ticks.values[i];
    }

    // Matplotlib RadialLocator: a full circle without a hole drops the ticks at or below the
    // origin (no label at the pole).
    const double r_origin = _axis_scale_inverse(scale, frame->chain.projection.rho0);
    const bool drop_origin = frame->full && !(frame->rho_in > 0.0) && isfinite(r_origin);
    uint32_t kept_index[DVZ_POLAR_MAX_TICKS];
    for (uint32_t i = 0; i < count; i++)
    {
        const double v = values[i];
        if (!(v >= lo - tol && v <= hi + tol))
            continue;
        if (drop_origin && v <= r_origin + tol)
            continue;
        kept_index[ticks->count] = i;
        ticks->values[ticks->count++] = v;
    }

    // Labels: explicit text, else the 2D formatter of the radius scale.
    if (axes->explicit_ticks[1] && axes->explicit_labels[1])
    {
        for (uint32_t i = 0; i < ticks->count; i++)
            dvz_strlcpy(
                ticks->labels[i], axes->explicit_text[1][kept_index[i]], DVZ_POLAR_LABEL_SIZE);
        return;
    }
    DvzAxisLabelPlan* plan = (DvzAxisLabelPlan*)dvz_calloc(1, sizeof(DvzAxisLabelPlan));
    bool planned = plan != NULL &&
                   _axis_label_plan(axes->label_axis, ticks->values, ticks->count, lo, hi, plan);
    // An offset label has no place on a polar plot: format the full values instead.
    if (planned && plan->has_offset_label)
        planned = false;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        if (planned)
            dvz_strlcpy(ticks->labels[i], plan->tick_labels[i], DVZ_POLAR_LABEL_SIZE);
        else
            dvz_snprintf(ticks->labels[i], DVZ_POLAR_LABEL_SIZE, "%g", ticks->values[i]);
    }
    dvz_free(plan);
}



/**
 * Fill the angle tick candidates for one target (auto sector ticks) or stride (full circle).
 */
static void _polar_angle_candidates(
    const DvzPolarAxes* axes, const DvzPolarFrame* frame, uint32_t target, uint32_t stride,
    DvzPolarTicks* out)
{
    out->count = 0;
    const double t0 = frame->theta[0];
    const double span = _polar_span(frame);
    const double tol = 1e-9 * span;
    const double span_deg = (frame->theta[1] - frame->theta[0]) * POLAR_DEG;
    if (axes->explicit_ticks[0])
    {
        for (uint32_t i = 0; i < axes->explicit_count[0]; i++)
        {
            const double v = axes->explicit_values[0][i];
            if (!(v >= t0 - tol && v <= frame->theta[1] + tol))
                continue;
            // A full turn draws theta_max on theta_min: one label.
            if (frame->full && v - t0 >= POLAR_TWO_PI - tol)
                continue;
            const uint32_t k = out->count++;
            out->values[k] = v;
            if (axes->explicit_labels[0])
                dvz_strlcpy(out->labels[k], axes->explicit_text[0][i], DVZ_POLAR_LABEL_SIZE);
            else
                _polar_format_theta(v, span_deg, out->labels[k], DVZ_POLAR_LABEL_SIZE);
        }
        return;
    }
    if (frame->full)
    {
        // Matplotlib ThetaLocator: min + arange(8) * 2 pi / 8, thinned by stride when crowded.
        for (uint32_t k = 0; k < 8; k += stride)
        {
            const uint32_t i = out->count++;
            out->values[i] = t0 + (double)k * POLAR_TWO_PI / 8.0;
            _polar_format_theta(out->values[i], span_deg, out->labels[i], DVZ_POLAR_LABEL_SIZE);
        }
        return;
    }
    // Sector: the 2D nice-step generator in degrees.
    DvzPolarTicks deg = {0};
    _polar_linear_ticks(t0 * POLAR_DEG, frame->theta[1] * POLAR_DEG, target, &deg);
    for (uint32_t i = 0; i < deg.count; i++)
    {
        const uint32_t k = out->count++;
        out->values[k] = deg.values[i] / POLAR_DEG;
        _polar_format_theta(out->values[k], span_deg, out->labels[k], DVZ_POLAR_LABEL_SIZE);
    }
}



/*************************************************************************************************/
/*  Overlay layout                                                                               */
/*************************************************************************************************/

/**
 * Measure one label in panel pixels: the text visual draws at `size * user_scale`.
 */
static void _polar_measure(
    DvzPolarAxes* axes, DvzPolarOverlay* ov, const char* text, float size, float us, double* w,
    double* h)
{
    float fw = 0.0f, fh = 0.0f;
    if (!_text_visual_measure(axes->panel->figure, axes->text, text, size, size, &fw, &fh) ||
        !(fw > 0.0f) || !(fh > 0.0f))
    {
        fw = POLAR_CHAR_WIDTH * size * (float)strlen(text);
        fh = size;
        ov->estimated = true;
    }
    *w = (double)(fw * us);
    *h = (double)(fh * us);
}



static void _polar_text_push(
    DvzPolarOverlay* ov, const char* text, const double center[2], const double panel_origin[2],
    float size, const uint8_t color[4])
{
    if (ov->text_count >= POLAR_TEXT_MAX)
        return;
    const uint32_t i = ov->text_count++;
    ov->strings[i] = text;
    ov->positions[i][0] = (float)(center[0] - panel_origin[0]);
    ov->positions[i][1] = (float)(center[1] - panel_origin[1]);
    ov->positions[i][2] = 0.0f;
    ov->anchors[i][0] = 0.5f;
    ov->anchors[i][1] = 0.5f;
    ov->sizes[i] = size;
    ov->colors[i] = (DvzColor){color[0], color[1], color[2], color[3]};
    ov->angles[i] = 0.0f;
}



/**
 * Return the outward distance from the spine to the angle labels, figure pixels.
 */
static double _polar_theta_label_offset(const DvzPolarAxes* axes, float us)
{
    const DvzAxisStyle* st = &axes->style[0];
    double d = (double)(st->tick_gap_px * us);
    if (st->show_spine)
        d += 0.5 * (double)(st->spine_width * us);
    if (st->show_major_ticks)
        d += (double)(st->major_tick_length * us);
    return d;
}



/**
 * Lay the angle labels out for the candidate ticks; return whether two labels overlap.
 */
static bool _polar_theta_layout(
    DvzPolarAxes* axes, const DvzPolarFrame* frame, const DvzPolarTicks* ticks, float us,
    DvzPolarOverlay* ov, double (*centers)[2], double (*sizes)[2], bool* valid)
{
    const DvzAxisStyle* st = &axes->style[0];
    const double offset = _polar_theta_label_offset(axes, us);
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        valid[i] = false;
        double p[2] = {0};
        if (!_polar_data_px(frame, ticks->values[i], frame->r_view, p))
            continue;
        double n[2] = {p[0] - frame->pole_px[0], p[1] - frame->pole_px[1]};
        const double len = hypot(n[0], n[1]);
        if (!(len > 0.0))
            continue;
        n[0] /= len;
        n[1] /= len;
        const double anchor[2] = {p[0] + n[0] * offset, p[1] + n[1] * offset};
        _polar_measure(
            axes, ov, ticks->labels[i], st->tick_size_px, us, &sizes[i][0], &sizes[i][1]);
        _polar_box_beyond(anchor, n, sizes[i][0], sizes[i][1], centers[i]);
        valid[i] = ticks->labels[i][0] != '\0';
    }
    // Overlap of consecutive labels (and the first and last on a full circle).
    const uint32_t n = ticks->count;
    for (uint32_t i = 0; i + 1 < n + (frame->full && n > 2 ? 1u : 0u); i++)
    {
        const uint32_t j = (i + 1) % n;
        if (!valid[i] || !valid[j])
            continue;
        if (fabs(centers[i][0] - centers[j][0]) < 0.5 * (sizes[i][0] + sizes[j][0]) &&
            fabs(centers[i][1] - centers[j][1]) < 0.5 * (sizes[i][1] + sizes[j][1]))
            return true;
    }
    return false;
}



/**
 * Resolve the angle ticks (thinned until the labels fit) and lay out their labels and marks.
 */
static void _polar_theta_overlay(
    DvzPolarAxes* axes, const DvzPolarFrame* frame, float us, const double origin[2],
    DvzPolarOverlay* ov)
{
    const DvzAxisStyle* st = &axes->style[0];
    DvzPolarTicks* ticks = &axes->ticks[0];
    double(*centers)[2] = dvz_calloc(DVZ_POLAR_MAX_TICKS, sizeof(*centers));
    double(*sizes)[2] = dvz_calloc(DVZ_POLAR_MAX_TICKS, sizeof(*sizes));
    bool* valid = (bool*)dvz_calloc(DVZ_POLAR_MAX_TICKS, sizeof(bool));
    if (centers == NULL || sizes == NULL || valid == NULL)
    {
        ticks->count = 0;
        goto cleanup;
    }

    const double arc_px = _polar_span(frame) * frame->rho_view * frame->px_per_unit;
    uint32_t target = _polar_tick_target(&axes->tick_policy[0], arc_px);
    uint32_t stride = 1;
    const bool labels = st->show_tick_labels;
    for (;;)
    {
        _polar_angle_candidates(axes, frame, target, stride, ticks);
        bool overlap =
            labels && _polar_theta_layout(axes, frame, ticks, us, ov, centers, sizes, valid);
        if (!overlap || axes->explicit_ticks[0])
            break;
        // Thin: fewer nice steps on a sector, every other 45 degrees on a full circle.
        if (frame->full)
        {
            if (stride >= 4)
                break;
            stride *= 2;
        }
        else
        {
            if (target <= 2 || ticks->count <= 2)
                break;
            target = ticks->count - 1 < target - 1 ? ticks->count - 1 : target - 1;
        }
    }

    const double tick_len = (double)(st->major_tick_length * us);
    const double spine_half = st->show_spine ? 0.5 * (double)(st->spine_width * us) : 0.0;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        double p[2] = {0};
        if (!_polar_data_px(frame, ticks->values[i], frame->r_view, p))
            continue;
        double n[2] = {p[0] - frame->pole_px[0], p[1] - frame->pole_px[1]};
        const double len = hypot(n[0], n[1]);
        if (!(len > 0.0))
            continue;
        n[0] /= len;
        n[1] /= len;
        if (st->show_major_ticks && tick_len > 0.0 && st->major_tick_width > 0.0f &&
            ov->seg_count < POLAR_SEGMENT_MAX)
        {
            const uint32_t s = ov->seg_count++;
            const double a[2] = {p[0] + n[0] * spine_half, p[1] + n[1] * spine_half};
            const double b[2] = {a[0] + n[0] * tick_len, a[1] + n[1] * tick_len};
            ov->starts[s][0] = (float)(a[0] - origin[0]);
            ov->starts[s][1] = (float)(a[1] - origin[1]);
            ov->starts[s][2] = 0.0f;
            ov->ends[s][0] = (float)(b[0] - origin[0]);
            ov->ends[s][1] = (float)(b[1] - origin[1]);
            ov->ends[s][2] = 0.0f;
            const uint8_t* c = st->major_tick_color;
            ov->seg_colors[s] = (DvzColor){c[0], c[1], c[2], c[3]};
            ov->seg_widths[s] = st->major_tick_width; // screen-space: scaled at upload
            _polar_bounds_add(
                ov, frame, p, fmin(a[0], b[0]), fmin(a[1], b[1]), fmax(a[0], b[0]),
                fmax(a[1], b[1]));
        }
        if (!labels || !valid[i])
            continue;
        _polar_text_push(
            ov, ticks->labels[i], centers[i], origin, st->tick_size_px, st->major_tick_color);
        memcpy(axes->label_center[0][i], centers[i], sizeof(centers[i]));
        memcpy(axes->label_size[0][i], sizes[i], sizeof(sizes[i]));
        _polar_bounds_add(
            ov, frame, p, centers[i][0] - 0.5 * sizes[i][0], centers[i][1] - 0.5 * sizes[i][1],
            centers[i][0] + 0.5 * sizes[i][0], centers[i][1] + 0.5 * sizes[i][1]);
    }

cleanup:
    dvz_free(centers);
    dvz_free(sizes);
    dvz_free(valid);
}



/**
 * Lay out the radius labels: on a full circle at their DATA point on the radius-label ray
 * (Matplotlib: bottom-left aligned, no pad); on a sector outside the start edge, anchored on the
 * edge's outward normal beyond the tick gap.
 */
static void _polar_radius_overlay(
    DvzPolarAxes* axes, const DvzPolarFrame* frame, float us, const double origin[2],
    DvzPolarOverlay* ov)
{
    const DvzAxisStyle* st = &axes->style[1];
    const DvzPolarTicks* ticks = &axes->ticks[1];
    if (!st->show_tick_labels)
        return;
    // The start edge in Matplotlib's sense: theta_min with a counterclockwise direction,
    // theta_max with a clockwise one (both are the edge drawn first on screen).
    const double edge_theta = frame->theta_direction > 0.0 ? frame->theta[0] : frame->theta[1];
    const double inner_theta = frame->theta_direction > 0.0
                                   ? frame->theta[0] + 1e-3 * _polar_span(frame)
                                   : frame->theta[1] - 1e-3 * _polar_span(frame);
    const double gap = (double)(st->tick_gap_px * us);
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        const char* text = ticks->labels[i];
        if (text[0] == '\0')
            continue;
        double w = 0.0, h = 0.0;
        _polar_measure(axes, ov, text, st->tick_size_px, us, &w, &h);
        double center[2] = {0};
        double p[2] = {0};
        if (frame->full)
        {
            if (!_polar_data_px(frame, axes->rlabel_angle, ticks->values[i], p))
                continue;
            center[0] = p[0] + 0.5 * w;
            center[1] = p[1] - 0.5 * h;
        }
        else
        {
            double q[2] = {0};
            if (!_polar_data_px(frame, edge_theta, ticks->values[i], p) ||
                !_polar_data_px(frame, inner_theta, ticks->values[i], q))
                continue;
            double e[2] = {p[0] - frame->pole_px[0], p[1] - frame->pole_px[1]};
            const double len = hypot(e[0], e[1]);
            if (!(len > 0.0))
            {
                // A tick at the pole: point away from the sector's interior.
                e[0] = p[0] - q[0];
                e[1] = p[1] - q[1];
            }
            double n[2] = {-e[1], e[0]};
            const double nl = hypot(n[0], n[1]);
            if (!(nl > 0.0))
                continue;
            n[0] /= nl;
            n[1] /= nl;
            // The outward normal of the edge points away from the interior.
            if (n[0] * (q[0] - p[0]) + n[1] * (q[1] - p[1]) > 0.0)
            {
                n[0] = -n[0];
                n[1] = -n[1];
            }
            const double anchor[2] = {p[0] + n[0] * gap, p[1] + n[1] * gap};
            _polar_box_beyond(anchor, n, w, h, center);
        }
        _polar_text_push(ov, text, center, origin, st->tick_size_px, st->major_tick_color);
        memcpy(axes->label_center[1][i], center, sizeof(center));
        axes->label_size[1][i][0] = w;
        axes->label_size[1][i][1] = h;
        _polar_bounds_add(
            ov, frame, p, center[0] - 0.5 * w, center[1] - 0.5 * h, center[0] + 0.5 * w,
            center[1] + 0.5 * h);
    }
}



/**
 * Grow the overlay bounds by the spine stroke: half its width around the outline of the drawn
 * region (the outer arc; on a sector also the inner arc, or the pole without a hole), sampled
 * in DATA angle. The labels alone leave the stroke straddling the plot box edge.
 *
 * @param axes polar axes and spine style
 * @param frame resolved plot and polar bounds
 * @param us figure user scale
 * @param ov overlay whose bounds are extended
 */
static void
_polar_spine_bounds(DvzPolarAxes* axes, const DvzPolarFrame* frame, float us, DvzPolarOverlay* ov)
{
    const DvzAxisStyle* st = &axes->style[0];
    if (!st->show_spine || !(st->spine_width > 0.0f))
        return;
    const double half = 0.5 * (double)(st->spine_width * us);
    const double t0 = frame->theta[0];
    const double span = _polar_span(frame);
    const double radii[2] = {frame->r_view, frame->r_in};
    // On a full circle the inner arc lies inside the outer one.
    const uint32_t arcs = frame->full ? 1u : 2u;
    for (uint32_t a = 0; a < arcs; a++)
    {
        for (uint32_t i = 0; i <= DVZ_POLAR_SPINE_SAMPLES; i++)
        {
            double p[2] = {0};
            const double theta = t0 + span * (double)i / (double)DVZ_POLAR_SPINE_SAMPLES;
            if (!_polar_data_px(frame, theta, radii[a], p))
                continue;
            _polar_bounds_add(ov, frame, p, p[0] - half, p[1] - half, p[0] + half, p[1] + half);
        }
    }
}



/**
 * Resolve the ticks and lay out the pixel overlay of one frame.
 */
static void
_polar_layout(DvzPolarAxes* axes, const DvzPolarFrame* frame, float us, DvzPolarOverlay* ov)
{
    memset(ov, 0, sizeof(*ov));
    memset(axes->label_center, 0, sizeof(axes->label_center));
    memset(axes->label_size, 0, sizeof(axes->label_size));
    float qx = 0.0f, qy = 0.0f, qw = 0.0f, qh = 0.0f;
    _scene_panel_pixel_rect(axes->panel, &qx, &qy, &qw, &qh);
    const double origin[2] = {(double)qx, (double)qy};
    _polar_radius_ticks(axes, frame);
    _polar_theta_overlay(axes, frame, us, origin, ov);
    _polar_radius_overlay(axes, frame, us, origin, ov);
    _polar_spine_bounds(axes, frame, us, ov);
}



/**
 * Return the logical-pixel reserve for one side of the plot box.
 *
 * @param over guide overflow in figure pixels
 * @param s figure pixels per logical pixel
 * @return overflow and outer clearance, or zero when no guide ink overflows
 */
static float _polar_band(double over, double s)
{
    return over > 0.0 ? (float)(over / s) + DVZ_POLAR_OUTER_CLEARANCE_PX : 0.0f;
}



/**
 * Return the reserve (logical pixels) that keeps the navigation-free overlay bounds around the
 * plot box, plus the outer clearance on each side the bounds overflow.
 */
static DvzPanelReserve
_polar_overflow_reserve(const DvzPolarFrame* frame, const DvzPolarOverlay* ov, float us)
{
    DvzPanelReserve r = {0};
    if (!ov->has_bounds)
        return r;
    const DvzRect* p = &frame->plot;
    const double s = (double)us;
    r.left_px = _polar_band((double)p->x - ov->bounds[0], s);
    r.top_px = _polar_band((double)p->y - ov->bounds[1], s);
    r.right_px = _polar_band(ov->bounds[2] - (double)(p->x + p->width), s);
    r.bottom_px = _polar_band(ov->bounds[3] - (double)(p->y + p->height), s);
    return r;
}



static bool _polar_reserve_close(const DvzPanelReserve* a, const DvzPanelReserve* b)
{
    const float t = DVZ_POLAR_RESERVE_TOL_PX;
    return fabsf(a->left_px - b->left_px) <= t && fabsf(a->right_px - b->right_px) <= t &&
           fabsf(a->top_px - b->top_px) <= t && fabsf(a->bottom_px - b->bottom_px) <= t;
}



static void _polar_set_reserve(DvzPolarAxes* axes, const DvzPanelReserve* reserve)
{
    const bool had = axes->has_reserve;
    const DvzPanelReserve old = axes->reserve;
    axes->has_reserve = reserve != NULL;
    axes->reserve = reserve != NULL ? *reserve : (DvzPanelReserve){0};
    if (had != axes->has_reserve || memcmp(&old, &axes->reserve, sizeof(old)) != 0)
        _scene_panel_refresh_axis_reserve(axes->panel);
}



/*************************************************************************************************/
/*  DATA geometry                                                                                */
/*************************************************************************************************/

typedef struct
{
    uint32_t count;    /* vertices */
    uint32_t subpaths; /* subpaths */
    vec3* pos;         /* DATA (theta, r, 0) */
    uint32_t* lengths; /* vertices per subpath */
    uint32_t capacity;
    uint32_t sub_capacity;
} DvzPolarPolyline;



static void _polar_poly_point(DvzPolarPolyline* pl, double theta, double r)
{
    if (pl->count >= pl->capacity)
        return;
    pl->pos[pl->count][0] = (float)theta;
    pl->pos[pl->count][1] = (float)r;
    pl->pos[pl->count][2] = 0.0f;
    pl->count++;
}



/** Append an arc at radius r from theta a to theta b, vertices at most a quarter turn apart. */
static uint32_t _polar_poly_arc(DvzPolarPolyline* pl, double a, double b, double r, bool first)
{
    const double span = fabs(b - a);
    uint32_t steps = (uint32_t)ceil(span / POLAR_ARC_STEP - 1e-9);
    steps = steps < 1 ? 1 : (steps > POLAR_ARC_MAX - 1 ? POLAR_ARC_MAX - 1 : steps);
    uint32_t added = 0;
    for (uint32_t k = first ? 0u : 1u; k <= steps; k++)
    {
        _polar_poly_point(pl, a + (b - a) * (double)k / (double)steps, r);
        added++;
    }
    return added;
}



static void _polar_poly_end(DvzPolarPolyline* pl, uint32_t length)
{
    if (length >= 2 && pl->subpaths < pl->sub_capacity)
        pl->lengths[pl->subpaths++] = length;
    else
        pl->count -= length;
}



/**
 * Upload one guide polyline set with one color and width, or hide the visual.
 */
static bool _polar_upload_path(
    DvzVisual* visual, const DvzPolarPolyline* pl, const uint8_t color[4], float width)
{
    if (visual == NULL)
        return false;
    if (pl->count < 2 || pl->subpaths == 0 || !(width > 0.0f))
    {
        _polar_show(visual, false);
        return true;
    }
    DvzColor* col = (DvzColor*)dvz_calloc(pl->count, sizeof(DvzColor));
    float* w = (float*)dvz_calloc(pl->count, sizeof(float));
    bool ok = false;
    if (col != NULL && w != NULL)
    {
        for (uint32_t i = 0; i < pl->count; i++)
        {
            col[i] = (DvzColor){color[0], color[1], color[2], color[3]};
            w[i] = width; // screen-space: scaled at upload
        }
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position", .data = pl->pos, .item_count = pl->count},
            {.attr_name = "color", .data = col, .item_count = pl->count},
            {.attr_name = "line_width", .data = w, .item_count = pl->count},
        };
        ok = dvz_visual_set_data_many(visual, updates, 3) == 0 &&
             dvz_path_set_subpaths(visual, pl->subpaths, pl->lengths) == DVZ_OK;
    }
    dvz_free(col);
    dvz_free(w);
    _polar_show(visual, ok);
    return ok;
}



/**
 * Rebuild the grid rays and rings and the spine as DATA paths.
 */
static void _polar_rebuild_geometry(DvzPolarAxes* axes, const DvzPolarFrame* frame)
{
    const uint32_t cap = POLAR_STYLE_GRID_MAX + 4u * POLAR_ARC_MAX;
    DvzPolarPolyline pl = {
        .pos = (vec3*)dvz_calloc(cap, sizeof(vec3)),
        .lengths = (uint32_t*)dvz_calloc(2u * DVZ_POLAR_MAX_TICKS + 2u, sizeof(uint32_t)),
        .capacity = cap,
        .sub_capacity = 2u * DVZ_POLAR_MAX_TICKS + 2u,
    };
    if (pl.pos == NULL || pl.lengths == NULL)
    {
        _polar_hide_all(axes);
        goto cleanup;
    }
    const double t0 = frame->theta[0];
    const double t1 = frame->full ? frame->theta[0] + POLAR_TWO_PI : frame->theta[1];
    const double r_in = frame->r_in, r_out = frame->r_view;
    const bool hole = frame->rho_in > 0.0;

    // Rays at the angle ticks, from the inner radius to the spine.
    if (axes->grid[0])
    {
        for (uint32_t i = 0; i < axes->ticks[0].count; i++)
        {
            const double theta = axes->ticks[0].values[i];
            _polar_poly_point(&pl, theta, r_in);
            _polar_poly_point(&pl, theta, r_out);
            _polar_poly_end(&pl, 2);
        }
    }
    const DvzAxisStyle* sx = &axes->style[0];
    (void)_polar_upload_path(
        axes->rays, &pl, sx->grid_color, axes->grid[0] ? sx->grid_width : 0.0f);

    // Rings at the radius ticks.
    pl.count = 0;
    pl.subpaths = 0;
    if (axes->grid[1])
    {
        for (uint32_t i = 0; i < axes->ticks[1].count; i++)
        {
            const double r = axes->ticks[1].values[i];
            _polar_poly_end(&pl, _polar_poly_arc(&pl, t0, t1, r, true));
        }
    }
    const DvzAxisStyle* sy = &axes->style[1];
    (void)_polar_upload_path(
        axes->rings, &pl, sy->grid_color, axes->grid[1] ? sy->grid_width : 0.0f);

    // Spine: the outer ring; a sector adds its two edges; a hole adds the inner arc.
    pl.count = 0;
    pl.subpaths = 0;
    if (sx->show_spine)
    {
        if (frame->full)
        {
            _polar_poly_end(&pl, _polar_poly_arc(&pl, t0, t1, r_out, true));
            if (hole)
                _polar_poly_end(&pl, _polar_poly_arc(&pl, t0, t1, r_in, true));
        }
        else
        {
            uint32_t n = 0;
            _polar_poly_point(&pl, t0, r_in);
            n++;
            _polar_poly_point(&pl, t0, r_out);
            n++;
            n += _polar_poly_arc(&pl, t0, t1, r_out, false);
            _polar_poly_point(&pl, t1, r_in);
            n++;
            if (hole)
                n += _polar_poly_arc(&pl, t1, t0, r_in, false);
            _polar_poly_end(&pl, n);
        }
    }
    (void)_polar_upload_path(
        axes->spine, &pl, sx->spine_color, sx->show_spine ? sx->spine_width : 0.0f);
    axes->geometry_rebuilds++;
    axes->geometry_valid = true;

cleanup:
    dvz_free(pl.pos);
    dvz_free(pl.lengths);
}



/**
 * Upload the pixel overlay (tick marks and labels).
 */
static void _polar_upload_overlay(DvzPolarAxes* axes, const DvzPolarOverlay* ov)
{
    bool marks_ok = false;
    if (ov->seg_count > 0)
    {
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position_start", .data = ov->starts, .item_count = ov->seg_count},
            {.attr_name = "position_end", .data = ov->ends, .item_count = ov->seg_count},
            {.attr_name = "color", .data = ov->seg_colors, .item_count = ov->seg_count},
            {.attr_name = "line_width", .data = ov->seg_widths, .item_count = ov->seg_count},
        };
        marks_ok = dvz_visual_set_data_many(axes->marks, updates, 4) == 0;
    }
    _polar_show(axes->marks, marks_ok);

    bool text_ok = false;
    if (ov->text_count > 0)
    {
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position", .data = ov->positions, .item_count = ov->text_count},
            {.attr_name = "anchor", .data = ov->anchors, .item_count = ov->text_count},
            {.attr_name = "size", .data = ov->sizes, .item_count = ov->text_count},
            {.attr_name = "color", .data = ov->colors, .item_count = ov->text_count},
            {.attr_name = "angle", .data = ov->angles, .item_count = ov->text_count},
        };
        text_ok = dvz_visual_set_strings(axes->text, "text", ov->strings, ov->text_count) == 0 &&
                  dvz_visual_set_data_many(axes->text, updates, 5) == 0;
    }
    _polar_show_text(axes, text_ok);
    axes->revision++;
}



/*************************************************************************************************/
/*  Frame preparation                                                                            */
/*************************************************************************************************/

static void _polar_prepare_hidden(DvzPolarAxes* axes, uint32_t status)
{
    _polar_hide_all(axes);
    _polar_set_reserve(axes, NULL);
    axes->ticks[0].count = 0;
    axes->ticks[1].count = 0;
    axes->status = status;
    axes->dirty = false;
}



/**
 * Prepare the polar axes of one panel for the next frame.
 *
 * @param axes the polar axes
 */
static void _polar_prepare(DvzPolarAxes* axes)
{
    ANN(axes);
    DvzPanel* panel = axes->panel;
    if (!axes->visible)
    {
        _polar_prepare_hidden(axes, DVZ_POLAR_AXES_STATUS_OK);
        return;
    }
    if (panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR)
    {
        axes->drag = DVZ_POLAR_DRAG_NONE;
        _polar_prepare_hidden(axes, DVZ_POLAR_AXES_STATUS_NO_POLAR);
        return;
    }

    const float us = _scene_scale_or_one(panel->figure->user_scale);
    const float screen = _scene_screen_scale(panel->figure);
    float panel_px[4] = {0};
    _scene_panel_pixel_rect(panel, &panel_px[0], &panel_px[1], &panel_px[2], &panel_px[3]);

    DvzPolarFrame frame = {0};
    if (!_panel_polar_frame(panel, &frame))
    {
        _polar_prepare_hidden(axes, DVZ_POLAR_AXES_STATUS_DEGENERATE);
        return;
    }
    // Nothing changed since the last prepared frame: same view, rectangle and scales.
    if (!axes->dirty && axes->overlay_valid && axes->geometry_valid &&
        memcmp(axes->key_uv_to_px, frame.uv_to_px, sizeof(frame.uv_to_px)) == 0 &&
        memcmp(axes->key_panel_px, panel_px, sizeof(panel_px)) == 0 &&
        axes->key_user_scale == us && axes->key_screen_scale == screen &&
        axes->key_theta[0] == frame.theta[0] && axes->key_theta[1] == frame.theta[1] &&
        axes->key_r[0] == frame.r_in && axes->key_r[1] == frame.r_view &&
        axes->key_rho0 == frame.chain.projection.rho0)
        return;

    DvzPolarOverlay* ov = (DvzPolarOverlay*)dvz_calloc(1, sizeof(DvzPolarOverlay));
    if (ov == NULL)
    {
        _polar_prepare_hidden(axes, DVZ_POLAR_AXES_STATUS_DEGENERATE);
        return;
    }

    // Grow the reserve until the measured labels fit around the plot box (each layout reads
    // the plot box the previous reserve left).
    const bool aligned = _scene_panel_is_aligned(panel);
    // A rotation drag keeps the plot box: the reserve is held until the drag ends.
    const bool hold = axes->drag == DVZ_POLAR_DRAG_ROTATE && axes->has_reserve;
    bool stable = false;
    if (hold)
    {
        _polar_layout(axes, &frame, us, ov);
        stable = true;
    }
    for (uint32_t it = 0; !hold && it < DVZ_POLAR_RESERVE_ITERATIONS; it++)
    {
        _polar_layout(axes, &frame, us, ov);
        DvzPanelReserve next = _polar_overflow_reserve(&frame, ov, us);
        if (axes->has_reserve && _polar_reserve_close(&next, &axes->reserve))
        {
            stable = true;
            break;
        }
        // Converge from above: keep the larger band when the layout oscillates.
        if (it + 1 >= DVZ_POLAR_RESERVE_ITERATIONS / 2 && axes->has_reserve)
        {
            next.left_px = fmaxf(next.left_px, axes->reserve.left_px);
            next.right_px = fmaxf(next.right_px, axes->reserve.right_px);
            next.top_px = fmaxf(next.top_px, axes->reserve.top_px);
            next.bottom_px = fmaxf(next.bottom_px, axes->reserve.bottom_px);
        }
        _polar_set_reserve(axes, &next);
        // An aligned grid solves its bands from the natural measure next frame.
        if (aligned)
            break;
        if (!_panel_polar_frame(panel, &frame))
        {
            dvz_free(ov);
            _polar_prepare_hidden(axes, DVZ_POLAR_AXES_STATUS_DEGENERATE);
            return;
        }
    }
    if (!stable)
    {
        // Lay out once more on the final plot box; the next frame refines the reserve.
        _polar_layout(axes, &frame, us, ov);
        _scene_notify_request_frame(panel->figure);
    }

    axes->status = DVZ_POLAR_AXES_STATUS_OK;
    axes->flags = ov->estimated ? DVZ_POLAR_AXES_STATE_TEXT_ESTIMATED : 0u;
    axes->r_view = frame.r_view;

    // DATA geometry key: drawn region, tick values, style and grid switches (through dirty).
    bool key_same = axes->geometry_valid && !axes->dirty && axes->key_theta[0] == frame.theta[0] &&
                    axes->key_theta[1] == frame.theta[1] && axes->key_r[0] == frame.r_in &&
                    axes->key_r[1] == frame.r_view &&
                    axes->key_rho0 == frame.chain.projection.rho0 && axes->key_full == frame.full;
    for (uint32_t d = 0; d < 2 && key_same; d++)
    {
        key_same = axes->key_count[d] == axes->ticks[d].count &&
                   memcmp(
                       axes->key_values[d], axes->ticks[d].values,
                       axes->ticks[d].count * sizeof(double)) == 0;
    }
    if (!key_same)
    {
        _polar_rebuild_geometry(axes, &frame);
        axes->key_theta[0] = frame.theta[0];
        axes->key_theta[1] = frame.theta[1];
        axes->key_r[0] = frame.r_in;
        axes->key_r[1] = frame.r_view;
        axes->key_rho0 = frame.chain.projection.rho0;
        axes->key_full = frame.full;
        for (uint32_t d = 0; d < 2; d++)
        {
            axes->key_count[d] = axes->ticks[d].count;
            memcpy(
                axes->key_values[d], axes->ticks[d].values, axes->ticks[d].count * sizeof(double));
        }
    }

    _polar_upload_overlay(axes, ov);
    memcpy(axes->key_uv_to_px, frame.uv_to_px, sizeof(frame.uv_to_px));
    _scene_panel_pixel_rect(panel, &panel_px[0], &panel_px[1], &panel_px[2], &panel_px[3]);
    memcpy(axes->key_panel_px, panel_px, sizeof(panel_px));
    axes->key_user_scale = us;
    axes->key_screen_scale = screen;
    axes->overlay_valid = stable;
    axes->dirty = false;
    dvz_free(ov);
}



/**
 * Refresh one panel's polar layout and reserves before aligned-grid band measurement.
 *
 * @param panel the panel; no-op without polar axes or an owning figure
 */
void _scene_panel_polar_prepare(DvzPanel* panel)
{
    if (panel != NULL && panel->polar_axes != NULL && panel->figure != NULL)
        _polar_prepare(panel->polar_axes);
}



void _scene_prepare_polar_visuals(DvzFigure* figure)
{
    if (figure == NULL)
        return;
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        DvzPanel* panel = &figure->panels[pi];
        if (panel->polar_axes != NULL && panel->figure == figure)
            _polar_prepare(panel->polar_axes);
    }
}
