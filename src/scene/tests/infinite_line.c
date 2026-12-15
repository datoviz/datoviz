/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing infinite lines (Matplotlib AxLine)                                                   */
/*************************************************************************************************/

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "annotation/prepare_internal.h"
#include "datoviz/controller/panzoom.h"
#include "datoviz/scene.h"
#include "test_scene.h"
#include "testing.h"
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "infinite_line_golden.h"

#define N_ITEMS(a) (sizeof(a) / sizeof((a)[0]))

static DvzInfiniteLineDesc _slope(uint32_t space, double ax, double ay, double slope)
{
    DvzInfiniteLineDesc d = {.struct_size = sizeof(DvzInfiniteLineDesc)};
    d.mode = DVZ_INFINITE_LINE_SLOPE;
    d.anchor_space = space;
    d.anchor[0] = ax;
    d.anchor[1] = ay;
    d.slope = slope;
    return d;
}

static DvzInfiniteLineState _st(DvzPanel* panel, DvzVisual* visual)
{
    DvzInfiniteLineState st = {.struct_size = sizeof(DvzInfiniteLineState)};
    if (dvz_panel_infinite_line_state(panel, visual, &st) != DVZ_OK)
        st.status = 99;
    return st;
}

static bool _is_limit(double v, const double lim[2]) { return v == lim[0] || v == lim[1]; }

/* A1: same case and order; DATA anchors bit-equal; a coordinate Matplotlib takes from a view
 * limit is bit-equal; any other coordinate is within the slope-aware bound (A1(c) amended, see
 * the implementation request): 8 eps max(|lo|, |hi|, |anchor|) on its own axis plus the other
 * axis' bound carried through the slope (y: |slope| ex; x: ey / |slope|), because the mapped
 * PLOT_FRACTION anchor error of one axis moves the intersection on the other. */
