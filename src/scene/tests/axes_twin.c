/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing ARCH-AXES-2 twin domains                                                             */
/*************************************************************************************************/

/*
 * Oracle. Matplotlib fits a twin y range to the same plot box as the host range, and toolbar pan
 * and zoom apply one affine map, in normalized plot coordinates, to every range of the box. So at
 * every pixel, before and after any navigation, the twin's scaled value t and the host's scaled
 * value p satisfy (t - t0) / (t1 - t0) = (p - p0) / (p1 - p0), where [p0, p1] and [t0, t1] are the
 * scaled endpoints the caller set. The tests read p and t back from Datoviz at chosen pixels and
 * check that relation; the pixel oracle uses only the plot rectangle and the primary visible
 * range. Matrices are float32 (the drawn model), so the relation holds to 1e-5 of a span.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "annotation/axis_internal.h"
#include "annotation/prepare_internal.h"
#include "annotation/text_internal.h"
#include "core/axis_scale_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2/packet.h"
#include "datoviz/scene.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define AX2_W 320
#define AX2_H 240
#define AX2_REL 1e-5

static const DvzPanelReserve AX2_RESERVE = {
    .left_px = 48.0f, .right_px = 52.0f, .top_px = 16.0f, .bottom_px = 28.0f};


static DvzAxisScaleDesc _ax2_log(void)
{
    DvzAxisScaleDesc desc = dvz_axis_scale_desc();
    desc.kind = DVZ_AXIS_SCALE_LOG;
    desc.base = 10.0;
    desc.nonpositive = DVZ_AXIS_SCALE_NONPOSITIVE_MASK;
    return desc;
}


static DvzAxisScaleDesc _ax2_symlog(void)
{
    DvzAxisScaleDesc desc = dvz_axis_scale_desc();
    desc.kind = DVZ_AXIS_SCALE_SYMLOG;
    desc.base = 10.0;
    desc.linthresh = 1.0;
    desc.linscale = 1.0;
    return desc;
}


/* Panel with a 2D view: x [0, 10], primary y [0, 10], given padding. */
static int _ax2_view(DvzPanel* panel, double padding)
{
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.mode = DVZ_PANEL_VIEW2D_CONTAIN;
    view.padding = padding;
    view.domain_x[0] = 0.0;
    view.domain_x[1] = 10.0;
    view.domain_y[0] = 0.0;
    view.domain_y[1] = 10.0;
    view.has_domain_x = true;
    view.has_domain_y = true;
    AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
    return 0;
}


static DvzAxis* _ax2_twin(DvzPanel* panel, DvzDim dim, DvzAxisSide side)
{
    DvzAxisDesc desc = dvz_axis_desc();
    desc.dim = dim;
    desc.role = DVZ_AXIS_ROLE_TWIN;
    desc.side = side;
    return dvz_panel_add_axis(panel, &desc);
}


static DvzVisual* _ax2_point(DvzScene* scene, double x, double y, DvzColor color)
{
    DvzVisual* points = dvz_point(scene, 0);
    if (points == NULL)
        return NULL;
    vec3 pos[1] = {{(float)x, (float)y, 0.0f}};
    DvzColor col[1] = {color};
    float size[1] = {9.0f};
    if (dvz_visual_set_data(points, "position", pos, 1) != DVZ_OK ||
        dvz_visual_set_data(points, "color", col, 1) != DVZ_OK ||
        dvz_visual_set_data(points, "size", size, 1) != DVZ_OK ||
        dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) != DVZ_OK)
        return NULL;
    return points;
}


/* Twin scaled value predicted from the primary scaled value (the Matplotlib invariant). */
static double _ax2_rel(double p, double p0, double p1, double t0, double t1)
{
    return t0 + (p - p0) * (t1 - t0) / (p1 - p0);
}


/* Check the invariant at a grid of figure pixels inside the plot, Y twin with scale f. */
static int _ax2_check_relation(
    DvzPanel* panel, const DvzAxisScaleDesc* twin_scale, double p0, double p1, double t0,
    double t1, uint32_t* out_checked)
{
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    uint32_t checked = 0;
    for (uint32_t i = 1; i < 8; i++)
    {
        for (uint32_t j = 1; j < 6; j++)
        {
            const double fig[2] = {
                plot.x + plot.width * (double)i / 8.0, plot.y + plot.height * (double)j / 6.0};
            double prim[2] = {0}, twin[2] = {0};
            AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, fig, prim));
            AT(dvz_panel_position_to_domains(
                panel, DVZ_PANEL_COORD_FIGURE_PX, fig, 0, 1, twin));
            // Same X (primary), related Y.
            AT(fabs(twin[0] - prim[0]) <= 1e-12 * fmax(1.0, fabs(prim[0])));
            const double want = _ax2_rel(prim[1], p0, p1, t0, t1);
            const double got = _axis_scale_forward(twin_scale, twin[1]);
            AT(fabs(got - want) <= AX2_REL * fabs(t1 - t0));
            checked++;
        }
    }
    *out_checked += checked;
    return 0;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/* Every refusal of the spec's negative list leaves the panel unchanged. */
static int test_axes2_refusals(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_ax2_view(panel, 0.0) == 0);
    const double xs[1] = {1.0}, ys[1] = {1.0};
    (void)xs;
    (void)ys;
    DvzVisual* points = dvz_point(scene, 0);
    AT(points != NULL);

    // Binding domain 1 without a twin; domains above 1 never exist.
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.domain_y = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, points, &attach) != DVZ_OK);
    attach.domain_y = 0;
    attach.domain_x = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, points, &attach) != DVZ_OK);
    AT(panel->visual_count == 0);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 0.0, 1.0) != DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_panel_set_scale_at(panel, DVZ_DIM_Y, 1, NULL) != DVZ_OK);
    double v0 = 0, v1 = 0;
    AT(!dvz_panel_visible_domain_at(panel, DVZ_DIM_Y, 1, &v0, &v1));
    const double mid[2] = {5.0, 5.0};
    double out[2] = {0};
    AT(!dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_DATA, mid, 0, 1, out));
    AT(!dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_DATA, mid, 2, 0, out));

    // Bad descriptors.
    DvzAxisDesc desc = dvz_axis_desc();
    AT(desc.struct_size == sizeof(DvzAxisDesc) && desc.role == DVZ_AXIS_ROLE_TWIN);
    AT(desc.convert.step_count == 0);
    desc.struct_size = 8;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_axis(panel, &desc) == NULL);
    desc = dvz_axis_desc();
    desc.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_axis(panel, &desc) == NULL);
    desc = dvz_axis_desc();
    desc.dim = DVZ_DIM_Z;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_axis(panel, &desc) == NULL);
    desc = dvz_axis_desc();
    desc.role = (DvzAxisRole)7;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_axis(panel, &desc) == NULL);
    // A Y twin on an X side, and on the side of the primary Y axis.
    desc = dvz_axis_desc();
    desc.dim = DVZ_DIM_Y;
    desc.side = DVZ_AXIS_SIDE_TOP;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_axis(panel, &desc) == NULL);
    desc.side = DVZ_AXIS_SIDE_LEFT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_axis(panel, &desc) == NULL);
    AT(panel->extra_axes[0] == NULL && panel->extra_axes[1] == NULL);

    // The accepted twin, then a third Y axis.
    DvzAxis* twin = _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_DEFAULT);
    AT(twin != NULL);
    AT(dvz_axis_domain_index(twin) == 1);
    AT(dvz_axis_domain_index(dvz_panel_axis(panel, DVZ_DIM_Y)) == 0);
    AT(dvz_axis_domain_index(NULL) == UINT32_MAX);
    AT(twin->side == DVZ_AXIS_SIDE_RIGHT);
    AT_EXPECTED_ERROR_STRICT(suite, _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) == NULL);
    AT(panel->extra_axes[DVZ_DIM_Y] == twin);

    // Equal aspect: refused while a twin exists, and a twin is refused under equal aspect.
    DvzPanelView2DDesc equal = dvz_panel_view2d_desc();
    equal.mode = DVZ_PANEL_VIEW2D_CONTAIN;
    equal.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_view2d(panel, &equal) != DVZ_OK);
    AT(panel->view2d.aspect == DVZ_PANEL_VIEW2D_ASPECT_FREE);
    DvzPanel* eq = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 0.5f});
    AT(dvz_panel_set_view2d(eq, &equal) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, _ax2_twin(eq, DVZ_DIM_X, DVZ_AXIS_SIDE_TOP) == NULL);
    AT(eq->extra_axes[0] == NULL);

    // Invalid endpoints of the twin domain; log needs positive endpoints.
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 3.0, 3.0) != DVZ_OK);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, NAN, 1.0) != DVZ_OK);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 1.0, 1e4) == DVZ_OK);
    DvzAxisScaleDesc lg = _ax2_log();
    AT(dvz_panel_set_scale_at(panel, DVZ_DIM_Y, 1, &lg) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, -1.0, 10.0) != DVZ_OK);
    AT(twin->domain.min == 1.0 && twin->domain.max == 1e4);
    // The twin scale stays off the primary scale.
    DvzAxisScaleDesc primary = {0};
    AT(dvz_panel_scale(panel, DVZ_DIM_Y, &primary) && primary.kind == DVZ_AXIS_SCALE_LINEAR);

    // Extra axes are refused on a 3D panel.
    DvzPanel* p3 = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.5f, 0.5f, 0.5f});
    DvzPanelView3DDesc view3d = dvz_panel_view3d_desc();
    AT(dvz_panel_set_view3d_desc(p3, &view3d) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, _ax2_twin(p3, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) == NULL);
    AT(p3->extra_axes[1] == NULL);

    dvz_scene_destroy(scene);
    return 0;
}


/* Twin read-out, visible range and navigation follow the Matplotlib invariant. */
static int test_axes2_twin_mapping(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_reserve(panel, &AX2_RESERVE) == DVZ_OK);
    AT(_ax2_view(panel, 0.07) == 0);
    DvzAxis* twin = _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL);
    DvzAxisScaleDesc lg = _ax2_log();
    AT(dvz_panel_set_scale_at(panel, DVZ_DIM_Y, 1, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 1.0, 1e4) == DVZ_OK);

    uint32_t checked = 0;
    // Log twin: scaled endpoints [0, 4] against primary [0, 10].
    AT(_ax2_check_relation(panel, &lg, 0.0, 10.0, 0.0, 4.0, &checked) == 0);

    // Visible ranges agree through the invariant.
    double a = 0, b = 0, c = 0, d = 0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &a, &b));
    AT(dvz_panel_visible_domain_at(panel, DVZ_DIM_Y, 1, &c, &d));
    AT(fabs(log10(c) - _ax2_rel(a, 0, 10, 0, 4)) <= AX2_REL * 4.0);
    AT(fabs(log10(d) - _ax2_rel(b, 0, 10, 0, 4)) <= AX2_REL * 4.0);
    // Padding widens the visible range past the endpoints on both domains.
    AT(a < 0.0 && b > 10.0 && c < 1.0 && d > 1e4);

    // Pixel oracle: plot rectangle and primary visible range only.
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    const double values[3] = {3.0, 250.0, 9000.0};
    for (uint32_t i = 0; i < 3; i++)
    {
        const double s = log10(values[i]) * 10.0 / 4.0;
        const double fig[2] = {plot.x + 0.3 * plot.width, plot.y + plot.height * (1.0 - (s - a) / (b - a))};
        double got[2] = {0};
        AT(dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_FIGURE_PX, fig, 0, 1, got));
        AT(fabs(log10(got[1]) - log10(values[i])) <= AX2_REL * 4.0);
    }

    // Navigation: zoom, pan, then a zoom about one pixel; the invariant holds throughout.
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(controller != NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    AT(pz != NULL);
    dvz_panzoom_zoom(pz, (vec2){1.7f, 1.3f});
    AT(_ax2_check_relation(panel, &lg, 0.0, 10.0, 0.0, 4.0, &checked) == 0);
    dvz_panzoom_pan(pz, (vec2){0.2f, -0.15f});
    AT(_ax2_check_relation(panel, &lg, 0.0, 10.0, 0.0, 4.0, &checked) == 0);
    // Zoom about a cursor pixel: the values under the cursor stay fixed in both domains.
    const double cursor[2] = {plot.x + 0.62 * plot.width, plot.y + 0.41 * plot.height};
    double before0[2], before1[2], after0[2], after1[2];
    AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, cursor, before0));
    AT(dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_FIGURE_PX, cursor, 0, 1, before1));
    // Pointer routing sets the panzoom viewport to the plot rectangle; do it here explicitly.
    AT(dvz_panzoom_viewport(pz, plot.x, plot.y, plot.width, plot.height) == DVZ_OK);
    // The wheel anchor is in viewport-local pixels.
    vec2 center = {(float)(cursor[0] - plot.x), (float)(cursor[1] - plot.y)};
    double za = 0, zb = 0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &za, &zb));
    AT(dvz_panzoom_zoom_wheel(pz, (vec2){0.0f, 2.0f}, center) == DVZ_OK);
    AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, cursor, after0));
    AT(dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_FIGURE_PX, cursor, 0, 1, after1));
    double na = 0, nb = 0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &na, &nb));
    AT(fabs(fabs(nb - na) - fabs(zb - za)) > 1e-3 * fabs(zb - za)); // the wheel zoomed
    AT(fabs(after0[1] - before0[1]) <= 1e-3 * fabs(nb - na));
    AT(fabs(log10(after1[1]) - log10(before1[1])) <= 1e-3 * 4.0 * fabs(nb - na) / 10.0);
    AT(_ax2_check_relation(panel, &lg, 0.0, 10.0, 0.0, 4.0, &checked) == 0);

    // Changing the twin scale and endpoints re-fits only the twin; the primary is unchanged.
    double p_before[2], p_after[2];
    AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, cursor, p_before));
    DvzAxisScaleDesc sym = _ax2_symlog();
    AT(dvz_panel_set_scale_at(panel, DVZ_DIM_Y, 1, &sym) == DVZ_OK);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, -50.0, 200.0) == DVZ_OK);
    AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, cursor, p_after));
    AT(p_before[0] == p_after[0] && p_before[1] == p_after[1]);
    AT(_ax2_check_relation(
           panel, &sym, 0.0, 10.0, _axis_scale_forward(&sym, -50.0),
           _axis_scale_forward(&sym, 200.0), &checked) == 0);

    // An X twin on top of the same panel, linear and reversed.
    DvzAxis* xtwin = _ax2_twin(panel, DVZ_DIM_X, DVZ_AXIS_SIDE_DEFAULT);
    AT(xtwin != NULL && xtwin->side == DVZ_AXIS_SIDE_TOP);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_X, 1, 100.0, -100.0) == DVZ_OK);
    const double fig[2] = {plot.x + 0.25 * plot.width, plot.y + 0.5 * plot.height};
    double px[2], tx[2];
    AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, fig, px));
    AT(dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_FIGURE_PX, fig, 1, 0, tx));
    AT(fabs(tx[0] - _ax2_rel(px[0], 0, 10, 100, -100)) <= AX2_REL * 200.0);
    AT(tx[1] == px[1]);

    // Without a 2D view the domains map [-1, 1] VIEW alike.
    DvzPanel* plain = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 0.5f});
    AT(dvz_panel_set_domain(plain, DVZ_DIM_Y, -5.0, 5.0) == DVZ_OK);
    AT(dvz_panel_set_domain(plain, DVZ_DIM_X, 0.0, 1.0) == DVZ_OK);
    AT(_ax2_twin(plain, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
    AT(dvz_panel_set_domain_at(plain, DVZ_DIM_Y, 1, 0.0, 100.0) == DVZ_OK);
    const DvzAxisScaleDesc linear = dvz_axis_scale_desc();
    AT(_ax2_check_relation(plain, &linear, -5.0, 5.0, 0.0, 100.0, &checked) == 0);

    AT(checked >= 6 * 35);
    dvz_scene_destroy(scene);
    return 0;
}


/* Attachments bound to a twin get its model, scaled copies, bounds and one binding per visual. */
static int test_axes2_twin_attach(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_reserve(panel, &AX2_RESERVE) == DVZ_OK);
    AT(_ax2_view(panel, 0.0) == 0);
    AT(_ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 100.0, 300.0) == DVZ_OK);

    DvzVisual* host = _ax2_point(scene, 4.0, 200.0, dvz_color_rgba(255, 0, 0, 255));
    DvzVisual* right = _ax2_point(scene, 4.0, 200.0, dvz_color_rgba(0, 255, 0, 255));
    vec3 pos[1] = {{4.0f, 200.0f, 0.0f}};
    AT(dvz_visual_set_data(right, "position", pos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(host, "position", pos, 1) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, host, NULL) == DVZ_OK);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.domain_y = 1;
    AT(dvz_panel_add_visual(panel, right, &attach) == DVZ_OK);
    uint32_t dom[2] = {9, 9};
    AT(dvz_panel_visual_domains(panel, right, dom) && dom[0] == 0 && dom[1] == 1);
    AT(dvz_panel_visual_domains(panel, host, dom) && dom[0] == 0 && dom[1] == 0);
    AT(!dvz_panel_visual_domains(panel, dvz_point(scene, 0), dom));
    // One binding per visual and panel.
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, right, NULL) != DVZ_OK);

    // The twin guide changed the reserve: resolve the layout before reading models.
    (void)_scene_figure_resolve_layouts(figure);
    // Linear twin: no scaled copy, its own model. Twin 200 is primary 5 (same normalized place).
    const DvzPanelAttach* ar = _panel_visual_attach(panel, right);
    const DvzPanelAttach* ah = _panel_visual_attach(panel, host);
    AT(_attach_binding_resolved(panel, ar));
    AT(_attach_coord_signature(panel, ar) == 0 && !_attach_scaled(panel, ar));
    DvzMVP mr = {0}, mh = {0};
    AT(_scene_panel_attachment_mvp(panel, right, ar, NULL, &mr));
    AT(_scene_panel_attachment_mvp(panel, host, ah, NULL, &mh));
    vec4 in_r = {4.0f, 200.0f, 0.0f, 1.0f}, in_h = {4.0f, 5.0f, 0.0f, 1.0f}, o_r, o_h;
    glm_mat4_mulv(mr.model, in_r, o_r);
    glm_mat4_mulv(mh.model, in_h, o_h);
    AT(fabsf(o_r[0] - o_h[0]) < 1e-6f && fabsf(o_r[1] - o_h[1]) < 1e-5f);
    AT(fabsf(mr.model[1][1] - mh.model[1][1] * 10.0f / 200.0f) < 1e-6f);

    // Log twin: a scaled copy keyed by the twin scale; the primary attachment stays identity.
    DvzAxisScaleDesc lg = _ax2_log();
    AT(dvz_panel_set_scale_at(panel, DVZ_DIM_Y, 1, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 1.0, 1e4) == DVZ_OK);
    AT(_attach_scaled(panel, ar) && !_attach_scaled(panel, ah));
    const uint64_t sig_twin = _attach_coord_signature(panel, ar);
    AT(sig_twin != 0);
    // A log primary Y gives the same signature (same scale), a different binding does not.
    DvzPanelAttach probe = *ah;
    AT(_attach_coord_signature(panel, &probe) == 0);
    AT(_attach_scale_forward(panel, ar, DVZ_DIM_Y, 1000.0) == 3.0);
    AT(_attach_scale_forward(panel, ah, DVZ_DIM_Y, 1000.0) == 1000.0);
    AT(dvz_panel_visual_coord_supported(panel, right));

    // SCREEN bounds of the twin visual equal those of the same point mapped to the primary
    // domain (twin 1000 is primary 7.5). Both go through the attachment's own model.
    vec3 pos2[1] = {{4.0f, 1000.0f, 0.0f}};
    AT(dvz_visual_set_data(right, "position", pos2, 1) == DVZ_OK);
    vec3 pos3[1] = {{4.0f, 7.5f, 0.0f}};
    AT(dvz_visual_set_data(host, "position", pos3, 1) == DVZ_OK);
    DvzBounds bt = {0}, bh = {0};
    AT(dvz_panel_visual_bounds(panel, right, DVZ_BOUNDS_SPACE_SCREEN, &bt) == DVZ_OK);
    AT(dvz_panel_visual_bounds(panel, host, DVZ_BOUNDS_SPACE_SCREEN, &bh) == DVZ_OK);
    for (uint32_t k = 0; k < 2; k++)
        AT(fabs(bt.min[k] - bh.min[k]) < 1e-3 && fabs(bt.max[k] - bh.max[k]) < 1e-3);
    // Panel VISUAL bounds stay in primary units: the twin point at y = 1000 is left out (AX2-07).
    DvzBounds pb = {0};
    AT(dvz_panel_bounds(panel, DVZ_BOUNDS_SPACE_VISUAL, &pb) == DVZ_OK);
    AT(fabs(pb.min[1] - 7.5) < 1e-6 && fabs(pb.max[1] - 7.5) < 1e-6);
    AT(fabs(pb.min[0] - 4.0) < 1e-6 && fabs(pb.max[0] - 4.0) < 1e-6);
    // Screen space keeps every attachment (both points are at the same pixel here).
    AT(dvz_panel_bounds(panel, DVZ_BOUNDS_SPACE_SCREEN, &pb) == DVZ_OK);
    AT(fabs(pb.max[1] - bh.max[1]) < 1e-3);

    // A frame emits with a twin attachment.
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, NULL);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    AT(artifact != NULL);
    dvz_scene_frame_artifact_destroy(artifact);
    dvz_scene_destroy(scene);
    return 0;
}


