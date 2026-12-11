/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Axis style tests: label colors, minor grid and plot face                                     */
/*************************************************************************************************/

/*
 * The CPU tests read the uploaded guide state (text colors, grid subpaths, attachment slots).
 * The GPU tests read rendered pixels: paint order (background, plot face, grid, data), GPU
 * dashes, label ink colors, DPR, user scale, pan and resize, and the runtime query.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/prepare_internal.h"
#include "core/generated_visual_policy.h"
#include "datoviz/scene.h"
#include "datoviz/scene/camera.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/_visual_internal.h"

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "paint_capture.h"
#endif



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

static const uint8_t AS_RED[4] = {230, 20, 20, 255};
static const uint8_t AS_BLUE[4] = {20, 20, 230, 255};
static const uint8_t AS_GREEN[4] = {0, 170, 0, 255};
static const uint8_t AS_MAGENTA[4] = {220, 0, 220, 255};
static const double AS_MAJORS[6] = {0.0, 2.0, 4.0, 6.0, 8.0, 10.0};



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Run the layout part of one frame twice: layouts, axes, text.
 *
 * @param figure the figure
 * @return true
 */
static bool _as_frame(DvzFigure* figure)
{
    for (uint32_t i = 0; i < 2; i++)
    {
        (void)_scene_figure_resolve_layouts(figure);
        _scene_prepare_axis_visuals(figure);
        _scene_prepare_text_visuals(figure);
    }
    return true;
}



/**
 * Return the number of uploaded positions of a visual.
 *
 * @param visual the visual, or NULL
 * @return position count, 0 for NULL
 */
static uint64_t _as_points(const DvzVisual* visual)
{
    if (visual == NULL)
        return 0;
    int idx = _attr_index(visual, "position");
    return idx < 0 ? 0 : visual->attrs[idx].item_count;
}



/**
 * Return the uploaded color of one guide vertex.
 *
 * @param visual the path visual
 * @param index the vertex index
 * @return the color
 */
static DvzColor _as_color(const DvzVisual* visual, uint32_t index)
{
    int idx = _attr_index(visual, "color");
    if (idx < 0 || index >= visual->attrs[idx].item_count)
        return (DvzColor){0};
    return ((const DvzColor*)visual->attrs[idx].data)[index];
}



static bool _as_rgba_eq(DvzColor c, const uint8_t rgba[4])
{
    return c.r == rgba[0] && c.g == rgba[1] && c.b == rgba[2] && c.a == rgba[3];
}



/**
 * Return the attachment slot of a visual in a panel.
 *
 * @param panel the panel
 * @param visual the visual
 * @return the slot, or NULL
 */
static const DvzPanelAttach* _as_slot(const DvzPanel* panel, const DvzVisual* visual)
{
    for (uint32_t i = 0; visual != NULL && i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual)
            return &panel->visuals[i];
    return NULL;
}



/**
 * Count the attachments of a panel with one generated role.
 *
 * @param panel the panel
 * @param role the generated role
 * @return the attachment count
 */
static uint32_t _as_role_count(const DvzPanel* panel, DvzGeneratedVisualRole role)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        count += panel->visuals[i].has_generated_role && panel->visuals[i].generated_role == role;
    return count;
}



/**
 * Set explicit majors every 2 on [0, 10] and the AUTO minor locator with `ndivs` divisions.
 *
 * @param axis the axis
 * @param ndivs minor divisions per major interval
 * @return 0 on success
 */