static int test_infinite_line_golden(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    double worst = 0.0;
    uint32_t ok = 0, exact = 0, ill = 0;
    for (uint32_t i = 0; i < N_ITEMS(GOLD_LINE); i++)
    {
        const GoldLine* g = &GOLD_LINE[i];
        DvzInfiniteLineDesc d = {.struct_size = sizeof(DvzInfiniteLineDesc)};
        d.mode = g->mode;
        d.anchor_space = g->space;
        memcpy(d.anchor, g->anchor, sizeof(d.anchor));
        memcpy(d.through, g->through, sizeof(d.through));
        d.slope = g->slope;
        DvzInfiniteLineState st = {0};
        _infinite_line_segment(&d, g->vx, g->vy, &st);
        if (g->result == 2)
        {
            AT(st.status == DVZ_INFINITE_LINE_REFUSED);
            AT(st.reason == DVZ_INFINITE_LINE_REASON_IDENTICAL);
            continue;
        }
        AT(g->result == 1);
        AT(st.status == DVZ_INFINITE_LINE_OK);
        ok++;
        if (g->space == DVZ_INFINITE_LINE_SPACE_DATA)
        {
            AT(memcmp(st.start, g->start, sizeof(st.start)) == 0);
            AT(memcmp(st.stop, g->stop, sizeof(st.stop)) == 0);
            exact++;
            continue;
        }
        // Case from the native result, checked against the golden shape.
        if (st.line_case == DVZ_INFINITE_LINE_CASE_HORIZONTAL)
            AT(g->start[1] == g->stop[1] && g->start[0] == g->vx[0] && g->stop[0] == g->vx[1]);
        if (st.line_case == DVZ_INFINITE_LINE_CASE_VERTICAL)
            AT(g->start[0] == g->stop[0] && g->start[1] == g->vy[0] && g->stop[1] == g->vy[1]);
        double m[2] = {0};
        for (uint32_t k = 0; k < 2; k++)
        {
            const double* lim = k == 0 ? g->vx : g->vy;
            m[k] = lim[0] + d.anchor[k] * (lim[1] - lim[0]);
        }
        const double ex =
            8.0 * DBL_EPSILON * fmax(fmax(fabs(g->vx[0]), fabs(g->vx[1])), fabs(m[0]));
        const double ey =
            8.0 * DBL_EPSILON * fmax(fmax(fabs(g->vy[0]), fabs(g->vy[1])), fabs(m[1]));
        double slope = d.slope;
        if (d.mode == DVZ_INFINITE_LINE_THROUGH)
            slope = (g->stop[1] - g->start[1]) / (g->stop[0] - g->start[0]);
        const bool finite_nonzero = isfinite(slope) && slope != 0;
        const double bound[2] = {
            ex + (finite_nonzero ? ey / fabs(slope) : 0.0),
            ey + (finite_nonzero ? fabs(slope) * ex : 0.0),
        };
        const double* want[2] = {g->start, g->stop};
        const double* got[2] = {st.start, st.stop};
        // Ill-conditioned: a fraction anchor on a view edge with a degenerate slope or a
        // near-zero witness. Matplotlib's affine round-off moves the anchor across the edge, so
        // the providers' A1 check refuses these (fail closed); they are counted, not compared.
        const double ext = fmax(fabs(g->vx[1] - g->vx[0]), fabs(g->vy[1] - g->vy[0]));
        const bool on_edge =
            d.anchor[0] == 0 || d.anchor[0] == 1 || d.anchor[1] == 0 || d.anchor[1] == 1;
        const bool degenerate =
            fabs(slope) < 1e-200 || fabs(slope) > 1e200 ||
            hypot(g->stop[0] - g->start[0], g->stop[1] - g->start[1]) < 1e-12 * ext;
        bool mismatch = false;
        for (uint32_t e = 0; e < 2; e++)
            for (uint32_t k = 0; k < 2; k++)
            {
                const double* lim = k == 0 ? g->vx : g->vy;
                if (got[e][k] != want[e][k] &&
                    (_is_limit(want[e][k], lim) || fabs(got[e][k] - want[e][k]) > bound[k]))
                    mismatch = true;
            }
        if (mismatch)
        {
            AT(on_edge && degenerate);
            ill++;
            continue;
        }
        for (uint32_t e = 0; e < 2; e++)
            for (uint32_t k = 0; k < 2; k++)
            {
                const double* lim = k == 0 ? g->vx : g->vy;
                const bool limit_want = _is_limit(want[e][k], lim);
                if (limit_want)
                {
                    AT(got[e][k] == want[e][k]); /* (b) a view-limit coordinate is bit-equal */
                    continue;
                }
                double err = fabs(got[e][k] - want[e][k]);
                AT(err <= bound[k]); /* (c), slope-aware */
                if (bound[k] > 0)
                    worst = fmax(worst, err / bound[k]);
            }
    }
    log_info(
        "infinite line golden: %u ok cases, %u bit-exact DATA, %u ill-conditioned (refused by the "
        "A1 check), worst %.4f of the bound",
        ok, exact, ill, worst);
    AT(ill == 1);
    return 0;
}

/* A3: an infinite intermediate intersection is not a refusal; a missed view is OK. */
static int test_infinite_line_edges(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double vx[2] = {0, 1}, vy[2] = {0, 1};
    DvzInfiniteLineState st = {0};
    DvzInfiniteLineDesc d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 0.5, 0.5, 1e-320);
    _infinite_line_segment(&d, vx, vy, &st);
    AT(st.status == DVZ_INFINITE_LINE_OK && st.line_case == DVZ_INFINITE_LINE_CASE_GENERAL);
    d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 0.0, 5.0, 0.0); /* misses the view */
    _infinite_line_segment(&d, vx, vy, &st);
    AT(st.status == DVZ_INFINITE_LINE_OK && st.line_case == DVZ_INFINITE_LINE_CASE_HORIZONTAL);
    AT(st.start[1] == 5.0 && st.stop[1] == 5.0);
    d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 0.0, 0.0, NAN);
    d.struct_size = sizeof(DvzInfiniteLineDesc);
    _infinite_line_segment(&d, vx, vy, &st);
    AT(st.status == DVZ_INFINITE_LINE_REFUSED && st.reason == DVZ_INFINITE_LINE_REASON_NONFINITE);
    const double bad[2] = {0, INFINITY};
    d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 0.0, 0.0, 1.0);
    _infinite_line_segment(&d, vx, bad, &st);
    AT(st.status == DVZ_INFINITE_LINE_REFUSED && st.reason == DVZ_INFINITE_LINE_REASON_NONFINITE);
    return 0;
}

