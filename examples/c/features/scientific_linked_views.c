/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/* This example links a 3D view of scattered sites with a 2D view of one slice through them.
 *
 * What to look for: the left panel shows lit analytic spheres ("sites") scattered in a cube and
 * one opaque textured plane at the slice height. The plane uses an alpha mask, so only the lobed
 * region is drawn and it hides the sites below it. The right panel shows the same texture as a 2D
 * image, with every site projected onto the slice as a point whose size grows as the site gets
 * closer to the slice. Sites above the slice are cyan and sites below are pink. Hover or click a
 * site in either panel: both visuals share link keys on one link channel, so the hover and
 * selection state of a site appears in both panels at once.
 *
 * Scenario: features_scientific_linked_views
 * Style: features, graphite_cyan, 1280x720 window target
 *
 * Build:  just example-c features/scientific_linked_views
 * Run:    ./build/examples/c/features/scientific_linked_views --live
 * Smoke:  ./build/examples/c/features/scientific_linked_views --png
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
#define SITE_COUNT     40u
#define SLICE_SIZE     160u
#define SLICE_Y        0.0f
#define QUERY_HOVER_ID 41u
#define QUERY_CLICK_ID 42u

DvzScenarioSpec dvz_example_scientific_linked_views_scenario(void);



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct LinkedViewsState
{
    DvzScene* scene;
    DvzPanel* panels[2]; // 0: 3D view, 1: 2D slice view
    DvzArcball* arcball;
    DvzSelection* selection;
    DvzHover* hover;
    DvzId visual_ids[2]; // site spheres, projected site points
    vec3 sites[SITE_COUNT];
    bool has_hover;
    uint64_t hover_key;
} LinkedViewsState;



/*************************************************************************************************/
/*  Data helpers                                                                                 */
/*************************************************************************************************/

/**
 * Fill deterministic pseudo-random site positions in [-0.85, 0.85]^3.
 *
 * A 32-bit linear congruential generator keeps the sites identical across platforms.
 *
 * @param sites output site positions
 */
static void _fill_sites(vec3 sites[SITE_COUNT])
{
    uint32_t seed = 20261206u;
    for (uint32_t i = 0; i < SITE_COUNT; i++)
    {
        for (uint32_t k = 0; k < 3; k++)
        {
            seed = 1664525u * seed + 1013904223u;
            sites[i][k] = 0.85f * (2.0f * (float)(seed >> 8) / 16777216.0f - 1.0f);
        }
    }
}


/**
 * Fill the slice texture: site density on a muted background inside a lobed mask region.
 *
 * Texture row 0 is the far edge of the plane (z = -1), shown at the top of the 2D image.
 *
 * @param sites site positions
 * @param pixels output RGBA8 pixels
 */
static void _fill_slice(vec3 sites[SITE_COUNT], uint8_t* pixels)
{
    const float stops[3][3] = {{18, 26, 44}, {52, 96, 142}, {214, 228, 240}};
    for (uint32_t row = 0; row < SLICE_SIZE; row++)
    {
        for (uint32_t col = 0; col < SLICE_SIZE; col++)
        {
            const float x = 2.0f * ((float)col + 0.5f) / SLICE_SIZE - 1.0f;
            const float z = 2.0f * ((float)row + 0.5f) / SLICE_SIZE - 1.0f;
            float s = 0.22f + 0.10f * sinf(6.0f * x) * cosf(5.0f * z);
            for (uint32_t i = 0; i < SITE_COUNT; i++)
            {
                // Sites close to the slice leave a bright footprint.
                const float dy = sites[i][1] - SLICE_Y;
                const float dx = x - sites[i][0];
                const float dz = z - sites[i][2];
                s += 0.9f * expf(-dy * dy / 0.03f) * expf(-(dx * dx + dz * dz) / 0.010f);
            }
            s = fminf(fmaxf(s, 0.0f), 1.0f) * 2.0f;
            const uint32_t k = s >= 1.0f ? 1u : 0u;
            const float t = s - (float)k;
            uint8_t* px = &pixels[4u * (row * SLICE_SIZE + col)];
            for (uint32_t c = 0; c < 3; c++)
                px[c] = (uint8_t)(stops[k][c] + t * (stops[k + 1][c] - stops[k][c]));

            // Hard-edged lobed region; the outside is fully transparent.
            const float edge = 0.80f + 0.10f * sinf(3.0f * atan2f(z, x) + 0.5f);
            px[3] = sqrtf(x * x + z * z) < edge ? 255 : 0;
        }
    }
}