static int _as_ticks(DvzAxis* axis, uint32_t ndivs)
{
    DvzAxisTicks majors = {
        DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 6, .values = AS_MAJORS};
    AT(dvz_axis_set_ticks(axis, &majors) == DVZ_OK);
    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    policy.minor_locator = DVZ_AXIS_MINOR_LOCATOR_AUTO;
    policy.minor_ndivs = ndivs;
    AT(dvz_axis_set_tick_policy(axis, &policy) == DVZ_OK);
    return 0;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Appended style fields: defaults keep the label colors and draw no minor grid, the previous ABI
 * size ignores the appended bytes, and invalid minor grid widths and dashes are refused.
 */
static int test_axis_style_abi(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzAxisStyle d = dvz_axis_style();
    AT(d.struct_size == sizeof(DvzAxisStyle));
    AT(!d.has_tick_label_color && !d.has_axis_label_color && !d.show_minor_grid);
    AT(memcmp(d.minor_grid_color, d.grid_color, 4) == 0);
    AT(d.minor_grid_width == d.grid_width && d.minor_grid_dash.count == 0);

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    AT(axis != NULL);
    AT(axis->minor_grid_visual == NULL);

    // A style of the previous size: the appended bytes hold garbage and must be ignored.
    DvzAxisStyle legacy = dvz_axis_style();
    legacy.struct_size = (uint32_t)offsetof(DvzAxisStyle, has_tick_label_color);
    legacy.major_tick_color[0] = 7;
    legacy.has_tick_label_color = true;
    legacy.has_axis_label_color = true;
    legacy.show_minor_grid = true;
    legacy.minor_grid_width = -5.0f;
    legacy.minor_grid_dash.count = 99;
    AT(dvz_axis_set_style(axis, &legacy) == DVZ_OK);
    AT(axis->style.struct_size == sizeof(DvzAxisStyle));
    AT(axis->style.major_tick_color[0] == 7);
    AT(!axis->style.has_tick_label_color && !axis->style.has_axis_label_color);
    AT(!axis->style.show_minor_grid && axis->style.minor_grid_width == 1.0f);
    AT(axis->style.minor_grid_dash.count == 0 && axis->minor_grid_visual == NULL);

    // Invalid minor grid widths and dashes reject the whole style.
    DvzAxisStyle bad = dvz_axis_style();
    bad.show_minor_grid = true;
    bad.minor_grid_width = -1.0f;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(axis, &bad) != DVZ_OK);
    bad.minor_grid_width = NAN;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(axis, &bad) != DVZ_OK);
    bad.minor_grid_width = 1.0f;
    bad.minor_grid_dash.count = 2;
    bad.minor_grid_dash.pattern_px[0] = -3.0f;
    bad.minor_grid_dash.pattern_px[1] = 2.0f;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(axis, &bad) != DVZ_OK);
    AT(axis->style.major_tick_color[0] == 7 && !axis->style.show_minor_grid);
    AT(axis->minor_grid_visual == NULL);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check the colors of one axis' uploaded text items.
 *
 * @param axis the axis
 * @param label the axis label
 * @param offset the offset text
 * @param tick expected tick-label color
 * @param offset_color expected offset-text color
 * @param label_color expected axis-label color
 * @return 0 on success
 */
static int _as_check_text_colors(
    const DvzAxis* axis, const char* label, const char* offset, const uint8_t tick[4],
    const uint8_t offset_color[4], const uint8_t label_color[4])
{
    uint32_t ticks = 0, labels = 0, offsets = 0;
    for (uint32_t i = 0; i < axis->text_count; i++)
    {
        const uint8_t* expected = tick;
        if (strcmp(axis->text_labels[i], label) == 0)
        {
            expected = label_color;
            labels++;
        }
        else if (offset != NULL && strcmp(axis->text_labels[i], offset) == 0)
        {
            expected = offset_color;
            offsets++;
        }
        else
            ticks++;
        if (memcmp(axis->text_colors[i], expected, 4) != 0)
            log_error(
                "text '%s' color %u,%u,%u,%u, expected %u,%u,%u,%u", axis->text_labels[i],
                axis->text_colors[i][0], axis->text_colors[i][1], axis->text_colors[i][2],
                axis->text_colors[i][3], expected[0], expected[1], expected[2], expected[3]);
        AT(memcmp(axis->text_colors[i], expected, 4) == 0);
    }
    AT(ticks >= 2 && labels == 1 && offsets == (offset != NULL ? 1u : 0u));
    return 0;
}



/**
 * Tick labels keep the major tick color and the axis label the spine color by default; explicit
 * tick-label and axis-label colors replace them, and the offset text follows the tick labels.
 * The tick marks keep their own color.
 */
