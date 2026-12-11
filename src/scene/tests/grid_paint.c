/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing axis grid placement in the panel paint order                                         */
/*************************************************************************************************/

/* dvz_axis_set_grid_paint(): frame-plan oracles for the ordered paint sequence, participation and
 * byte identity of the default, and GPU pixel oracles through the offscreen app route (exact
 * source-over values, x/y and major/minor ties, twins and add order, DPR, resize, dashes,
 * navigation, MSAA and picking). */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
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
#include "frame_plan/internal.h"
#include "paint_capture.h"
#include "scene_emit/panel_render_plan.h"
#include "scene_emit/scene_emit.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/_visual_internal.h"
#include "visuals/_visual_pipeline.h"

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#endif



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define GP_W       360
#define GP_H       280
#define GP_MAX_W   960
#define GP_MAX_H   720
#define GP_MAX_SEQ 64

static const DvzColor GP_FACE = {250, 250, 245, 255};
static const DvzColor GP_BAR = {220, 40, 40, 255};
static const DvzColor GP_XGRID = {0, 0, 200, 255};
static const DvzColor GP_YGRID = {0, 150, 0, 255};
static const DvzColor GP_MINOR = {200, 0, 200, 255};
static const DvzColor GP_TWIN_Y = {230, 120, 0, 255};
static const DvzColor GP_TWIN_X = {0, 180, 180, 255};
static const DvzColor GP_TWIN_DATA = {120, 40, 160, 255};



/*************************************************************************************************/
/*  Scene helpers                                                                                */
/*************************************************************************************************/

/**
 * Return an ORDERED grid placement at one z-layer.
 *
 * @param z_layer the z-layer
 * @return the descriptor
 */
static DvzGridPaintDesc _gp_ordered(int32_t z_layer)
{
    DvzGridPaintDesc desc = dvz_grid_paint_desc();
    desc.mode = DVZ_GRID_PAINT_ORDERED;
    desc.z_layer = z_layer;
    return desc;
}



/**
 * Set explicit ticks 2, 4, 6, 8, a grid color and width on one axis, and show its grid.
 *
 * @param axis the axis
 * @param color grid color
 * @param width grid width in logical pixels
 * @return whether the axis was updated
 */
static bool _gp_axis_grid(DvzAxis* axis, DvzColor color, float width)
{
    if (axis == NULL)
        return false;
    static const double values[4] = {2.0, 4.0, 6.0, 8.0};
    DvzAxisTicks ticks = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 4, .values = values};
    DvzAxisStyle style = axis->style;
    style.show_grid = true;
    style.grid_width = width;
    const uint8_t rgba[4] = {color.r, color.g, color.b, color.a};
    dvz_memcpy(style.grid_color, 4, rgba, 4);
    return dvz_axis_set_ticks(axis, &ticks) == DVZ_OK &&
           dvz_axis_set_style(axis, &style) == DVZ_OK;
}



/**
 * Create a full panel with a gray background, a light plot face, DATA domains [0, 10] and
 * gridded X and Y axes (ticks at 2, 4, 6, 8; blue X grid and green Y grid, 5 pixels wide).
 *
 * @param scene the scene
 * @param figure the figure
 * @param order panel paint order
 * @param samples MSAA sample count, 1 for none
 * @return the panel
 */
static DvzPanel*
_gp_panel(DvzScene* scene, DvzFigure* figure, DvzPanelPaintOrder order, uint32_t samples)
{
    (void)scene;
    DvzPanel* panel = dvz_panel_full(figure);
    if (panel == NULL || dvz_panel_set_paint_order(panel, order) != DVZ_OK ||
        dvz_panel_set_axes_2d(panel, NULL) != DVZ_OK)
        return NULL;
    (void)dvz_panel_set_background_color(panel, (DvzColor){128, 128, 128, 255});
    (void)dvz_panel_set_plot_background_color(panel, GP_FACE);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0);
    if (!_gp_axis_grid(dvz_panel_axis(panel, DVZ_DIM_X), GP_XGRID, 5.0f) ||
        !_gp_axis_grid(dvz_panel_axis(panel, DVZ_DIM_Y), GP_YGRID, 5.0f))
        return NULL;
    if (samples > 1)
    {
        DvzMsaaDesc msaa = dvz_msaa_desc();
        msaa.sample_count = samples;
        msaa.alpha_to_coverage = false;
        if (dvz_panel_set_msaa(panel, &msaa) != DVZ_OK)
            return NULL;
    }
    return panel;
}



/**
 * Create an unlit DATA rectangle (two triangles) of one color.
 *
 * @param scene the scene
 * @param x0 left DATA x
 * @param y0 bottom DATA y
 * @param x1 right DATA x
 * @param y1 top DATA y
 * @param color the color
 * @return the visual
 */
static DvzVisual*
_gp_rect(DvzScene* scene, double x0, double y0, double x1, double y1, DvzColor color)
{
    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    if (visual == NULL)
        return NULL;
    const float a = (float)x0, b = (float)y0, c = (float)x1, d = (float)y1;
    const vec3 pos[6] = {{a, b, 0}, {c, b, 0}, {c, d, 0}, {a, b, 0}, {c, d, 0}, {a, d, 0}};
    const DvzColor colors[6] = {color, color, color, color, color, color};
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    const DvzAlphaMode mode = color.a < 255 ? DVZ_ALPHA_BLENDED : DVZ_ALPHA_OPAQUE;
    material.alpha_mode = mode;
    if (dvz_visual_set_data(visual, "position", pos, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "color", colors, 6) != DVZ_OK ||
        dvz_visual_set_material(visual, &material) != DVZ_OK ||
        dvz_visual_set_alpha_mode(visual, mode) != DVZ_OK)
        return NULL;
    return visual;
}



/**
 * Attach a visual in DATA coordinates at one z-layer and Y domain.
 *
 * @param panel the panel
 * @param visual the visual
 * @param z_layer the z-layer
 * @param domain_y the Y domain index
 * @return whether the attachment succeeded
 */
static bool _gp_attach(DvzPanel* panel, DvzVisual* visual, int32_t z_layer, uint32_t domain_y)
{
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = z_layer;
    attach.domain_y = domain_y;
    return visual != NULL && dvz_panel_add_visual(panel, visual, &attach) == DVZ_OK;
}



/**
 * Return the attachment slot of one visual at one z-layer.
 *
 * @param panel the panel
 * @param visual the visual
 * @return the slot, or NULL
 */
static const DvzPanelAttach* _gp_slot(const DvzPanel* panel, const DvzVisual* visual)
{
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual)
            return &panel->visuals[i];
    return NULL;
}



/**
 * Add a twin axis on one dimension with DATA domain [0, 10] and a gridded style.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param color grid color
 * @return the twin axis
 */
static DvzAxis* _gp_twin(DvzPanel* panel, DvzDim dim, DvzColor color)
{
    DvzAxisDesc desc = dvz_axis_desc();
    desc.dim = dim;
    desc.role = DVZ_AXIS_ROLE_TWIN;
    DvzAxis* twin = dvz_panel_add_axis(panel, &desc);
    if (twin == NULL || dvz_panel_set_domain_at(panel, dim, 1, 0.0, 10.0) != DVZ_OK ||
        !_gp_axis_grid(twin, color, 5.0f))
        return NULL;
    return twin;
}



/*************************************************************************************************/
/*  Frame-plan helpers                                                                           */
/*************************************************************************************************/

/** One drawn attachment of the ordered paint pass, in draw order. */
typedef struct
{
    const DvzPanelAttach* attach[GP_MAX_SEQ];
    uint32_t count;
} GpSeq;



/**
 * Emit panel 0 and return the attachments of its ordered paint pass in draw order.
 *
 * Consecutive spans of one attachment count once.
 *
 * @param figure the figure
 * @param panel the panel
 * @param out the sequence
 * @return whether the panel emitted
 */
