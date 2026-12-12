/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 3D axes guide tests (ARCH-3D-1 stage 3D-3, CPU side)                                   */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axes3d_internal.h"
#include "annotation/prepare_internal.h"
#include "annotation/text_internal.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/_visual_internal.h"
#include "visuals/_visual_pipeline.h"
#include "visuals/registry/registry.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/* The prototype data limits and box (x-axes3d-proto: half extents 1, 1, 0.7). */
static const double AG_LIMITS[3][2] = {{-3.0, 3.0}, {-2.0, 2.0}, {-1.0, 1.5}};
static const double AG_ASPECT[3] = {2.0, 2.0, 1.4};
#define AG_DIST 5.2

/* The 14 prototype orientations (azimuth, elevation), in degrees. */
static const double AG_VIEWS[14][2] = {
    {-60, 28}, {30, 20},  {140, 25},  {220, 35}, {-50, -30}, {160, -45}, {-45, 0},
    {0, 8},    {-30, 80}, {120, -78}, {30, 3},   {30, -3},   {89.5, 25}, {90.5, 25},
};


static void _ag_eye(double az_deg, double el_deg, double dist, float eye[3])
{
    double az = az_deg * GLM_PI / 180.0, el = el_deg * GLM_PI / 180.0;
    eye[0] = (float)(0.5 * AG_ASPECT[0] + dist * cos(el) * cos(az));
    eye[1] = (float)(0.5 * AG_ASPECT[1] + dist * cos(el) * sin(az));
    eye[2] = (float)(0.5 * AG_ASPECT[2] + dist * sin(el));
}


static int _ag_set_camera(DvzPanel* panel, double az, double el, double dist, bool ortho)
{
    DvzPanelView3DDesc desc = dvz_panel_view3d_desc();
    _ag_eye(az, el, dist, desc.view.eye);
    for (uint32_t k = 0; k < 3; k++)
    {
        desc.view.target[k] = (float)(0.5 * AG_ASPECT[k]);
        desc.view.up[k] = k == 2 ? 1.0f : 0.0f;
    }
    desc.projection.type = ortho ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
    desc.projection.fov_y = 0.62f;
    desc.projection.ortho_height = (float)(0.62 * dist);
    desc.projection.near_clip = 0.05f;
    desc.projection.far_clip = 100.0f;
    return dvz_panel_set_view3d_desc(panel, &desc);
}


static DvzPanelDataBox3D _ag_box(void)
{
    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    for (uint32_t d = 0; d < 3; d++)
    {
        box.limits[d][0] = AG_LIMITS[d][0];
        box.limits[d][1] = AG_LIMITS[d][1];
        box.box_aspect[d] = AG_ASPECT[d];
    }
    return box;
}


/** A 3D panel with the prototype camera and DATA box. */
static DvzPanel* _ag_panel(DvzScene* scene, uint32_t w, uint32_t h, bool ortho, bool box)
{
    DvzFigure* figure = dvz_figure(scene, w, h, 0);
    if (figure == NULL)
        return NULL;
    DvzPanel* panel = dvz_panel_full(figure);
    if (panel == NULL || _ag_set_camera(panel, -60.0, 28.0, AG_DIST, ortho) != 0)
        return NULL;
    if (box)
    {
        DvzPanelDataBox3D b = _ag_box();
        if (dvz_panel_set_data_box3d(panel, &b) != DVZ_OK)
            return NULL;
    }
    return panel;
}


static DvzAxes3DSelection _ag_selection(const DvzAxes3D* axes, DvzDim dim)
{
    DvzAxes3DSelection out = {.struct_size = sizeof(DvzAxes3DSelection)};
    if (!dvz_axes3d_selection(axes, dim, &out))
        out.status = UINT32_MAX;
    return out;
}


/**
 * Build the rule input independently, from the public 3D view state and DATA box.
 *
 * @param panel the panel
 * @param out output rule input
 * @return whether the input was built
 */
static bool _ag_reference_input(DvzPanel* panel, DvzAxes3DRuleInput* out)
{
    DvzPanelView3DState state = {.struct_size = sizeof(DvzPanelView3DState)};
    DvzPanelDataBox3D box = {.struct_size = sizeof(DvzPanelDataBox3D)};
    DvzRect plot = {0};
    if (!dvz_panel_view3d_state(panel, &state) || !dvz_panel_data_box3d(panel, &box) ||
        !dvz_panel_plot_rect_px(panel, &plot))
        return false;
    memset(out, 0, sizeof(*out));
    double data[4][4] = {{0}};
    for (uint32_t d = 0; d < 3; d++)
    {
        out->limits[d][0] = box.limits[d][0];
        out->limits[d][1] = box.limits[d][1];
        double s = box.box_aspect[d] / (box.limits[d][1] - box.limits[d][0]);
        data[d][d] = s;
        data[3][d] = -box.limits[d][0] * s;
    }
    data[3][3] = 1.0;
    double mv[4][4], eye[4][4];
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
        {
            double a = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                a += (double)state.model_matrix[k][r] * data[c][k];
            mv[c][r] = a;
        }
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
        {
            double a = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                a += (double)state.view_matrix[k][r] * mv[c][k];
            eye[c][r] = a;
        }
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
        {
            double a = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                a += (double)state.projection_matrix[k][r] * eye[c][k];
            out->data_to_clip[c][r] = a;
            out->data_to_eye[c][r] = eye[c][r];
        }
    out->viewport_px[0] = plot.width;
    out->viewport_px[1] = plot.height;
    return true;
}


static DvzPanelAttach* _ag_attach(DvzPanel* panel, const DvzVisual* visual)
{
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual)
            return &panel->visuals[i];
    return NULL;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Creation guards: each refusal leaves the panel unchanged.
 */