static int test_axis_style_label_colors(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 600, 500, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzPanelAxes2DDesc axes = dvz_panel_axes_2d_desc();
    axes.x_label = "time";
    axes.y_label = "signal";
    AT(dvz_panel_set_axes_2d(panel, &axes) == DVZ_OK);
    // A narrow Y range far from zero gets an offset text.
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 1000000.0, 1000000.00001) == DVZ_OK);
    DvzAxis* axis[2] = {dvz_panel_axis(panel, DVZ_DIM_X), dvz_panel_axis(panel, DVZ_DIM_Y)};
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxisStyle style = axis[d]->style;
        dvz_memcpy(style.major_tick_color, 4, AS_RED, 4);
        dvz_memcpy(style.spine_color, 4, AS_BLUE, 4);
        AT(dvz_axis_set_style(axis[d], &style) == DVZ_OK);
    }
    _as_frame(figure);
    AT(_as_check_text_colors(axis[0], "time", NULL, AS_RED, AS_BLUE, AS_BLUE) == 0);
    AT(_as_check_text_colors(axis[1], "signal", "+1000000", AS_RED, AS_BLUE, AS_BLUE) == 0);

    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxisStyle style = axis[d]->style;
        style.has_tick_label_color = true;
        style.has_axis_label_color = true;
        dvz_memcpy(style.tick_label_color, 4, AS_GREEN, 4);
        dvz_memcpy(style.axis_label_color, 4, AS_MAGENTA, 4);
        AT(dvz_axis_set_style(axis[d], &style) == DVZ_OK);
    }
    _as_frame(figure);
    AT(_as_check_text_colors(axis[0], "time", NULL, AS_GREEN, AS_GREEN, AS_MAGENTA) == 0);
    AT(_as_check_text_colors(axis[1], "signal", "+1000000", AS_GREEN, AS_GREEN, AS_MAGENTA) ==
       0);
    // The marks keep the tick and spine colors.
    for (uint32_t d = 0; d < 2; d++)
    {
        uint32_t red = 0, green = 0;
        for (uint32_t i = 0; i < (uint32_t)_as_points(axis[d]->visual); i++)
        {
            DvzColor c = _as_color(axis[d]->visual, i);
            red += _as_rgba_eq(c, AS_RED);
            green += _as_rgba_eq(c, AS_GREEN);
        }
        AT(red > 0 && green == 0);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * The minor grid draws one line per drawn minor tick, from its own GPU-dashed path visual
 * below the data, whether or not the minor marks show. Overflow draws no minor tick and no
 * minor grid line, and a fitting view brings both back. Linear subdivision minors get the same
 * lines. The major grid is unchanged.
 */
static int test_axis_style_minor_grid(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    AT(_as_ticks(axis, 4) == 0);
    DvzAxisStyle style = axis->style;
    style.show_grid = true;
    style.show_minor_grid = true;
    style.show_minor_ticks = true;
    // A dashed minor tick gets its own mark visual, so its marks can be counted.
    style.minor_tick_dash.count = 2;
    style.minor_tick_dash.pattern_px[0] = 1.0f;
    style.minor_tick_dash.pattern_px[1] = 1.0f;
    dvz_memcpy(style.minor_grid_color, 4, AS_GREEN, 4);
    style.minor_grid_width = 1.5f;
    style.minor_grid_dash.count = 2;
    style.minor_grid_dash.pattern_px[0] = 3.0f;
    style.minor_grid_dash.pattern_px[1] = 2.0f;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    AT(axis->minor_grid_visual != NULL && axis->minor_grid_visual != axis->grid_visual);
    _as_frame(figure);

    // Majors 0..10 by 2 with 4 divisions: 3 minors per interval, 15 in all. The boundary major
    // grid lines at 0 and 10 lie on the spines and are skipped: 4 major lines.
    DvzVisual* minor_marks = axis->mark_extra[0];
    AT(minor_marks != NULL);
    AT(axis->minor_tick_count == 15);
    AT(_as_points(axis->minor_grid_visual) == 30 && axis->minor_grid_visual->visible);
    AT(_as_points(minor_marks) == 30);
    AT(_as_points(axis->grid_visual) == 8);
    AT(_as_rgba_eq(_as_color(axis->minor_grid_visual, 0), AS_GREEN));
    const DvzPathState* path = &_visual_family_state(axis->minor_grid_visual)->path;
    AT(path->dash.count == 2 && path->dash.pattern[0] == 3.0f);
    const DvzPanelAttach* slot = _as_slot(panel, axis->minor_grid_visual);
    AT(slot != NULL && slot->has_generated_role);
    AT(slot->generated_role == DVZ_GENERATED_VISUAL_AXIS_GRID && slot->z_layer < 0);

    // Hidden minor marks keep the minor grid.
    style.show_minor_ticks = false;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    _as_frame(figure);
    AT(_as_points(axis->minor_grid_visual) == 30);

    // Overflow: no minor tick and no minor grid line; the major grid stays.
    style.show_minor_ticks = true;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1.0e6, 1.0e6) == DVZ_OK);
    AT_EXPECTED_LOG_STRICT(suite, LOG_WARN, _as_frame(figure));
    AT(axis->minor_status == DVZ_AXIS_MINOR_STATUS_OVERFLOW);
    AT(!axis->minor_grid_visual->visible && !minor_marks->visible);
    AT(axis->grid_visual->visible);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == DVZ_OK);
    _as_frame(figure);
    AT(_as_points(axis->minor_grid_visual) == 30 && axis->minor_grid_visual->visible);

    // Linear subdivision minors (no minor locator): one minor grid line per minor mark.
    DvzAxis* yaxis = dvz_panel_axis(panel, DVZ_DIM_Y);
    DvzAxisStyle ystyle = style;
    AT(dvz_axis_set_style(yaxis, &ystyle) == DVZ_OK);
    _as_frame(figure);
    AT(!yaxis->minor_ticks_resolved && yaxis->mark_extra[0] != NULL);
    AT(_as_points(yaxis->mark_extra[0]) > 0);
    AT(_as_points(yaxis->minor_grid_visual) == _as_points(yaxis->mark_extra[0]));

    // Turning the minor grid off hides it.
    style.show_minor_grid = false;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    _as_frame(figure);
    AT(!axis->minor_grid_visual->visible && _as_points(axis->grid_visual) == 8);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * The plot face is one generated, fixed, non-pickable plot-viewport quad below the guide fills
 * and grids. The panel background is lowered below it whether set before or after. Updates do
 * not stack, translucent colors are refused, and clearing removes it. Panels without a face,
 * 2D or 3D, keep their slots unchanged.
 */