static bool _gp_sequence(DvzFigure* figure, DvzPanel* panel, GpSeq* out)
{
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    _scene_prepare_axis_visuals(figure);
    DvzFramePlan* plan = dvz_frame_plan("grid-paint.sequence", 0);
    if (plan == NULL)
        return false;
    bool ok = _scene_emit_panel_render(figure, 0, plan, "figure_0");
    for (uint32_t n = 0; ok && n < dvz_frame_plan_node_count(plan); n++)
    {
        const DvzFramePlanNode* node = dvz_frame_plan_node_get(plan, n);
        if (node == NULL || node->type != DVZ_FRAME_PLAN_NODE_RENDER ||
            node->u.render.draw_span_count == 0)
            continue;
        for (uint32_t s = 0; s < node->u.render.draw_span_count; s++)
        {
            const uint32_t slot = node->u.render.draw_spans[s].visual_slot;
            if (slot >= node->u.render.visual_count)
                continue;
            const uint64_t serial = node->u.render.visual_metadata[slot].source_attach_serial;
            const DvzPanelAttach* attach = NULL;
            for (uint32_t i = 0; i < panel->visual_count; i++)
                if (panel->visuals[i].attach_serial == serial)
                    attach = &panel->visuals[i];
            if (attach == NULL || out->count >= GP_MAX_SEQ ||
                (out->count > 0 && out->attach[out->count - 1] == attach))
                continue;
            out->attach[out->count++] = attach;
        }
    }
    dvz_frame_plan_destroy(plan);
    return ok;
}



/**
 * Return the position of one visual in an ordered paint sequence.
 *
 * @param seq the sequence
 * @param visual the visual
 * @param nth which occurrence (0 for the first)
 * @return the position, or -1 when the visual does not draw in the ordered pass
 */
static int _gp_pos(const GpSeq* seq, const DvzVisual* visual, uint32_t nth)
{
    for (uint32_t i = 0; i < seq->count; i++)
        if (seq->attach[i]->visual == visual && nth-- == 0)
            return (int)i;
    return -1;
}



/**
 * Emit one figure frame artifact and return its DRP2 JSON.
 *
 * @param figure the figure
 * @return an owned JSON string, or NULL
 */