int test_axes3d_guide_guards_keep_panel(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();

    // 2D panel (no 3D view).
    DvzFigure* fig2d = dvz_figure(scene, 400, 300, 0);
    DvzPanel* panel2d = dvz_panel_full(fig2d);
    uint32_t count = panel2d->visual_count;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_axes3d(panel2d) == NULL);
    AT(panel2d->visual_count == count && panel2d->axes3d == NULL);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_axes3d(NULL) == NULL);

    // 3D panel without a DATA box.
    DvzPanel* nobox = _ag_panel(scene, 400, 300, false, false);
    ANN(nobox);
    count = nobox->visual_count;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_axes3d(nobox) == NULL);
    AT(nobox->visual_count == count && nobox->axes3d == NULL);

    // 3D panel with 2D axes.
    DvzPanel* with2d = _ag_panel(scene, 400, 300, false, true);
    ANN(with2d);
    AT(dvz_panel_axis(with2d, DVZ_DIM_X) != NULL);
    count = with2d->visual_count;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_axes3d(with2d) == NULL);
    AT(with2d->visual_count == count && with2d->axes3d == NULL);

    // SOURCE paint order is 2D only.
    DvzPanel* source = _ag_panel(scene, 400, 300, false, true);
    ANN(source);
    AT(dvz_panel_set_paint_order(source, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    count = source->visual_count;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_axes3d(source) == NULL);
    AT(source->visual_count == count && source->axes3d == NULL);

    // Reversed limits and a zero box aspect are refused before any axes exist.
    DvzPanel* panel = _ag_panel(scene, 400, 300, false, true);
    ANN(panel);
    DvzPanelDataBox3D bad = _ag_box();
    bad.limits[0][0] = 3.0;
    bad.limits[0][1] = -3.0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_data_box3d(panel, &bad) == DVZ_ERROR);
    bad = _ag_box();
    bad.box_aspect[2] = 0.0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_data_box3d(panel, &bad) == DVZ_ERROR);

    // A valid panel gets one axes object and four generated visuals; 2D axes are then refused.
    count = panel->visual_count;
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);
    AT(panel->axes3d == axes && dvz_panel_axes3d(panel) == axes);
    AT(panel->visual_count == count + 4);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_axis(panel, DVZ_DIM_X) == NULL);
    AT(panel->axes[0].panel == NULL);

    // Setter refusals keep the state.
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_parts(axes, (DvzDim)3, 1) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_parts(axes, DVZ_DIM_X, 0x10) == DVZ_ERROR);
    AT(axes->parts[0] == DVZ_AXES3D_PARTS_ALL);
    DvzAxisTickPolicy policy = {
        .struct_size = sizeof(DvzAxisTickPolicy), .target_count = 1, .min_pixel_spacing = 45.0f};
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axes3d_set_tick_policy(axes, DVZ_DIM_Y, &policy) == DVZ_ERROR);
    policy.target_count = 6;
    policy.min_pixel_spacing = -1.0f;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axes3d_set_tick_policy(axes, DVZ_DIM_Y, &policy) == DVZ_ERROR);
    AT(axes->tick_policy[1].target_count == 6 && axes->tick_policy[1].min_pixel_spacing == 45.0f);
    double values[65] = {0};
    DvzAxisTicks ticks = {.struct_size = sizeof(DvzAxisTicks), .count = 65, .values = values};
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_ticks(axes, DVZ_DIM_Z, &ticks) == DVZ_ERROR);
    ticks.count = 1;
    values[0] = NAN;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_ticks(axes, DVZ_DIM_Z, &ticks) == DVZ_ERROR);
    AT(!axes->explicit_ticks[2]);
    DvzAxes3DStyle style = dvz_axes3d_style();
    style.tick_label_size_px = 0.0f;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_style(axes, &style) == DVZ_ERROR);
    style = dvz_axes3d_style();
    style.flags = 0x80;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_style(axes, &style) == DVZ_ERROR);
    AT(axes->style.tick_label_size_px == 13.0f && axes->style.flags == 0);

    // No selection before the first prepared frame.
    DvzAxes3DSelection sel = {.struct_size = sizeof(sel)};
    AT(!dvz_axes3d_selection(axes, DVZ_DIM_X, &sel));
    sel.struct_size = 4;
    AT(!dvz_axes3d_selection(axes, DVZ_DIM_X, &sel));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Panes and grids draw in the opaque phase below the data; lines and labels in the overlay
 * phase; none test or write depth.
 */