static int test_panel_plot_face(TstContext* suite, const TstCase* item)
{
    (void)item;
    const DvzColor gray = {128, 128, 128, 255}, khaki = {240, 220, 130, 255};
    const int32_t face_z = _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_PLOT_FACE).z_layer;
    AT(face_z < _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_GUIDE_FILL).z_layer);
    AT(face_z < _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_GRID).z_layer);
    AT(face_z < _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXES3D_PANE).z_layer);
    AT(face_z < _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXES3D_GRID).z_layer);

    for (uint32_t variant = 0; variant < 4; variant++)
    {
        const bool background_after = (variant & 1) != 0;
        const bool source = (variant & 2) != 0;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        if (source)
            AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
        AT(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK);
        DvzColor out = {0};
        AT(!dvz_panel_plot_background_color(panel, &out));
        if (!background_after)
            AT(dvz_panel_set_background_color(panel, gray) == DVZ_OK);
        AT(dvz_panel_set_plot_background_color(panel, khaki) == DVZ_OK);
        if (background_after)
            AT(dvz_panel_set_background_color(panel, gray) == DVZ_OK);
        AT(dvz_panel_plot_background_color(panel, &out));
        AT(out.r == 240 && out.g == 220 && out.b == 130 && out.a == 255);

        const DvzPanelAttach* face = _as_slot(panel, panel->plot_face_visual);
        AT(face != NULL && face->generated_role == DVZ_GENERATED_VISUAL_PLOT_FACE);
        AT(face->z_layer == face_z && face->controller_mode == DVZ_CONTROLLER_FIXED);
        AT(face->viewport_rect == DVZ_VISUAL_VIEWPORT_PLOT);
        AT(face->clip_rect == DVZ_VISUAL_CLIP_PLOT);
        AT(!face->source_paint);
        const DvzPanelAttach* bg = _as_slot(panel, panel->background_visual);
        AT(bg != NULL && bg->z_layer < face_z);

        // Repeat calls update the color without stacking; a translucent color is refused.
        DvzVisual* visual = panel->plot_face_visual;
        AT(dvz_panel_set_plot_background_color(panel, (DvzColor){10, 20, 30, 255}) == DVZ_OK);
        AT(panel->plot_face_visual == visual);
        AT(_as_role_count(panel, DVZ_GENERATED_VISUAL_PLOT_FACE) == 1);
        AT_EXPECTED_ERROR_STRICT(
            suite,
            dvz_panel_set_plot_background_color(panel, (DvzColor){1, 2, 3, 128}) != DVZ_OK);
        AT(dvz_panel_plot_background_color(panel, &out) && out.r == 10 && out.a == 255);
        // A background update keeps it below the face.
        AT(dvz_panel_set_background_color(panel, khaki) == DVZ_OK);
        bg = _as_slot(panel, panel->background_visual);
        AT(bg != NULL && bg->z_layer < face_z);

        AT(dvz_panel_clear_plot_background(panel) == DVZ_OK);
        AT(!dvz_panel_plot_background_color(panel, &out));
        AT(panel->plot_face_visual == NULL);
        AT(_as_role_count(panel, DVZ_GENERATED_VISUAL_PLOT_FACE) == 0);
        AT(dvz_panel_clear_plot_background(panel) == DVZ_OK);
        dvz_scene_destroy(scene);
    }

    // Defaults: no face slot and the 2D background keeps z_layer -1. A face on a 3D panel keeps
    // the background below itself.
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
    DvzPanel* p2 = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    DvzPanel* p3 = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    AT(dvz_panel_set_axes_2d(p2, NULL) == DVZ_OK);
    AT(dvz_panel_set_background_color(p2, gray) == DVZ_OK);
    AT(dvz_panel_set_background_color(p3, gray) == DVZ_OK);
    DvzPanelView3DDesc view3d = dvz_panel_view3d_desc();
    AT(dvz_panel_set_view3d_desc(p3, &view3d) == 0);
    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    for (uint32_t d = 0; d < 3; d++)
    {
        box.limits[d][0] = 0.0;
        box.limits[d][1] = 1.0;
    }
    AT(dvz_panel_set_data_box3d(p3, &box) == DVZ_OK);
    AT(dvz_panel_axes3d(p3) != NULL);
    _as_frame(figure);
    AT(_as_role_count(p2, DVZ_GENERATED_VISUAL_PLOT_FACE) == 0);
    AT(_as_role_count(p3, DVZ_GENERATED_VISUAL_PLOT_FACE) == 0);
    AT(_as_slot(p2, p2->background_visual)->z_layer == -1);
    const int32_t pane_z =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXES3D_PANE).z_layer;
    // The 3D axes lower the background under the panes when they prepare; either way it stays
    // above the plot-face layer until a face is set.
    const int32_t bg3 = _as_slot(p3, p3->background_visual)->z_layer;
    AT((bg3 == -1 || bg3 < pane_z) && bg3 > face_z);
    AT(dvz_panel_set_plot_background_color(p3, khaki) == DVZ_OK);
    _as_frame(figure);
    AT(_as_slot(p3, p3->background_visual)->z_layer < face_z);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

