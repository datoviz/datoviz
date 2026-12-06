/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/* This example mixes opaque, masked and translucent scientific 3D content in one arcball panel.
 *
 * What to look for: lit analytic spheres mark "sites" and two stroked 3D paths trace
 * "trajectories" between them. Three translucent lit ellipsoid regions and a translucent point
 * cloud use weighted order-independent transparency, so their colors blend without sorting. Two
 * textured data-space planes show slices: the floor slice uses an alpha mask with a cutoff, so
 * only the inside of the procedural region is drawn and it hides what lies below; the back slice
 * is translucent. Hover a site or a region to enlarge it and click to toggle its selection tint;
 * the query returns the frontmost covered surface, so a site in front of a region wins.
 *
 * Scenario: features_scientific_3d_mix
 * Style: features, graphite_cyan, 1280x720 window target
 *
 * Build:  just example-c features/scientific_3d_mix
 * Run:    ./build/examples/c/features/scientific_3d_mix --live
 * Smoke:  ./build/examples/c/features/scientific_3d_mix --png
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "_alloc.h"
#include "datoviz/geom.h"
#include "datoviz/scene.h"
#include "example_common.h"
#include "example_controller_preview.h"
#include "example_style.h"
#include "runner/scenario_runner.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define WIDTH          EXAMPLE_WINDOW_WIDTH
#define HEIGHT         EXAMPLE_WINDOW_HEIGHT
#define SITE_COUNT     16u
#define PATH_POINTS    96u
#define REGION_COUNT   3u
#define CLOUD_COUNT    720u
#define SLICE_SIZE     128u
#define QUERY_HOVER_ID 31u
#define QUERY_CLICK_ID 32u

static const float TAU = 6.28318530718f;

DvzScenarioSpec dvz_example_scientific_3d_mix_scenario(void);



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct Mix3DState
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzArcball* arcball;
    DvzSelection* selection;
    DvzHover* hover;
    DvzId sites_id;
    DvzId regions_id;
    DvzQueryResult latest_hover;
    bool has_hover;
    bool cursor_valid;
} Mix3DState;



/*************************************************************************************************/
/*  Data helpers                                                                                 */
/*************************************************************************************************/

/**
 * Return a color with a replaced alpha channel.
 *
 * @param role style color role
 * @param alpha alpha channel
 * @return color
 */
static DvzColor _role_color(ExampleStyleColorRole role, uint8_t alpha)
{
    DvzColor color = example_graphite_cyan_color(role);
    color.a = alpha;
    return color;
}


/**
 * Map a scalar in [0, 1] to a dark-blue, teal, amber ramp.
 *
 * @param s scalar value
 * @param alpha alpha channel
 * @param out output RGBA8 pixel
 */
static void _ramp(float s, uint8_t alpha, uint8_t out[4])
{
    const float stops[3][3] = {{28, 52, 128}, {40, 178, 170}, {250, 214, 92}};
    s = fminf(fmaxf(s, 0.0f), 1.0f) * 2.0f;
    const uint32_t i = s >= 1.0f ? 1u : 0u;
    const float t = s - (float)i;
    for (uint32_t c = 0; c < 3; c++)
        out[c] = (uint8_t)(stops[i][c] + t * (stops[i + 1][c] - stops[i][c]));
    out[3] = alpha;
}


/**
 * Fill the masked floor slice: a lobed region with a soft alpha edge and transparent outside.
 *
 * @param pixels output RGBA8 pixels, row 0 at the far edge
 */