static uint64_t _ax2_hash(uint64_t h, const void* data, uint64_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (uint64_t i = 0; i < size; i++)
    {
        h ^= bytes[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}


static int _ax2_frame_hash(DvzFigure* figure, uint64_t* out)
{
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, NULL);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    AT(artifact != NULL);
    uint64_t h = UINT64_C(1469598103934665603);
    const DvzDrp2PacketKind kinds[3] = {
        DVZ_DRP2_PACKET_SETUP, DVZ_DRP2_PACKET_UPDATE, DVZ_DRP2_PACKET_FRAME};
    for (uint32_t k = 0; k < 3; k++)
    {
        const void* packet = NULL;
        const void* arena = NULL;
        uint64_t packet_size = 0, arena_size = 0;
        AT(dvz_scene_frame_artifact_get_packet(
            artifact, kinds[k], &packet, &packet_size, &arena, &arena_size));
        h = _ax2_hash(h, &packet_size, sizeof(packet_size));
        h = _ax2_hash(h, &arena_size, sizeof(arena_size));
        if (packet != NULL)
            h = _ax2_hash(h, packet, packet_size);
        if (arena != NULL)
            h = _ax2_hash(h, arena, arena_size);
    }
    dvz_scene_frame_artifact_destroy(artifact);
    *out = h;
    return 0;
}


/* mode 0: primary binding; 1: twin binding with the primary's domain and scale, guide hidden. */
static int _ax2_identity_scene(uint32_t mode, uint64_t* out)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_reserve(panel, &AX2_RESERVE) == DVZ_OK);
    AT(_ax2_view(panel, 0.05) == 0);
    DvzAxisScaleDesc lg = _ax2_log();
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    DvzAxis* ax = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* ay = dvz_panel_axis(panel, DVZ_DIM_Y);
    AT(ax != NULL && ay != NULL);
    AT(dvz_axis_set_label(ay, "y") == DVZ_OK);
    DvzVisual* points = _ax2_point(scene, 30.0, 5.0, dvz_color_rgba(0, 255, 0, 255));
    AT(points != NULL);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    if (mode == 1)
    {
        DvzAxis* twin = _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
        AT(twin != NULL);
        AT(dvz_axis_set_visible(twin, false) == DVZ_OK);
        AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 0.0, 10.0) == DVZ_OK);
        attach.domain_y = 1;
    }
    AT(dvz_panel_add_visual(panel, points, &attach) == DVZ_OK);
    AT(_ax2_frame_hash(figure, out) == 0);
    dvz_scene_destroy(scene);
    return 0;
}


/* A twin equal to the primary domain changes no byte of the stream; the binding is real. */
static int test_axes2_identity(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    uint64_t h0 = 0, h1 = 0, h0b = 0;
    AT(_ax2_identity_scene(0, &h0) == 0);
    AT(_ax2_identity_scene(0, &h0b) == 0);
    AT(h0 == h0b);
    AT(_ax2_identity_scene(1, &h1) == 0);
    AT(h0 == h1);
    return 0;
}



/*************************************************************************************************/
/*  Stage 3: sides                                                                               */
/*************************************************************************************************/

/* Lay out one figure the way a frame does: layouts, then axis guides and their text. */
static void _ax2_layout(DvzFigure* figure)
{
    (void)_scene_figure_resolve_layouts(figure);
    _scene_prepare_axis_visuals(figure);
    (void)_scene_figure_resolve_layouts(figure);
    _scene_prepare_axis_visuals(figure);
}


/* Panel with labelled primary X and Y axes on a [0, 10] x [0, 10] view. */
static DvzPanel* _ax2_axes_panel(DvzFigure* figure, DvzPanel* panel)
{
    if (panel == NULL)
        panel = dvz_panel_full(figure);
    if (panel == NULL || _ax2_view(panel, 0.0) != 0)
        return NULL;
    DvzAxis* ax = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* ay = dvz_panel_axis(panel, DVZ_DIM_Y);
    if (ax == NULL || ay == NULL || dvz_axis_set_label(ax, "x") != DVZ_OK ||
        dvz_axis_set_label(ay, "y") != DVZ_OK)
        return NULL;
    return panel;
}


/* Text items of one axis guide, in panel pixels. */
static uint32_t _ax2_text_items(
    const DvzAxis* axis, const float** out_pos, const float** out_anchor, const float** out_size)
{
    if (axis->text_visual == NULL || !axis->text_visual->visible)
        return 0;
    DvzVisualDataView pos = {0}, anchor = {0}, size = {0};
    if (dvz_visual_data(axis->text_visual, "position", &pos) != 0 ||
        dvz_visual_data(axis->text_visual, "anchor", &anchor) != 0 ||
        dvz_visual_data(axis->text_visual, "size", &size) != 0)
        return 0;
    // Flat arrays: three floats per position, two per anchor.
    *out_pos = (const float*)pos.data;
    *out_anchor = (const float*)anchor.data;
    *out_size = (const float*)size.data;
    return pos.item_count;
}


/* Panel-pixel extent of an attached colorbar ramp on a 640x480 figure. */
static bool _ax2_ramp_extent(const DvzColorbar* colorbar, float* x0, float* y0, float* x1, float* y1)
{
    if (colorbar == NULL || colorbar->ramp_visual == NULL || !colorbar->ramp_visual->visible)
        return false;
    DvzVisualDataView pos = {0};
    if (dvz_visual_data(colorbar->ramp_visual, "position", &pos) != 0 || pos.item_count == 0)
        return false;
    const float* p = (const float*)pos.data;
    *x0 = *y0 = INFINITY;
    *x1 = *y1 = -INFINITY;
    for (uint32_t i = 0; i < pos.item_count; i++)
    {
        // Clip space to figure pixels, y down.
        const float x = 0.5f * (p[3 * i + 0] + 1.0f) * 640.0f;
        const float y = 0.5f * (1.0f - p[3 * i + 1]) * 480.0f;
        *x0 = fminf(*x0, x);
        *x1 = fmaxf(*x1, x);
        *y0 = fminf(*y0, y);
        *y1 = fmaxf(*y1, y);
    }
    return true;
}


/* An attached colorbar sits outside the axis guide on its side: tick marks and labels of a twin,
 * secondary or primary guide never lie under the ramp. */
static int test_axes2_colorbar_side_band(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const DvzSceneAnchor anchors[4] = {
        DVZ_SCENE_ANCHOR_PANEL_RIGHT, DVZ_SCENE_ANCHOR_PANEL_TOP, DVZ_SCENE_ANCHOR_PANEL_LEFT,
        DVZ_SCENE_ANCHOR_PANEL_BOTTOM};
    const DvzAxisSide sides[4] = {
        DVZ_AXIS_SIDE_RIGHT, DVZ_AXIS_SIDE_TOP, DVZ_AXIS_SIDE_LEFT, DVZ_AXIS_SIDE_BOTTOM};
    uint32_t cleared = 0;
    for (uint32_t c = 0; c < 4; c++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
        DvzPanel* panel = _ax2_axes_panel(figure, NULL);
        AT(panel != NULL);
        // Right: a Y twin with wide labels; top: an X twin; left and bottom: the primaries.
        if (c == 0)
        {
            AT(_ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
            AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 1000000.0, 1000010.0) == DVZ_OK);
        }
        else if (c == 1)
        {
            AT(_ax2_twin(panel, DVZ_DIM_X, DVZ_AXIS_SIDE_TOP) != NULL);
            AT(dvz_panel_set_domain_at(panel, DVZ_DIM_X, 1, 0.0, 1000.0) == DVZ_OK);
        }
        DvzScale* scale = dvz_scale(scene, NULL);
        AT(scale != NULL);
        dvz_scale_set_domain(scale, 0.0, 1.0);
        DvzColorbarDesc desc = dvz_colorbar_desc();
        desc.orientation = (c % 2) == 1 ? DVZ_COLORBAR_ORIENTATION_HORIZONTAL :
                                          DVZ_COLORBAR_ORIENTATION_VERTICAL;
        desc.anchor = anchors[c];
        DvzColorbar* colorbar = dvz_colorbar(panel, scale, &desc);
        AT(colorbar != NULL && colorbar->placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED);
        for (uint32_t k = 0; k < 3; k++)
        {
            _ax2_layout(figure);
            _scene_prepare_colorbar_visuals(figure, NULL);
        }
        const DvzAxis* axis = _scene_panel_axis_on_side(panel, sides[c]);
        AT(axis != NULL);
        const float band = _axis_side_band_px(axis);
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(panel, &plot));
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        AT(_ax2_ramp_extent(colorbar, &x0, &y0, &x1, &y1));
        float gap = 0.0f;
        if (c == 0)
            gap = x0 - (plot.x + plot.width + band);
        else if (c == 1)
            gap = (plot.y - band) - y1;
        else if (c == 2)
            gap = (plot.x - band) - x1;
        else
            gap = y0 - (plot.y + plot.height + band);
        log_info(
            "colorbar side %u: plot (%.1f %.1f %.1f %.1f) band %.1f ramp (%.1f %.1f %.1f %.1f) "
            "clearance %.1f",
            c, plot.x, plot.y, plot.width, plot.height, band, x0, y0, x1, y1, gap);
        // The ramp clears the guide band and stays inside the figure.
        cleared += gap >= -0.5f;
        AT(x0 >= -0.5f && y0 >= -0.5f && x1 <= 640.5f && y1 <= 480.5f);
        // Its tick labels and title anchors stay inside the (full-figure) panel too.
        AT(colorbar->text_count >= 2);
        for (uint32_t i = 0; i < colorbar->text_count; i++)
            AT(colorbar->text_positions[i][0] >= 0.0f && colorbar->text_positions[i][0] <= 640.0f &&
               colorbar->text_positions[i][1] >= 0.0f && colorbar->text_positions[i][1] <= 480.0f);
        dvz_scene_destroy(scene);
    }
    AT(cleared == 4);
    return 0;
}


/* dvz_axis_set_side(): sides per dimension, one axis per side, refusals leave the axis as is. */
static int test_axes2_sides(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = _ax2_axes_panel(figure, NULL);
    AT(panel != NULL);
    DvzAxis* ax = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* ay = dvz_panel_axis(panel, DVZ_DIM_Y);
    AT(_axis_resolved_side(ax) == DVZ_AXIS_SIDE_BOTTOM);
    AT(_axis_resolved_side(ay) == DVZ_AXIS_SIDE_LEFT);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_side(NULL, DVZ_AXIS_SIDE_TOP) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_side(ax, DVZ_AXIS_SIDE_LEFT) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_side(ay, (DvzAxisSide)9) == DVZ_ERROR);
    AT(_axis_resolved_side(ax) == DVZ_AXIS_SIDE_BOTTOM);

    // tick_top() and back.
    AT(dvz_axis_set_side(ax, DVZ_AXIS_SIDE_TOP) == DVZ_OK);
    AT(_axis_resolved_side(ax) == DVZ_AXIS_SIDE_TOP && _axis_far_side(ax));
    AT(dvz_axis_set_side(ax, DVZ_AXIS_SIDE_DEFAULT) == DVZ_OK);
    AT(_axis_resolved_side(ax) == DVZ_AXIS_SIDE_BOTTOM && !_axis_far_side(ax));

    // A twin takes the free side; the two Y axes cannot share a side.
    DvzAxis* twin = _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_DEFAULT);
    AT(twin != NULL && _axis_resolved_side(twin) == DVZ_AXIS_SIDE_RIGHT);
    AT(twin->enabled && twin->visual != NULL && twin->grid_visual != NULL);
    AT(!twin->style.show_grid);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_side(ay, DVZ_AXIS_SIDE_RIGHT) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_side(twin, DVZ_AXIS_SIDE_LEFT) == DVZ_ERROR);
    AT(_axis_resolved_side(ay) == DVZ_AXIS_SIDE_LEFT);
    AT(_axis_resolved_side(twin) == DVZ_AXIS_SIDE_RIGHT);
    AT(_scene_panel_axis_on_side(panel, DVZ_AXIS_SIDE_RIGHT) == twin);
    AT(_scene_panel_axis_on_side(panel, DVZ_AXIS_SIDE_LEFT) == ay);
    AT(_scene_panel_axis_on_side(panel, DVZ_AXIS_SIDE_TOP) == NULL);

    // A hidden axis does not hold its side for layout.
    AT(dvz_axis_set_visible(twin, false) == DVZ_OK);
    AT(_scene_panel_axis_on_side(panel, DVZ_AXIS_SIDE_RIGHT) == NULL);
    AT(dvz_axis_set_visible(twin, true) == DVZ_OK);

    // 3D panels have no 2D sides.
    DvzFigure* f3 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p3 = _ax2_axes_panel(f3, NULL);
    AT(p3 != NULL);
    DvzPanelView3DDesc v3 = dvz_panel_view3d_desc();
    AT(dvz_panel_set_view3d_desc(p3, &v3) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axis_set_side(dvz_panel_axis(p3, DVZ_DIM_X), DVZ_AXIS_SIDE_TOP) == DVZ_ERROR);
    dvz_scene_destroy(scene);
    return 0;
}


/* Right and top guides take their band on their own side, their text lies outside the plot on
 * that side, and a title sits above a top guide. */