/*************************************************************************************************/
/*  Visual helpers                                                                               */
/*************************************************************************************************/

/**
 * Add the opaque lit site spheres to the 3D panel.
 *
 * @param state scenario state
 * @param channel link channel shared by both site visuals
 * @param keys per-site link keys
 * @return the visual, or NULL on failure
 */
static DvzVisual*
_add_spheres(LinkedViewsState* state, DvzLinkChannel* channel, const uint64_t* keys)
{
    const DvzColor above = example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_ACCENT_PRIMARY);
    const DvzColor below = example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_ERROR);
    float radii[SITE_COUNT] = {0};
    DvzColor colors[SITE_COUNT] = {0};
    for (uint32_t i = 0; i < SITE_COUNT; i++)
    {
        radii[i] = 0.05f;
        colors[i] = state->sites[i][1] >= SLICE_Y ? above : below;
    }

    DvzVisual* visual = dvz_sphere(state->scene, DVZ_SPHERE_FLAGS_LIGHTING);
    if (visual == NULL)
        return NULL;
    dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
    DvzMaterialDesc material = example_default_standard_material_desc();
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = state->sites, .item_count = SITE_COUNT},
        {.attr_name = "radius", .data = radii, .item_count = SITE_COUNT},
        {.attr_name = "color", .data = colors, .item_count = SITE_COUNT},
    };
    if (dvz_sphere_set_mode(visual, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) != 0 ||
        dvz_visual_set_material(visual, &material) != 0 ||
        dvz_visual_set_data_many(visual, updates, 3) != 0 ||
        dvz_visual_set_link_keys(visual, channel, keys, SITE_COUNT) != 0 ||
        dvz_panel_add_visual(state->panels[0], visual, NULL) != 0)
        return NULL;
    return visual;
}


/**
 * Add the sites projected onto the slice as points in the 2D panel.
 *
 * The 2D data coordinates are (x, -z), so the far edge of the plane is at the top.
 *
 * @param state scenario state
 * @param channel link channel shared by both site visuals
 * @param keys per-site link keys
 * @return the visual, or NULL on failure
 */
static DvzVisual*
_add_projected(LinkedViewsState* state, DvzLinkChannel* channel, const uint64_t* keys)
{
    const DvzColor above = example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_ACCENT_PRIMARY);
    const DvzColor below = example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_ERROR);
    vec3 positions[SITE_COUNT] = {0};
    float sizes[SITE_COUNT] = {0};
    DvzColor colors[SITE_COUNT] = {0};
    for (uint32_t i = 0; i < SITE_COUNT; i++)
    {
        const float dy = state->sites[i][1] - SLICE_Y;
        positions[i][0] = state->sites[i][0];
        positions[i][1] = -state->sites[i][2];
        sizes[i] = 9.0f + 17.0f * expf(-dy * dy / 0.08f);
        colors[i] = state->sites[i][1] >= SLICE_Y ? above : below;
    }

    DvzVisual* visual = dvz_point(state->scene, 0);
    if (visual == NULL)
        return NULL;
    // Plain discs: GPU queries do not evaluate styled point coverage, so a point style would
    // make hover and click in this view fail closed.
    dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = SITE_COUNT},
        {.attr_name = "color", .data = colors, .item_count = SITE_COUNT},
        {.attr_name = "diameter_px", .data = sizes, .item_count = SITE_COUNT},
    };
    // Blended points on a higher z-layer draw after the blended image.
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = 1;
    if (dvz_visual_set_data_many(visual, updates, 3) != 0 ||
        dvz_visual_set_depth_test(visual, false) != 0 ||
        dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_BLENDED) != 0 ||
        dvz_visual_set_link_keys(visual, channel, keys, SITE_COUNT) != 0 ||
        dvz_panel_add_visual(state->panels[1], visual, &attach) != 0)
        return NULL;
    return visual;
}


/**
 * Add the opaque masked slice plane to the 3D panel (two triangles, unlit textured mesh).
 *
 * @param state scenario state
 * @param field slice texture
 * @return true on success
 */