static void _fill_mask_slice(uint8_t* pixels)
{
    for (uint32_t row = 0; row < SLICE_SIZE; row++)
    {
        for (uint32_t col = 0; col < SLICE_SIZE; col++)
        {
            const float x = 2.0f * ((float)col + 0.5f) / SLICE_SIZE - 1.0f;
            const float y = 2.0f * ((float)row + 0.5f) / SLICE_SIZE - 1.0f;
            const float r = sqrtf(x * x + y * y);
            const float edge = 0.74f + 0.14f * sinf(5.0f * atan2f(y, x));
            const float a = fminf(fmaxf((edge - r) / 0.10f + 0.5f, 0.0f), 1.0f);
            const float s = 0.5f + 0.5f * sinf(5.0f * x + 1.0f) * cosf(4.0f * y);
            _ramp(s, (uint8_t)(255.0f * a), &pixels[4u * (row * SLICE_SIZE + col)]);
        }
    }
}


/**
 * Fill the translucent back slice: two Gaussian bumps with value-dependent alpha.
 *
 * @param pixels output RGBA8 pixels, row 0 at the top edge
 */
static void _fill_wboit_slice(uint8_t* pixels)
{
    for (uint32_t row = 0; row < SLICE_SIZE; row++)
    {
        for (uint32_t col = 0; col < SLICE_SIZE; col++)
        {
            const float x = 2.0f * ((float)col + 0.5f) / SLICE_SIZE - 1.0f;
            const float y = 2.0f * ((float)row + 0.5f) / SLICE_SIZE - 1.0f;
            const float b0 =
                expf(-((x + 0.35f) * (x + 0.35f) + (y + 0.20f) * (y + 0.20f)) / 0.10f);
            const float b1 =
                expf(-((x - 0.45f) * (x - 0.45f) + (y - 0.30f) * (y - 0.30f)) / 0.06f);
            const float s = fminf(b0 + 0.85f * b1, 1.0f);
            _ramp(s, (uint8_t)(40.0f + 150.0f * s), &pixels[4u * (row * SLICE_SIZE + col)]);
        }
    }
}



/*************************************************************************************************/
/*  Visual helpers                                                                               */
/*************************************************************************************************/

/**
 * Add the opaque lit site spheres.
 *
 * @param scene scene owning the visual
 * @param panel panel receiving the visual
 * @return the visual, or NULL on failure
 */
static DvzVisual* _add_sites(DvzScene* scene, DvzPanel* panel)
{
    const ExampleStyleColorRole palette[3] = {
        EXAMPLE_STYLE_COLOR_ACCENT_PRIMARY,
        EXAMPLE_STYLE_COLOR_ERROR,
        EXAMPLE_STYLE_COLOR_TEXT,
    };
    vec3 positions[SITE_COUNT] = {0};
    float radii[SITE_COUNT] = {0};
    DvzColor colors[SITE_COUNT] = {0};
    for (uint32_t i = 0; i < SITE_COUNT; i++)
    {
        const float a = TAU * (float)i / (float)SITE_COUNT;
        const float r = 0.66f + 0.14f * sinf(3.0f * a);
        positions[i][0] = r * cosf(a);
        positions[i][1] = 0.32f * sinf(2.0f * a) + 0.06f;
        positions[i][2] = r * sinf(a);
        radii[i] = 0.06f + 0.025f * (1.0f + sinf(5.0f * a));
        colors[i] = _role_color(palette[i % 3u], 255);
    }

    DvzVisual* visual = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    if (visual == NULL)
        return NULL;
    dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
    DvzMaterialDesc material = example_default_standard_material_desc();
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = SITE_COUNT},
        {.attr_name = "radius", .data = radii, .item_count = SITE_COUNT},
        {.attr_name = "color", .data = colors, .item_count = SITE_COUNT},
    };
    if (dvz_sphere_set_mode(visual, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) != 0 ||
        dvz_visual_set_material(visual, &material) != 0 ||
        dvz_visual_set_data_many(visual, updates, 3) != 0 ||
        dvz_panel_add_visual(panel, visual, NULL) != 0)
        return NULL;
    return visual;
}


/**
 * Add two opaque stroked 3D trajectories.
 *
 * @param scene scene owning the visual
 * @param panel panel receiving the visual
 * @return true on success
 */