static DvzPanel*
_panel(DvzScene* scene, DvzFigure** out_figure, double x0, double x1, double y0, double y1)
{
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.domain_x[0] = x0;
    view.domain_x[1] = x1;
    view.domain_y[0] = y0;
    view.domain_y[1] = y1;
    view.has_domain_x = view.has_domain_y = true;
    view.padding = 0;
    if (dvz_panel_set_view2d(panel, &view) != DVZ_OK)
        return NULL;
    *out_figure = figure;
    return panel;
}

/* Finite doubles can either overflow float32 or silently collapse nearby coordinates. */
static int test_infinite_line_precision(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _panel(scene, &figure, 0.0, 1.0, 0.0, 1.0);
    ANN(panel);
    DvzVisual* line = dvz_path(scene, 0);
    DvzInfiniteLineDesc d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 0.0, 5.0, 1e-300);
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &d) == DVZ_OK);
    DvzInfiniteLineState st = _st(panel, line);
    AT(st.status == DVZ_INFINITE_LINE_REFUSED && !line->visible);
    AT(st.reason == DVZ_INFINITE_LINE_REASON_PRECISION);
    AT(dvz_panel_remove_infinite_line(panel, line) == DVZ_OK);

    panel = _panel(scene, &figure, 1e8, 1e8 + 1, 0.0, 1.0);
    ANN(panel);
    d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 1e8, 0.5, 0.0);
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &d) == DVZ_OK);
    st = _st(panel, line);
    AT(st.status == DVZ_INFINITE_LINE_REFUSED && !line->visible);
    AT(st.reason == DVZ_INFINITE_LINE_REASON_PRECISION);
    AT(_st(panel, line).generation == st.generation);
    dvz_scene_destroy(scene);
    return 0;
}

/* The panel path: exact source view, per-frame upload, A4 no side effects, A5 lifecycle. */
static int test_infinite_line_panel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _panel(scene, &figure, -10.0, 10.0, -0.05, 1.05);
    ANN(panel);

    // A data visual sets the bounds; the line must not change them.
    DvzVisual* data = dvz_path(scene, 0);
    float pts[2][3] = {{-1, 0, 0}, {1, 1, 0}};
    DvzVisualDataUpdate up = {.attr_name = "position", .data = pts, .item_count = 2};
    AT(dvz_visual_set_data_many(data, &up, 1) == 0);
    AT(dvz_panel_add_visual(panel, data, NULL) == DVZ_OK);
    DvzBounds before = {0};
    AT(dvz_panel_bounds(panel, DVZ_BOUNDS_SPACE_VISUAL, &before) == 0);

    DvzVisual* line = dvz_path(scene, 0);
    DvzInfiniteLineDesc d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 0.0, 0.5, 0.25);
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &d) == DVZ_OK);
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &d) == DVZ_ERROR); /* attached */
    DvzPanelAttach* attach = &panel->visuals[panel->visual_count - 1];
    AT(attach->infinite_line && attach->line_state.generation == 0); /* PENDING */
    AT(attach->line_state.status == DVZ_INFINITE_LINE_PENDING);
    AT(line->query_capabilities == 0 && !line->visible);

    _scene_prepare_axis_visuals(figure);
    DvzInfiniteLineState st = _st(panel, line);
    AT(st.status == DVZ_INFINITE_LINE_OK && st.generation == 1);
    AT(st.view_x[0] == -10.0 && st.view_x[1] == 10.0); /* exact source view */
    AT(st.view_y[0] == -0.05 && st.view_y[1] == 1.05);
    DvzInfiniteLineState expect = {0};
    _infinite_line_segment(&d, st.view_x, st.view_y, &expect);
    AT(memcmp(st.start, expect.start, sizeof(st.start)) == 0);
    AT(memcmp(st.stop, expect.stop, sizeof(st.stop)) == 0);
    AT(line->visible);
    DvzVisualDataView view = {0};
    AT(dvz_visual_data(line, "position", &view) == 0 && view.item_count == 2);
    const float* p = (const float*)view.data;
    AT(p[0] == (float)st.start[0] && p[1] == (float)st.start[1]);
    AT(p[3] == (float)st.stop[0] && p[4] == (float)st.stop[1]);

    // A4: bounds unchanged.
    DvzBounds after = {0};
    AT(dvz_panel_bounds(panel, DVZ_BOUNDS_SPACE_VISUAL, &after) == 0);
    AT(memcmp(&before, &after, sizeof(before)) == 0);

    // Same view: same generation. Navigation: recomputed from the visible domain.
    AT(_st(panel, line).generation == 1);
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    dvz_panzoom_zoom(dvz_controller_panzoom(controller), (vec2){2, 2});
    dvz_panzoom_pan(dvz_controller_panzoom(controller), (vec2){.3f, .1f});
    st = _st(panel, line);
    AT(st.status == DVZ_INFINITE_LINE_OK && st.generation == 2);
    double a = 0, b = 0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &a, &b));
    AT(st.view_x[0] == a && st.view_x[1] == b);

    // A5: removal; the state of a removed line is an error.
    AT(dvz_panel_remove_infinite_line(panel, line) == DVZ_OK);
    AT(_st(panel, line).status == 99);
    AT(dvz_panel_remove_infinite_line(panel, line) == DVZ_ERROR);
    AT(dvz_panel_remove_infinite_line(panel, data) == DVZ_ERROR); /* not an infinite line */
    dvz_scene_destroy(scene);
    return 0;
}