static int test_axes2_side_layout(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* fa = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzFigure* fb = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzFigure* fc = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* pa = _ax2_axes_panel(fa, NULL);
    DvzPanel* pb = _ax2_axes_panel(fb, NULL);
    DvzPanel* pc = _ax2_axes_panel(fc, NULL);
    AT(pa != NULL && pb != NULL && pc != NULL);
    DvzAxis* twin = _ax2_twin(pb, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL && dvz_axis_set_label(twin, "right") == DVZ_OK);
    AT(dvz_panel_set_domain_at(pb, DVZ_DIM_Y, 1, 100.0, 300.0) == DVZ_OK);
    DvzAxis* top = dvz_panel_axis(pc, DVZ_DIM_X);
    AT(dvz_axis_set_side(top, DVZ_AXIS_SIDE_TOP) == DVZ_OK);
    DvzPanelTitleDesc tdesc = dvz_panel_title_desc();
    tdesc.text = "Title";
    DvzPanelTitle* title = dvz_panel_title(pc, &tdesc);
    AT(title != NULL);
    _ax2_layout(fa);
    _ax2_layout(fb);
    _ax2_layout(fc);
    DvzRect ra = {0}, rb = {0}, rc = {0};
    AT(dvz_panel_plot_rect_px(pa, &ra) && dvz_panel_plot_rect_px(pb, &rb));
    AT(dvz_panel_plot_rect_px(pc, &rc));
    log_info(
        "axes2 layout: a=(%g %g %g %g) b=(%g %g %g %g) c=(%g %g %g %g)", ra.x, ra.y, ra.width,
        ra.height, rb.x, rb.y, rb.width, rb.height, rc.x, rc.y, rc.width, rc.height);

    // Right twin: same left, top and bottom; a right band at least as wide as the left one minus
    // the left pad.
    AT(fabsf(rb.x - ra.x) < 1e-3f && fabsf(rb.y - ra.y) < 1e-3f);
    AT(fabsf(rb.height - ra.height) < 1e-3f);
    const float band_a = (float)AX2_W - (ra.x + ra.width);
    const float band_b = (float)AX2_W - (rb.x + rb.width);
    AT(band_b > band_a + 20.0f);
    const float* pos = NULL;
    const float* anchor = NULL;
    const float* size = NULL;
    uint32_t n = _ax2_text_items(twin, &pos, &anchor, &size);
    AT(n >= 3);
    for (uint32_t i = 0; i < n; i++)
        AT(pos[3 * i] > rb.x + rb.width + 1.0f);
    // Primary Y text stays left of the plot.
    n = _ax2_text_items(dvz_panel_axis(pb, DVZ_DIM_Y), &pos, &anchor, &size);
    AT(n >= 3);
    for (uint32_t i = 0; i < n; i++)
        AT(pos[3 * i] < rb.x - 1.0f);

    // Top X: the top band grows, the bottom band shrinks to the Y end-label overhang.
    AT(rc.y > ra.y + 10.0f);
    AT(rc.y + rc.height > ra.y + ra.height + 10.0f);
    n = _ax2_text_items(top, &pos, &anchor, &size);
    AT(n >= 3);
    float text_top = (float)AX2_H;
    for (uint32_t i = 0; i < n; i++)
    {
        // Tick labels and the axis label stand on their line, above the plot.
        AT(pos[3 * i + 1] < rc.y - 1.0f);
        AT(fabsf(anchor[2 * i + 1] - 1.0f) < 0.5f);
        text_top = fminf(text_top, pos[3 * i + 1] - size[i]);
    }
    // The title bottom sits above the top guide's text.
    double tx = 0.0, ty = 0.0;
    _scene_panel_title_anchor_offset(title, &tx, &ty);
    log_info("axes2 layout: title bottom %g, top guide text top %g", ty, text_top);
    AT(ty <= (double)text_top + 0.5);
    dvz_scene_destroy(scene);
    return 0;
}


/* A twin formats its tick labels on its own visible range: a far-from-zero twin range gets an
 * offset label and short residual labels, while the [0, 10] primary gets neither. */
static int test_axes2_twin_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = _ax2_axes_panel(figure, NULL);
    AT(panel != NULL);
    DvzAxis* ay = dvz_panel_axis(panel, DVZ_DIM_Y);
    DvzAxis* twin = _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 1000000.0, 1000010.0) == DVZ_OK);
    _ax2_layout(figure);

    // The twin's measured range is its own, not the primary's.
    AT(twin->measure_visible_valid && ay->measure_visible_valid);
    log_info(
        "axes2 twin labels: twin [%.6f, %.6f] primary [%g, %g]", twin->measure_visible[0],
        twin->measure_visible[1], ay->measure_visible[0], ay->measure_visible[1]);
    AT(fabs(twin->measure_visible[0] - 1000000.0) < 1e-3);
    AT(fabs(twin->measure_visible[1] - 1000010.0) < 1e-3);
    AT(fabs(ay->measure_visible[0]) < 1e-9 && fabs(ay->measure_visible[1] - 10.0) < 1e-9);

    // Offset label "+1e6"-like text for the twin, none for the primary.
    uint32_t twin_offset = 0, twin_long = 0, primary_offset = 0;
    for (uint32_t i = 0; i < twin->text_count; i++)
    {
        const char* t = twin->text_labels[i];
        log_debug("axes2 twin label %u: '%s'", i, t);
        if (t[0] == '+')
            twin_offset++;
        else if (strlen(t) > 4 && strcmp(t, "right") != 0)
            twin_long++;
    }
    for (uint32_t i = 0; i < ay->text_count; i++)
        primary_offset += ay->text_labels[i][0] == '+';
    log_info(
        "axes2 twin labels: %u texts, %u offset, %u long; primary %u texts", twin->text_count,
        twin_offset, twin_long, ay->text_count);
    AT(twin->text_count >= 3);
    AT(twin_offset == 1 && twin_long == 0);
    AT(primary_offset == 0);
    dvz_scene_destroy(scene);
    return 0;
}


/*************************************************************************************************/
/*  Stage 4: converters and secondary axes                                                       */
/*************************************************************************************************/

static DvzAxisConvertDesc _ax2_conv1(DvzAxisConvertKind kind, double p0, double p1)
{
    DvzAxisConvertDesc c = dvz_axis_convert_desc();
    c.step_count = 1;
    c.steps[0] = (DvzAxisConvertStep){kind, 0, {p0, p1}};
    return c;
}


static DvzAxis* _ax2_secondary(DvzPanel* panel, DvzDim dim, const DvzAxisConvertDesc* convert)
{
    DvzAxisDesc desc = dvz_axis_desc();
    desc.dim = dim;
    desc.role = DVZ_AXIS_ROLE_SECONDARY;
    desc.parent_domain = 0;
    desc.convert = *convert;
    return dvz_panel_add_axis(panel, &desc);
}


static int _ax2_view_x(DvzPanel* panel, double x0, double x1)
{
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.mode = DVZ_PANEL_VIEW2D_CONTAIN;
    view.domain_x[0] = x0;
    view.domain_x[1] = x1;
    view.domain_y[0] = 0.0;
    view.domain_y[1] = 10.0;
    view.has_domain_x = true;
    view.has_domain_y = true;
    AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
    return 0;
}


static bool _ax2_layout_ok(DvzFigure* figure)
{
    _ax2_layout(figure);
    return true;
}


/* Forward then inverse, and inverse then forward where defined, within 1e-12 relative. */
static int _ax2_round_trip(const DvzAxisConvertDesc* c, const double* xs, uint32_t n)
{
    double y[8] = {0}, back[8] = {0};
    AT(n <= 8);
    AT(dvz_axis_convert_forward(c, n, xs, y) == DVZ_OK);
    AT(dvz_axis_convert_inverse(c, n, y, back) == DVZ_OK);
    for (uint32_t i = 0; i < n; i++)
    {
        AT(isfinite(y[i]));
        AT(fabs(back[i] - xs[i]) <= 1e-12 * fmax(1.0, fabs(xs[i])));
    }
    // The other way round, where the inverse is defined.
    AT(dvz_axis_convert_inverse(c, n, xs, y) == DVZ_OK);
    AT(dvz_axis_convert_forward(c, n, y, back) == DVZ_OK);
    for (uint32_t i = 0; i < n; i++)
        if (isfinite(y[i]))
            AT(fabs(back[i] - xs[i]) <= 1e-12 * fmax(1.0, fabs(xs[i])));
    return 0;
}


/* The converter registry: refusals, known conversions, chains, exact inverses, NaN outside the
 * domain of a step. */
static int test_axes2_convert(TstContext* suite, const TstCase* item)
{
    (void)item;
    double in[4] = {180.0, 90.0, -45.0, 0.0}, out[4] = {0};

    // Refusals.
    DvzAxisConvertDesc c = dvz_axis_convert_desc();
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(NULL, 1, in, out) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.0, 0.0);
    c.step_count = 5;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 0.0, 1.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_inverse(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1(DVZ_AXIS_CONVERT_RECIPROCAL, 0.0, 0.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1((DvzAxisConvertKind)7, 1.0, 0.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, NAN, 0.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.0, 0.0);
    c.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.0, 0.0);
    c.struct_size = 8;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, in, out) == DVZ_ERROR);
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.0, 0.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_convert_forward(&c, 1, NULL, out) == DVZ_ERROR);
    AT(dvz_axis_convert_forward(&c, 0, NULL, NULL) == DVZ_OK);

    // Degrees to radians.
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, M_PI / 180.0, 0.0);
    AT(dvz_axis_convert_forward(&c, 4, in, out) == DVZ_OK);
    AT(fabs(out[0] - M_PI) < 1e-15 && fabs(out[1] - M_PI / 2) < 1e-15 && out[3] == 0.0);
    AT(_ax2_round_trip(&c, in, 4) == 0);

    // Celsius to Fahrenheit, in place.
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.8, 32.0);
    double cf[3] = {100.0, -40.0, 0.0};
    AT(dvz_axis_convert_forward(&c, 3, cf, cf) == DVZ_OK);
    AT(fabs(cf[0] - 212.0) < 1e-12 && fabs(cf[1] + 40.0) < 1e-12 && fabs(cf[2] - 32.0) < 1e-12);

    // Reciprocal (period to frequency) and NaN at 0.
    c = _ax2_conv1(DVZ_AXIS_CONVERT_RECIPROCAL, 1.0, 0.0);
    double rx[3] = {4.0, -0.5, 0.0};
    AT(dvz_axis_convert_forward(&c, 3, rx, out) == DVZ_OK);
    AT(out[0] == 0.25 && out[1] == -2.0 && isnan(out[2]));
    AT(_ax2_round_trip(&c, rx, 2) == 0);

    // Day of year: days since 2020-01-01 to day of 2021 (an offset).
    c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.0, -366.0);
    double days[3] = {366.0, 400.0, 730.0};
    AT(dvz_axis_convert_forward(&c, 3, days, out) == DVZ_OK);
    AT(out[0] == 0.0 && out[1] == 34.0 && out[2] == 364.0);
    AT(_ax2_round_trip(&c, days, 3) == 0);

    // Chains: decibels 10 log10(x); 10^(0.5 x + 1); wavelength nm <-> wavenumber cm^-1.
    DvzAxisConvertDesc db = dvz_axis_convert_desc();
    db.step_count = 2;
    db.steps[0] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_LOG10, 0, {0, 0}};
    db.steps[1] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_AFFINE, 0, {10.0, 0.0}};
    double pw[3] = {100.0, 1.0, 0.001};
    AT(dvz_axis_convert_forward(&db, 3, pw, out) == DVZ_OK);
    AT(fabs(out[0] - 20.0) < 1e-12 && fabs(out[1]) < 1e-12 && fabs(out[2] + 30.0) < 1e-12);
    AT(_ax2_round_trip(&db, pw, 3) == 0);
    double bad[2] = {-1.0, 0.0};
    AT(dvz_axis_convert_forward(&db, 2, bad, out) == DVZ_OK);
    AT(isnan(out[0]) && isnan(out[1]));

    DvzAxisConvertDesc ex = dvz_axis_convert_desc();
    ex.step_count = 2;
    ex.steps[0] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_AFFINE, 0, {0.5, 1.0}};
    ex.steps[1] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_EXP10, 0, {0, 0}};
    double ev[3] = {2.0, -2.0, 0.0};
    AT(dvz_axis_convert_forward(&ex, 3, ev, out) == DVZ_OK);
    AT(fabs(out[0] - 100.0) < 1e-12 && fabs(out[1] - 1.0) < 1e-15 && fabs(out[2] - 10.0) < 1e-13);
    AT(_ax2_round_trip(&ex, ev, 3) == 0);
    // The inverse of 10^x is undefined at nonpositive values.
    AT(dvz_axis_convert_inverse(&ex, 2, bad, out) == DVZ_OK);
    AT(isnan(out[0]) && isnan(out[1]));

    DvzAxisConvertDesc wn = dvz_axis_convert_desc();
    wn.step_count = 3;
    wn.steps[0] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_AFFINE, 0, {1.0, 0.0}};
    wn.steps[1] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_RECIPROCAL, 0, {1e7, 0}};
    wn.steps[2] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_AFFINE, 0, {1.0, 0.0}};
    double nm[3] = {500.0, 1000.0, 250.0};
    AT(dvz_axis_convert_forward(&wn, 3, nm, out) == DVZ_OK);
    AT(fabs(out[0] - 20000.0) < 1e-9 && fabs(out[1] - 10000.0) < 1e-9);
    AT(_ax2_round_trip(&wn, nm, 3) == 0);

    // Four steps are the maximum.
    DvzAxisConvertDesc four = dvz_axis_convert_desc();
    four.step_count = 4;
    for (uint32_t i = 0; i < 4; i++)
        four.steps[i] = (DvzAxisConvertStep){DVZ_AXIS_CONVERT_AFFINE, 0, {2.0, 1.0}};
    double fx[2] = {1.0, -3.5};
    AT(dvz_axis_convert_forward(&four, 2, fx, out) == DVZ_OK);
    AT(fabs(out[0] - 31.0) < 1e-12);
    AT(_ax2_round_trip(&four, fx, 2) == 0);
    return 0;
}


/* Panel stays unchanged by a refused secondary axis. */
static int _ax2_refuse_secondary(
    TstContext* suite, DvzPanel* panel, DvzDim dim, uint32_t parent,
    const DvzAxisConvertDesc* convert)
{
    DvzAxis* before = panel->extra_axes[(uint32_t)dim];
    const uint32_t visual_count = panel->visual_count;
    DvzAxisDesc desc = dvz_axis_desc();
    desc.dim = dim;
    desc.role = DVZ_AXIS_ROLE_SECONDARY;
    desc.parent_domain = parent;
    desc.convert = *convert;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_axis(panel, &desc) == NULL);
    AT(panel->extra_axes[(uint32_t)dim] == before && panel->visual_count == visual_count);
    return 0;
}


/* Each visible secondary tick label sits where the parent value inverse(t) is drawn, and reads t. */
static uint32_t _ax2_secondary_label_check(DvzPanel* panel, const DvzAxis* sec, const DvzAxisConvertDesc* c)
{
    uint32_t matched = 0;
    for (uint32_t i = 0; i < sec->text_count; i++)
    {
        char* end = NULL;
        const double t = strtod(sec->text_labels[i], &end);
        if (end == sec->text_labels[i] || *end != '\0')
            continue;
        double parent = 0.0;
        if (dvz_axis_convert_inverse(c, 1, &t, &parent) != DVZ_OK || !isfinite(parent))
            return 0;
        double data[2] = {parent, parent}, px[2] = {0};
        if (!dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, data, px))
            return 0;
        const uint32_t k = sec->dim == DVZ_DIM_X ? 0 : 1;
        if (fabs((double)sec->text_positions[i][k] - px[k]) > 0.6)
        {
            log_error(
                "secondary label '%s' at %g, oracle %g", sec->text_labels[i],
                (double)sec->text_positions[i][k], px[k]);
            return 0;
        }
        matched++;
    }
    return matched;
}


/* Whether a positive value is an integer power of ten. */
static bool _ax2_is_decade(double v)
{
    if (!(v > 0.0))
        return false;
    const double e = log10(v);
    return fabs(e - round(e)) < 1e-9;
}


/* A secondary over a LOG parent uses a log locator (Matplotlib 'functionlog'): 1/x over a log
 * parent [0.02, 1] gives decade majors 1 and 10 with log minors at their parent positions. A
 * linear parent keeps linear ticks, a symlog parent stays linear (Matplotlib 'function'), and a
 * converted range that is not strictly positive falls back to linear. */