static bool _add_trajectories(DvzScene* scene, DvzPanel* panel)
{
    const uint32_t count = 2u * PATH_POINTS;
    vec3 positions[2u * PATH_POINTS] = {0};
    DvzColor colors[2u * PATH_POINTS] = {0};
    float widths[2u * PATH_POINTS] = {0};
    for (uint32_t i = 0; i < PATH_POINTS; i++)
    {
        const float t = (float)i / (float)(PATH_POINTS - 1u);
        // Rising helix that shrinks toward the top.
        const float a = TAU * 1.5f * t;
        const float r = 0.92f - 0.30f * t;
        positions[i][0] = r * cosf(a);
        positions[i][1] = -0.55f + 1.15f * t;
        positions[i][2] = r * sinf(a);
        colors[i] = _role_color(EXAMPLE_STYLE_COLOR_WARNING, 255);
        widths[i] = 4.0f;

        // Lissajous loop through the region cluster.
        const uint32_t j = PATH_POINTS + i;
        positions[j][0] = 0.70f * sinf(TAU * t + 0.4f);
        positions[j][1] = 0.40f * sinf(2.0f * TAU * t);
        positions[j][2] = 0.70f * cosf(TAU * t);
        colors[j] = _role_color(EXAMPLE_STYLE_COLOR_ACCENT_SECONDARY, 255);
        widths[j] = 3.0f;
    }
    const uint32_t lengths[2] = {PATH_POINTS, PATH_POINTS};

    DvzVisual* visual = dvz_path(scene, 0);
    if (visual == NULL)
        return false;
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = count},
        {.attr_name = "color", .data = colors, .item_count = count},
        {.attr_name = "stroke_width_px", .data = widths, .item_count = count},
    };
    return dvz_visual_set_data_many(visual, updates, 3) == 0 &&
           dvz_path_set_subpaths(visual, 2, lengths) == 0 &&
           dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_ROUND) == 0 &&
           dvz_path_set_join(visual, DVZ_PATH_JOIN_ROUND, 4.0f) == 0 &&
           dvz_panel_add_visual(panel, visual, NULL) == 0;
}


/**
 * Add three translucent lit ellipsoid regions as instances of one WBOIT mesh.
 *
 * @param scene scene owning the visual
 * @param panel panel receiving the visual
 * @return the visual, or NULL on failure
 */
static DvzVisual* _add_regions(DvzScene* scene, DvzPanel* panel)
{
    DvzGeometrySphereDesc desc = dvz_geometry_sphere_desc();
    desc.radius = 1.0;
    desc.rings = 24;
    desc.sectors = 48;
    desc.color = _role_color(EXAMPLE_STYLE_COLOR_ACCENT_SECONDARY, 96);
    DvzGeometry* geometry = dvz_geometry_sphere(&desc);
    if (geometry == NULL)
        return NULL;

    DvzVisual* visual = dvz_mesh(scene, 0);
    int rc = visual != NULL ? dvz_mesh_set_geometry(visual, geometry) : -1;
    dvz_geometry_destroy(geometry);
    if (rc != 0)
        return NULL;

    // Column-major affine transforms: axis scales on the diagonal, translation in 12..14.
    const float shapes[REGION_COUNT][6] = {
        {-0.34f, +0.08f, +0.06f, 0.40f, 0.28f, 0.32f},
        {+0.38f, -0.06f, -0.22f, 0.28f, 0.36f, 0.26f},
        {+0.06f, +0.34f, +0.40f, 0.26f, 0.20f, 0.28f},
    };
    float transforms[REGION_COUNT][16] = {{0}};
    for (uint32_t i = 0; i < REGION_COUNT; i++)
    {
        transforms[i][0] = shapes[i][3];
        transforms[i][5] = shapes[i][4];
        transforms[i][10] = shapes[i][5];
        transforms[i][12] = shapes[i][0];
        transforms[i][13] = shapes[i][1];
        transforms[i][14] = shapes[i][2];
        transforms[i][15] = 1.0f;
    }

    // A weak rim keeps the region color readable through the translucent surfaces.
    DvzMaterialDesc material = example_default_standard_material_desc();
    material.standard.rim_strength = 0.08f;
    material.alpha_mode = DVZ_ALPHA_WBOIT;
    dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
    if (dvz_visual_set_data(visual, "instance_transform", transforms, REGION_COUNT) != 0 ||
        dvz_visual_set_material(visual, &material) != 0 ||
        dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_WBOIT) != 0 ||
        dvz_panel_add_visual(panel, visual, NULL) != 0)
        return NULL;
    return visual;
}