static char* _gp_json(DvzFigure* figure)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzFramePlanEmitConfig config = dvz_frame_plan_emit_config();
    config.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    config.color_target_format = DVZ_FORMAT_R8G8B8A8_SRGB;
    config.target_width = GP_W;
    config.target_height = GP_H;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, NULL, &config);
    if (artifact == NULL)
        return NULL;
    char* json = dvz_scene_frame_artifact_json(artifact, "grid-paint");
    dvz_scene_frame_artifact_destroy(artifact);
    return json;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * The descriptor defaults, the validation errors leave the placement unchanged, NULL resets and
 * the state reports the request and the effective flag.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_api(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzGridPaintDesc def = dvz_grid_paint_desc();
    AT(def.struct_size == sizeof(DvzGridPaintDesc));
    AT(def.mode == DVZ_GRID_PAINT_BELOW_DATA && def.z_layer == 0 && def.flags == 0);

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GP_W, GP_H, 0);
    DvzPanel* panel = _gp_panel(scene, figure, DVZ_PANEL_PAINT_ORDER_SOURCE, 1);
    ANN(panel);
    DvzAxis* x = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzGridPaintState state = {0};
    AT(dvz_axis_grid_paint_state(x, &state));
    AT(memcmp(&state.requested, &def, sizeof(def)) == 0 && !state.effective);
    AT(!dvz_axis_grid_paint_state(NULL, &state));
    AT(!dvz_axis_grid_paint_state(x, NULL));

    DvzGridPaintDesc good = _gp_ordered(3);
    AT(dvz_axis_set_grid_paint(x, &good) == DVZ_OK);
    AT(dvz_axis_grid_paint_state(x, &state));
    AT(state.requested.mode == DVZ_GRID_PAINT_ORDERED && state.requested.z_layer == 3);
    AT(state.effective);

    // Each invalid descriptor is refused and leaves the previous placement.
    DvzGridPaintDesc bad = good;
    bad.struct_size = sizeof(DvzGridPaintDesc) - 4;
    bad.z_layer = 9;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_grid_paint(x, &bad) == DVZ_ERROR);
    bad = good;
    bad.mode = (DvzGridPaintMode)7;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_grid_paint(x, &bad) == DVZ_ERROR);
    bad = good;
    bad.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_grid_paint(x, &bad) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_grid_paint(NULL, &good) == DVZ_ERROR);
    AT(dvz_axis_grid_paint_state(x, &state));
    AT(state.requested.mode == DVZ_GRID_PAINT_ORDERED && state.requested.z_layer == 3);
    AT(_gp_slot(panel, x->grid_visual)->z_layer == 3);

    // Negative z-layers are valid; NULL resets to the default.
    DvzGridPaintDesc neg = _gp_ordered(-5);
    AT(dvz_axis_set_grid_paint(x, &neg) == DVZ_OK);
    AT(_gp_slot(panel, x->grid_visual)->z_layer == -5);
    AT(dvz_axis_set_grid_paint(x, NULL) == DVZ_OK);
    AT(dvz_axis_grid_paint_state(x, &state));
    AT(memcmp(&state.requested, &def, sizeof(def)) == 0 && !state.effective);
    const DvzPanelAttach* slot = _gp_slot(panel, x->grid_visual);
    AT(slot->z_layer == _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_GRID).z_layer);
    AT(!slot->grid_ordered && !slot->source_paint);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Grid slots join the SOURCE ordered pass only while the placement is effective, and follow
 * panel paint order changes; overlay roles (ticks, labels, legends) stay outside the pass.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_participation(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GP_W, GP_H, 0);
    DvzPanel* panel = _gp_panel(scene, figure, DVZ_PANEL_PAINT_ORDER_PHASED, 1);
    ANN(panel);
    DvzAxis* x = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y = dvz_panel_axis(panel, DVZ_DIM_Y);
    DvzVisual* bar = _gp_rect(scene, 3, 3, 7, 7, GP_BAR);
    AT(_gp_attach(panel, bar, 0, 0));
    const DvzGridPaintDesc paint = _gp_ordered(1);
    AT(dvz_axis_set_grid_paint(x, &paint) == DVZ_OK);
    const int32_t below = _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_GRID).z_layer;

    // PHASED: stored, not effective, grid stays at its policy z-layer and outside the pass.
    DvzGridPaintState state = {0};
    AT(dvz_axis_grid_paint_state(x, &state) && !state.effective);
    AT(_gp_slot(panel, x->grid_visual)->z_layer == below);
    AT(!_gp_slot(panel, x->grid_visual)->source_paint);
    AT(!x->grid_paint_warned);
    _scene_prepare_axis_visuals(figure);
    AT(x->grid_paint_warned && !y->grid_paint_warned); // one warning, logged once

    // SOURCE: effective; the X grid joins at z-layer 1, the Y grid keeps the default.
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    AT(dvz_axis_grid_paint_state(x, &state) && state.effective);
    const DvzPanelAttach* xs = _gp_slot(panel, x->grid_visual);
    const DvzPanelAttach* ys = _gp_slot(panel, y->grid_visual);
    AT(xs->z_layer == 1 && xs->grid_ordered && xs->source_paint && xs->grid_rank == 0);
    AT(ys->z_layer == below && !ys->grid_ordered && !ys->source_paint && ys->grid_rank == 2);
    DvzSceneVisualPassCaps caps = {0};
    AT(_scene_visual_pass_caps_from_visual(x->grid_visual, xs, &caps));
    AT(caps.layer == DVZ_SCENE_VISUAL_LAYER_PAINT);
    AT(_scene_visual_pass_caps_from_visual(y->grid_visual, ys, &caps));
    AT(caps.layer != DVZ_SCENE_VISUAL_LAYER_PAINT);
    // Ticks, spines and labels stay in the overlay phase.
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* a = &panel->visuals[i];
        AT(a->source_paint == _scene_panel_attach_joins_source_order(panel, a));
        if (a->has_generated_role && (a->generated_role == DVZ_GENERATED_VISUAL_AXIS_MARKS ||
                                      a->generated_role == DVZ_GENERATED_VISUAL_AXIS_TEXT))
            AT(!a->source_paint);
    }

    // Back to PHASED, then SOURCE again: the slot follows.
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_PHASED) == DVZ_OK);
    AT(xs->z_layer == below && !xs->grid_ordered && !xs->source_paint);
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    AT(xs->z_layer == 1 && xs->grid_ordered && xs->source_paint);

    // A legend stays above every grid: its roles keep the overlay phase.
    DvzScale* scale = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL});
    DvzScaleCategory categories[1] = {
        {.category_id = 1, .order = 0, .label = "One", .color = {255, 0, 0, 255}}};
    AT(dvz_scale_set_categories(scale, categories, 1) == DVZ_OK);
    AT(dvz_legend(panel, scale, NULL) != NULL);
    // A full emission realizes the legend visuals.
    char* json = _gp_json(figure);
    ANN(json);
    dvz_drp2_stream_json_destroy(json);
    GpSeq seq = {0};
    AT(_gp_sequence(figure, panel, &seq));
    uint32_t legend = 0;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* a = &panel->visuals[i];
        if (!a->has_generated_role || (a->generated_role != DVZ_GENERATED_VISUAL_LEGEND_MARKS &&
                                       a->generated_role != DVZ_GENERATED_VISUAL_LEGEND_TEXT))
            continue;
        legend++;
        AT(!a->source_paint && _gp_pos(&seq, a->visual, 0) < 0);
        if (_scene_visual_pass_caps_from_visual(a->visual, a, &caps))
            AT(caps.layer == DVZ_SCENE_VISUAL_LAYER_OVERLAY);
    }
    AT(legend >= 2);
    AT(_gp_pos(&seq, x->grid_visual, 0) > _gp_pos(&seq, bar, 0));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Frame-plan oracles of the ordered paint sequence: z-layer bands, ties after equal-layer data
 * (independent of creation order), X before Y, major before minor, a double attachment split by
 * the grid, twins after their primaries, extra axes in add order (not dimension order),
 * placement kept across style, grid, visibility and minor-grid changes.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_sequence(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GP_W, GP_H, 0);
    DvzPanel* panel = _gp_panel(scene, figure, DVZ_PANEL_PAINT_ORDER_SOURCE, 1);
    ANN(panel);
    DvzAxis* x = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y = dvz_panel_axis(panel, DVZ_DIM_Y);
    DvzVisual* a = _gp_rect(scene, 1, 1, 2, 2, GP_BAR);
    DvzVisual* b = _gp_rect(scene, 3, 3, 4, 4, GP_BAR);
    DvzVisual* c = _gp_rect(scene, 5, 5, 6, 6, GP_BAR);
    DvzVisual* twice = _gp_rect(scene, 7, 7, 8, 8, (DvzColor){0, 0, 255, 128});
    AT(_gp_attach(panel, a, 0, 0));
    AT(_gp_attach(panel, twice, 0, 0));
    AT(_gp_attach(panel, b, 1, 0));
    AT(_gp_attach(panel, c, 2, 0));
    AT(_gp_attach(panel, twice, 2, 0));

    // Default: no grid in the ordered pass.
    GpSeq seq = {0};
    AT(_gp_sequence(figure, panel, &seq));
    AT(seq.count == 5);
    AT(_gp_pos(&seq, x->grid_visual, 0) < 0 && _gp_pos(&seq, y->grid_visual, 0) < 0);

    // X grid at z-layer 0: after a and the first attachment of twice, before b, c and the second.
    DvzGridPaintDesc p0 = _gp_ordered(0);
    AT(dvz_axis_set_grid_paint(x, &p0) == DVZ_OK);
    AT(_gp_sequence(figure, panel, &seq));
    int gx = _gp_pos(&seq, x->grid_visual, 0);
    AT(seq.count == 6 && gx == 2);
    AT(_gp_pos(&seq, a, 0) < gx && _gp_pos(&seq, twice, 0) < gx);
    AT(gx < _gp_pos(&seq, b, 0) && gx < _gp_pos(&seq, c, 0) && gx < _gp_pos(&seq, twice, 1));

    // Tie: data attached after the grid exists still draws before it at equal z-layer.
    DvzVisual* late = _gp_rect(scene, 1, 8, 2, 9, GP_BAR);
    AT(_gp_attach(panel, late, 0, 0));
    AT(_gp_sequence(figure, panel, &seq));
    AT(_gp_pos(&seq, late, 0) < _gp_pos(&seq, x->grid_visual, 0));
    AT(_gp_pos(&seq, x->grid_visual, 0) < _gp_pos(&seq, b, 0));

    // Double attachment split at z-layer 1: first attachment, grid, second attachment.
    DvzGridPaintDesc p1 = _gp_ordered(1);
    AT(dvz_axis_set_grid_paint(x, &p1) == DVZ_OK);
    AT(_gp_sequence(figure, panel, &seq));
    gx = _gp_pos(&seq, x->grid_visual, 0);
    AT(_gp_pos(&seq, twice, 0) < gx && _gp_pos(&seq, b, 0) < gx);
    AT(gx < _gp_pos(&seq, c, 0) && gx < _gp_pos(&seq, twice, 1));

    // X and Y at one z-layer: X first, although Y may be set first.
    AT(dvz_axis_set_grid_paint(y, &p1) == DVZ_OK);
    AT(_gp_sequence(figure, panel, &seq));
    AT(_gp_pos(&seq, x->grid_visual, 0) + 1 == _gp_pos(&seq, y->grid_visual, 0));

    // Custom: Y below the data, X above (Matplotlib yaxis.set_zorder(0.5), xaxis 3.5).
    DvzGridPaintDesc low = _gp_ordered(-1), high = _gp_ordered(2);
    AT(dvz_axis_set_grid_paint(y, &low) == DVZ_OK);
    AT(dvz_axis_set_grid_paint(x, &high) == DVZ_OK);
    AT(_gp_sequence(figure, panel, &seq));
    AT(_gp_pos(&seq, y->grid_visual, 0) == 0);
    AT(_gp_pos(&seq, x->grid_visual, 0) == (int)seq.count - 1);

    // Minor grid created after the placement inherits it: major, then minor.
    DvzAxisStyle style = x->style;
    style.show_minor_grid = true;
    style.show_minor_ticks = true;
    AT(dvz_axis_set_style(x, &style) == DVZ_OK);
    ANN(x->minor_grid_visual);
    const DvzPanelAttach* ms = _gp_slot(panel, x->minor_grid_visual);
    AT(ms->grid_ordered && ms->z_layer == 2 && ms->grid_rank == 1);
    AT(_gp_slot(panel, x->grid_visual)->z_layer == 2);
    AT(_gp_sequence(figure, panel, &seq));
    AT(_gp_pos(&seq, x->grid_visual, 0) + 1 == _gp_pos(&seq, x->minor_grid_visual, 0));
    AT(_gp_pos(&seq, x->minor_grid_visual, 0) == (int)seq.count - 1);

    // Re-attaching the grid with its policy z-layer keeps the placement.
    AT(_scene_panel_add_generated_visual(
           panel, x->grid_visual, DVZ_GENERATED_VISUAL_AXIS_GRID, 0) == 0);
    AT(_gp_slot(panel, x->grid_visual)->z_layer == 2);
    AT(_gp_slot(panel, x->grid_visual)->grid_ordered);

    // Grid off and axis hidden: no grid drawn, placement kept, restored when shown.
    // dvz_axis_set_grid() toggles the major grid; the minor grid has its own style flag.
    AT(dvz_axis_set_grid(x, false) == DVZ_OK);
    AT(_gp_sequence(figure, panel, &seq));
    AT(_gp_pos(&seq, x->grid_visual, 0) < 0);
    AT(_gp_pos(&seq, x->minor_grid_visual, 0) == (int)seq.count - 1);
    AT(dvz_axis_set_grid(x, true) == DVZ_OK);
    AT(dvz_axis_set_visible(x, false) == DVZ_OK);
    AT(_gp_sequence(figure, panel, &seq));
    AT(_gp_pos(&seq, x->grid_visual, 0) < 0);
    AT(dvz_axis_set_visible(x, true) == DVZ_OK);
    AT(_gp_sequence(figure, panel, &seq));
    AT(_gp_pos(&seq, x->grid_visual, 0) == (int)seq.count - 2);
    AT(_gp_slot(panel, x->grid_visual)->z_layer == 2);
    dvz_scene_destroy(scene);

    // Extra axes rank after the primaries in add order, not dimension order. Eight grid slots on
    // four axes get distinct ranks.
    for (uint32_t y_first = 0; y_first < 2; y_first++)
    {
        scene = dvz_scene();
        figure = dvz_figure(scene, GP_W, GP_H, 0);
        panel = _gp_panel(scene, figure, DVZ_PANEL_PAINT_ORDER_SOURCE, 1);
        ANN(panel);
        x = dvz_panel_axis(panel, DVZ_DIM_X);
        y = dvz_panel_axis(panel, DVZ_DIM_Y);
        DvzAxis* t1 = _gp_twin(panel, y_first ? DVZ_DIM_Y : DVZ_DIM_X, GP_TWIN_Y);
        DvzAxis* t2 = _gp_twin(panel, y_first ? DVZ_DIM_X : DVZ_DIM_Y, GP_TWIN_X);
        ANN(t1);
        ANN(t2);
        AT(t1->add_order == 1 && t2->add_order == 2);
        DvzVisual* data = _gp_rect(scene, 3, 3, 7, 7, GP_BAR);
        AT(_gp_attach(panel, data, 0, 0));
        DvzAxis* axes[4] = {x, y, t1, t2};
        uint32_t ranks = 0;
        for (uint32_t i = 0; i < 4; i++)
        {
            style = axes[i]->style;
            style.show_minor_grid = true;
            AT(dvz_axis_set_style(axes[i], &style) == DVZ_OK);
            AT(dvz_axis_set_grid_paint(axes[i], &p0) == DVZ_OK);
            const DvzPanelAttach* major = _gp_slot(panel, axes[i]->grid_visual);
            const DvzPanelAttach* minor = _gp_slot(panel, axes[i]->minor_grid_visual);
            ANN(major);
            ANN(minor);
            AT(major->grid_rank == 2 * i && minor->grid_rank == 2 * i + 1);
            ranks |= (1u << major->grid_rank) | (1u << minor->grid_rank);
        }
        AT(ranks == 0xFF);
        AT(_gp_sequence(figure, panel, &seq));
        int last = _gp_pos(&seq, data, 0);
        for (uint32_t i = 0; i < 4; i++)
        {
            const int major = _gp_pos(&seq, axes[i]->grid_visual, 0);
            const int minor = _gp_pos(&seq, axes[i]->minor_grid_visual, 0);
            AT(major > last && minor == major + 1);
            last = minor;
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Default placement, a placement set then reset, and an ORDERED placement stored on a PHASED
 * panel emit byte-identical DRP2 streams; an effective placement changes the stream.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_default_identity(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t source = 0; source < 2; source++)
    {
        const DvzPanelPaintOrder order =
            source ? DVZ_PANEL_PAINT_ORDER_SOURCE : DVZ_PANEL_PAINT_ORDER_PHASED;
        char* json[3] = {0};
        for (uint32_t variant = 0; variant < 3; variant++)
        {
            // 0: never touched; 1: ORDERED then reset; 2: ORDERED kept.
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, GP_W, GP_H, 0);
            DvzPanel* panel = _gp_panel(scene, figure, order, 1);
            ANN(panel);
            DvzAxis* x = dvz_panel_axis(panel, DVZ_DIM_X);
            DvzAxisStyle style = x->style;
            style.show_minor_grid = true;
            AT(dvz_axis_set_style(x, &style) == DVZ_OK);
            AT(_gp_attach(panel, _gp_rect(scene, 3, 3, 7, 7, GP_BAR), 0, 0));
            AT(_gp_attach(panel, _gp_rect(scene, 2, 2, 5, 5, (DvzColor){0, 0, 255, 128}), 1, 0));
            if (variant > 0)
            {
                DvzGridPaintDesc paint = _gp_ordered(0);
                AT(dvz_axis_set_grid_paint(x, &paint) == DVZ_OK);
                AT(dvz_axis_set_grid_paint(dvz_panel_axis(panel, DVZ_DIM_Y), &paint) == DVZ_OK);
            }
            if (variant == 1)
            {
                AT(dvz_axis_set_grid_paint(x, NULL) == DVZ_OK);
                AT(dvz_axis_set_grid_paint(dvz_panel_axis(panel, DVZ_DIM_Y), NULL) == DVZ_OK);
            }
            json[variant] = _gp_json(figure);
            ANN(json[variant]);
            dvz_scene_destroy(scene);
        }
        log_info(
            "grid paint %s stream bytes: default %zu, reset %zu, ordered %zu",
            source ? "SOURCE" : "PHASED", strlen(json[0]), strlen(json[1]), strlen(json[2]));
        AT(strcmp(json[0], json[1]) == 0);
        // SOURCE: the placement is effective; PHASED: stored, not effective.
        const bool same = strcmp(json[0], json[2]) == 0;
        AT(same == (source == 0));
        for (uint32_t i = 0; i < 3; i++)
            dvz_drp2_stream_json_destroy(json[i]);
    }
    return 0;
}