int test_axes3d_guide_roles_route_to_phases(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 800, 600, false, true);
    ANN(panel);
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);

    _scene_prepare_axes3d_visuals(panel->figure);
    const DvzVisual* visuals[4] = {axes->pane, axes->grid, axes->lines, axes->text};
    const DvzGeneratedVisualRole roles[4] = {
        DVZ_GENERATED_VISUAL_AXES3D_PANE, DVZ_GENERATED_VISUAL_AXES3D_GRID,
        DVZ_GENERATED_VISUAL_AXES3D_LINE, DVZ_GENERATED_VISUAL_AXES3D_TEXT};
    for (uint32_t i = 0; i < 4; i++)
    {
        DvzPanelAttach* attach = _ag_attach(panel, visuals[i]);
        ANN(attach);
        AT(attach->has_generated_role && attach->generated_role == roles[i]);
        AT(!visuals[i]->depth_test_enabled);
        AT(!attach->source_paint);
        DvzSceneVisualPassCaps caps = {0};
        if (!_scene_visual_pass_caps_from_visual(visuals[i], attach, &caps))
        {
            // The text visual draws through its realized glyph visual: check the role routing.
            AT(i == 3);
            caps.draws_in_opaque_pass = true;
            caps.writes_depth = true;
            _scene_visual_pass_caps_apply_generated_role(roles[i], &caps);
        }
        AT(!caps.writes_depth);
        if (i < 2)
        {
            AT(attach->z_layer < 0);
            // Box-world vertices mapped from DATA in float64: camera-only VIEW attachment.
            AT(attach->coord_space == DVZ_VISUAL_COORD_VIEW);
            AT(attach->controller_mode == DVZ_CONTROLLER_APPLY);
            AT(caps.phase_participation != DVZ_SCENE_VISUAL_PHASE_OVERLAY);
            AT(caps.draws_in_opaque_pass);
        }
        else
        {
            AT(attach->z_layer >= 1000);
            AT(attach->coord_space == DVZ_VISUAL_COORD_PANEL_PIXEL);
            AT(attach->controller_mode == DVZ_CONTROLLER_FIXED);
            AT(caps.phase_participation == DVZ_SCENE_VISUAL_PHASE_OVERLAY);
            AT(!caps.draws_in_opaque_pass && !caps.draws_in_wboit_pass);
        }
    }

    // The panel background stays below the panes, whenever it is attached.
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(250, 250, 250, 255)) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    DvzPanelAttach* bg = _ag_attach(panel, panel->background_visual);
    ANN(bg);
    AT(bg->z_layer < _ag_attach(panel, axes->pane)->z_layer);
    AT(_ag_attach(panel, axes->pane)->z_layer < _ag_attach(panel, axes->grid)->z_layer);

    // A data visual keeps its depth-tested opaque route.
    DvzVisual* data = dvz_point(scene, 0);
    AT(dvz_panel_add_visual(panel, data, NULL) == 0);
    DvzPanelAttach* data_attach = _ag_attach(panel, data);
    ANN(data_attach);
    AT(!data_attach->has_generated_role && data_attach->z_layer == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * The prepared selection equals the rule run on the public view state, for the 14 prototype
 * orientations in both projections.
 */
int test_axes3d_guide_selection_matches_view_state(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    for (uint32_t ortho = 0; ortho < 2; ortho++)
    {
        DvzPanel* panel = _ag_panel(scene, 1000, 750, ortho != 0, true);
        ANN(panel);
        DvzAxes3D* axes = dvz_panel_axes3d(panel);
        ANN(axes);
        AT(dvz_axes3d_set_label(axes, DVZ_DIM_X, "X axis") == DVZ_OK);
        AT(dvz_axes3d_set_label(axes, DVZ_DIM_Y, "Y axis") == DVZ_OK);
        AT(dvz_axes3d_set_label(axes, DVZ_DIM_Z, "Z value") == DVZ_OK);
        uint64_t revision = 0;
        for (uint32_t v = 0; v < 14; v++)
        {
            AT(_ag_set_camera(panel, AG_VIEWS[v][0], AG_VIEWS[v][1], AG_DIST, ortho != 0) == 0);
            _scene_prepare_axes3d_visuals(panel->figure);
            DvzAxes3DRuleInput input = {0};
            AT(_ag_reference_input(panel, &input));
            DvzAxes3DRuleAxis ref[3] = {0};
            AT(_axes3d_rule_select(&input, ref) == DVZ_AXES3D_STATUS_OK);
            for (uint32_t d = 0; d < 3; d++)
            {
                DvzAxes3DSelection s = _ag_selection(axes, (DvzDim)d);
                AT(s.status == DVZ_AXES3D_STATUS_OK);
                AT(s.camera_revision > revision);
                AT(s.far_side == ref[d].far_side);
                AT(s.tick_edge == ref[d].tick_edge);
                AC(s.outward_px[0], (float)ref[d].outward_px[0], 1e-4f);
                AC(s.outward_px[1], (float)ref[d].outward_px[1], 1e-4f);
                AC(s.edge_length_px, (float)ref[d].edge_length_px, 1e-2f);
                AC(s.label_angle_deg, (float)ref[d].label_angle_deg, 1e-2f);
                AT(s.labels_hidden == ref[d].labels_hidden);
                AT(s.tick_target == ref[d].tick_target);
                AT(s.label_angle_deg > -75.0f && s.label_angle_deg <= 105.0f);
                // Auto ticks stay inside the limits and follow the camera target.
                AT(axes->ticks[d].count >= 2 && axes->ticks[d].count <= 2 * s.tick_target + 1);
                for (uint32_t t = 0; t < axes->ticks[d].count; t++)
                    AT(axes->ticks[d].values[t] >= AG_LIMITS[d][0] &&
                       axes->ticks[d].values[t] <= AG_LIMITS[d][1]);
            }
            revision = _ag_selection(axes, DVZ_DIM_X).camera_revision;
            AT(axes->pane->visible && axes->grid->visible && axes->lines->visible &&
               axes->text->visible);
            // Label bounds: finite and overlapping the panel; inside it for the default view.
            AT(axes->has_text_bounds);
            for (uint32_t k = 0; k < 4; k++)
                AT(isfinite(axes->text_bounds[k]));
            AT(axes->text_bounds[0] < 1000.0f && axes->text_bounds[2] > 0.0f);
            AT(axes->text_bounds[1] < 750.0f && axes->text_bounds[3] > 0.0f);
            if (v == 0)
            {
                AT(axes->text_bounds[0] >= 0.0f && axes->text_bounds[1] >= 0.0f);
                AT(axes->text_bounds[2] <= 1000.0f && axes->text_bounds[3] <= 750.0f);
            }
            log_debug(
                "axes3d %s view %u: text bounds %.0f %.0f %.0f %.0f", ortho ? "ortho" : "persp", v,
                axes->text_bounds[0], axes->text_bounds[1], axes->text_bounds[2],
                axes->text_bounds[3]);
        }
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A box corner behind a perspective camera sets status 1 and draws no axes; moving the camera
 * back restores them.
 */
int test_axes3d_guide_behind_camera(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 800, 600, false, true);
    ANN(panel);
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(_ag_selection(axes, DVZ_DIM_Z).status == DVZ_AXES3D_STATUS_OK);

    // Eye inside the box.
    AT(_ag_set_camera(panel, -60.0, 28.0, 0.3, false) == 0);
    _scene_prepare_axes3d_visuals(panel->figure);
    for (uint32_t d = 0; d < 3; d++)
        AT(_ag_selection(axes, (DvzDim)d).status == DVZ_AXES3D_STATUS_BEHIND_CAMERA);
    AT(!axes->pane->visible && !axes->grid->visible && !axes->lines->visible &&
       !axes->text->visible);

    AT(_ag_set_camera(panel, -60.0, 28.0, AG_DIST, false) == 0);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(_ag_selection(axes, DVZ_DIM_Z).status == DVZ_AXES3D_STATUS_OK);
    AT(axes->pane->visible && axes->lines->visible && axes->text->visible);

    // Clearing the DATA box reports status 3 and hides the axes; setting it back restores them.
    AT(dvz_panel_set_data_box3d(panel, NULL) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(_ag_selection(axes, DVZ_DIM_X).status == DVZ_AXES3D_STATUS_NO_DATA_BOX);
    AT(!axes->pane->visible && !axes->lines->visible);
    DvzPanelDataBox3D box = _ag_box();
    AT(dvz_panel_set_data_box3d(panel, &box) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(_ag_selection(axes, DVZ_DIM_X).status == DVZ_AXES3D_STATUS_OK);
    AT(axes->pane->visible);

    // Hidden axes draw nothing and keep no stale selection work.
    AT(dvz_axes3d_set_visible(axes, false) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(!axes->pane->visible && !axes->grid->visible && !axes->lines->visible &&
       !axes->text->visible);
    AT(dvz_axes3d_set_visible(axes, true) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(axes->pane->visible && axes->text->visible);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Synthetic drag (the prototype self-test path): every camera change rebuilds the overlay in the
 * same frame (0 stale frames) and the panes and grids rebuild only when the key changes.
 */
int test_axes3d_guide_drag_rebuilds(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    const uint32_t w = 1000, h = 750;
    for (uint32_t ortho = 0; ortho < 2; ortho++)
    {
        DvzPanel* panel = _ag_panel(scene, w, h, ortho != 0, true);
        ANN(panel);
        DvzAxes3D* axes = dvz_panel_axes3d(panel);
        ANN(axes);
        _scene_prepare_axes3d_visuals(panel->figure);
        uint64_t overlay0 = axes->overlay_rebuilds;
        uint64_t geometry0 = axes->geometry_rebuilds;

        // Turntable response: yaw += dx / w * pi, pitch -= dy / h * pi, wheel dolly 0.2.
        double az = -60.0, el = 28.0, dist = AG_DIST;
        uint32_t stale = 0;
        const uint32_t frames = 400;
        for (uint32_t i = 1; i <= frames; i++)
        {
            uint32_t k = i % 120;
            double dx = k < 60 ? 9.0 : 2.0;
            double dy = k < 60 ? 0.0 : ((i / 120) % 2 == 0 ? 4.0 : -4.0);
            az -= dx / w * 180.0;
            el += dy / h * 180.0;
            el = fmin(fmax(el, -89.9), 89.9);
            if (i % 40 == 20)
                dist += i < frames / 2 ? -0.2 : 0.2;
            AT(_ag_set_camera(panel, az, el, dist, ortho != 0) == 0);
            uint64_t before = _ag_selection(axes, DVZ_DIM_X).camera_revision;
            _scene_prepare_axes3d_visuals(panel->figure);
            if (_ag_selection(axes, DVZ_DIM_X).camera_revision == before)
                stale++;
        }
        uint64_t overlay = axes->overlay_rebuilds - overlay0;
        uint64_t geometry = axes->geometry_rebuilds - geometry0;
        log_info(
            "axes3d drag (%s): %u frames, %u stale, %" PRIu64 " overlay and %" PRIu64
            " pane/grid rebuilds",
            ortho ? "ortho" : "persp", frames, stale, overlay, geometry);
        AT(stale == 0);
        AT(overlay == frames);
        // The prototype saw 6 to 18 pane/grid rebuilds for this drag.
        AT(geometry >= 6 && geometry <= 18);

        // An unchanged camera does no work.
        uint64_t revision = _ag_selection(axes, DVZ_DIM_X).camera_revision;
        _scene_prepare_axes3d_visuals(panel->figure);
        AT(axes->overlay_rebuilds - overlay0 == frames);
        AT(_ag_selection(axes, DVZ_DIM_X).camera_revision == revision);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Resize and screen scales rebuild the overlay; the projected edges follow the plot size.
 */
int test_axes3d_guide_resize_and_scale(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 800, 600, false, true);
    ANN(panel);
    DvzFigure* figure = panel->figure;
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);
    _scene_prepare_axes3d_visuals(figure);
    DvzAxes3DSelection a = _ag_selection(axes, DVZ_DIM_X);
    uint64_t geometry = axes->geometry_rebuilds;

    AT(dvz_figure_resize(figure, 1600, 1200) == DVZ_OK);
    _scene_prepare_axes3d_visuals(figure);
    DvzAxes3DSelection b = _ag_selection(axes, DVZ_DIM_X);
    AT(b.camera_revision == a.camera_revision + 1);
    AT(b.far_side == a.far_side && b.tick_edge == a.tick_edge);
    AC(b.edge_length_px, 2.0f * a.edge_length_px, 0.01f * a.edge_length_px);
    AC(b.outward_px[0], a.outward_px[0], 1e-4f);
    AT(axes->text_bounds[2] <= 1600.0f && axes->text_bounds[3] <= 1200.0f);

    // The user scale and DPR (screen scale) rebuild the overlay only: grid widths are
    // screen-space attributes scaled at upload; an unchanged frame rebuilds nothing.
    uint64_t overlay = axes->overlay_rebuilds;
    uint64_t geometry_resized = axes->geometry_rebuilds;
    AT(geometry_resized <= geometry + 1); // the resize changes the tick targets at most
    figure->user_scale = 2.0f;
    _scene_prepare_axes3d_visuals(figure);
    AT(axes->overlay_rebuilds == overlay + 1);
    AT(axes->geometry_rebuilds == geometry_resized);
    const DvzVisualAttr* lw = _attr_get_or_create(axes->lines, "line_width", sizeof(float));
    ANN(lw);
    AT(lw->item_count > 0 && ((const float*)lw->data)[0] == dvz_axes3d_style().axis_width_px);
    figure->device_scale_x = figure->device_scale_y = 2.0f;
    _scene_prepare_axes3d_visuals(figure);
    AT(axes->overlay_rebuilds == overlay + 2);
    AT(axes->geometry_rebuilds == geometry_resized);
    _scene_prepare_axes3d_visuals(figure);
    AT(axes->overlay_rebuilds == overlay + 2);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Explicit ticks are filtered to the limits and keep their labels; the tick policy bounds the
 * automatic target; panes pre-blend translucent colors and report it.
 */
int test_axes3d_guide_ticks_policy_style(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 1000, 750, false, true);
    ANN(panel);
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);

    double values[4] = {-5.0, -1.0, 0.5, 9.0};
    const char* labels[4] = {"out", "low", "mid", "out"};
    DvzAxisTicks ticks = {
        .struct_size = sizeof(DvzAxisTicks), .count = 4, .values = values, .labels = labels};
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_Z, &ticks) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(axes->ticks[2].count == 2);
    AT(axes->ticks[2].values[0] == -1.0 && axes->ticks[2].values[1] == 0.5);
    AT(strcmp(axes->ticks[2].labels[0], "low") == 0 &&
       strcmp(axes->ticks[2].labels[1], "mid") == 0);
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_Z, NULL) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(axes->ticks[2].count >= 2 && !axes->explicit_ticks[2]);

    // Formatted labels without explicit text.
    ticks.labels = NULL;
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_Z, &ticks) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(axes->ticks[2].count == 2 && axes->ticks[2].labels[1][0] != '\0');
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_Z, NULL) == DVZ_OK);

    // Policy: at most 3 ticks on X.
    DvzAxisTickPolicy policy = {
        .struct_size = sizeof(DvzAxisTickPolicy), .target_count = 3, .min_pixel_spacing = 45.0f};
    AT(dvz_axes3d_set_tick_policy(axes, DVZ_DIM_X, &policy) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(_ag_selection(axes, DVZ_DIM_X).tick_target <= 3);
    AT(_axes3d_tick_target(&policy, 1000.0) == 3);
    AT(_axes3d_tick_target(&policy, 10.0) == 2);

    // The default policy is the rule: int(clamp(len / 45, 2, 6)).
    DvzAxisTickPolicy def = {
        .struct_size = sizeof(def), .target_count = 6, .min_pixel_spacing = 45.0f};
    AT(_axes3d_tick_target(&def, 44.0) == 2);
    AT(_axes3d_tick_target(&def, 180.0) == 4);
    AT(_axes3d_tick_target(&def, 9000.0) == 6);

    // The 2D step ladder: range 6 with 6 ticks -> step 1.
    DvzAxes3DTicks t = {0};
    _axes3d_auto_ticks(-3.0, 3.0, 6, &t);
    AT(t.count == 7 && t.values[0] == -3.0 && t.values[3] == 0.0 && t.values[6] == 3.0);
    _axes3d_auto_ticks(-1.0, 1.5, 2, &t);
    AT(t.count == 3 && t.values[0] == -1.0 && t.values[2] == 1.0);

    // A translucent pane is pre-blended and reported.
    DvzAxes3DStyle style = dvz_axes3d_style();
    style.pane_color[1][3] = 128;
    AT(dvz_axes3d_set_style(axes, &style) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT((_ag_selection(axes, DVZ_DIM_X).flags & DVZ_AXES3D_SELECTION_PANE_PREBLENDED) != 0);
    AT(dvz_axes3d_set_style(axes, NULL) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT((_ag_selection(axes, DVZ_DIM_X).flags & DVZ_AXES3D_SELECTION_PANE_PREBLENDED) == 0);

    // Parts: no pane and no axis on Z.
    AT(dvz_axes3d_set_parts(axes, DVZ_DIM_Z, DVZ_AXES3D_PART_GRID) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(axes->pane->visible && axes->lines->visible);
    for (uint32_t d = 0; d < 3; d++)
        AT(dvz_axes3d_set_parts(axes, (DvzDim)d, 0) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(!axes->pane->visible && !axes->grid->visible && !axes->lines->visible &&
       !axes->text->visible);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Destroying the panel releases the axes; a new panel starts without them.
 */
int test_axes3d_guide_panel_destroy(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 800, 600, false, true);
    ANN(panel);
    DvzFigure* figure = panel->figure;
    AT(dvz_panel_axes3d(panel) != NULL);
    _scene_prepare_axes3d_visuals(figure);
    dvz_panel_destroy(panel);
    AT(panel->axes3d == NULL && !panel->has_data_box3d);
    _scene_prepare_axes3d_visuals(figure);
    DvzPanel* again = dvz_panel_full(figure);
    ANN(again);
    AT(again->axes3d == NULL && !again->has_data_box3d);
    dvz_scene_destroy(scene);
    return 0;
}



/** Double every length and size of a style (the user scale 2 equivalent at user scale 1). */
static DvzAxes3DStyle _ag_doubled_style(void)
{
    DvzAxes3DStyle st = dvz_axes3d_style();
    st.grid_width_px *= 2.0f;
    st.axis_width_px *= 2.0f;
    st.tick_length_px *= 2.0f;
    st.tick_width_px *= 2.0f;
    st.tick_label_size_px *= 2.0f;
    st.tick_label_gap_px *= 2.0f;
    st.axis_label_size_px *= 2.0f;
    st.axis_label_gap_px *= 2.0f;
    return st;
}



/**
 * The user scale magnifies the measured text like every other overlay length: user scale 2 with
 * the default style culls and places labels exactly like user scale 1 with a doubled style.
 */
int test_axes3d_guide_user_scale_text(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    uint32_t total_culled = 0;
    for (uint32_t ortho = 0; ortho < 2; ortho++)
    {
        for (uint32_t v = 0; v < 14; v++)
        {
            DvzScene* scene = dvz_scene();
            DvzPanel* pa = _ag_panel(scene, 700, 520, ortho != 0, true);
            DvzPanel* pb = _ag_panel(scene, 700, 520, ortho != 0, true);
            ANN(pa);
            ANN(pb);
            AT(_ag_set_camera(pa, AG_VIEWS[v][0], AG_VIEWS[v][1], AG_DIST, ortho != 0) == 0);
            AT(_ag_set_camera(pb, AG_VIEWS[v][0], AG_VIEWS[v][1], AG_DIST, ortho != 0) == 0);
            DvzAxes3D* a = dvz_panel_axes3d(pa);
            DvzAxes3D* b = dvz_panel_axes3d(pb);
            ANN(a);
            ANN(b);
            const char* names[3] = {"x position", "y position", "z height"};
            for (uint32_t d = 0; d < 3; d++)
            {
                AT(dvz_axes3d_set_label(a, (DvzDim)d, names[d]) == DVZ_OK);
                AT(dvz_axes3d_set_label(b, (DvzDim)d, names[d]) == DVZ_OK);
            }
            DvzAxes3DStyle doubled = _ag_doubled_style();
            AT(dvz_axes3d_set_style(b, &doubled) == DVZ_OK);
            pa->figure->user_scale = 2.0f;
            _scene_prepare_axes3d_visuals(pa->figure);
            _scene_prepare_axes3d_visuals(pb->figure);
            AT(a->has_text_bounds && b->has_text_bounds);
            for (uint32_t d = 0; d < 3; d++)
            {
                AT(a->selection[d].status == DVZ_AXES3D_STATUS_OK);
                AT(a->selection[d].culled_labels == b->selection[d].culled_labels);
                AT(a->ticks[d].count == b->ticks[d].count);
                total_culled += a->selection[d].culled_labels;
            }
            for (uint32_t k = 0; k < 4; k++)
                AC(a->text_bounds[k], b->text_bounds[k], 0.05f);
            dvz_scene_destroy(scene);
        }
    }
    log_info(
        "axes3d user scale text: %u labels culled at user scale 2 over 28 views", total_culled);
    AT(total_culled > 0); // the comparison exercises the cull
    return 0;
}



/** Project one float32 vertex through a float32 attachment MVP, as the GPU does (y down). */
static bool
_ag_gpu_px(const DvzMVP* mvp, const float pos[3], const double viewport[2], double out[2])
{
    vec4 p = {pos[0], pos[1], pos[2], 1.0f}, m = {0}, v = {0}, c = {0};
    glm_mat4_mulv((vec4*)mvp->model, p, m);
    glm_mat4_mulv((vec4*)mvp->view, m, v);
    glm_mat4_mulv((vec4*)mvp->proj, v, c);
    if (!(c[3] != 0.0f))
        return false;
    out[0] = ((double)c[0] / c[3] + 1.0) * 0.5 * viewport[0];
    out[1] = (1.0 - (double)c[1] / c[3]) * 0.5 * viewport[1];
    return isfinite(out[0]) && isfinite(out[1]);
}



/**
 * Grid lines of an offset DATA range land on their float64 tick marks: every grid vertex, drawn
 * through its float32 attachment, projects within 0.5 px of the float64 overlay projection, and
 * grid endpoints that meet a tick mark in DATA meet it on screen.
 */
int test_axes3d_guide_offset_range_grids(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const double offsets[3] = {0.0, 1e6, 1e7};
    for (uint32_t o = 0; o < 3; o++)
    {
        for (uint32_t ortho = 0; ortho < 2; ortho++)
        {
            DvzScene* scene = dvz_scene();
            DvzPanel* panel = _ag_panel(scene, 800, 600, ortho != 0, false);
            ANN(panel);
            DvzPanelDataBox3D box = _ag_box();
            box.limits[0][0] = offsets[o];
            box.limits[0][1] = offsets[o] + 1.0;
            box.limits[1][0] = -offsets[o] - 1.0;
            box.limits[1][1] = -offsets[o];
            AT(dvz_panel_set_data_box3d(panel, &box) == DVZ_OK);
            DvzAxes3D* axes = dvz_panel_axes3d(panel);
            ANN(axes);
            _scene_prepare_axes3d_visuals(panel->figure);
            AT(axes->selection[0].status == DVZ_AXES3D_STATUS_OK);
            AT(axes->ticks[0].count >= 2 && axes->ticks[1].count >= 2);

            DvzPanelAttach* attach = _ag_attach(panel, axes->grid);
            ANN(attach);
            DvzMVP mvp = {0};
            AT(_scene_panel_attachment_mvp(panel, axes->grid, attach, NULL, &mvp));
            const DvzVisualAttr* attr = _attr_get_or_create(axes->grid, "position", sizeof(vec3));
            ANN(attr);
            const float(*pos)[3] = (const float(*)[3])attr->data;
            ANN(pos);

            DvzAxes3DRuleAxis rule[3] = {0};
            AT(_axes3d_rule_select(&axes->input, rule) == DVZ_AXES3D_STATUS_OK);
            double(*lim)[2] = axes->input.limits;
            const double* vp = axes->input.viewport_px;
            double max_err = 0.0, max_meet = 0.0;
            uint32_t line = 0, meets = 0;
            for (uint32_t k = 0; k < 3; k++)
            {
                for (uint32_t i = 0; i < 3; i++)
                {
                    if (i == k)
                        continue;
                    uint32_t other = 3 - i - k;
                    for (uint32_t t = 0; t < axes->ticks[k].count; t++, line++)
                    {
                        AT(2 * line + 1 < attr->item_count);
                        for (uint32_t end = 0; end < 2; end++)
                        {
                            double p[3];
                            p[i] = lim[i][rule[i].far_side];
                            p[k] = axes->ticks[k].values[t];
                            p[other] = lim[other][end];
                            double want[2], got[2];
                            AT(_axes3d_project_px(&axes->input, p, want));
                            AT(_ag_gpu_px(&mvp, pos[2 * line + end], vp, got));
                            double err = hypot(got[0] - want[0], got[1] - want[1]);
                            max_err = fmax(max_err, err);
                            // The endpoint meets the tick mark of axis k when it lies on the
                            // tick edge in DATA.
                            uint32_t b = k == 0 ? 1u : 0u, c = k == 2 ? 1u : 2u;
                            uint32_t side_b = b == i ? rule[i].far_side : (uint32_t)end;
                            uint32_t side_c = c == i ? rule[i].far_side : (uint32_t)end;
                            if (side_b == rule[k].edge_side[0] && side_c == rule[k].edge_side[1])
                            {
                                double q[3];
                                q[k] = p[k];
                                q[b] = lim[b][rule[k].edge_side[0]];
                                q[c] = lim[c][rule[k].edge_side[1]];
                                double tick[2];
                                AT(_axes3d_project_px(&axes->input, q, tick));
                                max_meet =
                                    fmax(max_meet, hypot(got[0] - tick[0], got[1] - tick[1]));
                                meets++;
                            }
                        }
                    }
                }
            }
            log_info(
                "axes3d offset %g (%s): %u grid lines, max |grid - overlay| %.3g px, %u tick "
                "endpoints, max %.3g px",
                offsets[o], ortho ? "ortho" : "persp", line, max_err, meets, max_meet);
            AT(line > 0 && meets > 0);
            AT(max_err < 0.5);
            AT(max_meet < 0.5);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}



/**
 * A panned perspective target keeps each far pane on the far side from the eye (public API),
 * and the panes follow it.
 */
int test_axes3d_guide_offcentre_target(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzPanelView3DDesc desc = dvz_panel_view3d_desc();
    const float eye[3] = {1.5f, -4.0f, 0.5f}, target[3] = {2.3f, 0.0f, 0.5f};
    for (uint32_t k = 0; k < 3; k++)
    {
        desc.view.eye[k] = eye[k];
        desc.view.target[k] = target[k];
        desc.view.up[k] = k == 2 ? 1.0f : 0.0f;
    }
    desc.projection.type = DVZ_CAMERA_PERSPECTIVE;
    desc.projection.fov_y = 0.9f;
    desc.projection.near_clip = 0.05f;
    desc.projection.far_clip = 100.0f;
    AT(dvz_panel_set_view3d_desc(panel, &desc) == DVZ_OK);
    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc(); // [0, 1]^3, aspect 1: DATA = world
    AT(dvz_panel_set_data_box3d(panel, &box) == DVZ_OK);
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);
    _scene_prepare_axes3d_visuals(figure);
    AT(_ag_selection(axes, DVZ_DIM_X).status == DVZ_AXES3D_STATUS_OK);
    // The eye is beyond x = 1 and before y = 0: the far panes are x = 0 and y = 1.
    AT(_ag_selection(axes, DVZ_DIM_X).far_side == 0);
    AT(_ag_selection(axes, DVZ_DIM_Y).far_side == 1);
    double e[3] = {0};
    AT(_axes3d_perspective_eye(&axes->input, e));
    for (uint32_t k = 0; k < 3; k++)
        AC(e[k], eye[k], 1e-4);
    // The x pane lies on x = 0 (box-world = DATA here).
    const DvzVisualAttr* attr = _attr_get_or_create(axes->pane, "position", sizeof(vec3));
    ANN(attr);
    AT(attr->item_count == 18);
    const float(*pos)[3] = (const float(*)[3])attr->data;
    for (uint32_t v = 0; v < 6; v++)
        AT(pos[v][0] == 0.0f);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Panel-level guards and refreshes: SOURCE paint order is refused while 3D axes exist; a DATA box
 * float32 cannot draw is refused; a background change re-blends translucent panes.
 */
int test_axes3d_guide_panel_guards(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 800, 600, false, true);
    ANN(panel);
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);

    // SOURCE stays 2D only.
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_ERROR);
    AT(dvz_panel_paint_order(panel) == DVZ_PANEL_PAINT_ORDER_PHASED);
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_PHASED) == DVZ_OK);

    // A scale that float32 flushes or overflows is refused and keeps the box.
    DvzPanelDataBox3D tiny = _ag_box();
    tiny.limits[0][0] = 0.0;
    tiny.limits[0][1] = 1e-39;
    DvzPanelDataBox3D huge = _ag_box();
    huge.limits[2][0] = 0.0;
    huge.limits[2][1] = 1e-8;
    huge.box_aspect[2] = 1e35; // scale 1e43: finite in float64, infinite in float32
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_data_box3d(panel, &tiny) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_data_box3d(panel, &huge) == DVZ_ERROR);
    DvzPanelDataBox3D kept = {.struct_size = sizeof(kept)};
    AT(dvz_panel_data_box3d(panel, &kept));
    AT(kept.limits[0][0] == AG_LIMITS[0][0] && kept.limits[0][1] == AG_LIMITS[0][1]);
    DvzPanelDataBox3D offset = _ag_box();
    offset.limits[0][0] = 1e7;
    offset.limits[0][1] = 1e7 + 1.0;
    AT(dvz_panel_set_data_box3d(panel, &offset) == DVZ_OK);

    // A translucent pane follows the panel background without any other change.
    DvzAxes3DStyle style = dvz_axes3d_style();
    style.pane_color[0][3] = 100;
    AT(dvz_axes3d_set_style(axes, &style) == DVZ_OK);
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(255, 255, 255, 255)) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    const DvzVisualAttr* col = _attr_get_or_create(axes->pane, "color", sizeof(DvzColor));
    ANN(col);
    AT(col->item_count > 0);
    DvzColor before = ((const DvzColor*)col->data)[0];
    uint64_t rebuilds = axes->geometry_rebuilds;
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    col = _attr_get_or_create(axes->pane, "color", sizeof(DvzColor));
    DvzColor after = ((const DvzColor*)col->data)[0];
    AT(axes->geometry_rebuilds == rebuilds + 1);
    AT(after.r < before.r && after.g < before.g && after.b < before.b);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(axes->geometry_rebuilds == rebuilds + 1);

    dvz_scene_destroy(scene);
    return 0;
}


/** A single rotated formula, mixed tick culling and plain reset on a reused text visual. */
int test_axes3d_guide_label_markup(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 1000, 750, false, true);
    ANN(panel);
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);
    DvzTextVisualState* text = &_visual_family_state(axes->text)->text;
    const char* formula = "$\\frac{x^2}{y_1}$";
    AT(dvz_axes3d_set_parts(axes, DVZ_DIM_Y, 0) == DVZ_OK);
    AT(dvz_axes3d_set_parts(axes, DVZ_DIM_Z, 0) == DVZ_OK);
    DvzAxisTicks ticks = {.struct_size = sizeof(DvzAxisTicks)};
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_X, &ticks) == DVZ_OK);
    panel->figure->user_scale = 1.5f;
    AT(dvz_axes3d_set_label(axes, DVZ_DIM_X, formula) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(text->string_count == 1 && text->item_markup == NULL);
    AT(dvz_axes3d_set_label_markup(axes, DVZ_DIM_X, DVZ_TEXT_MARKUP_MATHTEXT) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axes3d_set_label_markup(NULL, DVZ_DIM_X, DVZ_TEXT_MARKUP_PLAIN) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axes3d_set_label_markup(axes, (DvzDim)3, DVZ_TEXT_MARKUP_PLAIN) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axes3d_set_label_markup(axes, DVZ_DIM_X, (DvzTextMarkup)-1) == DVZ_ERROR);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(text->string_count == 1 &&
       _text_visual_item_markup(axes->text, 0) == DVZ_TEXT_MARKUP_MATHTEXT);
    float w = 0, h = 0;
    float size = axes->style.axis_label_size_px;
    AT(_text_visual_measure_markup(
        panel->figure, axes->text, formula, DVZ_TEXT_MARKUP_MATHTEXT, size,
        fmaxf(size, axes->style.tick_label_size_px), &w, &h));
    const DvzVisualAttr* angles = _attr_get_or_create(axes->text, "angle", sizeof(float));
    const float rad = ((const float*)angles->data)[0];
    AC(rad, (float)(axes->selection[0].label_angle_deg * GLM_PI / 180.0), 1e-5f);
    AT(fabsf(rad) > 0.01f);
    float c = fabsf(cosf(rad)), s = fabsf(sinf(rad));
    AC(axes->text_bounds[2] - axes->text_bounds[0], 1.5f * (c * w + s * h), 0.01f);
    AC(axes->text_bounds[3] - axes->text_bounds[1], 1.5f * (s * w + c * h), 0.01f);

    double values[] = {0, 0.0001};
    const char* labels[] = {"$tick$", "culled"};
    ticks.values = values;
    ticks.labels = labels;
    ticks.count = 2;
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_X, &ticks) == DVZ_OK);
    AT(dvz_axes3d_set_parts(axes, DVZ_DIM_Y, DVZ_AXES3D_PART_AXIS) == DVZ_OK);
    DvzAxisTicks empty = {.struct_size = sizeof(DvzAxisTicks)};
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_Y, &empty) == DVZ_OK);
    AT(dvz_axes3d_set_label(axes, DVZ_DIM_Y, "$plain$") == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(axes->selection[0].culled_labels == 1 && text->string_count == 3);
    AT(strcmp(text->strings[0], "$tick$") == 0 && strcmp(text->strings[1], formula) == 0 &&
       strcmp(text->strings[2], "$plain$") == 0);
    AT(_text_visual_item_markup(axes->text, 0) == DVZ_TEXT_MARKUP_PLAIN);
    AT(_text_visual_item_markup(axes->text, 1) == DVZ_TEXT_MARKUP_MATHTEXT);
    AT(_text_visual_item_markup(axes->text, 2) == DVZ_TEXT_MARKUP_PLAIN);
    _scene_prepare_text_visuals(panel->figure);
    AT(text->formula_visual != NULL && text->formula_visual->visible);
    AT(dvz_axes3d_set_parts(axes, DVZ_DIM_X, 0) == DVZ_OK);
    AT(dvz_axes3d_set_parts(axes, DVZ_DIM_Y, 0) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(!axes->text->visible && !text->formula_visual->visible);
    AT(dvz_axes3d_set_parts(axes, DVZ_DIM_X, DVZ_AXES3D_PART_AXIS) == DVZ_OK);
    AT(dvz_axes3d_set_label_markup(axes, DVZ_DIM_X, DVZ_TEXT_MARKUP_PLAIN) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    _scene_prepare_text_visuals(panel->figure);
    AT(axes->text->visible && text->item_markup == NULL && !text->formula_visual->visible);
    dvz_scene_destroy(scene);
    return 0;
}



/** Numeric suffixes remain literal and never consume storage from an axis label. */
int test_axes3d_guide_label_markup_offset(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzPanel* panel = _ag_panel(scene, 1000, 750, false, false);
    ANN(panel);
    DvzPanelDataBox3D box = _ag_box();
    box.limits[0][0] = 1e7;
    box.limits[0][1] = 1e7 + 1;
    AT(dvz_panel_set_data_box3d(panel, &box) == DVZ_OK);
    DvzAxes3D* axes = dvz_panel_axes3d(panel);
    ANN(axes);
    const DvzTextVisualState* text = &_visual_family_state(axes->text)->text;
    const char* formula = "$x^2$";
    AT(dvz_axes3d_set_label(axes, DVZ_DIM_X, formula) == DVZ_OK);
    AT(dvz_axes3d_set_label_markup(axes, DVZ_DIM_X, DVZ_TEXT_MARKUP_MATHTEXT) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    const char* offset = axes->ticks[0].offset_label;
    AT(offset[0] != '\0' && text->string_count >= 2);
    uint32_t i = text->string_count - 2;
    AT(strcmp(text->strings[i], formula) == 0 && strcmp(text->strings[i + 1], offset) == 0);
    AT(_text_visual_item_markup(axes->text, i) == DVZ_TEXT_MARKUP_MATHTEXT);
    AT(_text_visual_item_markup(axes->text, i + 1) == DVZ_TEXT_MARKUP_PLAIN);
    const float* angle = _attr_get_or_create(axes->text, "angle", sizeof(float))->data;
    const vec3* pos = _attr_get_or_create(axes->text, "position", sizeof(vec3))->data;
    AC(angle[i], angle[i + 1], 1e-6f);
    float dx = pos[i + 1][0] - pos[i][0], dy = pos[i + 1][1] - pos[i][1];
    AC(dx * sinf(angle[i]) + dy * cosf(angle[i]), 0.0f, 0.001f);
    AT(dx * cosf(angle[i]) - dy * sinf(angle[i]) > 0);

    AT(dvz_axes3d_set_label(axes, DVZ_DIM_X, NULL) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(text->item_markup == NULL && strcmp(text->strings[i], offset) == 0);

    char label[DVZ_AXES3D_LABEL_SIZE + 1];
    memset(label, 'x', sizeof(label));
    memcpy(label + sizeof(label) - 3, "\xce\xb1", 3);
    AT(dvz_axes3d_set_label(axes, DVZ_DIM_X, label + 1) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_label(axes, DVZ_DIM_X, label) == DVZ_ERROR);
    AT(dvz_axes3d_set_label_markup(axes, DVZ_DIM_X, DVZ_TEXT_MARKUP_PLAIN) == DVZ_OK);
    _scene_prepare_axes3d_visuals(panel->figure);
    AT(text->string_count == i + 1 && offset[0] != '\0');
    AT(strncmp(text->strings[i], label + 1, strlen(label + 1)) == 0);
    AT(text->strings[i][strlen(label + 1)] == ' ');
    AT(strcmp(text->strings[i] + DVZ_AXES3D_LABEL_SIZE, offset) == 0);

    // Plain explicit ticks retain the legacy bounded prefix, including at a UTF-8 boundary.
    double value = 1e7;
    const char* labels[] = {label};
    DvzAxisTicks ticks = {
        .struct_size = sizeof(DvzAxisTicks), .count = 1, .values = &value, .labels = labels};
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_X, &ticks) == DVZ_OK);
    AT(strlen(axes->explicit_text[DVZ_DIM_X][0]) == DVZ_AXES3D_LABEL_SIZE - 2);
    AT(strncmp(axes->explicit_text[DVZ_DIM_X][0], label, DVZ_AXES3D_LABEL_SIZE - 2) == 0);
    labels[0] = label + 1;
    AT(dvz_axes3d_set_ticks(axes, DVZ_DIM_X, &ticks) == DVZ_OK);
    AT(strcmp(axes->explicit_text[DVZ_DIM_X][0], label + 1) == 0);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Suite                                                                                        */
/*************************************************************************************************/

int test_scene_axes3d_guide(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,axes3d";
    TST_MODULE(suite, "scene");
    TST_GROUP("axes3d-guide");
    TST_CASE(test_axes3d_guide_guards_keep_panel);
    TST_CASE(test_axes3d_guide_roles_route_to_phases);
    TST_CASE(test_axes3d_guide_selection_matches_view_state);
    TST_CASE(test_axes3d_guide_behind_camera);
    TST_CASE(test_axes3d_guide_drag_rebuilds);
    TST_CASE(test_axes3d_guide_resize_and_scale);
    TST_CASE(test_axes3d_guide_ticks_policy_style);
    TST_CASE(test_axes3d_guide_label_markup);
    TST_CASE(test_axes3d_guide_label_markup_offset);
    TST_CASE(test_axes3d_guide_panel_destroy);
    TST_CASE(test_axes3d_guide_user_scale_text);
    TST_CASE(test_axes3d_guide_offset_range_grids);
    TST_CASE(test_axes3d_guide_offcentre_target);
    TST_CASE(test_axes3d_guide_panel_guards);
    return 0;
}