#define AS_MAX_W 1000
#define AS_MAX_H 640

typedef struct
{
    const char* name;
    DvzPanelPaintOrder order;
    float device;
    float user;
    uint32_t width;
    uint32_t height;
    double x0; /* panned X view start; the view spans 10 */
} AsCase;



/**
 * Render one figure offscreen and capture the framebuffer.
 *
 * @return 1 on success, 0 when skipped, -1 on failure
 */
static int _as_render(
    TstContext* suite, DvzScene* scene, DvzFigure* figure, const AsCase* c, uint8_t* rgba)
{
    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, c->width, c->height);
    uint32_t fw = (uint32_t)lroundf((float)c->width * c->device);
    uint32_t fh = (uint32_t)lroundf((float)c->height * c->device);
    int rc = -1;
    if (view != NULL &&
        (c->device == 1.0f || dvz_view_resize_scaled(view, c->width, c->height, c->device) == 0) &&
        (c->user == 1.0f || dvz_view_set_user_scale(view, c->user) == DVZ_OK) &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_canvas_capture_rgba_into(dvz_view_canvas(view), fw, fh, rgba, (DvzSize)fw * fh * 4) ==
            0)
    {
        rc = 1;
        char path[TST_PATH_MAX] = {0};
        if (tst_tmp_path(c->name, path, sizeof(path)) == 0 && dvz_view_capture_png(view, path) == 0)
            log_info("axis style capture: %s", path);
    }
    dvz_app_destroy(app);
    return rc;
}



/**
 * Return whether a framebuffer pixel is close to a color.
 */
static bool _as_px_is(
    const uint8_t* rgba, uint32_t fw, uint32_t fh, double x, double y, const uint8_t c[4], int tol)
{
    int ix = (int)floor(x), iy = (int)floor(y);
    if (ix < 0 || iy < 0 || ix >= (int)fw || iy >= (int)fh)
        return false;
    const uint8_t* p = &rgba[((size_t)iy * fw + (size_t)ix) * 4];
    return abs(p[0] - c[0]) <= tol && abs(p[1] - c[1]) <= tol && abs(p[2] - c[2]) <= tol;
}