/**
 * An ORDERED grid in a SOURCE panel with 4x MSAA draws in the same paint group as the data,
 * which continues the opaque multisample target and resolves once.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_msaa_plan(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GP_W, GP_H, 0);
    DvzPanel* panel = _gp_panel(scene, figure, DVZ_PANEL_PAINT_ORDER_SOURCE, 4);
    ANN(panel);
    DvzAxis* x = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzVisual* bar = _gp_rect(scene, 3, 3, 7, 7, GP_BAR);
    AT(_gp_attach(panel, bar, 0, 0));
    DvzGridPaintDesc paint = _gp_ordered(0);
    AT(dvz_axis_set_grid_paint(x, &paint) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    caps.max_color_sample_count = 4;
    caps.max_depth_sample_count = 4;
    DvzPanelRenderPlan* plan = (DvzPanelRenderPlan*)dvz_calloc(1, sizeof(DvzPanelRenderPlan));
    ANN(plan);
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    AT(_scene_panel_render_plan_build(figure, 0, "figure_0", &caps, &report, plan));
    uint32_t grid_group = UINT32_MAX, bar_group = UINT32_MAX;
    for (uint32_t i = 0; i < plan->blended_visual_count; i++)
    {
        const DvzPanelRenderVisualPlan* v = &plan->blended_visuals[i];
        if (v->visual == x->grid_visual)
            grid_group = v->blend_group;
        if (v->visual == bar)
            bar_group = v->blend_group;
        if (v->visual == x->grid_visual || v->visual == bar)
            AT(v->layer == DVZ_SCENE_VISUAL_LAYER_PAINT);
    }
    AT(grid_group != UINT32_MAX && grid_group == bar_group);
    uint32_t resolves = 0, paint_samples = 0;
    for (uint32_t i = 0; i < plan->composition.pass_count; i++)
    {
        const DvzSceneResolvedPass* pass = &plan->composition.passes[i];
        if (pass->resolve_policy != DVZ_RENDER_PRODUCT_RESOLVE_NONE)
            resolves++;
        if (pass->technique_id == DVZ_SCENE_TECHNIQUE_PAINT_COMPOSITE)
            paint_samples = pass->sample_count;
    }
    log_info(
        "grid paint msaa plan: paint samples %u, resolving passes %u", paint_samples, resolves);
    AT(paint_samples == 4 && resolves == 1);
    dvz_free(plan);
    dvz_scene_destroy(scene);
    return 0;
}



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
/*************************************************************************************************/
/*  GPU helpers                                                                                  */
/*************************************************************************************************/