static int test_axes2_secondary_log_parent(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    const DvzAxisConvertDesc recip = _ax2_conv1(DVZ_AXIS_CONVERT_RECIPROCAL, 1.0, 0.0);
    const DvzAxisScaleDesc lg = _ax2_log();
    const DvzAxisScaleDesc sym = _ax2_symlog();

    // R1: log parent.
    DvzFigure* f1 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p1 = _ax2_axes_panel(f1, NULL);
    AT(p1 != NULL && dvz_panel_set_scale(p1, DVZ_DIM_X, &lg) == DVZ_OK);
    AT(_ax2_view_x(p1, 0.02, 1.0) == 0);
    DvzAxis* s1 = _ax2_secondary(p1, DVZ_DIM_X, &recip);
    AT(s1 != NULL);
    _ax2_layout(f1);
    const DvzAxisScaleDesc* ts = _axis_tick_scale(s1);
    AT(ts != NULL && ts->kind == DVZ_AXIS_SCALE_LOG && ts->base == 10.0);
    uint32_t decades = 0;
    bool saw_1 = false, saw_10 = false;
    for (uint32_t i = 0; i < s1->tick_count; i++)
    {
        const double t = s1->ticks[i];
        if (t < 1.0 - 1e-9 || t > 50.0 + 1e-9)
            continue;
        AT(_ax2_is_decade(t));
        decades++;
        saw_1 = saw_1 || fabs(t - 1.0) < 1e-12;
        saw_10 = saw_10 || fabs(t - 10.0) < 1e-12;
    }
    log_info("axes2 log-parent secondary: %u majors in view, %u minors", decades,
             s1->minor_tick_count);
    AT(decades == 2 && saw_1 && saw_10);
    bool label_1 = false, label_10 = false;
    for (uint32_t i = 0; i < s1->text_count; i++)
    {
        log_info("axes2 log-parent secondary label %u: '%s'", i, s1->text_labels[i]);
        label_1 = label_1 || strcmp(s1->text_labels[i], "10⁰") == 0;
        label_10 = label_10 || strcmp(s1->text_labels[i], "10¹") == 0;
    }
    // Decade labels, as Matplotlib's LogFormatterSciNotation.
    AT(label_1 && label_10);
    // LogLocator minors: k * 10^n, not on a decade.
    AT(s1->minor_tick_count >= 8);
    for (uint32_t i = 0; i < s1->minor_tick_count; i++)
    {
        const double m = s1->minor_ticks[i];
        const double d = pow(10.0, floor(log10(m) + 1e-12));
        AT(fabs(m / d - round(m / d)) < 1e-9 && !_ax2_is_decade(m));
    }
    // Majors and minors sit at their parent values 1/t on the log parent.
    for (uint32_t i = 0; i < s1->tick_count; i++)
    {
        double parent = 0.0;
        AT(dvz_axis_convert_inverse(&recip, 1, &s1->ticks[i], &parent) == DVZ_OK);
        AT(fabs(parent * s1->ticks[i] - 1.0) < 1e-12);
    }

    // R1c: linear parent, the same converter keeps linear nice numbers (10, 20, ..., 50).
    DvzFigure* f2 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p2 = _ax2_axes_panel(f2, NULL);
    AT(p2 != NULL && _ax2_view_x(p2, 0.02, 1.0) == 0);
    DvzAxis* s2 = _ax2_secondary(p2, DVZ_DIM_X, &recip);
    AT(s2 != NULL);
    _ax2_layout(f2);
    AT(_axis_tick_scale(s2) == NULL);
    bool saw_20 = false;
    for (uint32_t i = 0; i < s2->tick_count; i++)
        saw_20 = saw_20 || fabs(s2->ticks[i] - 20.0) < 1e-9;
    AT(saw_20);
    AT(_ax2_secondary_label_check(p2, s2, &recip) >= 4);

    // Symlog parent: linear locator.
    DvzFigure* f3 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p3 = _ax2_axes_panel(f3, NULL);
    AT(p3 != NULL && dvz_panel_set_scale(p3, DVZ_DIM_X, &sym) == DVZ_OK);
    AT(_ax2_view_x(p3, 1.0, 10.0) == 0);
    const DvzAxisConvertDesc twice = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 2.0, 0.0);
    DvzAxis* s3 = _ax2_secondary(p3, DVZ_DIM_X, &twice);
    AT(s3 != NULL);
    _ax2_layout(f3);
    AT(_axis_tick_scale(s3) == NULL && s3->tick_count >= 3);

    // Log parent, negated values: the converted range is negative, so the locator is linear.
    DvzFigure* f4 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p4 = _ax2_axes_panel(f4, NULL);
    AT(p4 != NULL && dvz_panel_set_scale(p4, DVZ_DIM_X, &lg) == DVZ_OK);
    AT(_ax2_view_x(p4, 1.0, 100.0) == 0);
    const DvzAxisConvertDesc neg = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, -1.0, 0.0);
    DvzAxis* s4 = _ax2_secondary(p4, DVZ_DIM_X, &neg);
    AT(s4 != NULL);
    _ax2_layout(f4);
    AT(_axis_tick_scale(s4) == NULL && s4->tick_count >= 3);
    AT(_ax2_secondary_label_check(p4, s4, &neg) >= 3);

    dvz_scene_destroy(scene);
    return 0;
}


/* Extra 2D axes and projection exclude each other in both orders (A-7, AX2-05): with a twin or a
 * secondary, a 3D view, camera or 3D controller is refused with the panel unchanged; with a 3D
 * view, dvz_panel_add_axis() is refused. Panzoom stays allowed. */
static int test_axes2_projection_orders(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    for (uint32_t k = 0; k < 2; k++)
    {
        DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
        DvzPanel* panel = _ax2_axes_panel(figure, NULL);
        AT(panel != NULL);
        if (k == 0)
        {
            AT(_ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
        }
        else
        {
            const DvzAxisConvertDesc c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 2.0, 0.0);
            AT(_ax2_secondary(panel, DVZ_DIM_X, &c) != NULL);
        }
        const DvzPanelViewKind kind = panel->active_view_kind;
        DvzPanelView3DDesc view3d = dvz_panel_view3d_desc();
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_view3d_desc(panel, &view3d) != DVZ_OK);
        DvzCameraDesc camera = dvz_camera_desc();
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_camera_desc(panel, &camera) != DVZ_OK);
        DvzController* controllers[3] = {
            dvz_arcball(scene, NULL), dvz_turntable(scene, NULL), dvz_fly(scene, NULL)};
        for (uint32_t i = 0; i < 3; i++)
        {
            AT(controllers[i] != NULL);
            AT_EXPECTED_ERROR_STRICT(
                suite,
                dvz_panel_bind_controller(panel, controllers[i], DVZ_DIM_MASK_XYZ) != DVZ_OK);
        }
        // Unchanged: no camera, no 3D controller, the same view kind, the extra axis kept.
        AT(panel->camera == NULL && panel->arcball == NULL && panel->turntable == NULL &&
           panel->fly == NULL && panel->active_view_kind == kind);
        AT(panel->controllers[DVZ_DIM_X] == NULL && panel->controllers[DVZ_DIM_Z] == NULL);
        AT(panel->extra_axes[k == 0 ? DVZ_DIM_Y : DVZ_DIM_X] != NULL);
        AT(dvz_panel_bind_controller(panel, dvz_panzoom(scene, NULL), DVZ_DIM_MASK_XY) == DVZ_OK);
    }
    // The other order: a 3D view first refuses a twin.
    DvzFigure* f3 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p3 = dvz_panel_full(f3);
    DvzPanelView3DDesc view3d = dvz_panel_view3d_desc();
    AT(dvz_panel_set_view3d_desc(p3, &view3d) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, _ax2_twin(p3, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) == NULL);
    AT(p3->extra_axes[DVZ_DIM_X] == NULL && p3->extra_axes[DVZ_DIM_Y] == NULL);
    dvz_scene_destroy(scene);
    return 0;
}



/* AXES-2 and POLAR are mutually exclusive in both orders, atomically: a panel with an extra axis
 * refuses the projection (still unprojected, extra axis kept), and a POLAR panel refuses extra axes
 * and side changes (no extra axis, sides unchanged). */
static int test_axes2_polar_orders(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzCoordTransformDesc polar = dvz_coord_transform_desc();
    polar.kind = DVZ_COORD_TRANSFORM_POLAR;
    polar.params[2] = NAN;
    for (uint32_t k = 0; k < 2; k++)
    {
        DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
        DvzPanel* panel = _ax2_axes_panel(figure, NULL);
        AT(panel != NULL);
        if (k == 0)
        {
            AT(_ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
        }
        else
        {
            const DvzAxisConvertDesc c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 2.0, 0.0);
            AT(_ax2_secondary(panel, DVZ_DIM_X, &c) != NULL);
        }
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &polar) != DVZ_OK);
        AT(panel->coord_transform.kind == DVZ_COORD_TRANSFORM_NONE);
        AT(panel->extra_axes[k == 0 ? DVZ_DIM_Y : DVZ_DIM_X] != NULL);
        AT(panel->axes[DVZ_DIM_X].enabled && panel->axes[DVZ_DIM_Y].enabled);
    }
    // The other order: a POLAR panel refuses twins, secondaries and 2D side changes.
    DvzFigure* f2 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p2 = dvz_panel_full(f2);
    AT(dvz_panel_set_domain(p2, DVZ_DIM_X, 0.0, 6.0) == DVZ_OK);
    AT(dvz_panel_set_domain(p2, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);
    AT(dvz_panel_set_coord_transform(p2, &polar) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, _ax2_twin(p2, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) == NULL);
    const DvzAxisConvertDesc c2 = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 2.0, 0.0);
    AT_EXPECTED_ERROR_STRICT(suite, _ax2_secondary(p2, DVZ_DIM_X, &c2) == NULL);
    const DvzAxisSide side_before = p2->axes[DVZ_DIM_X].side;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axis_set_side(dvz_panel_axis(p2, DVZ_DIM_X), DVZ_AXIS_SIDE_TOP) != DVZ_OK);
    AT(p2->axes[DVZ_DIM_X].side == side_before);
    AT(p2->extra_axes[DVZ_DIM_X] == NULL && p2->extra_axes[DVZ_DIM_Y] == NULL);
    // Clearing the projection makes the panel 2D again: a twin is accepted.
    AT(dvz_panel_set_coord_transform(p2, NULL) == DVZ_OK);
    AT(_ax2_twin(p2, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
    dvz_scene_destroy(scene);
    return 0;
}

/* Frame-snapshot tick-label records carry the value of their own tick (AX2-08): on x in
 * [0.02, 1] the first ticks fall outside the plot, so text index and tick index differ. Covers
 * the primary X and Y guides and a 1/x secondary. */
static int test_axes2_tick_label_values(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = _ax2_axes_panel(figure, NULL);
    AT(panel != NULL && _ax2_view_x(panel, 0.02, 1.0) == 0);
    const DvzAxisConvertDesc recip = _ax2_conv1(DVZ_AXIS_CONVERT_RECIPROCAL, 1.0, 0.0);
    AT(_ax2_secondary(panel, DVZ_DIM_X, &recip) != NULL);
    _ax2_layout(figure);
    DvzPanelFrameSnapshot* frame = dvz_panel_resolve_frame(panel);
    AT(frame != NULL);
    uint32_t checked = 0, with_value = 0;
    for (uint32_t g = 0; g < dvz_panel_frame_guide_count(frame); g++)
    {
        DvzGuideLayout layout = {0};
        AT(dvz_panel_frame_guide_layout(frame, g, &layout));
        if (layout.role != DVZ_GUIDE_ROLE_AXIS_TICK_LABEL)
            continue;
        with_value += layout.has_data_value;
        char* end = NULL;
        const double parsed = strtod(layout.label, &end);
        if (end == layout.label || *end != '\0')
            continue;
        AT(layout.has_data_value);
        if (fabs(layout.data_value - parsed) > 1e-9 * fmax(1.0, fabs(parsed)))
        {
            log_error("tick label '%s' reports %g", layout.label, layout.data_value);
            return 1;
        }
        checked++;
    }
    log_info("axes2 tick-label values: %u checked, %u with a value", checked, with_value);
    AT(checked >= 12);
    dvz_panel_frame_unref(frame);
    dvz_scene_destroy(scene);
    return 0;
}


/* Extra axes keep their dvz_panel_add_axis() order after the primaries (AX2-06): a Y twin added
 * before an X secondary is listed first, and the reverse order lists X first. */
static int test_axes2_add_order(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    const DvzAxisConvertDesc c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 2.0, 0.0);
    for (uint32_t k = 0; k < 2; k++)
    {
        DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
        DvzPanel* panel = _ax2_axes_panel(figure, NULL);
        AT(panel != NULL);
        DvzAxis* first = NULL;
        DvzAxis* second = NULL;
        if (k == 0)
        {
            first = _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
            second = _ax2_secondary(panel, DVZ_DIM_X, &c);
        }
        else
        {
            first = _ax2_secondary(panel, DVZ_DIM_X, &c);
            second = _ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
        }
        AT(first != NULL && second != NULL && first->add_order < second->add_order);
        DvzAxis* list[4] = {0};
        AT(_scene_panel_axis_list(panel, list) == 4);
        AT(list[0] == dvz_panel_axis(panel, DVZ_DIM_X) && list[1] == dvz_panel_axis(panel, DVZ_DIM_Y));
        AT(list[2] == first && list[3] == second);
    }
    dvz_scene_destroy(scene);
    return 0;
}


/* Guide records name their axis (AX2-09): role, resolved side and domain for the primary, twin
 * and secondary guides; V0-sized copies leave the appended fields alone, other sizes fail. */
static int test_axes2_guide_identity(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(offsetof(DvzGuideLayout, axis_role) == DVZ_GUIDE_LAYOUT_SIZE_V0);
    AT(offsetof(DvzGuideHit, axis_role) == DVZ_GUIDE_HIT_SIZE_V0);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = _ax2_axes_panel(figure, NULL);
    AT(panel != NULL);
    AT(_ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
    const DvzAxisConvertDesc c = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 2.0, 0.0);
    AT(_ax2_secondary(panel, DVZ_DIM_X, &c) != NULL);
    _ax2_layout(figure);
    DvzPanelFrameSnapshot* frame = dvz_panel_resolve_frame(panel);
    AT(frame != NULL);
    // Tick-label records per (role, side, domain).
    uint32_t seen[4] = {0}; // primary X bottom, primary Y left, twin Y right, secondary X top
    uint32_t twin_label = UINT32_MAX;
    for (uint32_t g = 0; g < dvz_panel_frame_guide_count(frame); g++)
    {
        DvzGuideLayout l = {0};
        AT(dvz_panel_frame_guide_layout(frame, g, &l));
        AT(l.struct_size == sizeof(DvzGuideLayout));
        if (l.kind != DVZ_GUIDE_KIND_AXIS)
        {
            AT(!l.has_axis);
            continue;
        }
        AT(l.has_axis);
        if (l.role != DVZ_GUIDE_ROLE_AXIS_TICK_LABEL)
            continue;
        if (l.axis_role == 0 && l.axis_side == DVZ_AXIS_SIDE_BOTTOM && l.axis_domain == 0)
            seen[0]++;
        else if (l.axis_role == 0 && l.axis_side == DVZ_AXIS_SIDE_LEFT && l.axis_domain == 0)
            seen[1]++;
        else if (
            l.axis_role == DVZ_AXIS_ROLE_TWIN && l.axis_side == DVZ_AXIS_SIDE_RIGHT &&
            l.axis_domain == 1)
        {
            seen[2]++;
            twin_label = g;
        }
        else if (
            l.axis_role == DVZ_AXIS_ROLE_SECONDARY && l.axis_side == DVZ_AXIS_SIDE_TOP &&
            l.axis_domain == 0)
            seen[3]++;
        else
            AT(false);
    }
    log_info("axes2 guide identity: %u %u %u %u tick labels", seen[0], seen[1], seen[2], seen[3]);
    for (uint32_t k = 0; k < 4; k++)
        AT(seen[k] >= 3);

    // A V0-sized copy leaves the appended fields as they were; other sizes are refused.
    DvzGuideLayout v0 = {0};
    memset(&v0, 0xA5, sizeof(v0));
    v0.struct_size = DVZ_GUIDE_LAYOUT_SIZE_V0;
    AT(dvz_panel_frame_guide_layout(frame, twin_label, &v0));
    AT(v0.struct_size == DVZ_GUIDE_LAYOUT_SIZE_V0 && v0.role == DVZ_GUIDE_ROLE_AXIS_TICK_LABEL);
    AT(v0.axis_role == 0xA5A5A5A5u && v0.axis_domain == 0xA5A5A5A5u);
    DvzGuideLayout bad = {0};
    bad.struct_size = 100;
    AT_EXPECTED_ERROR_STRICT(suite, !dvz_panel_frame_guide_layout(frame, 0, &bad));

    // A hit on the twin tick label reports the twin identity.
    DvzGuideLayout tl = {0};
    AT(dvz_panel_frame_guide_layout(frame, twin_label, &tl));
    DvzGuideHit hit = {0};
    AT(dvz_panel_frame_guide_hit(
        frame, tl.box_px.x + 0.5f * tl.box_px.width, tl.box_px.y + 0.5f * tl.box_px.height, &hit));
    AT(hit.struct_size == sizeof(DvzGuideHit) && hit.has_axis);
    AT(hit.axis_role == DVZ_AXIS_ROLE_TWIN && hit.axis_side == DVZ_AXIS_SIDE_RIGHT &&
       hit.axis_domain == 1);
    DvzGuideHit hv0 = {0};
    memset(&hv0, 0x5A, sizeof(hv0));
    hv0.struct_size = DVZ_GUIDE_HIT_SIZE_V0;
    AT(dvz_panel_frame_guide_hit(
        frame, tl.box_px.x + 0.5f * tl.box_px.width, tl.box_px.y + 0.5f * tl.box_px.height, &hv0));
    AT(hv0.struct_size == DVZ_GUIDE_HIT_SIZE_V0 && hv0.hit && hv0.axis_role == 0x5A5A5A5Au);
    dvz_panel_frame_unref(frame);
    dvz_scene_destroy(scene);
    return 0;
}


/* Secondary axes: refusals with the panel unchanged, a guide on the free side, and ticks that are
 * nice numbers of the converted range, drawn where their parent values are. */