static bool _add_plane(LinkedViewsState* state, DvzSampledField* field)
{
    // Corners: top-left, bottom-left, top-right, bottom-right; texture row 0 is the far edge.
    const vec3 corners[4] = {
        {-1.0f, SLICE_Y, -1.0f},
        {-1.0f, SLICE_Y, +1.0f},
        {+1.0f, SLICE_Y, -1.0f},
        {+1.0f, SLICE_Y, +1.0f}};
    const vec2 corner_uv[4] = {{0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    const uint32_t order[6] = {0, 1, 2, 2, 1, 3};
    vec3 positions[6] = {0};
    vec3 normals[6] = {0};
    vec2 texcoords[6] = {0};
    DvzColor colors[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
    {
        dvz_memcpy(positions[i], sizeof(vec3), corners[order[i]], sizeof(vec3));
        dvz_memcpy(texcoords[i], sizeof(vec2), corner_uv[order[i]], sizeof(vec2));
        normals[i][1] = 1.0f;
        colors[i] = (DvzColor){255, 255, 255, 255};
    }

    DvzVisual* visual = dvz_mesh(state->scene, 0);
    if (visual == NULL)
        return false;
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = 6},
        {.attr_name = "color", .data = colors, .item_count = 6},
        {.attr_name = "normal", .data = normals, .item_count = 6},
        {.attr_name = "texcoords", .data = texcoords, .item_count = 6},
    };
    return dvz_visual_set_data_many(visual, updates, 4) == DVZ_OK &&
           dvz_visual_set_field(visual, "texture", field) == DVZ_OK &&
           dvz_visual_set_material(visual, &material) == DVZ_OK &&
           dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_MASK) == DVZ_OK &&
           dvz_visual_set_alpha_cutoff(visual, 0.5f) == DVZ_OK &&
           dvz_panel_add_visual(state->panels[0], visual, NULL) == DVZ_OK;
}


/**
 * Create the slice texture, add the masked plane in 3D and a 2D image with row 0 at the top.
 *
 * @param state scenario state
 * @return true on success
 */