/**
 * Map a DATA point of a panel to framebuffer pixels.
 */
static void _as_data_px(DvzPanel* panel, double x, double y, float device, double out[2])
{
    double data[2] = {x, y}, px[2] = {0};
    (void)dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, data, px);
    out[0] = px[0] * device;
    out[1] = px[1] * device;
}



/**
 * Build the style scene: gray panel background, khaki plot face, blue major grid, dashed green
 * minor grid at the odd values, magenta tick labels, and an opaque red data square on
 * [3.6, 6.4]^2 over grid lines.
 */
static DvzPanel* _as_style_scene(DvzScene* scene, DvzFigure* figure, const AsCase* c)
{
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    (void)dvz_panel_set_paint_order(panel, c->order);
    (void)dvz_panel_set_axes_2d(panel, NULL);
    (void)dvz_panel_set_background_color(panel, (DvzColor){128, 128, 128, 255});
    (void)dvz_panel_set_plot_background_color(panel, (DvzColor){240, 220, 130, 255});
    (void)dvz_panel_set_domain(panel, DVZ_DIM_X, c->x0, c->x0 + 10.0);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0);
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxis* axis = dvz_panel_axis(panel, (DvzDim)d);
        (void)_as_ticks(axis, 2);
        DvzAxisStyle style = axis->style;
        const uint8_t black[4] = {0, 0, 0, 255}, blue[4] = {0, 0, 160, 255};
        dvz_memcpy(style.spine_color, 4, black, 4);
        dvz_memcpy(style.major_tick_color, 4, black, 4);
        style.show_minor_ticks = false;
        style.show_grid = true;
        style.grid_width = 3.0f;
        dvz_memcpy(style.grid_color, 4, blue, 4);
        style.show_minor_grid = true;
        style.minor_grid_width = 2.0f;
        dvz_memcpy(style.minor_grid_color, 4, AS_GREEN, 4);
        style.minor_grid_dash.count = 2;
        style.minor_grid_dash.pattern_px[0] = 6.0f;
        style.minor_grid_dash.pattern_px[1] = 4.0f;
        style.has_tick_label_color = true;
        dvz_memcpy(style.tick_label_color, 4, AS_MAGENTA, 4);
        style.tick_size_px = 16.0f;
        (void)dvz_axis_set_style(axis, &style);
    }
    DvzVisual* data = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    const float a = 3.6f, b = 6.4f;
    const vec3 pos[6] = {{a, a, 0}, {b, a, 0}, {b, b, 0}, {a, a, 0}, {b, b, 0}, {a, b, 0}};
    const DvzColor red = {230, 20, 20, 255};
    const DvzColor colors[6] = {red, red, red, red, red, red};
    (void)dvz_visual_set_data(data, "position", pos, 6);
    (void)dvz_visual_set_data(data, "color", colors, 6);
    // SOURCE order keeps authored colors only with an unlit material.
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    (void)dvz_visual_set_material(data, &material);
    (void)dvz_panel_add_visual(panel, data, NULL);
    return panel;
}



/**
 * Rendered paint order and styles. In every case (PHASED and SOURCE orders, DPR 1 and 2, user
 * scale 2, a panned view and another figure size): the reserve bands show the panel background,
 * the plot rectangle the face up to its corners, major grid lines lie over the face, the minor
 * grid alternates dashes and gaps on the GPU, the data covers the grid lines, and the tick
 * labels are drawn in their explicit color.
 */