static int test_axes2_secondary(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = _ax2_axes_panel(figure, NULL);
    AT(panel != NULL && _ax2_view_x(panel, 0.0, 360.0) == 0);

    // Refusals.
    DvzAxisConvertDesc ok = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, M_PI / 180.0, 0.0);
    DvzAxisConvertDesc none = dvz_axis_convert_desc();
    DvzAxisConvertDesc five = ok;
    five.step_count = 5;
    DvzAxisConvertDesc zero = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 0.0, 1.0);
    DvzAxisConvertDesc rzero = _ax2_conv1(DVZ_AXIS_CONVERT_RECIPROCAL, 0.0, 0.0);
    DvzAxisConvertDesc kind = _ax2_conv1((DvzAxisConvertKind)9, 1.0, 0.0);
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 1, &ok) == 0); // no twin domain
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 2, &ok) == 0);
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 0, &none) == 0);
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 0, &five) == 0);
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 0, &zero) == 0);
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 0, &rzero) == 0);
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 0, &kind) == 0);

    // Degrees on the bottom, radians on the top.
    DvzAxis* sec = _ax2_secondary(panel, DVZ_DIM_X, &ok);
    AT(sec != NULL && sec->role == DVZ_AXIS_ROLE_SECONDARY);
    AT(dvz_axis_domain_index(sec) == UINT32_MAX);
    AT(_axis_resolved_side(sec) == DVZ_AXIS_SIDE_TOP && !sec->style.show_grid);
    // One extra axis per dimension in v1.
    AT(_ax2_refuse_secondary(suite, panel, DVZ_DIM_X, 0, &ok) == 0);
    AT_EXPECTED_ERROR_STRICT(suite, _ax2_twin(panel, DVZ_DIM_X, DVZ_AXIS_SIDE_DEFAULT) == NULL);

    // Celsius on the left, Fahrenheit on the right.
    DvzAxisConvertDesc c2f = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.8, 32.0);
    DvzAxis* fahr = _ax2_secondary(panel, DVZ_DIM_Y, &c2f);
    AT(fahr != NULL && _axis_resolved_side(fahr) == DVZ_AXIS_SIDE_RIGHT);
    _ax2_layout(figure);

    // Radian ticks: nice numbers of [0, 2 pi], at their degree positions.
    log_info(
        "axes2 secondary: %u radian ticks, %u texts; %u fahrenheit ticks", sec->tick_count,
        sec->text_count, fahr->tick_count);
    AT(sec->tick_count >= 4 && sec->measure_visible_valid);
    AT(fabs(sec->measure_visible[0]) < 1e-12 && fabs(sec->measure_visible[1] - 2 * M_PI) < 1e-9);
    bool saw_integer = false;
    for (uint32_t i = 0; i < sec->tick_count; i++)
        saw_integer = saw_integer || (sec->ticks[i] > 0.5 && fabs(sec->ticks[i] - round(sec->ticks[i])) < 1e-12);
    AT(saw_integer);
    AT(_ax2_secondary_label_check(panel, sec, &ok) >= 4);
    // Fahrenheit ticks over [32, 50].
    AT(fabs(fahr->measure_visible[0] - 32.0) < 1e-9 && fabs(fahr->measure_visible[1] - 50.0) < 1e-9);
    AT(_ax2_secondary_label_check(panel, fahr, &c2f) >= 4);

    // Pan: the secondary range follows the parent.
    AT(_ax2_view_x(panel, 90.0, 180.0) == 0);
    _ax2_layout(figure);
    AT(fabs(sec->measure_visible[0] - M_PI / 2) < 1e-9 && fabs(sec->measure_visible[1] - M_PI) < 1e-9);
    AT(_ax2_secondary_label_check(panel, sec, &ok) >= 3);

    // Each recognised converter regenerates its ticks when the parent view zooms, and keeps them
    // at their parent positions: 1/x away from 0, Celsius to Fahrenheit, day of year.
    {
        const DvzAxisConvertDesc convs[3] = {
            _ax2_conv1(DVZ_AXIS_CONVERT_RECIPROCAL, 1.0, 0.0),
            _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.8, 32.0),
            _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, 1.0, -366.0),
        };
        const double views[3][4] = {
            {1.0, 5.0, 2.0, 2.5}, {0.0, 100.0, 20.0, 25.0}, {366.0, 731.0, 400.0, 430.0}};
        for (uint32_t i = 0; i < 3; i++)
        {
            DvzFigure* fi = dvz_figure(scene, AX2_W, AX2_H, 0);
            DvzPanel* pi = _ax2_axes_panel(fi, NULL);
            AT(pi != NULL && _ax2_view_x(pi, views[i][0], views[i][1]) == 0);
            DvzAxis* si = _ax2_secondary(pi, DVZ_DIM_X, &convs[i]);
            AT(si != NULL);
            _ax2_layout(fi);
            double before[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
            const uint32_t n = si->tick_count;
            memcpy(before, si->ticks, n * sizeof(double));
            AT(_ax2_secondary_label_check(pi, si, &convs[i]) >= 3);
            AT(_ax2_view_x(pi, views[i][2], views[i][3]) == 0);
            _ax2_layout(fi);
            bool changed = si->tick_count != n;
            for (uint32_t k = 0; !changed && k < n; k++)
                changed = si->ticks[k] != before[k];
            log_info(
                "axes2 secondary converter %u: %u ticks, then %u after zoom", i, n,
                si->tick_count);
            AT(changed);
            AT(_ax2_secondary_label_check(pi, si, &convs[i]) >= 3);
        }
    }

    // A panel without a 2D view maps the secondary through its parent's domain too.
    DvzFigure* f4 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p4 = dvz_panel_full(f4);
    AT(p4 != NULL && !p4->view2d_enabled);
    AT(dvz_panel_set_domain(p4, DVZ_DIM_X, 0.0, 360.0) == 0);
    AT(dvz_panel_axis(p4, DVZ_DIM_X) != NULL);
    DvzAxis* s4 = _ax2_secondary(p4, DVZ_DIM_X, &ok);
    AT(s4 != NULL);
    _ax2_layout(f4);
    AT(fabs(s4->measure_visible[1] - 2 * M_PI) < 1e-9);
    AT(_ax2_secondary_label_check(p4, s4, &ok) >= 4);

    // 3D panels have no secondary axes.
    DvzFigure* f3 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p3 = _ax2_axes_panel(f3, NULL);
    AT(p3 != NULL);
    DvzPanelView3DDesc v3 = dvz_panel_view3d_desc();
    AT(dvz_panel_set_view3d_desc(p3, &v3) == DVZ_OK);
    AT(_ax2_refuse_secondary(suite, p3, DVZ_DIM_X, 0, &ok) == 0);
    dvz_scene_destroy(scene);
    return 0;
}


/* Number of overlapping pairs among the tick labels of a horizontal guide, measured with the
 * text layout boxes the guide uses. */
static uint32_t _ax2_label_overlaps(const DvzAxis* sec, uint32_t* out_labels)
{
    float lo[DVZ_SCENE_MAX_AXIS_TEXTS] = {0}, hi[DVZ_SCENE_MAX_AXIS_TEXTS] = {0};
    float spec = 0.0f;
    for (uint32_t i = 0; i < sec->text_count; i++)
        spec = fmaxf(spec, sec->text_sizes[i]);
    uint32_t n = 0;
    for (uint32_t i = 0; i < sec->text_count; i++)
    {
        if (!sec->text_tick_valid[i])
            continue;
        DvzTextLineBox box = {0};
        if (!_text_visual_measure_line_box(
                sec->panel->figure, sec->text_visual, sec->text_labels[i], sec->text_sizes[i],
                spec, &box))
            return UINT32_MAX;
        lo[n] = sec->text_positions[i][0] - sec->text_anchors[i][0] * box.layout_width;
        hi[n] = lo[n] + box.layout_width;
        n++;
    }
    uint32_t overlaps = 0;
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t j = i + 1; j < n; j++)
            overlaps += lo[i] < hi[j] - 0.01f && lo[j] < hi[i] - 0.01f;
    if (out_labels != NULL)
        *out_labels = n;
    return overlaps;
}


/* Converter undefined in view (1/x across 0, log10 at or below 0): the spine and axis label stay,
 * ticks cover only the widest valid piece at least 12 px from the singular point, at their parent
 * positions, and one warning marks each transition. With no valid piece, keep the spine and label. */
static int _ax2_partial_check(DvzPanel* panel, DvzAxis* sec, const DvzAxisConvertDesc* c,
                              double singular, double lo, double hi)
{
    AT(sec->secondary_invalid);
    AT(sec->visual != NULL && sec->visual->visible);
    AT(sec->text_visual != NULL && sec->text_visual->visible);
    AT(sec->tick_count >= 3);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    const double px_per_unit = plot.width / (hi - lo);
    for (uint32_t i = 0; i < sec->tick_count; i++)
    {
        double parent = 0.0;
        AT(dvz_axis_convert_inverse(c, 1, &sec->ticks[i], &parent) == DVZ_OK);
        AT(isfinite(parent) && parent >= lo && parent <= hi);
        AT(fabs(parent - singular) * px_per_unit >= 12.0 - 1e-6);
    }
    // Automatic labels crowded toward the singular point are culled where their boxes overlap;
    // the tick marks stay.
    uint32_t labels = 0;
    const uint32_t overlaps = _ax2_label_overlaps(sec, &labels);
    char kept[256] = {0};
    for (uint32_t i = 0; i < sec->text_count; i++)
        if (sec->text_tick_valid[i])
        {
            char one[48] = {0};
            dvz_snprintf(
                one, sizeof(one), " %s@%.1f", sec->text_labels[i],
                (double)sec->text_positions[i][0]);
            dvz_strlcpy(kept + strlen(kept), one, sizeof(kept) - strlen(kept));
        }
    log_info(
        "axes2 partial secondary: %u ticks, %u labels, %u label overlaps:%s", sec->tick_count,
        labels, overlaps, kept);
    AT(overlaps == 0);
    AT(labels >= 2 && labels <= sec->tick_count);
    AT(_ax2_secondary_label_check(panel, sec, c) == labels);
    // The axis label is among the texts.
    bool label = false;
    for (uint32_t i = 0; i < sec->text_count; i++)
        label = label || strcmp(sec->text_labels[i], "secondary") == 0;
    AT(label);
    return 0;
}


static int test_axes2_reciprocal_zero(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = _ax2_axes_panel(figure, NULL);
    AT(panel != NULL && _ax2_view_x(panel, -2.0, 8.0) == 0);
    DvzAxisConvertDesc inv = _ax2_conv1(DVZ_AXIS_CONVERT_RECIPROCAL, 1.0, 0.0);
    DvzAxis* sec = _ax2_secondary(panel, DVZ_DIM_X, &inv);
    AT(sec != NULL && dvz_axis_set_label(sec, "secondary") == DVZ_OK);

    // 1/x over [-2, 8]: ticks on (0, 8] only, the widest valid piece.
    AT_EXPECTED_LOG_STRICT(suite, LOG_WARN, _ax2_layout_ok(figure));
    AT(_ax2_partial_check(panel, sec, &inv, 0.0, -2.0, 8.0) == 0);
    for (uint32_t i = 0; i < sec->tick_count; i++)
        AT(sec->ticks[i] > 0.0);
    // Still partial on the next layout: no new warning.
    AT(_ax2_view_x(panel, -2.0, 7.5) == 0);
    _ax2_layout(figure);
    AT(sec->secondary_invalid && sec->tick_count >= 3);
    // The primary guide is unaffected.
    DvzAxis* ax = dvz_panel_axis(panel, DVZ_DIM_X);
    AT(ax->visual->visible && ax->tick_count >= 3);

    // Away from 0: the full range again, without a warning.
    AT(_ax2_view_x(panel, 1.0, 5.0) == 0);
    _ax2_layout(figure);
    AT(!sec->secondary_invalid && sec->visual->visible);
    AT(fabs(sec->measure_visible[0] - 1.0) < 1e-12 && fabs(sec->measure_visible[1] - 0.2) < 1e-12);
    AT(_ax2_secondary_label_check(panel, sec, &inv) >= 3);

    // Back across 0 on the negative side: a new diagnostic, ticks on [-8, 0).
    AT(_ax2_view_x(panel, -8.0, 1.0) == 0);
    AT_EXPECTED_LOG_STRICT(suite, LOG_WARN, _ax2_layout_ok(figure));
    AT(_ax2_partial_check(panel, sec, &inv, 0.0, -8.0, 1.0) == 0);
    for (uint32_t i = 0; i < sec->tick_count; i++)
        AT(sec->ticks[i] < 0.0);

    // log10 from 0: ticks on (0, 100].
    DvzFigure* f2 = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* p2 = _ax2_axes_panel(f2, NULL);
    AT(p2 != NULL && _ax2_view_x(p2, 0.0, 100.0) == 0);
    DvzAxisConvertDesc lg = _ax2_conv1(DVZ_AXIS_CONVERT_LOG10, 0.0, 0.0);
    DvzAxis* s2 = _ax2_secondary(p2, DVZ_DIM_X, &lg);
    AT(s2 != NULL && dvz_axis_set_label(s2, "secondary") == DVZ_OK);
    AT_EXPECTED_LOG_STRICT(suite, LOG_WARN, _ax2_layout_ok(f2));
    AT(_ax2_partial_check(p2, s2, &lg, 0.0, 0.0, 100.0) == 0);
    AT(_ax2_view_x(p2, 1.0, 100.0) == 0);
    _ax2_layout(f2);
    AT(!s2->secondary_invalid);
    AT(fabs(s2->measure_visible[0]) < 1e-12 && fabs(s2->measure_visible[1] - 2.0) < 1e-12);
    AT(_ax2_secondary_label_check(p2, s2, &lg) >= 3);

    // With no valid log interval the guide keeps its label but has no ticks.
    AT(dvz_axis_set_label_position(s2, DVZ_GUIDE_LABEL_POSITION_END) == DVZ_OK);
    AT(_ax2_view_x(p2, -5.0, -1.0) == 0);
    AT_EXPECTED_LOG_STRICT(suite, LOG_WARN, _ax2_layout_ok(f2));
    AT(s2->secondary_invalid && s2->tick_count == 0 && s2->minor_tick_count == 0);
    AT(s2->visual != NULL && s2->visual->visible);
    AT(s2->text_count == 1 && s2->text_visual->visible);
    AT(strcmp(s2->text_labels[0], "secondary") == 0);
    AT(s2->text_anchors[0][0] == 1.0f);
    AT(_ax2_view_x(p2, 1.0, 100.0) == 0);
    _ax2_layout(f2);
    AT(!s2->secondary_invalid && s2->tick_count > 0 && s2->text_count > 1);

    // The paired GSP sizes (640 x 480): 1/x over [-2, 8] and log10 over [0, 100] keep all their
    // tick marks and show no overlapping labels; the full-range case culls nothing.
    const DvzAxisConvertDesc pc[2] = {inv, lg};
    const double pr[2][2] = {{-2.0, 8.0}, {0.0, 100.0}};
    for (uint32_t k = 0; k < 2; k++)
    {
        DvzFigure* fk = dvz_figure(scene, 640, 480, 0);
        DvzPanel* pk = _ax2_axes_panel(fk, NULL);
        AT(pk != NULL && _ax2_view_x(pk, pr[k][0], pr[k][1]) == 0);
        DvzAxis* sk = _ax2_secondary(pk, DVZ_DIM_X, &pc[k]);
        AT(sk != NULL && dvz_axis_set_label(sk, "secondary") == DVZ_OK);
        AT_EXPECTED_LOG_STRICT(suite, LOG_WARN, _ax2_layout_ok(fk));
        AT(_ax2_partial_check(pk, sk, &pc[k], 0.0, pr[k][0], pr[k][1]) == 0);
        uint32_t labels = 0;
        AT(_ax2_label_overlaps(sk, &labels) == 0);
        AT(labels < sk->tick_count);
        // Away from the singular point every tick keeps its label.
        AT(_ax2_view_x(pk, k == 0 ? 1.0 : 1.0, k == 0 ? 5.0 : 100.0) == 0);
        _ax2_layout(fk);
        AT(!sk->secondary_invalid);
        uint32_t full = 0;
        (void)_ax2_label_overlaps(sk, &full);
        uint32_t visible = 0;
        for (uint32_t i = 0; i < sk->text_count; i++)
            visible += sk->text_tick_valid[i];
        AT(full == visible && _ax2_secondary_label_check(pk, sk, &pc[k]) >= 3);
    }
    dvz_scene_destroy(scene);
    return 0;
}


/* Aligned 2x2 grid where only the top-right plot has a twin: both plots of the right column get
 * the same right band, wider than the left column's. */
static int test_axes2_aligned_grid(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 2);
    AT(grid != NULL);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[2][2] = {{NULL}};
    for (uint32_t r = 0; r < 2; r++)
        for (uint32_t c = 0; c < 2; c++)
        {
            panels[r][c] = _ax2_axes_panel(figure, dvz_grid_panel(grid, r, c));
            AT(panels[r][c] != NULL);
        }
    DvzAxis* twin = _ax2_twin(panels[0][1], DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL && dvz_axis_set_label(twin, "twin") == DVZ_OK);
    AT(dvz_panel_set_domain_at(panels[0][1], DVZ_DIM_Y, 1, 100.0, 300.0) == DVZ_OK);
    _ax2_layout(figure);
    float bands[2][2] = {{0}};
    for (uint32_t r = 0; r < 2; r++)
        for (uint32_t c = 0; c < 2; c++)
        {
            DvzRect plot = {0};
            AT(dvz_panel_plot_rect_px(panels[r][c], &plot));
            float x = 0, y = 0, w = 0, h = 0;
            _scene_panel_pixel_rect(panels[r][c], &x, &y, &w, &h);
            bands[r][c] = (x + w) - (plot.x + plot.width);
        }
    log_info(
        "axes2 aligned right bands: %g %g / %g %g", bands[0][0], bands[0][1], bands[1][0],
        bands[1][1]);
    AT(fabsf(bands[0][1] - bands[1][1]) < 1e-3f);
    AT(bands[0][1] > bands[0][0] + 20.0f);
    AT(fabsf(bands[0][0] - bands[1][0]) < 1e-3f);
    // The twin guide is measured like the primary guides.
    AT(twin->measure_valid);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/* Panel-local pixels of the realized anchors of one DvzText. */
static uint32_t _ax2_text_anchor_px(const DvzText* text, const float** out_pos)
{
    if (text->visual == NULL || !text->visual->visible)
        return 0;
    DvzVisualDataView pos = {0};
    if (dvz_visual_data(text->visual, "position", &pos) != 0)
        return 0;
    *out_pos = (const float*)pos.data;
    return pos.item_count;
}


/* Whether a figure pixel lies within 0.5 px of the pixel that the public inverse maps back to
 * (x, y) in X domain 0 and Y domain 1: the target lies between the inverses of p - 0.5 and
 * p + 0.5 on both axes. */
static bool _ax2_px_maps_to_twin(DvzPanel* panel, const double p[2], double x, double y)
{
    double lo[2] = {0}, hi[2] = {0};
    const double a[2] = {p[0] - 0.5, p[1] - 0.5};
    const double b[2] = {p[0] + 0.5, p[1] + 0.5};
    if (!dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_FIGURE_PX, a, 0, 1, lo) ||
        !dvz_panel_position_to_domains(panel, DVZ_PANEL_COORD_FIGURE_PX, b, 0, 1, hi))
        return false;
    const bool in_x = (x - lo[0]) * (x - hi[0]) <= 0.0;
    const bool in_y = (y - lo[1]) * (y - hi[1]) <= 0.0;
    if (!in_x || !in_y)
        log_error(
            "twin text pixel (%.3f, %.3f) maps to [%g, %g] x [%g, %g], target (%g, %g)", p[0],
            p[1], lo[0], hi[0], lo[1], hi[1], x, y);
    return in_x && in_y;
}