/** One offscreen render: framebuffer pixels and their size. */
typedef struct
{
    uint8_t* rgba;
    uint32_t w, h;
    float device;
} GpImage;



/**
 * Render a figure twice through an offscreen app view and capture its pixels.
 *
 * @param suite active test context
 * @param scene the scene
 * @param figure the figure
 * @param name PNG name in the test temporary directory
 * @param device device pixel ratio
 * @param image output image, rgba storage of GP_MAX_W x GP_MAX_H pixels
 * @return 1 on success, 0 when the GPU app is unavailable (skipped), -1 on failure
 */
static int _gp_render(
    TstContext* suite, DvzScene* scene, DvzFigure* figure, const char* name, float device,
    GpImage* image)
{
    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, GP_W, GP_H);
    image->w = (uint32_t)lroundf((float)GP_W * device);
    image->h = (uint32_t)lroundf((float)GP_H * device);
    image->device = device;
    int rc = -1;
    if (view != NULL &&
        (device == 1.0f || dvz_view_resize_scaled(view, GP_W, GP_H, device) == 0) &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_canvas_capture_rgba_into(
            dvz_view_canvas(view), image->w, image->h, image->rgba,
            (DvzSize)image->w * image->h * 4) == 0)
    {
        rc = 1;
        char path[TST_PATH_MAX] = {0};
        if (tst_tmp_path(name, path, sizeof(path)) == 0 && dvz_view_capture_png(view, path) == 0)
            log_info("grid paint capture: %s", path);
    }
    dvz_app_destroy(app);
    return rc;
}



/**
 * Return the framebuffer pixel at one primary DATA point.
 *
 * @param image the image
 * @param panel the panel
 * @param x DATA x
 * @param y DATA y
 * @return the RGBA8 pixel
 */
static const uint8_t* _gp_px(const GpImage* image, DvzPanel* panel, double x, double y)
{
    double data[2] = {x, y}, px[2] = {0};
    (void)dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, data, px);
    int ix = (int)floor(px[0] * image->device), iy = (int)floor(px[1] * image->device);
    ix = ix < 0 ? 0 : (ix >= (int)image->w ? (int)image->w - 1 : ix);
    iy = iy < 0 ? 0 : (iy >= (int)image->h ? (int)image->h - 1 : iy);
    return &image->rgba[((size_t)iy * image->w + (size_t)ix) * 4];
}



/**
 * Return the working value of colors composited in order over nothing (first must be opaque).
 *
 * @param colors the colors, bottom first
 * @param count the color count
 * @return the working value in the linear pipeline
 */
static PoWork _gp_stack(const DvzColor* colors, uint32_t count)
{
    PoWork work = {0};
    for (uint32_t i = 0; i < count; i++)
        _po_over(false, &work, colors[i]);
    return work;
}



/**
 * Return whether a pixel matches colors composited in order within the test tolerance.
 *
 * @param pixel the pixel
 * @param colors the colors, bottom first
 * @param count the color count
 * @param label log label
 * @return whether the pixel matches
 */
static bool _gp_is(const uint8_t* pixel, const DvzColor* colors, uint32_t count, const char* label)
{
    const PoWork work = _gp_stack(colors, count);
    return _po_match(pixel, false, &work, label);
}



#define GP_IS1(pixel, c0, label) _gp_is(pixel, (DvzColor[]){c0}, 1, label)
#define GP_IS(pixel, label, ...)                                                                  \
    _gp_is(                                                                                       \
        pixel, (DvzColor[]){__VA_ARGS__}, sizeof((DvzColor[]){__VA_ARGS__}) / sizeof(DvzColor),   \
        label)



/** A gridded panel scene for one GPU case. */
typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzAxis* x;
    DvzAxis* y;
    DvzVisual* bar;
} GpScene;



/**
 * Create the standard case: SOURCE (or PHASED) panel, gridded axes and an opaque red bar on
 * [3, 7] x [3, 7] at z-layer 0.
 *
 * @param s output scene
 * @param order panel paint order
 * @param samples MSAA samples
 * @return whether the scene was created
 */