/* Refusals: invalid descriptors, non-path visuals, log scales, then a scale change back. */
static int test_infinite_line_refused(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _panel(scene, &figure, 1.0, 100.0, 0.0, 1.0);
    ANN(panel);
    DvzVisual* line = dvz_path(scene, 0);
    DvzInfiniteLineDesc d = _slope(DVZ_INFINITE_LINE_SPACE_DATA, 1.0, 0.5, 0.25);
    DvzInfiniteLineDesc bad = d;
    bad.struct_size = 8;
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &bad) == DVZ_ERROR);
    bad = d;
    bad.flags = 1;
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &bad) == DVZ_ERROR);
    bad = d;
    bad.anchor_space = 7;
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &bad) == DVZ_ERROR);
    bad = d;
    bad.anchor[0] = INFINITY;
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &bad) == DVZ_ERROR);
    DvzVisual* points = dvz_point(scene, 0);
    AT(dvz_panel_add_visual_infinite_line(panel, points, NULL, &d) == DVZ_ERROR);
    AT(dvz_panel_add_visual_infinite_line(panel, line, NULL, &d) == DVZ_OK);

    DvzAxisScaleDesc logd = {.struct_size = sizeof(DvzAxisScaleDesc)};
    AT(dvz_panel_scale(panel, DVZ_DIM_X, &logd));
    logd.kind = DVZ_AXIS_SCALE_LOG;
    logd.base = 10.0;
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &logd) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    DvzInfiniteLineState st = _st(panel, line);
    AT(st.status == DVZ_INFINITE_LINE_REFUSED && st.reason == DVZ_INFINITE_LINE_REASON_SCALE);
    AT(!line->visible);
    logd.kind = DVZ_AXIS_SCALE_LINEAR;
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &logd) == DVZ_OK);
    st = _st(panel, line);
    AT(st.status == DVZ_INFINITE_LINE_OK && line->visible);
    dvz_scene_destroy(scene);
    return 0;
}

int test_scene_infinite_line(TstSuite* suite)
{
    const char* tags = "scene";
    TST_MODULE(suite, "scene");
    TST_GROUP("infinite-line");
    TST_CASE(test_infinite_line_golden);
    TST_CASE(test_infinite_line_edges);
    TST_CASE(test_infinite_line_precision);
    TST_CASE(test_infinite_line_panel);
    TST_CASE(test_infinite_line_refused);
    return 0;
}