/* AX2-01: DATA text reads its position in the placement's X/Y domains. Twin DATA text (clipped
 * and unclipped) binds the twin; the unclipped anchor lands within 0.5 px of the public inverse
 * and moves after a twin-only domain change. Domains need DATA placement and an existing twin;
 * refusals leave the text and panel unchanged; a V0-size placement takes domain 0. */
static int test_axes2_twin_text(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(offsetof(DvzTextPlacement, domain_y) == DVZ_TEXT_PLACEMENT_SIZE_V0);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_reserve(panel, &AX2_RESERVE) == DVZ_OK);
    AT(_ax2_view(panel, 0.0) == 0);
    DvzText* unclipped = dvz_text(panel, 0);
    DvzText* clipped = dvz_text(panel, 0);
    AT(unclipped != NULL && clipped != NULL);
    AT(dvz_text_set_string(unclipped, "W") == DVZ_OK);
    AT(dvz_text_set_string(clipped, "W") == DVZ_OK);

    // Refusals before the twin exists: the stored placement and the panel stay unchanged.
    DvzTextPlacement pl = dvz_text_placement();
    pl.mode = DVZ_TEXT_PLACEMENT_DATA;
    pl.flags = DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP;
    pl.position[0] = 4.0;
    pl.position[1] = 100.0;
    const DvzTextPlacement before = unclipped->placement;
    const uint32_t visuals_before = panel->visual_count;
    // A missing twin is a queryable refusal. Malformed placements below still log errors.
    pl.domain_x = 1;
    AT(dvz_text_set_placement(unclipped, &pl) != DVZ_OK);
    AT(memcmp(&before, &unclipped->placement, sizeof(before)) == 0);
    pl.domain_x = 0;
    pl.domain_y = 1;
    AT(dvz_text_set_placement(unclipped, &pl) != DVZ_OK);
    AT(memcmp(&before, &unclipped->placement, sizeof(before)) == 0);
    AT(panel->visual_count == visuals_before);
    pl.domain_y = 2;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_text_set_placement(unclipped, &pl) != DVZ_OK);
    pl.domain_y = 1;
    pl.mode = DVZ_TEXT_PLACEMENT_SCREEN;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_text_set_placement(unclipped, &pl) != DVZ_OK);
    pl.mode = DVZ_TEXT_PLACEMENT_DATA;
    AT(memcmp(&before, &unclipped->placement, sizeof(before)) == 0);
    // A V0-size caller owns no domains: domain_x sits in its tail padding and is ignored.
    {
        DvzTextPlacement v0 = pl;
        v0.struct_size = DVZ_TEXT_PLACEMENT_SIZE_V0;
        v0.domain_x = 0xA5A5A5A5u;
        AT(dvz_text_set_placement(unclipped, &v0) == DVZ_OK);
        AT(unclipped->placement.struct_size == sizeof(DvzTextPlacement));
        AT(unclipped->placement.domain_x == 0 && unclipped->placement.domain_y == 0);
        v0.struct_size = DVZ_TEXT_PLACEMENT_SIZE_V0 + 4u;
        AT_EXPECTED_ERROR_STRICT(suite, dvz_text_set_placement(unclipped, &v0) != DVZ_OK);
    }
    // Annotations are screen-space: they refuse DATA domains.
    {
        const DvzAnnotationDesc ad = dvz_annotation_desc();
        DvzAnnotation* note = dvz_annotation(panel, &ad);
        AT(note != NULL);
        {
            DvzTextPlacement ap = dvz_text_placement();
            ap.domain_y = 1;
            AT_EXPECTED_ERROR_STRICT(suite, dvz_annotation_set_placement(note, &ap) != DVZ_OK);
        }
    }

    // Log twin Y on [1, 1e4] next to a linear [0, 10] primary.
    AT(_ax2_twin(panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT) != NULL);
    AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 1.0, 1e4) == DVZ_OK);
    DvzAxisScaleDesc lg = _ax2_log();
    AT(dvz_panel_set_scale_at(panel, DVZ_DIM_Y, 1, &lg) == DVZ_OK);
    AT(dvz_text_set_placement(unclipped, &pl) == DVZ_OK);
    AT(unclipped->placement.domain_y == 1);
    DvzTextPlacement cl = pl;
    cl.flags = 0;
    AT(dvz_text_set_placement(clipped, &cl) == DVZ_OK);

    double first_y = 0;
    for (uint32_t step = 0; step < 2; step++)
    {
        if (step == 1)
        {
            // A twin-only domain change moves the unclipped anchor.
            AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, 1.0, 1e3) == DVZ_OK);
        }
        _ax2_layout(figure);
        _scene_prepare_text_visuals(figure);
        float px = 0, py = 0, pw = 0, ph = 0;
        _scene_panel_pixel_rect(panel, &px, &py, &pw, &ph);
        const float* pos = NULL;
        AT(_ax2_text_anchor_px(unclipped, &pos) == 1);
        const double fig[2] = {(double)pos[0] + px, (double)pos[1] + py};
        AT(_ax2_px_maps_to_twin(panel, fig, 4.0, 100.0));
        // The primary route would read y = 100 on [0, 10]: far above the plot.
        double prim[2] = {0};
        AT(dvz_panel_data_to_position(
            panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){4.0, 100.0}, prim));
        AT(fabs(prim[1] - fig[1]) > 50.0);
        if (step == 0)
            first_y = fig[1];
        else
            AT(fabs(fig[1] - first_y) > 10.0);

        // Clipped DATA text binds the twin on the GPU route: DATA positions, Y domain 1.
        uint32_t dom[2] = {9, 9};
        AT(clipped->visual != NULL);
        AT(dvz_panel_visual_domains(panel, clipped->visual, dom) && dom[0] == 0 && dom[1] == 1);
        const DvzPanelAttach* at = _panel_visual_attach(panel, clipped->visual);
        AT(at != NULL && at->coord_space == DVZ_VISUAL_COORD_DATA);
        AT(_attach_scale_forward(panel, at, DVZ_DIM_Y, 100.0) == 2.0);
        AT(dvz_panel_visual_domains(panel, unclipped->visual, dom) && dom[0] == 0 && dom[1] == 1);
    }

    // The panel frame emits with twin text.
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, NULL);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    AT(artifact != NULL);
    dvz_scene_frame_artifact_destroy(artifact);
    dvz_scene_destroy(scene);
    return 0;
}


#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    float device;
    uint32_t fw, fh;
    uint8_t* rgba;
} Ax2Gpu;


static int _ax2_gpu_open(TstContext* suite, Ax2Gpu* g, float device)
{
    g->app = dvz_app(g->scene);
    if (g->app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    g->view = dvz_view_offscreen(g->app, g->figure, AX2_W, AX2_H);
    if (g->view == NULL)
        return -1;
    g->device = device;
    if (device != 1.0f && dvz_view_resize_scaled(g->view, AX2_W, AX2_H, device) != 0)
        return -1;
    g->fw = (uint32_t)lroundf((float)AX2_W * device);
    g->fh = (uint32_t)lroundf((float)AX2_H * device);
    return 1;
}


static int _ax2_gpu_frame(Ax2Gpu* g, const char* name)
{
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        AT(dvz_view_request_frame(g->view) == DVZ_OK);
        AT(dvz_view_render_once(g->view) == DVZ_CANVAS_FRAME_READY);
    }
    dvz_free(g->rgba);
    g->rgba = NULL;
    uint32_t width = 0, height = 0;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(g->view), &width, &height, &g->rgba) == DVZ_OK);
    AT(g->rgba != NULL && width == g->fw && height == g->fh);
    char path[TST_PATH_MAX] = {0};
    if (name != NULL && tst_tmp_path(name, path, sizeof(path)) == 0 &&
        dvz_view_capture_png(g->view, path) == 0)
        log_info("axes2 capture: %s", path);
    return 0;
}


static void _ax2_gpu_free(Ax2Gpu* g)
{
    dvz_free(g->rgba);
    if (g->app != NULL)
        dvz_app_destroy(g->app);
    if (g->scene != NULL)
        dvz_scene_destroy(g->scene);
    *g = (Ax2Gpu){0};
}


/* Weighted centroid, in device pixels, of pixels where `channel` dominates. */
static uint32_t _ax2_centroid(const Ax2Gpu* g, uint32_t channel, double out[2])
{
    double sx = 0, sy = 0, sw = 0;
    uint32_t lit = 0;
    for (uint32_t y = 0; y < g->fh; y++)
        for (uint32_t x = 0; x < g->fw; x++)
        {
            const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + x)];
            int other = 0;
            for (uint32_t c = 0; c < 3; c++)
                if (c != channel && p[c] > other)
                    other = p[c];
            double w = (double)p[channel] - (double)other;
            if (w <= 40.0)
                continue;
            lit++;
            sx += w * (x + 0.5);
            sy += w * (y + 0.5);
            sw += w;
        }
    out[0] = sw > 0 ? sx / sw : NAN;
    out[1] = sw > 0 ? sy / sw : NAN;
    return lit;
}


/* Figure pixel of a twin Y value by the oracle (plot rectangle and primary visible range). */
static int _ax2_oracle_px(DvzPanel* panel, double x, double ty, double out[2])
{
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    double xa = 0, xb = 0, ya = 0, yb = 0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &xa, &xb));
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &ya, &yb));
    // Twin log [1, 1e4] against primary [0, 10].
    const double p = log10(ty) * 10.0 / 4.0;
    out[0] = plot.x + plot.width * (x - xa) / (xb - xa);
    out[1] = plot.y + plot.height * (1.0 - (p - ya) / (yb - ya));
    return 0;
}