static bool _gp_case(GpScene* s, DvzPanelPaintOrder order, uint32_t samples)
{
    dvz_memset(s, sizeof(*s), 0, sizeof(*s));
    s->scene = dvz_scene();
    s->figure = dvz_figure(s->scene, GP_W, GP_H, 0);
    s->panel = _gp_panel(s->scene, s->figure, order, samples);
    if (s->panel == NULL)
        return false;
    s->x = dvz_panel_axis(s->panel, DVZ_DIM_X);
    s->y = dvz_panel_axis(s->panel, DVZ_DIM_Y);
    s->bar = _gp_rect(s->scene, 3, 3, 7, 7, GP_BAR);
    return _gp_attach(s->panel, s->bar, 0, 0);
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Pixel oracles of grid placement: opaque and translucent grids over an opaque bar (exact
 * source-over), x/y crossing colors at equal and different z-layers, major/minor overlap and a
 * translucent visual attached twice around the grid; each with its default negative control.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_gpu_order(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GP_MAX_W * GP_MAX_H * 4];
    GpImage im = {.rgba = rgba};
    GpScene s = {0};
    const DvzGridPaintDesc z0 = _gp_ordered(0), z1 = _gp_ordered(1), z3 = _gp_ordered(3);

    // 1. Default: the bar covers the grid; the grid shows on the face. ORDERED at z-layer 0: the
    // opaque X grid draws over the bar; the default Y grid stays below it.
    for (uint32_t ordered = 0; ordered < 2; ordered++)
    {
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        if (ordered)
            AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
        int rc = _gp_render(
            suite, s.scene, s.figure,
            ordered ? "grid_paint_x_ordered.png" : "grid_paint_default.png", 1, &im);
        if (rc == 0)
        {
            dvz_scene_destroy(s.scene);
            return 0;
        }
        AT(rc == 1);
        AT(GP_IS1(_gp_px(&im, s.panel, 4, 5), ordered ? GP_XGRID : GP_BAR, "x grid over bar"));
        AT(GP_IS1(_gp_px(&im, s.panel, 4, 9), GP_XGRID, "x grid on face"));
        AT(GP_IS1(_gp_px(&im, s.panel, 5, 4), GP_BAR, "default y grid under bar"));
        AT(GP_IS1(_gp_px(&im, s.panel, 9, 4), GP_YGRID, "y grid on face"));
        AT(GP_IS1(_gp_px(&im, s.panel, 5, 5), GP_BAR, "bar interior"));
        AT(GP_IS1(_gp_px(&im, s.panel, 9, 9), GP_FACE, "face"));
        dvz_scene_destroy(s.scene);
    }

    // 2. Translucent grid (alpha 102) over the opaque bar: exact source-over in ORDERED mode,
    // the bar alone by default.
    const DvzColor xt = {0, 0, 200, 102};
    for (uint32_t ordered = 0; ordered < 2; ordered++)
    {
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        AT(_gp_axis_grid(s.x, xt, 5.0f));
        if (ordered)
            AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
        AT(_gp_render(
               suite, s.scene, s.figure,
               ordered ? "grid_paint_translucent_ordered.png"
                       : "grid_paint_translucent_default.png",
               1, &im) == 1);
        if (ordered)
        {
            AT(GP_IS(_gp_px(&im, s.panel, 4, 5), "translucent grid over bar", GP_BAR, xt));
        }
        else
        {
            AT(GP_IS1(_gp_px(&im, s.panel, 4, 5), GP_BAR, "translucent grid under bar"));
        }
        AT(GP_IS(_gp_px(&im, s.panel, 4, 9), "translucent grid on face", GP_FACE, xt));
        dvz_scene_destroy(s.scene);
    }
    {
        const PoWork over = _gp_stack((DvzColor[]){GP_BAR, xt}, 2);
        const PoWork under = _gp_stack((DvzColor[]){GP_BAR}, 1);
        AT(_po_distinct(false, &over, false, &under));
    }

    // 3. X and Y grids crossing inside the bar: Y over X at one z-layer, X over Y when X is
    // higher.
    for (uint32_t x_high = 0; x_high < 2; x_high++)
    {
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        AT(dvz_axis_set_grid_paint(s.x, x_high ? &z1 : &z0) == DVZ_OK);
        AT(dvz_axis_set_grid_paint(s.y, &z0) == DVZ_OK);
        AT(_gp_render(
               suite, s.scene, s.figure,
               x_high ? "grid_paint_crossing_x_high.png" : "grid_paint_crossing_same.png", 1,
               &im) == 1);
        AT(GP_IS1(
            _gp_px(&im, s.panel, 4, 4), x_high ? GP_XGRID : GP_YGRID,
            x_high ? "crossing, X higher" : "crossing, one layer"));
        AT(GP_IS1(_gp_px(&im, s.panel, 5, 4), GP_YGRID, "y grid over bar"));
        dvz_scene_destroy(s.scene);
    }

    // 4. Major and minor X grid of one axis: a fixed minor line at 4.25 inside a wide major line
    // at 4 shows the minor color; both over the bar when ORDERED, both under it by default.
    for (uint32_t ordered = 0; ordered < 2; ordered++)
    {
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        AT(_gp_axis_grid(s.x, GP_XGRID, 24.0f));
        static const double minor[1] = {4.25};
        DvzAxisTicks ticks = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 1, .values = minor};
        AT(dvz_axis_set_minor_ticks(s.x, &ticks) == DVZ_OK);
        DvzAxisStyle style = s.x->style;
        style.show_minor_grid = true;
        style.show_minor_ticks = true;
        style.minor_grid_width = 3.0f;
        const uint8_t magenta[4] = {GP_MINOR.r, GP_MINOR.g, GP_MINOR.b, 255};
        dvz_memcpy(style.minor_grid_color, 4, magenta, 4);
        AT(dvz_axis_set_style(s.x, &style) == DVZ_OK);
        if (ordered)
            AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
        AT(_gp_render(
               suite, s.scene, s.figure,
               ordered ? "grid_paint_minor_ordered.png" : "grid_paint_minor_default.png", 1,
               &im) == 1);
        AT(GP_IS1(_gp_px(&im, s.panel, 4.25, 5), ordered ? GP_MINOR : GP_BAR, "minor in bar"));
        AT(GP_IS1(_gp_px(&im, s.panel, 3.9, 5), ordered ? GP_XGRID : GP_BAR, "major in bar"));
        AT(GP_IS1(_gp_px(&im, s.panel, 4.25, 9), GP_MINOR, "minor over major on face"));
        dvz_scene_destroy(s.scene);
    }

    // 5. A translucent visual attached at z-layers 0 and 2 (no bar): grid at 1 lies between the
    // two attachments, at 3 above both, by default below both. Three distinct exact values.
    const DvzColor tb = {0, 0, 255, 128};
    const DvzColor xo = {30, 160, 60, 255};
    for (uint32_t variant = 0; variant < 3; variant++)
    {
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        AT(_gp_axis_grid(s.x, xo, 5.0f));
        AT(dvz_visual_set_visible(s.bar, false) == DVZ_OK);
        DvzVisual* twice = _gp_rect(s.scene, 3, 3, 7, 7, tb);
        AT(_gp_attach(s.panel, twice, 0, 0));
        AT(_gp_attach(s.panel, twice, 2, 0));
        if (variant > 0)
            AT(dvz_axis_set_grid_paint(s.x, variant == 1 ? &z1 : &z3) == DVZ_OK);
        const char* twice_names[3] = {
            "grid_paint_twice_default.png", "grid_paint_twice_z1.png", "grid_paint_twice_z3.png"};
        AT(_gp_render(suite, s.scene, s.figure, twice_names[variant], 1, &im) == 1);
        const uint8_t* p = _gp_px(&im, s.panel, 4, 5);
        if (variant == 0)
        {
            AT(GP_IS(p, "grid below both attachments", GP_FACE, xo, tb, tb));
        }
        else if (variant == 1)
        {
            AT(GP_IS(p, "grid between attachments", GP_FACE, tb, xo, tb));
        }
        else
        {
            AT(GP_IS(p, "grid above both attachments", GP_FACE, tb, tb, xo));
        }
        dvz_scene_destroy(s.scene);
    }
    {
        const PoWork below = _gp_stack((DvzColor[]){GP_FACE, xo, tb, tb}, 4);
        const PoWork between = _gp_stack((DvzColor[]){GP_FACE, tb, xo, tb}, 4);
        AT(_po_distinct(false, &below, false, &between));
    }
    return 0;
}