static bool _add_slice(LinkedViewsState* state)
{
    uint8_t* pixels = (uint8_t*)dvz_calloc(SLICE_SIZE * SLICE_SIZE * 4u, 1);
    if (pixels == NULL)
        return false;
    _fill_slice(state->sites, pixels);

    DvzSampledFieldDesc desc = dvz_sampled_field_desc();
    desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    desc.width = SLICE_SIZE;
    desc.height = SLICE_SIZE;
    DvzSampledField* field = dvz_sampled_field(state->scene, &desc);
    DvzFieldDataView view = dvz_field_data_view();
    view.data = pixels;
    view.bytes_per_row = SLICE_SIZE * 4u;
    view.rows_per_image = SLICE_SIZE;
    bool ok = field != NULL && dvz_sampled_field_set_data(field, &view) == DVZ_OK;
    dvz_free(pixels);
    if (!ok || !_add_plane(state, field))
        return false;

    // The 2D image covers [-1, 1]^2.
    const vec3 positions[4] = {
        {-1.0f, +1.0f, 0.0f}, {-1.0f, -1.0f, 0.0f}, {+1.0f, +1.0f, 0.0f}, {+1.0f, -1.0f, 0.0f}};
    const vec2 texcoords[4] = {{0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    DvzVisual* image = dvz_image(state->scene, 0);
    return image != NULL && dvz_visual_set_data(image, "position", positions, 4) == DVZ_OK &&
           dvz_visual_set_data(image, "texcoords", texcoords, 4) == DVZ_OK &&
           dvz_visual_set_field(image, "field", field) == DVZ_OK &&
           dvz_visual_set_depth_test(image, false) == DVZ_OK &&
           dvz_visual_set_alpha_mode(image, DVZ_ALPHA_BLENDED) == DVZ_OK &&
           dvz_panel_add_visual(state->panels[1], image, NULL) == DVZ_OK;
}


/**
 * Add a screen label at the top-left corner of a panel.
 *
 * @param panel panel receiving the label
 * @param text label text
 * @return true on success
 */
static bool _add_label(DvzPanel* panel, const char* text)
{
    DvzLabelDesc desc = dvz_label_desc();
    desc.text = text;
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
 * Queue hover and click queries in the panel under the pointer.
 *
 * @param state scenario state
 * @param event portable pointer event
 */
static void _on_pointer(LinkedViewsState* state, const DvzScenarioPointerEvent* event)
{
    const bool click =
        event->type == DVZ_SCENARIO_POINTER_CLICK && event->button == DVZ_POINTER_BUTTON_LEFT;
    if (event->type != DVZ_SCENARIO_POINTER_MOVE && !click)
        return;

    for (uint32_t i = 0; i < 2; i++)
    {
        DvzRect rect = {0};
        if (!dvz_panel_inner_rect_px(state->panels[i], &rect) || event->x < rect.x ||
            event->y < rect.y || event->x >= rect.x + rect.width ||
            event->y >= rect.y + rect.height)
            continue;
        double pos[2] = {0};
        if (!dvz_panel_transform_point(
                state->panels[i], DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX,
                (const double[2]){event->x, event->y}, pos))
            continue;
        DvzQueryRequest request = dvz_query_request();
        request.target = DVZ_SCENE_TARGET_ITEM;
        request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
        request.request_id = click ? QUERY_CLICK_ID : QUERY_HOVER_ID;
        if (dvz_panel_query_px(state->panels[i], pos[0], pos[1], &request) != 0)
            fprintf(stderr, "dvz_panel_query_px() failed\n");
        return;
    }

    // Outside both panels: clear the hover, and the selection on click.
    if (state->has_hover)
        dvz_hover_clear(state->hover);
    state->has_hover = false;
    if (click)
        dvz_selection_clear(state->selection);
}


/**
 * Apply one query result to the shared hover or selection.
 *
 * The site visuals share link keys, so the state of a site shows in both panels.
 *
 * @param state scenario state
 * @param query query result
 */
static void _on_query(LinkedViewsState* state, const DvzQueryResult* query)
{
    const bool hit =
        query->status == DVZ_QUERY_STATUS_HIT && query->hit &&
        query->resolved_target == DVZ_SCENE_TARGET_ITEM && query->resolved_id < SITE_COUNT &&
        (query->visual_id == state->visual_ids[0] || query->visual_id == state->visual_ids[1]);
    const char* view = query->visual_id == state->visual_ids[0] ? "3d" : "2d";
    if (query->request_id == QUERY_CLICK_ID)
    {
        if (!hit)
        {
            dvz_selection_clear(state->selection);
            return;
        }
        if (dvz_selection_apply_query(state->selection, query) != 0)
            fprintf(stderr, "dvz_selection_apply_query() failed\n");
        fprintf(stdout, "toggle site %" PRIu64 " from %s view\n", query->resolved_id, view);
    }
    else if (query->request_id == QUERY_HOVER_ID)
    {
        if (!hit)
        {
            if (state->has_hover)
                dvz_hover_clear(state->hover);
            state->has_hover = false;
            return;
        }
        if (!state->has_hover || state->hover_key != query->link_key)
        {
            if (dvz_hover_apply_query(state->hover, query) != 0)
                fprintf(stderr, "dvz_hover_apply_query() failed\n");
            fprintf(stdout, "hover site %" PRIu64 " from %s view\n", query->resolved_id, view);
        }
        state->has_hover = true;
        state->hover_key = query->link_key;
    }
}


/**
 * Consume query results after each frame.
 *
 * @param ctx scenario context
 * @param user scenario state
 */
static void _scenario_post_frame(DvzScenarioContext* ctx, void* user)
{
    (void)ctx;
    LinkedViewsState* state = (LinkedViewsState*)user;
    if (state == NULL)
        return;
    DvzQueryResult query = {0};
    while (dvz_scene_poll_query(state->scene, &query))
        _on_query(state, &query);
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
    if (event != NULL && user != NULL && event->kind == DVZ_SCENARIO_EVENT_POINTER)
        _on_pointer((LinkedViewsState*)user, &event->content.pointer);
}



/*************************************************************************************************/
/*  Scenario callbacks                                                                           */
/*************************************************************************************************/

/**
 * Create the shared link channel, hover and selection objects, and the linked site visuals.
 *
 * @param ctx scenario context
 * @param state scenario state
 * @return true on success
 */
static bool _add_sites(DvzScenarioContext* ctx, LinkedViewsState* state)
{
    DvzLinkChannel* channel = dvz_link_channel(state->scene, "sites");
    if (channel == NULL)
        return false;
    // Signed site ids: sites below the slice get negative ids. A link key holds the 64-bit
    // pattern of the signed id, so queries return it unchanged.
    uint64_t keys[SITE_COUNT] = {0};
    for (uint32_t i = 0; i < SITE_COUNT; i++)
    {
        const int64_t id = state->sites[i][1] >= SLICE_Y ? (int64_t)i + 1 : -((int64_t)i + 1);
        keys[i] = (uint64_t)id;
    }
    DvzVisual* spheres = _add_spheres(state, channel, keys);
    DvzVisual* points = spheres != NULL ? _add_projected(state, channel, keys) : NULL;
    if (points == NULL)
        return false;
    state->visual_ids[0] = dvz_visual_id(spheres);
    state->visual_ids[1] = dvz_visual_id(points);
    // Named targets let the browser smoke check which visual a query resolved to.
    if (dvz_scenario_register_visual(ctx, "sites_3d", spheres) != 0 ||
        dvz_scenario_register_visual(ctx, "sites_2d", points) != 0)
        return false;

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
    hover_style.scale = 1.4f;
    return dvz_hover_set_visual_style(state->hover, &hover_style) == 0;
}


/**
 * Create the 3D and 2D panels with their controllers and labels.
 *
 * @param ctx scenario context
 * @param state scenario state
 * @return true on success
 */
static bool _add_panels(DvzScenarioContext* ctx, LinkedViewsState* state)
{
    DvzGrid* grid = dvz_figure_grid(ctx->figure, 1, 2);
    if (grid == NULL || !example_configure_compact_grid(grid, 34.0f, 0.0f))
        return false;
    state->panels[0] = dvz_grid_panel(grid, 0, 0);
    state->panels[1] = dvz_grid_panel(grid, 0, 1);
    if (state->panels[0] == NULL || state->panels[1] == NULL)
        return false;

    example_graphite_cyan_set_panel_background(state->panels[0]);
    if (example_set_default_3d_camera(state->panels[0], 0.95f) == NULL ||
        !_add_label(state->panels[0], "3D sites and masked slice plane"))
        return false;
    DvzController* controller = dvz_arcball(ctx->scene, NULL);
    if (controller == NULL ||
        dvz_scenario_bind_controller(ctx, state->panels[0], controller, DVZ_DIM_MASK_XYZ) != 0)
        return false;
    state->arcball = dvz_controller_arcball(controller);
    if (state->arcball == NULL)
        return false;
    dvz_arcball_set(state->arcball, (vec3){0.40f, -0.35f, 0.0f});

    const DvzDataDomain domain = {.min = -1.0, .max = 1.0};
    return example_configure_equal_aspect_panel(state->panels[1], domain, domain, 0.04) &&
           _add_label(state->panels[1], "Slice with projected sites") &&
           dvz_scenario_panzoom(ctx, state->panels[1], NULL, DVZ_DIM_MASK_XY) != NULL;
}


/**
 * Initialize the linked views scenario.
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

    LinkedViewsState* state = (LinkedViewsState*)dvz_calloc(1, sizeof(*state));
    if (state == NULL)
        return false;
    if (out_user != NULL)
        *out_user = state;
    state->scene = ctx->scene;
    _fill_sites(state->sites);

    ctx->figure = dvz_figure(ctx->scene, ctx->width, ctx->height, 0);
    return ctx->figure != NULL && _add_panels(ctx, state) && _add_slice(state) &&
           _add_sites(ctx, state);
}


/**
 * Rotate the arcball in deterministic preview mode.
 *
 * @param ctx scenario context
 * @param user scenario state
 */
static void _scenario_frame(DvzScenarioContext* ctx, void* user)
{
    LinkedViewsState* state = (LinkedViewsState*)user;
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
 * Return the scientific linked views scenario specification.
 *
 * @return scenario specification
 */
DvzScenarioSpec dvz_example_scientific_linked_views_scenario(void)
{
    return (DvzScenarioSpec){
        .id = "features_scientific_linked_views",
        .title = "Scientific Linked Views",
        .width = WIDTH,
        .height = HEIGHT,
        .fps = 60.0,
        .requirements = DVZ_SCENARIO_REQ_POINT_VISUAL | DVZ_SCENARIO_REQ_MESH_VISUAL |
                        DVZ_SCENARIO_REQ_IMAGE_VISUAL | DVZ_SCENARIO_REQ_QUERY_READBACK |
                        DVZ_SCENARIO_REQ_CONTROLLER | DVZ_SCENARIO_REQ_ARCBALL |
                        DVZ_SCENARIO_REQ_PANZOOM | DVZ_SCENARIO_REQ_FRAME_CALLBACKS,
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
 * Run the scientific linked views example through the native scenario runner.
 *
 * @param argc command-line argument count
 * @param argv command-line argument vector
 * @return process exit code
 */
int main(int argc, char** argv)
{
    DvzScenarioSpec spec = dvz_example_scientific_linked_views_scenario();
    return dvz_scenario_run_native_cli(&spec, argc, argv) == 0 ? 0 : 1;
}
#endif