static int _ax2_two_scales_run(TstContext* suite, float device, const char* name)
{
    Ax2Gpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, AX2_W, AX2_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_reserve(g.panel, &AX2_RESERVE) == DVZ_OK);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_ax2_view(g.panel, 0.0) == 0);
    DvzAxis* twin = _ax2_twin(g.panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL);
    // An integer band keeps the plot rectangle on the pixel grid, where the query read-out of
    // the drawn geometry equals dvz_panel_position_to_domains() exactly.
    DvzAxisStyle style = dvz_axis_style();
    style.reserve_px = 40.0f;
    style.show_grid = false;
    AT(dvz_axis_set_style(twin, &style) == DVZ_OK);
    DvzAxisScaleDesc lg = _ax2_log();
    AT(dvz_panel_set_scale_at(g.panel, DVZ_DIM_Y, 1, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain_at(g.panel, DVZ_DIM_Y, 1, 1.0, 1e4) == DVZ_OK);
    // Red on the primary domain at (3, 2); green on the twin at (6, 300).
    DvzVisual* red = _ax2_point(g.scene, 3.0, 2.0, dvz_color_rgba(255, 0, 0, 255));
    DvzVisual* green = _ax2_point(g.scene, 6.0, 300.0, dvz_color_rgba(0, 255, 0, 255));
    AT(red != NULL && green != NULL);
    AT(dvz_panel_add_visual(g.panel, red, NULL) == DVZ_OK);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.domain_y = 1;
    AT(dvz_panel_add_visual(g.panel, green, &attach) == DVZ_OK);
    int ready = _ax2_gpu_open(suite, &g, device);
    if (ready <= 0)
    {
        _ax2_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    DvzPanzoom* pz = NULL;
    uint64_t request_id = 7700;
    const uint64_t gid = _scene_visual_public_id(g.scene, green);
    for (uint32_t nav = 0; nav < 3; nav++)
    {
        if (nav == 1)
        {
            DvzController* controller = dvz_panzoom(g.scene, NULL);
            AT(controller != NULL);
            AT(dvz_panel_bind_controller(g.panel, controller, DVZ_DIM_MASK_XY) == 0);
            pz = dvz_controller_panzoom(controller);
            AT(pz != NULL);
            dvz_panzoom_zoom(pz, (vec2){1.4f, 1.6f});
        }
        else if (nav == 2)
            dvz_panzoom_pan(pz, (vec2){-0.1f, 0.12f});
        AT(_ax2_gpu_frame(&g, nav == 2 ? name : NULL) == 0);
        // Ink positions against the oracle.
        double want_g[2], want_r[2], cg[2], cr[2];
        AT(_ax2_oracle_px(g.panel, 6.0, 300.0, want_g) == 0);
        AT(_ax2_oracle_px(g.panel, 3.0, pow(10.0, 2.0 * 4.0 / 10.0), want_r) == 0);
        AT(_ax2_centroid(&g, 1, cg) > 10);
        AT(_ax2_centroid(&g, 0, cr) > 10);
        const double d = (double)g.device;
        AT(fabs(cg[0] - want_g[0] * d) <= 0.75 * d && fabs(cg[1] - want_g[1] * d) <= 0.75 * d);
        AT(fabs(cr[0] - want_r[0] * d) <= 0.75 * d && fabs(cr[1] - want_r[1] * d) <= 0.75 * d);
        // Query the green point slightly off centre: item id and Q1 in right-axis units.
        const double qx = want_g[0] + 1.5, qy = want_g[1] - 1.0;
        AT(dvz_panel_query_px(
               g.panel, qx - g.panel->desc.x * AX2_W, qy - g.panel->desc.y * AX2_H,
               &(DvzQueryRequest){
                   DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = ++request_id,
                   .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
        AT(dvz_view_render_once(g.view) == DVZ_CANVAS_FRAME_READY);
        DvzQueryResult r = {0};
        AT(dvz_scene_poll_query(g.scene, &r) && r.request_id == request_id);
        AT(r.hit && r.status == DVZ_QUERY_STATUS_HIT && r.visual_id == gid && r.item_id == 0);
        AT(r.has_data_position);
        double expected[2] = {0};
        AT(dvz_panel_position_to_domains(
            g.panel, DVZ_PANEL_COORD_PANEL_PX, r.panel_position, 0, 1, expected));
        for (uint32_t k = 0; k < 2; k++)
            AT(fabs(r.data_position[k] - expected[k]) <= 1e-12 * fmax(1.0, fabs(expected[k])));
        AT(fabs(r.data_position[0] - 6.0) < 0.2 && fabs(log10(r.data_position[1]) - log10(300.0)) < 0.05);
        // The read-out in primary units differs: right-axis units are not primary units.
        double prim[2] = {0};
        AT(dvz_panel_position_to_data(g.panel, DVZ_PANEL_COORD_PANEL_PX, r.panel_position, prim));
        AT(fabs(prim[1] - log10(300.0) * 2.5) < 0.2);
    }
    _ax2_gpu_free(&g);
    return 0;
}


static int test_axes2_gpu_two_scales(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_ax2_two_scales_run(suite, 1.0f, "axes2_two_scales.png") == 0);
    AT(_ax2_two_scales_run(suite, 2.0f, "axes2_two_scales_dpr2.png") == 0);
    return 0;
}


/* A dense envelope path on a twin draws exactly like the same path pre-mapped to the primary
 * domain: the envelope plans with the attachment's own model. */
static int test_axes2_gpu_envelope(TstContext* suite, const TstCase* item)
{
    (void)item;
    Ax2Gpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, AX2_W, AX2_H, 0);
    DvzPanel* left = dvz_panel(g.figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    DvzPanel* right = dvz_panel(g.figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    DvzPanel* panels[2] = {left, right};
    const uint32_t n = 200000;
    vec3* twin_pos = (vec3*)dvz_calloc(n, sizeof(vec3));
    vec3* prim_pos = (vec3*)dvz_calloc(n, sizeof(vec3));
    DvzColor* color = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    float* width = (float*)dvz_calloc(n, sizeof(float));
    AT(twin_pos != NULL && prim_pos != NULL && color != NULL && width != NULL);
    uint64_t s = UINT64_C(0x9E3779B97F4A7C15);
    for (uint32_t i = 0; i < n; i++)
    {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        const double noise = (double)(s >> 11) / 9007199254740992.0 - 0.5;
        const double x = 10.0 * (double)i / (double)(n - 1);
        // Twin domain [100, 300]; the primary equivalent is (t - 100) / 20 on [0, 10].
        const double t = 200.0 + 60.0 * sin(x * 1.3) + 25.0 * noise;
        twin_pos[i][0] = prim_pos[i][0] = (float)x;
        twin_pos[i][1] = (float)t;
        prim_pos[i][1] = (float)((t - 100.0) / 20.0);
        color[i] = dvz_color_rgba(255, 255, 255, 255);
        width[i] = 1.0f;
    }
    DvzVisual* paths[2] = {NULL, NULL};
    for (uint32_t p = 0; p < 2; p++)
    {
        AT(dvz_panel_set_reserve(panels[p], &(DvzPanelReserve){8, 8, 8, 8}) == DVZ_OK);
        AT(dvz_panel_set_background_color(panels[p], dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
        AT(_ax2_view(panels[p], 0.0) == 0);
        paths[p] = dvz_path(g.scene, 0);
        AT(paths[p] != NULL);
        AT(dvz_visual_set_data(paths[p], "position", p == 0 ? twin_pos : prim_pos, n) == DVZ_OK);
        AT(dvz_visual_set_data(paths[p], "color", color, n) == DVZ_OK);
        AT(dvz_visual_set_data(paths[p], "line_width", width, n) == DVZ_OK);
        AT(dvz_path_set_line_mode(paths[p], DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    }
    // The twin guide is hidden so both panels keep the same plot rectangle.
    DvzAxis* twin = _ax2_twin(left, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL);
    AT(dvz_axis_set_visible(twin, false) == DVZ_OK);
    AT(dvz_panel_set_domain_at(left, DVZ_DIM_Y, 1, 100.0, 300.0) == DVZ_OK);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.domain_y = 1;
    AT(dvz_panel_add_visual(left, paths[0], &attach) == DVZ_OK);
    AT(dvz_panel_add_visual(right, paths[1], NULL) == DVZ_OK);
    dvz_free(twin_pos);
    dvz_free(prim_pos);
    dvz_free(color);
    dvz_free(width);
    int ready = _ax2_gpu_open(suite, &g, 1.0f);
    if (ready <= 0)
    {
        _ax2_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    AT(_ax2_gpu_frame(&g, "axes2_envelope.png") == 0);
    for (uint32_t p = 0; p < 2; p++)
    {
        DvzPathLineStatus status = {0};
        AT(dvz_panel_path_line_status(panels[p], paths[p], &status) == DVZ_OK);
        AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    }
    const uint32_t half = g.fw / 2;
    uint32_t lit = 0, bad = 0;
    for (uint32_t y = 0; y < g.fh; y++)
        for (uint32_t x = 0; x < half; x++)
        {
            const uint8_t* a = &g.rgba[4 * ((size_t)y * g.fw + x)];
            const uint8_t* b = &g.rgba[4 * ((size_t)y * g.fw + x + half)];
            lit += a[0] > 60 ? 1u : 0u;
            for (uint32_t c = 0; c < 3; c++)
                if (abs((int)a[c] - (int)b[c]) > 8)
                {
                    bad++;
                    break;
                }
        }
    log_info("axes2 envelope: %u lit, %u differing pixels", lit, bad);
    AT(lit > 2000);
    // Float32 data rounding may move a few column extrema by one pixel.
    AT(bad <= lit / 200);
    _ax2_gpu_free(&g);
    return 0;
}


/* Count pixels where `channel` dominates in a device-pixel box. */
static uint32_t _ax2_ink(const Ax2Gpu* g, uint32_t channel, double x0, double y0, double x1, double y1)
{
    uint32_t count = 0;
    for (int64_t y = (int64_t)floor(y0); y < (int64_t)ceil(y1); y++)
        for (int64_t x = (int64_t)floor(x0); x < (int64_t)ceil(x1); x++)
        {
            if (x < 0 || y < 0 || x >= (int64_t)g->fw || y >= (int64_t)g->fh)
                continue;
            const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + (size_t)x)];
            int other = 0;
            for (uint32_t c = 0; c < 3; c++)
                if (c != channel && p[c] > other)
                    other = p[c];
            count += (int)p[channel] - other > 60 ? 1u : 0u;
        }
    return count;
}


static DvzAxisStyle _ax2_colored_style(uint8_t r, uint8_t gr, uint8_t b)
{
    DvzAxisStyle style = dvz_axis_style();
    const uint8_t color[4] = {r, gr, b, 255};
    memcpy(style.spine_color, color, 4);
    memcpy(style.major_tick_color, color, 4);
    memcpy(style.minor_tick_color, color, 4);
    style.show_grid = false;
    return style;
}


/* Right log twin in green, left linear primary in red, top X in blue: every major tick of the
 * twin is drawn at its oracle position on the right edge; after a 10x zoom the right ticks are
 * regenerated from the zoomed twin range; nothing green on the left, nothing blue below. */
static int _ax2_sides_run(TstContext* suite, float device, const char* name)
{
    Ax2Gpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, AX2_W, AX2_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_ax2_view(g.panel, 0.0) == 0);
    DvzAxis* ax = dvz_panel_axis(g.panel, DVZ_DIM_X);
    DvzAxis* ay = dvz_panel_axis(g.panel, DVZ_DIM_Y);
    DvzAxis* twin = _ax2_twin(g.panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(ax != NULL && ay != NULL && twin != NULL);
    DvzAxisStyle sx = _ax2_colored_style(0, 0, 255), sy = _ax2_colored_style(255, 0, 0);
    DvzAxisStyle st = _ax2_colored_style(0, 255, 0);
    AT(dvz_axis_set_style(ax, &sx) == DVZ_OK && dvz_axis_set_style(ay, &sy) == DVZ_OK);
    AT(dvz_axis_set_style(twin, &st) == DVZ_OK);
    AT(dvz_axis_set_side(ax, DVZ_AXIS_SIDE_TOP) == DVZ_OK);
    DvzAxisScaleDesc lg = _ax2_log();
    AT(dvz_panel_set_scale_at(g.panel, DVZ_DIM_Y, 1, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain_at(g.panel, DVZ_DIM_Y, 1, 1.0, 1e4) == DVZ_OK);
    int ready = _ax2_gpu_open(suite, &g, device);
    if (ready <= 0)
    {
        _ax2_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    const double d = (double)device;
    double first_ticks[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    uint32_t first_count = 0;
    for (uint32_t nav = 0; nav < 2; nav++)
    {
        if (nav == 1)
        {
            DvzController* controller = dvz_panzoom(g.scene, NULL);
            AT(controller != NULL);
            AT(dvz_panel_bind_controller(g.panel, controller, DVZ_DIM_MASK_XY) == 0);
            DvzPanzoom* pz = dvz_controller_panzoom(controller);
            AT(pz != NULL);
            dvz_panzoom_zoom(pz, (vec2){1.0f, 10.0f});
        }
        AT(_ax2_gpu_frame(&g, nav == 1 ? name : NULL) == 0);
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(g.panel, &plot));
        double a = 0, b = 0;
        AT(dvz_panel_visible_domain_at(g.panel, DVZ_DIM_Y, 1, &a, &b));
        const double right = plot.x + plot.width;
        const double tick = st.major_tick_length > 0 ? st.major_tick_length : 3.5;
        uint32_t checked = 0;
        for (uint32_t i = 0; i < twin->tick_count; i++)
        {
            const double t = twin->ticks[i];
            if (!(t >= fmin(a, b) && t <= fmax(a, b)))
                continue;
            // Oracle: log position within the twin's visible range on the plot rectangle.
            const double y = plot.y + plot.height * (1.0 - (log10(t) - log10(a)) / (log10(b) - log10(a)));
            if (y < plot.y + 1.0 || y > plot.y + plot.height - 1.0)
                continue;
            AT(_ax2_ink(&g, 1, (right + 0.5) * d, (y - 1.0) * d, (right + tick + 1.0) * d,
                        (y + 1.0) * d) > 0);
            checked++;
        }
        log_info("axes2 sides dpr%.0f nav%u: %u right ticks on [%g, %g]", d, nav, checked, a, b);
        // 0.4 decades after the zoom hold a single decade, as with Matplotlib's LogLocator.
        AT(checked >= (nav == 0 ? 3u : 1u));
        // Right guide text in green right of the ticks; no green left of the plot.
        AT(_ax2_ink(&g, 1, (right + tick + 2.0) * d, plot.y * d, g.fw, (plot.y + plot.height) * d) > 20);
        AT(_ax2_ink(&g, 1, 0, 0, (plot.x - 0.5) * d, g.fh) == 0);
        // Top X guide in blue above the plot; nothing blue below it.
        AT(_ax2_ink(&g, 2, plot.x * d, 0, right * d, (plot.y - 0.5) * d) > 20);
        AT(_ax2_ink(&g, 2, 0, (plot.y + plot.height + 0.5) * d, g.fw, g.fh) == 0);
        // The primary Y guide stays on the left, in red.
        AT(_ax2_ink(&g, 0, 0, plot.y * d, (plot.x - 0.5) * d, (plot.y + plot.height) * d) > 20);
        AT(_ax2_ink(&g, 0, (right + 0.5) * d, 0, g.fw, g.fh) == 0);
        if (nav == 0)
        {
            // Unzoomed: the right ticks are the decades of [1, 1e4].
            first_count = twin->tick_count;
            memcpy(first_ticks, twin->ticks, first_count * sizeof(double));
            for (uint32_t i = 0; i < twin->tick_count; i++)
            {
                const double e = log10(twin->ticks[i]);
                AT(fabs(e - round(e)) < 1e-12);
            }
        }
        else
        {
            // Zoomed 10x: the right ticks are regenerated for the narrower range.
            bool changed = twin->tick_count != first_count;
            for (uint32_t i = 0; !changed && i < first_count; i++)
                changed = twin->ticks[i] != first_ticks[i];
            AT(changed);
            AT(fabs(log10(fmax(a, b)) - log10(fmin(a, b)) - 0.4) < 1e-3);
            // The left axis stays linear: equal steps.
            AT(ay->tick_count >= 3);
            const double step = ay->ticks[1] - ay->ticks[0];
            for (uint32_t i = 2; i < ay->tick_count; i++)
                AT(fabs(ay->ticks[i] - ay->ticks[i - 1] - step) < 1e-9 * fabs(step));
        }
    }
    _ax2_gpu_free(&g);
    return 0;
}


/* Rendered widths at one row: the longest run of each color (≥ half coverage on black). */
static void _ax2_row_runs(const Ax2Gpu* g, uint32_t row, uint32_t out[3], uint32_t* out_grid)
{
    out[0] = out[1] = out[2] = 0;
    uint32_t run[3] = {0}, grid_run = 0;
    *out_grid = 0;
    for (uint32_t x = 0; x < g->fw; x++)
    {
        const uint8_t* p = &g->rgba[((size_t)row * g->fw + x) * 4];
        for (uint32_t c = 0; c < 3; c++)
        {
            bool hit = p[c] >= 128 && p[(c + 1) % 3] < 64 && p[(c + 2) % 3] < 64;
            run[c] = hit ? run[c] + 1 : 0;
            out[c] = run[c] > out[c] ? run[c] : out[c];
        }
        // Gray grid: equal channels in [100, 200].
        bool gray = p[0] >= 100 && p[0] <= 200 && abs((int)p[0] - (int)p[1]) < 8 &&
                    abs((int)p[0] - (int)p[2]) < 8;
        grid_run = gray ? grid_run + 1 : 0;
        *out_grid = grid_run > *out_grid ? grid_run : *out_grid;
    }
}


/* Guide stroke widths scale once with the user scale: a 3 px red spine, 3 px green twin spine
 * and 2 px gray X grid render 3/3/2 px at scale 1, 6/6/4 px at user scale 2 and 12/12/8
 * framebuffer px at device and user scale 2. */
static int _ax2_widths_run(TstContext* suite, float device, float user, uint32_t out[4])
{
    Ax2Gpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, AX2_W, AX2_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    // A solid panel background paints over 2D grids; a plot face keeps it below them.
    AT(dvz_panel_set_plot_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_ax2_view(g.panel, 0.0) == 0);
    DvzAxis* ax = dvz_panel_axis(g.panel, DVZ_DIM_X);
    DvzAxis* ay = dvz_panel_axis(g.panel, DVZ_DIM_Y);
    DvzAxis* twin = _ax2_twin(g.panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(ax != NULL && ay != NULL && twin != NULL);
    DvzAxisStyle sx = _ax2_colored_style(0, 0, 255), sy = _ax2_colored_style(255, 0, 0);
    DvzAxisStyle st = _ax2_colored_style(0, 255, 0);
    sx.show_grid = true;
    sx.grid_width = 2.0f;
    const uint8_t gray[4] = {150, 150, 150, 255};
    memcpy(sx.grid_color, gray, 4);
    sy.spine_width = st.spine_width = 3.0f;
    DvzAxisStyle* all[3] = {&sx, &sy, &st};
    for (uint32_t i = 0; i < 3; i++)
        all[i]->show_major_ticks = all[i]->show_minor_ticks = all[i]->show_tick_labels = false;
    AT(dvz_axis_set_style(ax, &sx) == DVZ_OK && dvz_axis_set_style(ay, &sy) == DVZ_OK);
    AT(dvz_axis_set_style(twin, &st) == DVZ_OK);
    AT(dvz_panel_set_domain_at(g.panel, DVZ_DIM_Y, 1, 0.0, 100.0) == DVZ_OK);
    int ready = _ax2_gpu_open(suite, &g, device);
    if (ready <= 0)
    {
        _ax2_gpu_free(&g);
        return ready < 0 ? -1 : 1;
    }
    if (user != 1.0f)
        AT(dvz_view_set_user_scale(g.view, user) == DVZ_OK);
    char name[64] = {0};
    dvz_snprintf(name, sizeof(name), "axes2_widths_d%g_u%g.png", (double)device, (double)user);
    AT(_ax2_gpu_frame(&g, name) == 0);
    uint32_t runs[3] = {0}, grid = 0;
    _ax2_row_runs(&g, g.fh / 2, runs, &grid);
    out[0] = runs[0];
    out[1] = runs[1];
    out[2] = grid;
    log_info(
        "axes2 widths device %g user %g: red spine %u, green twin spine %u, gray grid %u",
        (double)device, (double)user, runs[0], runs[1], grid);
    _ax2_gpu_free(&g);
    return 0;
}


static int test_axes2_gpu_widths(TstContext* suite, const TstCase* item)
{
    (void)item;
    // Spines are 3 px and the grid 2 px at scale 1; each scale multiplies them once, within one
    // pixel of antialiasing.
    const float scales[3][2] = {{1.0f, 1.0f}, {1.0f, 2.0f}, {2.0f, 2.0f}};
    for (uint32_t i = 0; i < 3; i++)
    {
        uint32_t w[4] = {0};
        int r = _ax2_widths_run(suite, scales[i][0], scales[i][1], w);
        AT(r >= 0);
        if (r > 0)
            return 0;
        const int k = (int)lroundf(scales[i][0] * scales[i][1]);
        AT(abs((int)w[0] - 3 * k) <= 1 && abs((int)w[1] - 3 * k) <= 1);
        AT(abs((int)w[2] - 2 * k) <= 1);
    }
    return 0;
}


/* Secondary radians on top of a degree X axis: green tick marks above the plot at the pixel of
 * inverse(t), regenerated after a 4x X zoom; nothing green below the plot. */
static int _ax2_secondary_run(TstContext* suite, float device, const char* name)
{
    Ax2Gpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, AX2_W, AX2_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_ax2_view_x(g.panel, 0.0, 360.0) == 0);
    DvzAxis* ax = dvz_panel_axis(g.panel, DVZ_DIM_X);
    DvzAxis* ay = dvz_panel_axis(g.panel, DVZ_DIM_Y);
    DvzAxisConvertDesc rad = _ax2_conv1(DVZ_AXIS_CONVERT_AFFINE, M_PI / 180.0, 0.0);
    DvzAxis* sec = _ax2_secondary(g.panel, DVZ_DIM_X, &rad);
    AT(ax != NULL && ay != NULL && sec != NULL);
    DvzAxisStyle sx = _ax2_colored_style(0, 0, 255), sy = _ax2_colored_style(255, 0, 0);
    DvzAxisStyle ss = _ax2_colored_style(0, 255, 0);
    AT(dvz_axis_set_style(ax, &sx) == DVZ_OK && dvz_axis_set_style(ay, &sy) == DVZ_OK);
    AT(dvz_axis_set_style(sec, &ss) == DVZ_OK);
    int ready = _ax2_gpu_open(suite, &g, device);
    if (ready <= 0)
    {
        _ax2_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    const double d = (double)device;
    double first_ticks[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    uint32_t first_count = 0;
    for (uint32_t nav = 0; nav < 2; nav++)
    {
        if (nav == 1)
        {
            DvzController* controller = dvz_panzoom(g.scene, NULL);
            AT(controller != NULL);
            AT(dvz_panel_bind_controller(g.panel, controller, DVZ_DIM_MASK_XY) == 0);
            DvzPanzoom* pz = dvz_controller_panzoom(controller);
            AT(pz != NULL);
            dvz_panzoom_zoom(pz, (vec2){4.0f, 1.0f});
        }
        AT(_ax2_gpu_frame(&g, nav == 1 ? name : NULL) == 0);
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(g.panel, &plot));
        double a = 0, b = 0;
        AT(dvz_panel_visible_domain(g.panel, DVZ_DIM_X, &a, &b));
        const double tick = ss.major_tick_length > 0 ? ss.major_tick_length : 3.5;
        uint32_t checked = 0;
        for (uint32_t i = 0; i < sec->tick_count; i++)
        {
            // Oracle: the degree position of the radian tick on the plot rectangle.
            const double deg = sec->ticks[i] * 180.0 / M_PI;
            const double x = plot.x + plot.width * (deg - a) / (b - a);
            if (x < plot.x + 1.0 || x > plot.x + plot.width - 1.0)
                continue;
            AT(_ax2_ink(&g, 1, (x - 1.0) * d, (plot.y - tick - 1.0) * d, (x + 1.0) * d,
                        (plot.y - 0.5) * d) > 0);
            checked++;
        }
        log_info(
            "axes2 secondary dpr%.0f nav%u: %u top ticks on [%g, %g] deg", d, nav, checked, a, b);
        AT(checked >= 3);
        // Labels above the ticks; nothing green inside or below the plot.
        AT(_ax2_ink(&g, 1, plot.x * d, 0, (plot.x + plot.width) * d, (plot.y - tick - 1.5) * d) > 20);
        AT(_ax2_ink(&g, 1, 0, (plot.y + 0.5) * d, g.fw, g.fh) == 0);
        // The degree axis stays at the bottom in blue.
        AT(_ax2_ink(&g, 2, plot.x * d, (plot.y + plot.height + 0.5) * d, (plot.x + plot.width) * d, g.fh) > 20);
        if (nav == 0)
        {
            first_count = sec->tick_count;
            memcpy(first_ticks, sec->ticks, first_count * sizeof(double));
        }
        else
        {
            bool changed = sec->tick_count != first_count;
            for (uint32_t i = 0; !changed && i < first_count; i++)
                changed = sec->ticks[i] != first_ticks[i];
            AT(changed);
            AT(fabs((b - a) - 90.0) < 1e-6);
        }
    }
    _ax2_gpu_free(&g);
    return 0;
}


static int test_axes2_gpu_secondary(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_ax2_secondary_run(suite, 1.0f, "axes2_secondary.png") == 0);
    AT(_ax2_secondary_run(suite, 2.0f, "axes2_secondary_dpr2.png") == 0);
    return 0;
}


/* AX2-01 render: twin DATA text (clipped blue, unclipped green) on a hidden log twin draws like
 * the same text on a log primary, before and after a domain change of that twin alone. */
static int test_axes2_gpu_twin_text(TstContext* suite, const TstCase* item)
{
    (void)item;
    Ax2Gpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, AX2_W, AX2_H, 0);
    DvzPanel* left = dvz_panel(g.figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    DvzPanel* right = dvz_panel(g.figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    DvzPanel* panels[2] = {left, right};
    const DvzAxisScaleDesc lg = _ax2_log();
    for (uint32_t p = 0; p < 2; p++)
    {
        AT(dvz_panel_set_reserve(panels[p], &(DvzPanelReserve){8, 8, 8, 8}) == DVZ_OK);
        AT(dvz_panel_set_background_color(panels[p], dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
        AT(_ax2_view(panels[p], 0.0) == 0);
    }
    // Left: hidden log twin Y; right: log primary Y. Both span [1, 1e4].
    DvzAxis* twin = _ax2_twin(left, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL);
    AT(dvz_axis_set_visible(twin, false) == DVZ_OK);
    AT(dvz_panel_set_domain_at(left, DVZ_DIM_Y, 1, 1.0, 1e4) == DVZ_OK);
    AT(dvz_panel_set_scale_at(left, DVZ_DIM_Y, 1, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain(right, DVZ_DIM_Y, 1.0, 1e4) == DVZ_OK);
    AT(dvz_panel_set_scale(right, DVZ_DIM_Y, &lg) == DVZ_OK);
    for (uint32_t p = 0; p < 2; p++)
    {
        for (uint32_t k = 0; k < 2; k++)
        {
            DvzText* text = dvz_text(panels[p], 0);
            AT(text != NULL);
            DvzTextStyle style = dvz_text_style();
            style.size_px = 18.0f;
            style.color[0] = 0;
            style.color[1] = k == 1 ? 255 : 0;
            style.color[2] = k == 0 ? 255 : 0;
            AT(dvz_text_set_style(text, &style) == DVZ_OK);
            AT(dvz_text_set_string(text, "W") == DVZ_OK);
            DvzTextPlacement pl = dvz_text_placement();
            pl.mode = DVZ_TEXT_PLACEMENT_DATA;
            pl.flags = k == 1 ? DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP : 0;
            pl.position[0] = k == 0 ? 3.0 : 7.0;
            pl.position[1] = k == 0 ? 100.0 : 1000.0;
            pl.domain_y = p == 0 ? 1u : 0u;
            AT(dvz_text_set_placement(text, &pl) == DVZ_OK);
        }
    }
    int ready = _ax2_gpu_open(suite, &g, 1.0f);
    if (ready <= 0)
    {
        _ax2_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    for (uint32_t step = 0; step < 2; step++)
    {
        if (step == 1)
        {
            AT(dvz_panel_set_domain_at(left, DVZ_DIM_Y, 1, 1.0, 1e3) == DVZ_OK);
            AT(dvz_panel_set_domain(right, DVZ_DIM_Y, 1.0, 1e3) == DVZ_OK);
        }
        AT(_ax2_gpu_frame(&g, step == 0 ? "axes2_twin_text.png" : "axes2_twin_text_zoom.png") ==
           0);
        const uint32_t half = g.fw / 2;
        uint32_t lit[3] = {0}, bad = 0;
        for (uint32_t y = 0; y < g.fh; y++)
            for (uint32_t x = 0; x < half; x++)
            {
                const uint8_t* a = &g.rgba[4 * ((size_t)y * g.fw + x)];
                const uint8_t* b = &g.rgba[4 * ((size_t)y * g.fw + x + half)];
                for (uint32_t c = 1; c < 3; c++)
                    lit[c] += a[c] > 100 ? 1u : 0u;
                for (uint32_t c = 0; c < 3; c++)
                    if (abs((int)a[c] - (int)b[c]) > 8)
                    {
                        bad++;
                        break;
                    }
            }
        log_info(
            "axes2 twin text step %u: %u blue, %u green, %u differing pixels", step, lit[2],
            lit[1], bad);
        AT(lit[1] > 20 && lit[2] > 20);
        AT(bad <= 4);
    }
    _ax2_gpu_free(&g);
    return 0;
}


/* Twin z-order (Matplotlib twin_axes_zorder): a large red marker on the twin domain and a small
 * green marker on the primary domain at the same pixel. The attachment z layer decides which one
 * paints on top, whatever domain each binds. Returns the center color channel (0 red, 1 green). */
static int _ax2_zorder_run(
    TstContext* suite, DvzPanelPaintOrder order, int32_t twin_z, uint32_t* out_center,
    uint32_t* out_ring)
{
    Ax2Gpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, AX2_W, AX2_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_paint_order(g.panel, order) == DVZ_OK);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_ax2_view(g.panel, 0.0) == 0);
    DvzAxis* twin = _ax2_twin(g.panel, DVZ_DIM_Y, DVZ_AXIS_SIDE_RIGHT);
    AT(twin != NULL);
    AT(dvz_panel_set_domain_at(g.panel, DVZ_DIM_Y, 1, 0.0, 100.0) == DVZ_OK);
    // Primary (5, 5) and twin (5, 50) are the same pixel.
    DvzVisual* green = _ax2_point(g.scene, 5.0, 5.0, dvz_color_rgba(0, 255, 0, 255));
    DvzVisual* red = _ax2_point(g.scene, 5.0, 50.0, dvz_color_rgba(255, 0, 0, 255));
    AT(green != NULL && red != NULL);
    float big[1] = {40.0f};
    AT(dvz_visual_set_data(red, "size", big, 1) == DVZ_OK);
    // The twin fill is added first, as in Matplotlib where the twin axes is created later but
    // ordered by zorder.
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.domain_y = 1;
    attach.z_layer = twin_z;
    AT(dvz_panel_add_visual(g.panel, red, &attach) == DVZ_OK);
    AT(dvz_panel_add_visual(g.panel, green, NULL) == DVZ_OK);
    int ready = _ax2_gpu_open(suite, &g, 1.0f);
    if (ready <= 0)
    {
        _ax2_gpu_free(&g);
        return ready < 0 ? -1 : 1;
    }
    AT(_ax2_gpu_frame(&g, NULL) == 0);
    double data[2] = {5.0, 5.0}, px[2] = {0};
    AT(dvz_panel_data_to_position(g.panel, DVZ_PANEL_COORD_FIGURE_PX, data, px));
    *out_center = _ax2_ink(&g, 1, px[0] - 2, px[1] - 2, px[0] + 2, px[1] + 2) > 0 ? 1u
                  : _ax2_ink(&g, 0, px[0] - 2, px[1] - 2, px[0] + 2, px[1] + 2) > 0 ? 0u
                                                                                    : 9u;
    *out_ring = _ax2_ink(&g, 0, px[0] + 12, px[1] - 2, px[0] + 16, px[1] + 2);
    _ax2_gpu_free(&g);
    return 0;
}


static int test_axes2_gpu_zorder(TstContext* suite, const TstCase* item)
{
    (void)item;
    const DvzPanelPaintOrder orders[2] = {DVZ_PANEL_PAINT_ORDER_PHASED, DVZ_PANEL_PAINT_ORDER_SOURCE};
    const int32_t zs[2] = {-1, 1};
    for (uint32_t o = 0; o < 2; o++)
        for (uint32_t k = 0; k < 2; k++)
        {
            uint32_t center = 0, ring = 0;
            int r = _ax2_zorder_run(suite, orders[o], zs[k], &center, &ring);
            AT(r >= 0);
            if (r > 0)
                return 0;
            log_info(
                "axes2 zorder order %u twin z %d: center %u ring %u", (uint32_t)orders[o], zs[k],
                center, ring);
            // Below (z -1): the main marker covers the twin fill at the center. Above: the twin
            // fill covers it. The twin ring shows either way.
            AT(center == (zs[k] < 0 ? 1u : 0u));
            AT(ring > 0);
        }
    return 0;
}


static int test_axes2_gpu_sides(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_ax2_sides_run(suite, 1.0f, "axes2_sides.png") == 0);
    AT(_ax2_sides_run(suite, 2.0f, "axes2_sides_dpr2.png") == 0);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Check that a mixed path keeps exactly one plot-relative coordinate across pan and zoom.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_axes2_mixed_coordinates(TstContext* suite, const TstCase* item)
{
    (void)item;
    for (uint32_t dim = 0; dim < 2; dim++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, AX2_W, AX2_H, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        AT(dvz_panel_set_reserve(panel, &AX2_RESERVE) == DVZ_OK);
        AT(_ax2_view(panel, 0.0) == 0);
        DvzAxisScaleDesc lg = _ax2_log();
        AT(dvz_panel_set_domain_at(panel, (DvzDim)dim, 0, 0.1, 200.0) == DVZ_OK);
        AT(dvz_panel_set_scale(panel, (DvzDim)dim, &lg) == DVZ_OK);
        DvzPlotFractionAxis fraction = dim == 0 ? DVZ_PLOT_FRACTION_AXIS_X :
                                                DVZ_PLOT_FRACTION_AXIS_Y;
        DvzVisual* path = dvz_path(scene, 0);
        vec3 positions[2] = {{5, 5, 0}, {5, 5, 0}};
        positions[0][dim] = 0;
        positions[1][dim] = 1;
        AT(dvz_visual_set_data(path, "position", positions, 2) == DVZ_OK);
        uint32_t count = panel->visual_count;
        const vec2 corners[4] = {{1, 1}, {2, 1}, {2, 2}, {1, 2}};
        DvzVisual* rectangle =
            dvz_path_rectangle(scene, corners, (DvzColor){0, 0, 255, 128}, 4, 4);
        AT(rectangle != NULL);
        AT(dvz_panel_add_visual_mixed(panel, rectangle, NULL, fraction) == DVZ_ERROR);
        AT(panel->visual_count == count);
        AT(dvz_panel_add_visual_mixed(panel, path, NULL, DVZ_PLOT_FRACTION_AXIS_NONE) ==
           DVZ_ERROR);
        DvzVisualAttachDesc desc = dvz_visual_attach_desc();
        desc.viewport_rect = DVZ_VISUAL_VIEWPORT_PANEL;
        AT(dvz_panel_add_visual_mixed(panel, path, &desc, fraction) == DVZ_ERROR);
        AT(panel->visual_count == count);
        AT(dvz_panel_add_visual_mixed(panel, path, NULL, fraction) == DVZ_OK);
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, path, NULL) != DVZ_OK);
        AT(dvz_panel_clear_view2d(panel) == DVZ_ERROR);
        AT_EXPECTED_ERROR_STRICT(
            suite, dvz_visual_set_data(path, "position", positions, 2) == DVZ_ERROR);
        AT(panel->visual_count == count + 1);
        const DvzPanelAttach* attach = _panel_visual_attach(panel, path);
        DvzVisual* span = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        vec3 rect[6] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 0, 0}, {0, 1, 0}, {0, 1, 0}};
        DvzColor colors[6] = {0};
        memset(colors, 255, sizeof(colors));
        AT(dvz_visual_set_data(span, "position", rect, 6) == DVZ_OK);
        AT(dvz_visual_set_data(span, "color", colors, 6) == DVZ_OK);
        AT(dvz_panel_add_visual_mixed(panel, span, NULL, fraction) == DVZ_ERROR);
        rect[5][0] = 1;
        colors[4] = (DvzColor){0};
        AT(dvz_visual_set_data(span, "position", rect, 6) == DVZ_OK);
        AT(dvz_visual_set_data(span, "color", colors, 6) == DVZ_OK);
        AT(dvz_panel_add_visual_mixed(panel, span, NULL, fraction) == DVZ_ERROR);
        colors[4] = colors[0];
        AT(dvz_visual_set_data(span, "color", colors, 6) == DVZ_OK);
        AT(dvz_panel_add_visual_mixed(panel, span, NULL, fraction) == DVZ_OK);
        AT(dvz_visual_set_item_range(span, 0, 3) == DVZ_ERROR);
        AT(dvz_visual_set_index_data(span, (DvzIndex[]){0, 1, 2}, 3) == DVZ_ERROR);
        AT_EXPECTED_ERROR_STRICT(
            suite, dvz_visual_set_data(span, "color", colors, 6) == DVZ_ERROR);
        AT(attach != NULL && attach->fraction_axis == fraction);
        AT(_attach_coord_signature(panel, attach) == 0 && !_attach_scaled(panel, attach));
        DvzController* controller = dvz_panzoom(scene, NULL);
        AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
        DvzPanzoom* pz = dvz_controller_panzoom(controller);
        for (uint32_t step = 0; step < 3; step++)
        {
            if (step == 1)
                dvz_panzoom_zoom(pz, (vec2){1.7f, 1.3f});
            if (step == 2)
                dvz_panzoom_pan(pz, (vec2){0.2f, -0.15f});
            (void)_scene_figure_resolve_layouts(figure);
            DvzRect plot = {0};
            AT(dvz_panel_plot_rect_px(panel, &plot));
            const double viewport[4] = {plot.x, plot.y, plot.width, plot.height};
            const double px[2] = {plot.x + .33 * plot.width, plot.y + .22 * plot.height};
            double source[2] = {0};
            AT(_scene_panel_attach_viewport_to_data(panel, attach, viewport, px, source));
            AT(fabs(source[dim] - (dim == 0 ? .33 : .78)) < 1e-6);
            DvzMVP mvp = {0};
            AT(_scene_panel_attachment_mvp(panel, path, attach, NULL, &mvp));
            vec4 value = {(float)source[0], (float)source[1], 0, 1};
            vec4 model = {0}, view = {0}, clip = {0};
            glm_mat4_mulv(mvp.model, value, model);
            glm_mat4_mulv(mvp.view, model, view);
            glm_mat4_mulv(mvp.proj, view, clip);
            AT(fabsf(clip[0] + .34f) < 1e-5f && fabsf(clip[1] - .56f) < 1e-5f);
        }
        DvzPanel* other = dvz_panel_full(dvz_figure(scene, AX2_W, AX2_H, 0));
        AT(_ax2_view(other, 0.0) == 0);
        DvzController* peer = dvz_panzoom(scene, NULL);
        AT(dvz_panel_bind_controller(other, peer, DVZ_DIM_MASK_XY) == DVZ_OK);
        DvzDim data_dim = dim == 0 ? DVZ_DIM_Y : DVZ_DIM_X;
        uint32_t mask = dim == 0 ? DVZ_CONTROLLER_LINK_EXTENT_Y : DVZ_CONTROLLER_LINK_EXTENT_X;
        AT(dvz_controller_link(scene, peer, controller, mask, DVZ_CONTROLLER_LINK_TWO_WAY) != NULL);
        AT(dvz_panel_set_scale(other, data_dim, &lg) == DVZ_ERROR);
        AT(_panel_axis_scale(other, data_dim) == NULL && _panel_axis_scale(panel, data_dim) == NULL);
        AT(dvz_panel_set_scale(panel, (DvzDim)dim, NULL) == DVZ_OK);
        // A wide source range makes the unused ordinary data inverse singular by the
        // panel threshold. It must not invalidate the independently drawn fraction.
        AT(dvz_panel_set_domain_at(panel, (DvzDim)dim, 0, 0.0, 1e13) == DVZ_OK);
        const double viewport2[4] = {23, 8, 200, 150};
        const double px2[2] = {73, 38};
        double source2[2] = {0};
        AT(_scene_panel_attach_viewport_to_data(panel, attach, viewport2, px2, source2));
        AT(fabs(source2[dim] - (dim == 0 ? .25 : .80)) < 1e-6);
        AT(dvz_panel_set_domain_at(panel, (DvzDim)dim, 0, 0.1, 200.0) == DVZ_OK);
        AT(dvz_panel_set_scale(panel, (DvzDim)dim, &lg) == DVZ_OK);
        dvz_scene_destroy(scene);
    }
    return 0;
}



int test_scene_axes_twin(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("axes2");
    const char* tags = "scene";
    TST_CASE(test_axes2_refusals);
    TST_CASE(test_axes2_twin_mapping);
    TST_CASE(test_axes2_twin_attach);
    TST_CASE(test_axes2_mixed_coordinates);
    TST_CASE(test_axes2_identity);
    TST_CASE(test_axes2_sides);
    TST_CASE(test_axes2_side_layout);
    TST_CASE(test_axes2_twin_labels);
    TST_CASE(test_axes2_colorbar_side_band);
    TST_CASE(test_axes2_aligned_grid);
    TST_CASE(test_axes2_convert);
    TST_CASE(test_axes2_secondary);
    TST_CASE(test_axes2_reciprocal_zero);
    TST_CASE(test_axes2_secondary_log_parent);
    TST_CASE(test_axes2_projection_orders);
    TST_CASE(test_axes2_polar_orders);
    TST_CASE(test_axes2_tick_label_values);
    TST_CASE(test_axes2_add_order);
    TST_CASE(test_axes2_guide_identity);
    TST_CASE(test_axes2_twin_text);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[] = {
        "test_axes2_gpu_two_scales", "test_axes2_gpu_envelope", "test_axes2_gpu_sides",
        "test_axes2_gpu_widths", "test_axes2_gpu_secondary", "test_axes2_gpu_zorder",
        "test_axes2_gpu_twin_text"};
    TstFunction gpu_fns[] = {
        test_axes2_gpu_two_scales, test_axes2_gpu_envelope, test_axes2_gpu_sides,
        test_axes2_gpu_widths, test_axes2_gpu_secondary, test_axes2_gpu_zorder,
        test_axes2_gpu_twin_text};
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(gpu_fns); i++)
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