/**
 * Add a translucent point cloud with weighted order-independent transparency.
 *
 * @param scene scene owning the visual
 * @param panel panel receiving the visual
 * @return true on success
 */
static bool _add_cloud(DvzScene* scene, DvzPanel* panel)
{
    vec3* positions = (vec3*)dvz_calloc(CLOUD_COUNT, sizeof(vec3));
    DvzColor* colors = (DvzColor*)dvz_calloc(CLOUD_COUNT, sizeof(DvzColor));
    float* sizes = (float*)dvz_calloc(CLOUD_COUNT, sizeof(float));
    bool ok = false;
    if (positions == NULL || colors == NULL || sizes == NULL)
        goto cleanup;

    // Golden-angle shell samples with deterministic radial jitter.
    for (uint32_t i = 0; i < CLOUD_COUNT; i++)
    {
        const float y = 1.0f - 2.0f * ((float)i + 0.5f) / (float)CLOUD_COUNT;
        const float ring = sqrtf(fmaxf(1.0f - y * y, 0.0f));
        const float phi = 2.39996323f * (float)i;
        const float jitter = fmodf(0.6180339887f * (float)i, 1.0f);
        const float rad = 0.55f + 0.45f * jitter;
        positions[i][0] = rad * ring * cosf(phi);
        positions[i][1] = 0.80f * rad * y;
        positions[i][2] = rad * ring * sinf(phi);
        colors[i] = _role_color(EXAMPLE_STYLE_COLOR_ACCENT_PRIMARY, 110);
        sizes[i] = 5.0f;
    }

    DvzVisual* visual = dvz_point(scene, 0);
    if (visual == NULL)
        goto cleanup;
    DvzPointStyleDesc style = dvz_point_style_desc();
    style.aspect = DVZ_SHAPE_ASPECT_FILLED;
    style.stroke_width_px = 0.0f;
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = CLOUD_COUNT},
        {.attr_name = "color", .data = colors, .item_count = CLOUD_COUNT},
        {.attr_name = "diameter_px", .data = sizes, .item_count = CLOUD_COUNT},
    };
    ok = dvz_visual_set_data_many(visual, updates, 3) == 0 &&
         dvz_point_set_style(visual, &style) == 0 &&
         dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_WBOIT) == 0 &&
         dvz_panel_add_visual(panel, visual, NULL) == 0;

cleanup:
    dvz_free(sizes);
    dvz_free(colors);
    dvz_free(positions);
    return ok;
}


/**
 * Add one textured data-space plane (two triangles, normals, unlit material).
 *
 * @param scene scene owning the visual
 * @param panel panel receiving the visual
 * @param corners top-left, bottom-left, top-right, bottom-right corners; row 0 is the top edge
 * @param normal plane normal
 * @param pixels RGBA8 texture pixels of size SLICE_SIZE x SLICE_SIZE
 * @param mode alpha mode
 * @return true on success
 */