static int test_axis_style_gpu_paint(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[AS_MAX_W * AS_MAX_H * 4];
    const AsCase cases[6] = {
        {"axis_style_phased.png", DVZ_PANEL_PAINT_ORDER_PHASED, 1, 1, 480, 320, 0.0},
        {"axis_style_source.png", DVZ_PANEL_PAINT_ORDER_SOURCE, 1, 1, 480, 320, 0.0},
        {"axis_style_dpr2.png", DVZ_PANEL_PAINT_ORDER_SOURCE, 2, 1, 480, 320, 0.0},
        {"axis_style_user2.png", DVZ_PANEL_PAINT_ORDER_PHASED, 1, 2, 480, 320, 0.0},
        {"axis_style_pan.png", DVZ_PANEL_PAINT_ORDER_SOURCE, 1, 1, 480, 320, 1.0},
        {"axis_style_resize.png", DVZ_PANEL_PAINT_ORDER_PHASED, 1, 1, 600, 260, 0.0},
    };
    const uint8_t gray[4] = {128, 128, 128, 255}, khaki[4] = {240, 220, 130, 255},
                  blue[4] = {0, 0, 160, 255};
    for (uint32_t k = 0; k < 6; k++)
    {
        const AsCase* c = &cases[k];
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, c->width, c->height, 0);
        DvzPanel* panel = _as_style_scene(scene, figure, c);
        int rc = _as_render(suite, scene, figure, c, rgba);
        if (rc == 0)
        {
            dvz_scene_destroy(scene);
            return 0;
        }
        AT(rc == 1);
        const float s = c->device;
        const uint32_t fw = (uint32_t)lroundf((float)c->width * s);
        const uint32_t fh = (uint32_t)lroundf((float)c->height * s);
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(panel, &plot));
        const double px0 = plot.x * s, py0 = plot.y * s;
        const double px1 = (plot.x + plot.width) * s, py1 = (plot.y + plot.height) * s;
        const double in = 4.0 * s * c->user;
        log_info(
            "%s: plot [%.1f %.1f %.1f %.1f] framebuffer px", c->name, px0, py0, px1, py1);
        uint32_t fails = 0;
#define AS_EXPECT(what, ok)                                                                       \
    do                                                                                            \
    {                                                                                             \
        if (!(ok))                                                                                \
        {                                                                                         \
            log_error("%s: %s", c->name, what);                                                   \
            fails++;                                                                              \
        }                                                                                         \
    } while (0)
        // Reserve bands: panel background, right of the plot and below-left of the figure.
        AS_EXPECT("right band", _as_px_is(rgba, fw, fh, px1 + in, 0.5 * (py0 + py1), gray, 3));
        AS_EXPECT("corner band", _as_px_is(rgba, fw, fh, 2 * s, fh - 2 * s, gray, 3));
        // Face up to the top-right corner of the plot.
        AS_EXPECT("face corner", _as_px_is(rgba, fw, fh, px1 - in, py0 + in, khaki, 3));
        double p[2] = {0};
        const double gx = c->x0 > 0 ? 8.0 : 2.0;
        _as_data_px(panel, gx + 0.5, 8.5, s, p);
        AS_EXPECT("face interior", _as_px_is(rgba, fw, fh, p[0], p[1], khaki, 3));
        // Major grid over the face; data over the grid.
        _as_data_px(panel, 4.0, 8.5, s, p);
        AS_EXPECT("major grid", _as_px_is(rgba, fw, fh, p[0], p[1], blue, 40));
        _as_data_px(panel, 4.0, 5.0, s, p);
        AS_EXPECT("data over major grid", _as_px_is(rgba, fw, fh, p[0], p[1], AS_RED, 3));
        _as_data_px(panel, 5.0, 5.2, s, p);
        AS_EXPECT("data over minor grid", _as_px_is(rgba, fw, fh, p[0], p[1], AS_RED, 3));
        // The minor grid at x = 5 above the data: dashes and gaps on the face.
        double top[2] = {0}, bottom[2] = {0};
        _as_data_px(panel, 5.0, 9.6, s, top);
        _as_data_px(panel, 5.0, 6.8, s, bottom);
        uint32_t dash = 0, gap = 0, other = 0;
        for (double y = top[1]; y <= bottom[1]; y += 1.0)
        {
            bool g = _as_px_is(rgba, fw, fh, top[0], y, AS_GREEN, 60);
            bool f = _as_px_is(rgba, fw, fh, top[0], y, khaki, 20);
            dash += g;
            gap += f;
            other += !g && !f;
        }
        log_info("%s: minor grid column %u dash, %u gap, %u other px", c->name, dash, gap, other);
        AS_EXPECT("minor dashes", dash >= 6 * s && gap >= 6 * s && other <= 6 * s);
        // Tick labels: magenta ink left of the Y ticks, no black ink there.
        uint32_t magenta = 0, black = 0;
        const uint8_t blk[4] = {0, 0, 0, 255};
        for (double y = py0; y < py1; y += 1.0)
        {
            for (double x = 0; x < px0 - 12.0 * s * c->user; x += 1.0)
            {
                magenta += _as_px_is(rgba, fw, fh, x, y, AS_MAGENTA, 50);
                black += _as_px_is(rgba, fw, fh, x, y, blk, 40);
            }
        }
        log_info("%s: tick-label band %u magenta, %u black px", c->name, magenta, black);
        AS_EXPECT("tick label color", magenta > 20 && black == 0);