/**
 * Pixel oracles of visibility, twins and extra-axis add order: a hidden grid draws nowhere and
 * comes back with its placement; a twin Y grid coinciding with the primary draws after it at
 * one z-layer; with twin X and twin Y, the axis added last draws last.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_gpu_axes(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GP_MAX_W * GP_MAX_H * 4];
    GpImage im = {.rgba = rgba};
    GpScene s = {0};
    const DvzGridPaintDesc z0 = _gp_ordered(0), z1 = _gp_ordered(1);

    // Hidden and shown again.
    AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
    AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
    AT(dvz_axis_set_grid(s.x, false) == DVZ_OK);
    int rc = _gp_render(suite, s.scene, s.figure, "grid_paint_hidden.png", 1, &im);
    if (rc == 0)
    {
        dvz_scene_destroy(s.scene);
        return 0;
    }
    AT(rc == 1);
    AT(GP_IS1(_gp_px(&im, s.panel, 4, 5), GP_BAR, "hidden grid, bar"));
    AT(GP_IS1(_gp_px(&im, s.panel, 4, 9), GP_FACE, "hidden grid, face"));
    AT(dvz_axis_set_grid(s.x, true) == DVZ_OK);
    AT(_gp_render(suite, s.scene, s.figure, "grid_paint_shown.png", 1, &im) == 1);
    AT(GP_IS1(_gp_px(&im, s.panel, 4, 5), GP_XGRID, "shown grid keeps placement"));
    dvz_scene_destroy(s.scene);

    // Twin Y grid over twin data and over the coinciding primary Y grid.
    for (uint32_t primary_high = 0; primary_high < 2; primary_high++)
    {
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        DvzAxis* twin = _gp_twin(s.panel, DVZ_DIM_Y, GP_TWIN_Y);
        ANN(twin);
        DvzVisual* twin_data = _gp_rect(s.scene, 3, 3, 7, 7, GP_TWIN_DATA);
        AT(_gp_attach(s.panel, twin_data, 0, 1));
        AT(dvz_axis_set_grid_paint(s.y, primary_high ? &z1 : &z0) == DVZ_OK);
        AT(dvz_axis_set_grid_paint(twin, &z0) == DVZ_OK);
        AT(_gp_render(
               suite, s.scene, s.figure,
               primary_high ? "grid_paint_twin_primary_high.png" : "grid_paint_twin_same.png", 1,
               &im) == 1);
        AT(GP_IS1(
            _gp_px(&im, s.panel, 5, 4), primary_high ? GP_YGRID : GP_TWIN_Y,
            primary_high ? "primary Y higher" : "twin after primary"));
        AT(GP_IS1(_gp_px(&im, s.panel, 5, 5), GP_TWIN_DATA, "twin data"));
        dvz_scene_destroy(s.scene);
    }

    // Twin X and twin Y, both orders of addition: the grid of the axis added last is on top
    // where all four grids cross.
    for (uint32_t y_first = 0; y_first < 2; y_first++)
    {
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        DvzAxis* t1 =
            _gp_twin(s.panel, y_first ? DVZ_DIM_Y : DVZ_DIM_X, y_first ? GP_TWIN_Y : GP_TWIN_X);
        DvzAxis* t2 =
            _gp_twin(s.panel, y_first ? DVZ_DIM_X : DVZ_DIM_Y, y_first ? GP_TWIN_X : GP_TWIN_Y);
        ANN(t1);
        ANN(t2);
        DvzAxis* axes[4] = {s.x, s.y, t1, t2};
        for (uint32_t i = 0; i < 4; i++)
            AT(dvz_axis_set_grid_paint(axes[i], &z0) == DVZ_OK);
        AT(_gp_render(
               suite, s.scene, s.figure,
               y_first ? "grid_paint_add_twin_y_first.png" : "grid_paint_add_twin_x_first.png", 1,
               &im) == 1);
        AT(GP_IS1(
            _gp_px(&im, s.panel, 4, 4), y_first ? GP_TWIN_X : GP_TWIN_Y,
            y_first ? "twin X added last" : "twin Y added last"));
        dvz_scene_destroy(s.scene);
    }
    return 0;
}



/**
 * The same order holds at DPR 2, after a live resize and after a domain change (navigation);
 * the plot rectangle, the tick labels outside the plot and the grid dashes on the face are
 * unchanged by the placement; a PHASED panel with a stored placement and a SOURCE panel with
 * the placement reset render byte-identical frames to the default.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_gpu_layout(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t a[GP_MAX_W * GP_MAX_H * 4], b[GP_MAX_W * GP_MAX_H * 4];
    GpImage ia = {.rgba = a}, ib = {.rgba = b};
    GpScene s = {0}, d = {0};
    const DvzGridPaintDesc z0 = _gp_ordered(0);

    // DPR 1 and 2, dashed X grid: the placement keeps the plot rectangle, the labels outside the
    // plot and the dash pattern on the face.
    for (uint32_t dpr = 1; dpr <= 2; dpr++)
    {
        GpImage* images[2] = {&ia, &ib};
        GpScene* scenes[2] = {&d, &s};
        DvzRect plots[2] = {0};
        for (uint32_t ordered = 0; ordered < 2; ordered++)
        {
            GpScene* c = scenes[ordered];
            AT(_gp_case(c, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
            DvzAxisStyle style = c->x->style;
            style.grid_dash = dvz_stroke_dash();
            style.grid_dash.count = 2;
            style.grid_dash.pattern_px[0] = 6.0f;
            style.grid_dash.pattern_px[1] = 4.0f;
            AT(dvz_axis_set_style(c->x, &style) == DVZ_OK);
            if (ordered)
                AT(dvz_axis_set_grid_paint(c->x, &z0) == DVZ_OK);
            const char* names[2][2] = {
                {"grid_paint_dpr1_default.png", "grid_paint_dpr1_ordered.png"},
                {"grid_paint_dpr2_default.png", "grid_paint_dpr2_ordered.png"}};
            int rc = _gp_render(
                suite, c->scene, c->figure, names[dpr - 1][ordered], (float)dpr, images[ordered]);
            if (rc == 0)
            {
                dvz_scene_destroy(c->scene);
                if (ordered)
                    dvz_scene_destroy(d.scene);
                return 0;
            }
            AT(rc == 1);
            AT(dvz_panel_plot_rect_px(c->panel, &plots[ordered]));
        }
        AT(memcmp(&plots[0], &plots[1], sizeof(DvzRect)) == 0);
        // The dashed line on the face, above the bar, is identical in both modes and dashed.
        uint32_t on = 0, off = 0, diff = 0;
        for (double yy = 7.6; yy < 9.9; yy += 0.02)
        {
            // Skip the crossing with the Y grid at 8, where the ORDERED X grid is on top.
            if (fabs(yy - 8.0) < 0.3)
                continue;
            const uint8_t* p = _gp_px(&ib, s.panel, 4, yy);
            const uint8_t* q = _gp_px(&ia, d.panel, 4, yy);
            diff += memcmp(p, q, 3) != 0;
            on += abs(p[2] - GP_XGRID.b) <= 3 && p[0] <= 3;
            off += abs(p[0] - GP_FACE.r) <= 3 && abs(p[2] - GP_FACE.b) <= 3;
        }
        log_info("grid paint dpr %u: dash on %u off %u diff %u", dpr, on, off, diff);
        AT(on > 10 && off > 10 && diff == 0);
        // Everything outside the plot rectangle (labels, ticks, spines, background) is identical.
        uint32_t outside_diff = 0;
        const double x0 = plots[0].x * dpr, y0 = plots[0].y * dpr;
        const double x1 = x0 + plots[0].width * dpr, y1 = y0 + plots[0].height * dpr;
        for (uint32_t py = 0; py < ia.h; py++)
            for (uint32_t px = 0; px < ia.w; px++)
                if (px + 2 < x0 || px > x1 + 2 || py + 2 < y0 || py > y1 + 2)
                    outside_diff +=
                        memcmp(&a[(py * ia.w + px) * 4], &b[(py * ib.w + px) * 4], 4) != 0;
        log_info("grid paint dpr %u: %u pixels differ outside the plot", dpr, outside_diff);
        AT(outside_diff == 0);
        // The order holds at this DPR: grid over the bar on the dash, bar by default.
        uint32_t over = 0;
        for (double yy = 3.2; yy < 6.8; yy += 0.02)
        {
            const uint8_t* p = _gp_px(&ib, s.panel, 4, yy);
            const uint8_t* q = _gp_px(&ia, d.panel, 4, yy);
            over += abs(p[2] - GP_XGRID.b) <= 3 && p[0] <= 3;
            AT(abs(q[0] - GP_BAR.r) <= 2 || abs(q[1] - GP_YGRID.g) <= 2 || q[1] >= 100);
        }
        AT(over > 10);
        dvz_scene_destroy(s.scene);
        dvz_scene_destroy(d.scene);
    }

    // Live resize and domain change on one app.
    AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
    AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
    DvzApp* app = dvz_app(s.scene);
    ANN(app);
    DvzView* view = dvz_view_offscreen(app, s.figure, GP_W, GP_H);
    ANN(view);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_resize(view, 480, 320) == DVZ_OK);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    ia.w = 480, ia.h = 320, ia.device = 1;
    AT(dvz_canvas_capture_rgba_into(dvz_view_canvas(view), 480, 320, a, (DvzSize)480 * 320 * 4) ==
       0);
    AT(GP_IS1(_gp_px(&ia, s.panel, 4, 5), GP_XGRID, "after resize, grid over bar"));
    AT(GP_IS1(_gp_px(&ia, s.panel, 5, 4), GP_BAR, "after resize, y grid under bar"));
    AT(dvz_panel_set_domain(s.panel, DVZ_DIM_X, 1.0, 11.0) == DVZ_OK);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_canvas_capture_rgba_into(dvz_view_canvas(view), 480, 320, a, (DvzSize)480 * 320 * 4) ==
       0);
    AT(GP_IS1(_gp_px(&ia, s.panel, 4, 5), GP_XGRID, "after domain change, grid over bar"));
    AT(GP_IS1(_gp_px(&ia, s.panel, 6, 5), GP_XGRID, "after domain change, moved line"));
    AT(GP_IS1(_gp_px(&ia, s.panel, 5, 5), GP_BAR, "after domain change, bar"));
    char path[TST_PATH_MAX] = {0};
    if (tst_tmp_path("grid_paint_resized.png", path, sizeof(path)) == 0 &&
        dvz_view_capture_png(view, path) == 0)
        log_info("grid paint capture: %s", path);
    dvz_app_destroy(app);
    dvz_scene_destroy(s.scene);

    // Byte-identical frames: PHASED with a stored placement, SOURCE with a reset placement.
    for (uint32_t source = 0; source < 2; source++)
    {
        const DvzPanelPaintOrder order =
            source ? DVZ_PANEL_PAINT_ORDER_SOURCE : DVZ_PANEL_PAINT_ORDER_PHASED;
        AT(_gp_case(&d, order, 1));
        AT(_gp_render(
               suite, d.scene, d.figure,
               source ? "grid_paint_control_source.png" : "grid_paint_control_phased.png", 1,
               &ia) == 1);
        AT(_gp_case(&s, order, 1));
        AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
        if (source)
            AT(dvz_axis_set_grid_paint(s.x, NULL) == DVZ_OK);
        AT(_gp_render(
               suite, s.scene, s.figure,
               source ? "grid_paint_reset_source.png" : "grid_paint_stored_phased.png", 1,
               &ib) == 1);
        AT(memcmp(a, b, (size_t)GP_W * GP_H * 4) == 0);
        dvz_scene_destroy(s.scene);
        dvz_scene_destroy(d.scene);
    }
    return 0;
}



/**
 * With 4x SOURCE MSAA, an ORDERED grid still draws over the bar while the slanted fill edges
 * keep multisample coverage (mixed edge pixels that single-sample rendering does not produce).
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_gpu_msaa(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GP_MAX_W * GP_MAX_H * 4];
    GpImage im = {.rgba = rgba};
    uint32_t mixed[2] = {0};
    for (uint32_t m = 0; m < 2; m++)
    {
        GpScene s = {0};
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, m ? 4 : 1));
        AT(dvz_visual_set_visible(s.bar, false) == DVZ_OK);
        // A slanted opaque quad: its edges cross pixels at fractional coverage.
        DvzVisual* quad = dvz_primitive(s.scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        const vec3 pos[6] = {{3.1f, 2.6f, 0}, {7.3f, 3.4f, 0}, {6.8f, 7.2f, 0},
                             {3.1f, 2.6f, 0}, {6.8f, 7.2f, 0}, {2.7f, 6.4f, 0}};
        const DvzColor colors[6] = {GP_BAR, GP_BAR, GP_BAR, GP_BAR, GP_BAR, GP_BAR};
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        AT(dvz_visual_set_data(quad, "position", pos, 6) == DVZ_OK);
        AT(dvz_visual_set_data(quad, "color", colors, 6) == DVZ_OK);
        AT(dvz_visual_set_material(quad, &material) == DVZ_OK);
        AT(_gp_attach(s.panel, quad, 0, 0));
        const DvzGridPaintDesc z0 = _gp_ordered(0);
        AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
        int rc = _gp_render(
            suite, s.scene, s.figure, m ? "grid_paint_msaa4.png" : "grid_paint_msaa1.png", 1, &im);
        if (rc == 0)
        {
            dvz_scene_destroy(s.scene);
            return 0;
        }
        AT(rc == 1);
        AT(GP_IS1(_gp_px(&im, s.panel, 4, 5), GP_XGRID, "msaa grid over fill"));
        AT(GP_IS1(_gp_px(&im, s.panel, 5, 5), GP_BAR, "msaa fill interior"));
        // Count fill-edge pixels strictly between the face and the fill, away from the grid
        // lines and outside the plot text.
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(s.panel, &plot));
        for (uint32_t py = (uint32_t)plot.y + 2; py + 2 < (uint32_t)(plot.y + plot.height); py++)
        {
            for (uint32_t px = (uint32_t)plot.x + 2; px + 2 < (uint32_t)(plot.x + plot.width);
                 px++)
            {
                double fig[2] = {px + 0.5, py + 0.5}, data[2] = {0};
                if (!dvz_panel_position_to_data(s.panel, DVZ_PANEL_COORD_FIGURE_PX, fig, data))
                    continue;
                const double fx = fabs(data[0] / 2.0 - round(data[0] / 2.0)) * 2.0;
                const double fy = fabs(data[1] / 2.0 - round(data[1] / 2.0)) * 2.0;
                if (fx < 0.35 || fy < 0.35)
                    continue;
                const uint8_t* p = &rgba[((size_t)py * GP_W + px) * 4];
                mixed[m] += p[1] > GP_BAR.g + 6 && p[1] < GP_FACE.g - 6 && p[0] > GP_BAR.r + 3 &&
                            p[0] < GP_FACE.r - 3;
            }
        }
        dvz_scene_destroy(s.scene);
    }
    log_info("grid paint msaa: mixed fill-edge pixels 1x %u, 4x %u", mixed[0], mixed[1]);
    AT(mixed[1] > 40 && mixed[1] > 8 * mixed[0]);
    return 0;
}



/**
 * Picking is unchanged with the grid above the data: a query on the grid over the bar names the
 * bar, as by default, and a query on the grid over the face misses in both modes.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_grid_paint_gpu_query(TstContext* suite, const TstCase* item)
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
    uint64_t hits[2] = {0}; // bar item hit in each mode
    for (uint32_t ordered = 0; ordered < 2; ordered++)
    {
        DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&config);
        ANN(runtime);
        GpScene s = {0};
        AT(_gp_case(&s, DVZ_PANEL_PAINT_ORDER_SOURCE, 1));
        dvz_visual_set_query_capabilities(s.bar, DVZ_QUERY_CAPABILITY_ITEM);
        if (ordered)
        {
            const DvzGridPaintDesc z0 = _gp_ordered(0);
            AT(dvz_axis_set_grid_paint(s.x, &z0) == DVZ_OK);
            AT(dvz_axis_set_grid_paint(s.y, &z0) == DVZ_OK);
        }
        _scene_prepare_axis_visuals(s.figure);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_glsl = true;
        const double points[2][2] = {{4, 4}, {4, 9}};
        for (uint32_t q = 0; q < 2; q++)
        {
            double data[2] = {points[q][0], points[q][1]}, px[2] = {0};
            AT(dvz_panel_data_to_position(s.panel, DVZ_PANEL_COORD_FIGURE_PX, data, px));
            DvzQueryRequest request = dvz_query_request();
            request.request_id = 700 + 2 * ordered + q;
            request.target = DVZ_SCENE_TARGET_ITEM;
            DvzQueryResult result = {0};
            AT(dvz_panel_query_px(s.panel, (float)px[0], (float)px[1], &request) == DVZ_OK);
            AT(dvz_figure_process_queries(s.figure, runtime, &caps) == 1);
            AT(dvz_scene_poll_query(s.scene, &result));
            log_info(
                "grid paint query %s on %s: status=%d hit=%d", ordered ? "ORDERED" : "default",
                q ? "grid over face" : "grid crossing over bar", (int)result.status,
                (int)result.hit);
            if (q == 0)
            {
                AT(result.status == DVZ_QUERY_STATUS_HIT && result.hit);
                AT(result.visual_id == _scene_visual_public_id(s.scene, s.bar));
                hits[ordered] = result.item_id;
            }
            else
            {
                AT(!result.hit);
            }
        }
        dvz_scene_destroy(s.scene);
        dvz_drp2_runtime_destroy(runtime);
    }
    AT(hits[0] == hits[1]);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}
#endif



/*************************************************************************************************/
/*  Entry point                                                                                  */
/*************************************************************************************************/

int test_scene_grid_paint(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("grid-paint");
    const char* tags = "scene";
    TST_CASE(test_grid_paint_api);
    TST_CASE(test_grid_paint_participation);
    TST_CASE(test_grid_paint_sequence);
    TST_CASE(test_grid_paint_default_identity);
    TST_CASE(test_grid_paint_msaa_plan);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[5] = {
        "test_grid_paint_gpu_order", "test_grid_paint_gpu_axes", "test_grid_paint_gpu_layout",
        "test_grid_paint_gpu_msaa", "test_grid_paint_gpu_query"};
    TstFunction gpu_fns[5] = {
        test_grid_paint_gpu_order, test_grid_paint_gpu_axes, test_grid_paint_gpu_layout,
        test_grid_paint_gpu_msaa, test_grid_paint_gpu_query};
    for (uint32_t i = 0; i < 5; i++)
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