static bool _add_slice(
    DvzScene* scene, DvzPanel* panel, const vec3 corners[4], const vec3 normal,
    const uint8_t* pixels, DvzAlphaMode mode)
{
    const vec2 corner_uv[4] = {{0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    const uint32_t order[6] = {0, 1, 2, 2, 1, 3};
    vec3 positions[6] = {0};
    vec3 normals[6] = {0};
    vec2 texcoords[6] = {0};
    DvzColor colors[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
    {
        dvz_memcpy(positions[i], sizeof(vec3), corners[order[i]], sizeof(vec3));
        dvz_memcpy(normals[i], sizeof(vec3), normal, sizeof(vec3));
        dvz_memcpy(texcoords[i], sizeof(vec2), corner_uv[order[i]], sizeof(vec2));
        colors[i] = (DvzColor){255, 255, 255, 255};
    }

    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    field_desc.width = SLICE_SIZE;
    field_desc.height = SLICE_SIZE;
    DvzSampledField* field = dvz_sampled_field(scene, &field_desc);
    if (field == NULL)
        return false;
    DvzFieldDataView view = dvz_field_data_view();
    view.data = pixels;
    view.bytes_per_row = SLICE_SIZE * 4u;
    view.rows_per_image = SLICE_SIZE;
    if (dvz_sampled_field_set_data(field, &view) != DVZ_OK)
        return false;

    DvzVisual* visual = dvz_mesh(scene, 0);
    if (visual == NULL)
        return false;
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    DvzFieldSamplingDesc sampling = dvz_field_sampling_desc();
    sampling.min_filter = DVZ_FIELD_FILTER_LINEAR;
    sampling.mag_filter = DVZ_FIELD_FILTER_LINEAR;
    if (dvz_visual_set_data(visual, "position", positions, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "color", colors, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "normal", normals, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "texcoords", texcoords, 6) != DVZ_OK ||
        dvz_visual_set_field(visual, "texture", field) != DVZ_OK ||
        dvz_visual_set_field_sampling(visual, "texture", &sampling) != DVZ_OK ||
        dvz_visual_set_material(visual, &material) != DVZ_OK ||
        dvz_visual_set_alpha_mode(visual, mode) != DVZ_OK)
        return false;
    if (mode == DVZ_ALPHA_MASK && dvz_visual_set_alpha_cutoff(visual, 0.5f) != DVZ_OK)
        return false;
    return dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK;
}


/**
 * Add the masked floor slice and the translucent back slice.
 *
 * @param scene scene owning the visuals
 * @param panel panel receiving the visuals
 * @return true on success
 */
static bool _add_slices(DvzScene* scene, DvzPanel* panel)
{
    uint8_t* pixels = (uint8_t*)dvz_calloc(SLICE_SIZE * SLICE_SIZE * 4u, 1);
    if (pixels == NULL)
        return false;

    // Floor slice at y = -0.72; the far edge (-z) is texture row 0.
    const vec3 floor_corners[4] = {
        {-1.0f, -0.72f, -1.0f},
        {-1.0f, -0.72f, +1.0f},
        {+1.0f, -0.72f, -1.0f},
        {+1.0f, -0.72f, +1.0f}};
    _fill_mask_slice(pixels);
    bool ok =
        _add_slice(scene, panel, floor_corners, (vec3){0.0f, 1.0f, 0.0f}, pixels, DVZ_ALPHA_MASK);

    // Back slice at z = -0.95; the top edge (+y) is texture row 0.
    const vec3 back_corners[4] = {
        {-1.0f, +0.85f, -0.95f},
        {-1.0f, -0.72f, -0.95f},
        {+1.0f, +0.85f, -0.95f},
        {+1.0f, -0.72f, -0.95f}};
    _fill_wboit_slice(pixels);
    ok = ok &&
         _add_slice(scene, panel, back_corners, (vec3){0.0f, 0.0f, 1.0f}, pixels, DVZ_ALPHA_WBOIT);
    dvz_free(pixels);
    return ok;
}


/**
 * Add the panel label naming the scene elements.
 *
 * @param panel panel receiving the label
 * @return true on success
 */
static bool _add_label(DvzPanel* panel)
{
    DvzLabelDesc desc = dvz_label_desc();
    desc.text =
        "Sites, trajectories, translucent regions and cloud, masked and translucent slices";
    DvzTextStyle style = example_graphite_cyan_text_style(EXAMPLE_STYLE_TEXT_PANEL_LABEL);
    style.renderer = DVZ_TEXT_RENDERER_MSDF_ATLAS;
    DvzTextPlacement placement = dvz_text_placement();
    placement.mode = DVZ_TEXT_PLACEMENT_SCREEN;
    placement.anchor = DVZ_SCENE_ANCHOR_PANEL_TOP_LEFT;
    placement.position[0] = EXAMPLE_PANEL_LABEL_X_PX;
    placement.position[1] = EXAMPLE_PANEL_LABEL_Y_PX;
    placement.text_anchor[0] = 0.0f;
    placement.text_anchor[1] = 0.0f;
    placement.has_text_anchor = true;
    DvzAnnotation* annotation = dvz_annotation_label(panel, &desc);
    return annotation != NULL && dvz_annotation_set_style(annotation, &style) == 0 &&
           dvz_annotation_set_placement(annotation, &placement) == 0;
}



/*************************************************************************************************/
/*  Query callbacks                                                                              */
/*************************************************************************************************/

/**
 * Return whether a query hit a selectable site sphere or region instance.
 *
 * @param state scenario state
 * @param query query result
 * @return true for a site or region item hit
 */
static bool _is_item_hit(const Mix3DState* state, const DvzQueryResult* query)
{
    if (query->status != DVZ_QUERY_STATUS_HIT || !query->hit ||
        query->resolved_target != DVZ_SCENE_TARGET_ITEM)
        return false;
    if (query->visual_id == state->sites_id)
        return query->resolved_id < SITE_COUNT;
    if (query->visual_id == state->regions_id)
        return query->resolved_id < REGION_COUNT;
    return false;
}


/**
 * Return a short name for the hit item kind.
 *
 * @param state scenario state
 * @param query item hit
 * @return "site" or "region"
 */
static const char* _item_name(const Mix3DState* state, const DvzQueryResult* query)
{
    return query->visual_id == state->sites_id ? "site" : "region";
}


/**
 * Queue hover and click queries from panel-local pointer events.
 *
 * @param state scenario state
 * @param event portable pointer event
 */
static void _on_pointer(Mix3DState* state, const DvzScenarioPointerEvent* event)
{
    if (event->type != DVZ_SCENARIO_POINTER_MOVE && event->type != DVZ_SCENARIO_POINTER_CLICK)
        return;
    const bool click =
        event->type == DVZ_SCENARIO_POINTER_CLICK && event->button == DVZ_POINTER_BUTTON_LEFT;
    if (event->type == DVZ_SCENARIO_POINTER_CLICK && !click)
        return;

    double pos[2] = {0};
    state->cursor_valid = dvz_panel_transform_point(
        state->panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX,
        (const double[2]){event->x, event->y}, pos);
    if (!state->cursor_valid)
    {
        if (state->has_hover)
            dvz_hover_clear(state->hover);
        state->has_hover = false;
        if (click)
            dvz_selection_clear(state->selection);
        return;
    }

    DvzQueryRequest request = dvz_query_request();
    request.target = DVZ_SCENE_TARGET_ITEM;
    request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
    request.request_id = click ? QUERY_CLICK_ID : QUERY_HOVER_ID;
    if (dvz_panel_query_px(state->panel, pos[0], pos[1], &request) != 0)
        fprintf(stderr, "dvz_panel_query_px() failed\n");
}


/**
 * Apply one hover query result.
 *
 * @param state scenario state
 * @param query query result
 */
static void _on_hover(Mix3DState* state, const DvzQueryResult* query)
{
    if (!state->cursor_valid)
        return;
    if (!_is_item_hit(state, query))
    {
        if (state->has_hover)
            dvz_hover_clear(state->hover);
        state->has_hover = false;
        return;
    }
    const bool same = state->has_hover && state->latest_hover.visual_id == query->visual_id &&
                      state->latest_hover.resolved_id == query->resolved_id;
    if (!same)
    {
        if (dvz_hover_apply_query(state->hover, query) != 0)
            fprintf(stderr, "dvz_hover_apply_query() failed\n");
        fprintf(stdout, "hover %s id=%" PRIu64 "\n", _item_name(state, query), query->resolved_id);
    }
    state->has_hover = true;
    state->latest_hover = *query;
}


/**
 * Consume query results: clicks toggle selection, hovers enlarge the frontmost item.
 *
 * @param ctx scenario context
 * @param user scenario state
 */
static void _scenario_post_frame(DvzScenarioContext* ctx, void* user)
{
    (void)ctx;
    Mix3DState* state = (Mix3DState*)user;
    if (state == NULL)
        return;
    DvzQueryResult query = {0};
    while (dvz_scene_poll_query(state->scene, &query))
    {
        if (query.request_id == QUERY_HOVER_ID)
        {
            _on_hover(state, &query);
        }
        else if (query.request_id == QUERY_CLICK_ID)
        {
            if (!_is_item_hit(state, &query))
            {
                dvz_selection_clear(state->selection);
                continue;
            }
            if (dvz_selection_apply_query(state->selection, &query) != 0)
                fprintf(stderr, "dvz_selection_apply_query() failed\n");
            fprintf(
                stdout, "toggle %s id=%" PRIu64 "\n", _item_name(state, &query),
                query.resolved_id);
        }
    }
}


/**
 * Handle portable scenario events.
 *
 * @param ctx scenario context
 * @param event portable event
 * @param user scenario state
 */
static void _scenario_event(DvzScenarioContext* ctx, const DvzScenarioEvent* event, void* user)
{
    (void)ctx;
    if (event == NULL || user == NULL)
        return;
    if (event->kind == DVZ_SCENARIO_EVENT_POINTER)
        _on_pointer((Mix3DState*)user, &event->content.pointer);
}



/*************************************************************************************************/
/*  Scenario callbacks                                                                           */
/*************************************************************************************************/

/**
 * Create the hover and selection item-state objects.
 *
 * @param state scenario state
 * @return true on success
 */
static bool _add_interaction(Mix3DState* state)
{
    state->selection = dvz_selection(
        state->scene, &(DvzSelectionDesc){
                          DVZ_STRUCT_INIT_FIELDS(DvzSelectionDesc),
                          .mode = DVZ_SELECT_TOGGLE,
                          .target = DVZ_SCENE_TARGET_ITEM,
                      });
    if (state->selection == NULL)
        return false;
    DvzSelectionVisualStyle selection_style = dvz_selection_visual_style();
    selection_style.selected_visual_flags = DVZ_ITEM_STATE_VISUAL_TINT;
    selection_style.selected_tint = example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_WARNING);
    selection_style.selected_tint_mix = 1.0f;
    selection_style.unselected_visual_flags = DVZ_ITEM_STATE_VISUAL_NONE;
    if (dvz_selection_set_visual_style(state->selection, &selection_style) != 0)
        return false;

    state->hover = dvz_hover(
        state->scene, &(DvzHoverDesc){
                          DVZ_STRUCT_INIT_FIELDS(DvzHoverDesc),
                          .target = DVZ_SCENE_TARGET_ITEM,
                          .hit_policy = DVZ_QUERY_HIT_FRONTMOST,
                      });
    if (state->hover == NULL)
        return false;
    DvzItemStateVisualStyle hover_style = dvz_item_state_visual_style();
    hover_style.visual_flags = DVZ_ITEM_STATE_VISUAL_SCALE;
    hover_style.scale = 1.25f;
    return dvz_hover_set_visual_style(state->hover, &hover_style) == 0;
}


/**
 * Initialize the scientific 3D mix scenario.
 *
 * @param ctx scenario context
 * @param out_user scenario state output
 * @return true on success
 */
static bool _scenario_init(DvzScenarioContext* ctx, void** out_user)
{
    if (ctx == NULL)
        return false;
    if (out_user != NULL)
        *out_user = NULL;

    Mix3DState* state = (Mix3DState*)dvz_calloc(1, sizeof(*state));
    if (state == NULL)
        return false;
    if (out_user != NULL)
        *out_user = state;
    state->scene = ctx->scene;

    ctx->figure = dvz_figure(ctx->scene, ctx->width, ctx->height, 0);
    if (ctx->figure == NULL)
        return false;
    state->panel = dvz_panel_full(ctx->figure);
    if (state->panel == NULL)
        return false;
    example_graphite_cyan_set_panel_background(state->panel);
    if (example_set_default_3d_camera(state->panel, 0.82f) == NULL || !_add_label(state->panel))
        return false;

    DvzVisual* sites = _add_sites(ctx->scene, state->panel);
    DvzVisual* regions = sites != NULL ? _add_regions(ctx->scene, state->panel) : NULL;
    if (sites == NULL || regions == NULL || !_add_trajectories(ctx->scene, state->panel) ||
        !_add_cloud(ctx->scene, state->panel) || !_add_slices(ctx->scene, state->panel) ||
        !_add_interaction(state))
        return false;
    state->sites_id = dvz_visual_id(sites);
    state->regions_id = dvz_visual_id(regions);

    DvzController* controller = dvz_arcball(ctx->scene, NULL);
    if (controller == NULL)
        return false;
    if (dvz_scenario_bind_controller(ctx, state->panel, controller, DVZ_DIM_MASK_XYZ) != 0)
        return false;
    state->arcball = dvz_controller_arcball(controller);
    if (state->arcball == NULL)
        return false;
    dvz_arcball_set(state->arcball, (vec3){-0.10f, -0.30f, 0.0f});
    return true;
}


/**
 * Rotate the arcball in deterministic preview mode.
 *
 * @param ctx scenario context
 * @param user scenario state
 */
static void _scenario_frame(DvzScenarioContext* ctx, void* user)
{
    Mix3DState* state = (Mix3DState*)user;
    if (ctx == NULL || !ctx->preview_mode || state == NULL)
        return;
    ExamplePreviewArcballDesc desc = example_preview_arcball_cube_desc();
    example_preview_arcball(
        state->arcball, ctx->preview_frame_index, ctx->preview_frame_count, &desc);
}


/**
 * Destroy the scenario state.
 *
 * @param ctx scenario context
 * @param user scenario state
 */
static void _scenario_destroy(DvzScenarioContext* ctx, void* user)
{
    (void)ctx;
    dvz_free(user);
}


/**
 * Return the scientific 3D mix scenario specification.
 *
 * @return scenario specification
 */
DvzScenarioSpec dvz_example_scientific_3d_mix_scenario(void)
{
    return (DvzScenarioSpec){
        .id = "features_scientific_3d_mix",
        .title = "Scientific 3D Mix",
        .width = WIDTH,
        .height = HEIGHT,
        .fps = 60.0,
        .requirements = DVZ_SCENARIO_REQ_POINT_VISUAL | DVZ_SCENARIO_REQ_MESH_VISUAL |
                        DVZ_SCENARIO_REQ_QUERY_READBACK | DVZ_SCENARIO_REQ_CONTROLLER |
                        DVZ_SCENARIO_REQ_ARCBALL | DVZ_SCENARIO_REQ_FRAME_CALLBACKS,
        .init = _scenario_init,
        .event = _scenario_event,
        .frame = _scenario_frame,
        .post_frame = _scenario_post_frame,
        .destroy = _scenario_destroy,
    };
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

#ifndef DVZ_EXAMPLE_NO_MAIN
/**
 * Run the scientific 3D mix example through the native scenario runner.
 *
 * @param argc command-line argument count
 * @param argv command-line argument vector
 * @return process exit code
 */
int main(int argc, char** argv)
{
    DvzScenarioSpec spec = dvz_example_scientific_3d_mix_scenario();
    return dvz_scenario_run_native_cli(&spec, argc, argv) == 0 ? 0 : 1;
}
#endif