#undef AS_EXPECT
        dvz_scene_destroy(scene);
        AT(fails == 0);
    }
    return 0;
}



/**
 * Run one GPU item query at a DATA point.
 */
static bool _as_query(
    DvzDrp2Runtime* runtime, DvzFigure* figure, DvzPanel* panel, double x, double y,
    DvzQueryResult* out)
{
    static uint64_t request_id = 9100;
    DvzQueryRequest request = dvz_query_request();
    request.request_id = ++request_id;
    request.target = DVZ_SCENE_TARGET_ITEM;
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    *out = (DvzQueryResult){0};
    return dvz_panel_query_data(panel, x, y, &request) == DVZ_OK &&
           dvz_figure_process_queries(figure, runtime, &caps) == 1 &&
           dvz_scene_poll_query(dvz_figure_scene(figure), out) && out->request_id == request_id;
}



/**
 * The plot face is never picked: a query on the empty plot misses with and without a face, and
 * a query on a data point hits it through the face, in both paint orders.
 */
static int test_panel_plot_face_gpu_query(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzGpuCtx* ctx = _po_gpu(suite);
    if (ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    DvzDrp2RuntimeConfig config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&config);
    ANN(runtime);
    for (uint32_t variant = 0; variant < 4; variant++)
    {
        const bool face = (variant & 1) != 0;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        AT(dvz_panel_set_paint_order(
               panel, (variant & 2) ? DVZ_PANEL_PAINT_ORDER_SOURCE
                                    : DVZ_PANEL_PAINT_ORDER_PHASED) == DVZ_OK);
        AT(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK);
        AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == DVZ_OK);
        AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0) == DVZ_OK);
        AT(dvz_panel_set_background_color(panel, (DvzColor){128, 128, 128, 255}) == DVZ_OK);
        if (face)
            AT(dvz_panel_set_plot_background_color(panel, (DvzColor){240, 220, 130, 255}) ==
               DVZ_OK);
        DvzVisual* points = dvz_point(scene, 0);
        const vec3 pos[1] = {{5.0f, 5.0f, 0.0f}};
        const DvzColor color[1] = {{230, 20, 20, 255}};
        const float size[1] = {12.0f};
        AT(dvz_visual_set_data(points, "position", pos, 1) == DVZ_OK);
        AT(dvz_visual_set_data(points, "color", color, 1) == DVZ_OK);
        AT(dvz_visual_set_data(points, "size", size, 1) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);
        const DvzId points_id = _scene_visual_public_id(scene, points);
        DvzQueryResult r = {0};
        AT(_as_query(runtime, figure, panel, 2.5, 8.5, &r));
        log_info("plot face %d: empty-plot query hit=%d visual=%llu", face, r.hit,
                 (unsigned long long)r.visual_id);
        AT(!r.hit);
        AT(_as_query(runtime, figure, panel, 5.0, 5.0, &r));
        AT(r.hit && r.visual_id == points_id && r.item_id == 0);
        dvz_scene_destroy(scene);
    }
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Entry point                                                                                  */
/*************************************************************************************************/

int test_scene_axis_style(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("axis-style");
    const char* tags = "scene";
    TST_CASE(test_axis_style_abi);
    TST_CASE(test_axis_style_label_colors);
    TST_CASE(test_axis_style_minor_grid);
    TST_CASE(test_panel_plot_face);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[2] = {"test_axis_style_gpu_paint", "test_panel_plot_face_gpu_query"};
    TstFunction gpu_fns[2] = {test_axis_style_gpu_paint, test_panel_plot_face_gpu_query};
    for (uint32_t i = 0; i < 2; i++)
    {
        TstCaseDesc desc = tst_case_desc(gpu_names[i], gpu_names[i], gpu_fns[i]);
        desc.tags = "scene";
        desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
        desc.isolation = TST_ISOLATION_PROCESS;
        desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
        tst_suite_add_case(suite, desc);
    }
#endif
    return 0;
}
