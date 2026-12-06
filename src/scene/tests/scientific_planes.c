/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  RC4 scientific 3D tests: textured planes (WBOIT and alpha mask)                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdlib.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "datoviz/drp2.h"
#include "datoviz/scene.h"
#include "frame_plan/emit.h"
#include "helpers.h"
#include "scientific.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define PLANE_SIZE 64u



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef struct PlaneDesc PlaneDesc;



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

/* One axis-aligned textured plane in panel NDC; depth varies linearly from x0 to x1. */
struct PlaneDesc
{
    float x0, x1, y0, y1;
    float z0, z1;
    const uint8_t* pixels;
    uint32_t tex_width, tex_height;
    uint8_t vertex_alpha;
    DvzAlphaMode alpha_mode;
    float cutoff;
    float opacity;
    float base_alpha;
    DvzFieldFilter filter;
};



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return a full-panel opaque unlit plane description with nearest sampling.
 *
 * @param pixels RGBA8 texture pixels, row 0 at the top of the plane
 * @param width texture width
 * @param height texture height
 * @param z plane depth
 * @return the plane description
 */
static PlaneDesc _plane_desc(const uint8_t* pixels, uint32_t width, uint32_t height, float z)
{
    PlaneDesc desc = {0};
    desc.x0 = -1.0f;
    desc.x1 = +1.0f;
    desc.y0 = -1.0f;
    desc.y1 = +1.0f;
    desc.z0 = z;
    desc.z1 = z;
    desc.pixels = pixels;
    desc.tex_width = width;
    desc.tex_height = height;
    desc.vertex_alpha = 255;
    desc.alpha_mode = DVZ_ALPHA_OPAQUE;
    desc.cutoff = -1.0f;
    desc.opacity = 1.0f;
    desc.base_alpha = 1.0f;
    desc.filter = DVZ_FIELD_FILTER_NEAREST;
    return desc;
}



/**
 * Add one textured two-triangle plane (XYZ, UV, normals, texture) to a panel.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @param desc plane description
 * @return the visual, or NULL on failure
 */
static DvzVisual* _plane_add(DvzScene* scene, DvzPanel* panel, const PlaneDesc* desc)
{
    ANN(scene);
    ANN(panel);
    ANN(desc);

    DvzVisual* visual = dvz_mesh(scene, 0);
    if (visual == NULL)
        return NULL;

    // Corners: top-left, bottom-left, top-right, bottom-right; texture row 0 is the top edge.
    vec3 corners[4] = {
        {desc->x0, desc->y1, desc->z0},
        {desc->x0, desc->y0, desc->z0},
        {desc->x1, desc->y1, desc->z1},
        {desc->x1, desc->y0, desc->z1},
    };
    vec2 corner_uv[4] = {{0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    const uint32_t order[6] = {0, 1, 2, 2, 1, 3};
    vec3 positions[6] = {0};
    vec3 normals[6] = {0};
    vec2 texcoords[6] = {0};
    DvzColor colors[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
    {
        dvz_memcpy(positions[i], sizeof(vec3), corners[order[i]], sizeof(vec3));
        dvz_memcpy(texcoords[i], sizeof(vec2), corner_uv[order[i]], sizeof(vec2));
        normals[i][2] = 1.0f;
        colors[i] = (DvzColor){255, 255, 255, desc->vertex_alpha};
    }

    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    field_desc.color_role = DVZ_COLOR_ROLE_LINEAR_COLOR;
    field_desc.width = desc->tex_width;
    field_desc.height = desc->tex_height;
    DvzSampledField* field = dvz_sampled_field(scene, &field_desc);
    if (field == NULL)
        return NULL;
    DvzFieldDataView view = dvz_field_data_view();
    view.data = desc->pixels;
    view.bytes_per_row = desc->tex_width * 4;
    view.rows_per_image = desc->tex_height;
    if (dvz_sampled_field_set_data(field, &view) != DVZ_OK)
        return NULL;

    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.opacity = desc->opacity;
    material.base_color_factor[3] = desc->base_alpha;
    DvzFieldSamplingDesc sampling = dvz_field_sampling_desc();
    sampling.min_filter = desc->filter;
    sampling.mag_filter = desc->filter;

    if (dvz_visual_set_data(visual, "position", positions, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "color", colors, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "normal", normals, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "texcoords", texcoords, 6) != DVZ_OK ||
        dvz_visual_set_field(visual, "texture", field) != DVZ_OK ||
        dvz_visual_set_field_sampling(visual, "texture", &sampling) != DVZ_OK ||
        dvz_visual_set_material(visual, &material) != DVZ_OK ||
        dvz_visual_set_alpha_mode(visual, desc->alpha_mode) != DVZ_OK)
        return NULL;
    if (desc->cutoff >= 0.0f && dvz_visual_set_alpha_cutoff(visual, desc->cutoff) != DVZ_OK)
        return NULL;
    if (dvz_panel_add_visual(panel, visual, NULL) != DVZ_OK)
        return NULL;
    return visual;
}



/**
 * Add one opaque unlit primitive quad.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @param x0 minimum X coordinate
 * @param x1 maximum X coordinate
 * @param z depth
 * @param color quad color
 * @return the visual, or NULL on failure
 */
static DvzVisual* _opaque_quad_add(
    DvzScene* scene, DvzPanel* panel, float x0, float x1, float z, DvzColor color)
{
    ANN(scene);
    ANN(panel);
    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    if (visual == NULL)
        return NULL;
    vec3 positions[6] = {
        {x0, -1.0f, z}, {x1, -1.0f, z}, {x1, 1.0f, z},
        {x0, -1.0f, z}, {x1, 1.0f, z},  {x0, 1.0f, z},
    };
    DvzColor colors[6] = {color, color, color, color, color, color};
    if (dvz_visual_set_data(visual, "position", positions, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "color", colors, 6) != DVZ_OK ||
        dvz_panel_add_visual(panel, visual, NULL) != DVZ_OK)
        return NULL;
    return visual;
}



/**
 * Create a scene with one full figure panel on a black background.
 *
 * @param out_figure figure output
 * @param out_panel panel output
 * @return the scene
 */
static DvzScene* _plane_scene(DvzFigure** out_figure, DvzPanel** out_panel)
{
    ANN(out_figure);
    ANN(out_panel);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    *out_figure = dvz_figure(scene, PLANE_SIZE, PLANE_SIZE, 0);
    ANN(*out_figure);
    *out_panel = dvz_panel(*out_figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(*out_panel);
    dvz_panel_set_background_color(*out_panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));
    return scene;
}



/**
 * Capture a figure and destroy its scene.
 *
 * @param suite active test context
 * @param scene scene to render and destroy
 * @param figure figure to render
 * @return the capture
 */
static TstScientificCapture _plane_capture(TstContext* suite, DvzScene* scene, DvzFigure* figure)
{
    TstScientificCapture capture =
        _test_scientific_capture(suite, scene, figure, PLANE_SIZE, PLANE_SIZE, 3);
    dvz_scene_destroy(scene);
    return capture;
}



/**
 * Destroy a scene whose setup failed and return an empty, non-skipped capture.
 *
 * @param scene scene to destroy
 * @return an empty capture (rgba is NULL)
 */
static TstScientificCapture _plane_setup_failed(DvzScene* scene)
{
    TstScientificCapture capture = {0};
    dvz_scene_destroy(scene);
    return capture;
}



/**
 * Return whether a pixel is close to an RGB color.
 *
 * @param px RGBA pixel
 * @param r expected red
 * @param g expected green
 * @param b expected blue
 * @param tol per-channel tolerance
 * @return whether every channel is within tolerance
 */
static bool _px_near(const uint8_t* px, int r, int g, int b, int tol)
{
    ANN(px);
    return abs((int)px[0] - r) <= tol && abs((int)px[1] - g) <= tol &&
           abs((int)px[2] - b) <= tol;
}



/**
 * Return the summed absolute RGB difference between two pixels.
 *
 * @param a first pixel
 * @param b second pixel
 * @return the difference
 */
static int _px_diff(const uint8_t* a, const uint8_t* b)
{
    ANN(a);
    ANN(b);
    return abs((int)a[0] - (int)b[0]) + abs((int)a[1] - (int)b[1]) +
           abs((int)a[2] - (int)b[2]);
}



/**
 * Return a capture pixel at a quadrant center (qx, qy in {0, 1}, top-left origin).
 *
 * @param capture capture
 * @param qx quadrant column
 * @param qy quadrant row
 * @return the pixel
 */
static const uint8_t* _quadrant(const TstScientificCapture* capture, uint32_t qx, uint32_t qy)
{
    return _test_scientific_pixel(
        capture, PLANE_SIZE / 4 + qx * PLANE_SIZE / 2, PLANE_SIZE / 4 + qy * PLANE_SIZE / 2);
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Emit a textured plane stream and report its pipeline and binding facts.
 *
 * @param suite active test context
 * @param mode alpha mode
 * @param wgsl whether to emit WGSL instead of GLSL
 * @param out_pipeline_label pipeline label prefix to match
 * @param out_depth_write output: depth-write flag of the matching pipeline
 * @param out_bind_group output: whether a material+texture+sampler bind group was emitted
 * @return whether a matching pipeline with a depth attachment was found
 */
static bool _plane_emit_facts(
    TstContext* suite, DvzAlphaMode mode, bool wgsl, const char* pipeline_label,
    bool* out_depth_write, bool* out_bind_group)
{
    ANN(suite);
    ANN(pipeline_label);
    ANN(out_depth_write);
    ANN(out_bind_group);
    static const uint8_t pixels[4] = {255, 0, 0, 255};
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzScene* scene = _plane_scene(&figure, &panel);
    PlaneDesc desc = _plane_desc(pixels, 1, 1, 0.5f);
    desc.alpha_mode = mode;
    if (_plane_add(scene, panel, &desc) == NULL)
    {
        dvz_scene_destroy(scene);
        return false;
    }

    // WBOIT needs two blendable float color targets.
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.max_color_attachments = 2;
    caps.render_target_format_rgba16float = true;
    caps.render_target_format_r16float = true;
    caps.supports_render_target_sampling = true;
    caps.supports_color_blending = true;
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    if (wgsl)
    {
        caps.shader_format_wgsl = true;
        caps.shader_format_glsl = false;
        emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    }
    else
    {
        emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    }
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    bool found = false;
    *out_depth_write = false;
    *out_bind_group = false;
    if (stream == NULL || dvz_diagnostic_report_count(&report) != 0)
    {
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
        return false;
    }

    uint64_t texture_id = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        ANN(cmd);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_TEXTURE && cmd->u.create_texture.width == 1 &&
            cmd->u.create_texture.height == 1)
        {
            texture_id = cmd->u.create_texture.id;
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_CREATE_BIND_GROUP && texture_id != 0)
        {
            bool has_material = false, has_texture = false, has_sampler = false;
            for (uint32_t j = 0; j < cmd->u.create_bind_group.entry_count; j++)
            {
                const DvzDrp2BindGroupEntry* entry = &cmd->u.create_bind_group.entries[j];
                has_material = has_material ||
                               (entry->binding == 0 &&
                                entry->binding_type == DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER);
                has_texture = has_texture ||
                              (entry->binding == 1 &&
                               entry->binding_type == DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE &&
                               entry->resource_id == texture_id);
                has_sampler = has_sampler || (entry->binding == 2 &&
                                              entry->binding_type == DVZ_DRP2_BINDING_TYPE_SAMPLER);
            }
            *out_bind_group = *out_bind_group || (has_material && has_texture && has_sampler);
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_render_pipeline.id);
            if (label != NULL && strstr(label, pipeline_label) != NULL &&
                cmd->u.create_render_pipeline.has_depth_attachment)
            {
                found = true;
                *out_depth_write = cmd->u.create_render_pipeline.depth_write_enabled;
            }
        }
    }
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return found;
}



/**
 * One panel mixing every admitted scientific WBOIT family emits complete WGSL (T07 packet shape).
 *
 * Covers lit mesh, point and textured-plane WBOIT in one accumulation run, a masked plane, and
 * opaque analytic spheres and paths; every shader module must carry WGSL code.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_mixed_wboit_wgsl_emission(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    static const uint8_t pixels[16] = {
        255, 0, 0, 255, 0, 255, 0, 64, 0, 0, 255, 0, 255, 255, 255, 200};
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzScene* scene = _plane_scene(&figure, &panel);

    PlaneDesc wboit_plane = _plane_desc(pixels, 2, 2, 0.4f);
    wboit_plane.alpha_mode = DVZ_ALPHA_WBOIT;
    PlaneDesc mask_plane = _plane_desc(pixels, 2, 2, 0.6f);
    mask_plane.alpha_mode = DVZ_ALPHA_MASK;
    AT(_plane_add(scene, panel, &wboit_plane) != NULL);
    AT(_plane_add(scene, panel, &mask_plane) != NULL);

    DvzVisual* mesh = dvz_mesh(scene, 0);
    vec3 tri[3] = {{-0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, 0.5f}, {0.0f, 0.5f, 0.5f}};
    vec3 normals[3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    DvzColor tri_colors[3] = {{0, 128, 255, 128}, {0, 128, 255, 128}, {0, 128, 255, 128}};
    AT(dvz_visual_set_data(mesh, "position", tri, 3) == DVZ_OK);
    AT(dvz_visual_set_data(mesh, "normal", normals, 3) == DVZ_OK);
    AT(dvz_visual_set_data(mesh, "color", tri_colors, 3) == DVZ_OK);
    AT(dvz_visual_set_alpha_mode(mesh, DVZ_ALPHA_WBOIT) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);

    DvzVisual* points = dvz_point(scene, 0);
    vec3 pos[2] = {{-0.2f, 0.1f, 0.3f}, {0.2f, -0.1f, 0.7f}};
    DvzColor pcolors[2] = {{255, 200, 0, 160}, {255, 200, 0, 160}};
    float sizes[2] = {12.0f, 12.0f};
    AT(dvz_visual_set_data(points, "position", pos, 2) == DVZ_OK);
    AT(dvz_visual_set_data(points, "color", pcolors, 2) == DVZ_OK);
    AT(dvz_visual_set_data(points, "size", sizes, 2) == DVZ_OK);
    AT(dvz_visual_set_alpha_mode(points, DVZ_ALPHA_WBOIT) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);

    DvzVisual* spheres = dvz_sphere(scene, 0);
    vec3 spos[1] = {{0.5f, 0.5f, 0.2f}};
    float radii[1] = {0.1f};
    DvzColor scolors[1] = {{200, 40, 40, 255}};
    AT(dvz_visual_set_data(spheres, "position", spos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(spheres, "radius", radii, 1) == DVZ_OK);
    AT(dvz_visual_set_data(spheres, "color", scolors, 1) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, spheres, NULL) == DVZ_OK);

    DvzVisual* path = dvz_path(scene, 0);
    vec3 ppos[3] = {{-0.8f, -0.8f, 0.8f}, {0.0f, -0.6f, 0.8f}, {0.8f, -0.8f, 0.8f}};
    DvzColor pathc[3] = {{40, 220, 40, 255}, {40, 220, 40, 255}, {40, 220, 40, 255}};
    float widths[3] = {6.0f, 6.0f, 6.0f};
    AT(dvz_visual_set_data(path, "position", ppos, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", pathc, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, 3) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    /* Hover on the WBOIT mesh creates item state; its WGSL item-state vertex stage must exist. */
    DvzHover* hover = dvz_hover(scene, NULL);
    ANN(hover);
    DvzQueryResult query = {0};
    query.scene_id = dvz_scene_id(scene);
    query.visual_id = dvz_visual_id(mesh);
    query.status = DVZ_QUERY_STATUS_HIT;
    query.hit = true;
    query.resolved_target = DVZ_SCENE_TARGET_ITEM;
    query.resolved_id = 0;
    AT(dvz_hover_apply_query(hover, &query) == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.max_color_attachments = 2;
    caps.render_target_format_rgba16float = true;
    caps.render_target_format_r16float = true;
    caps.supports_render_target_sampling = true;
    caps.supports_color_blending = true;
    caps.shader_format_wgsl = true;
    caps.shader_format_glsl = false;
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
        log_warn("wgsl emission diagnostic: %s", dvz_diagnostic_report_get(&report, i));
    ANN(stream);
    AT(dvz_diagnostic_report_count(&report) == 0);

    uint32_t modules = 0;
    bool point_wboit = false, plane_wboit = false, lit_wboit = false, resolve = false;
    bool lit_item_state = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type != DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE)
            continue;
        modules++;
        AT(strcmp(cmd->u.create_shader_module.format, "wgsl") == 0);
        AT(cmd->u.create_shader_module.code != NULL);
        const char* variant = cmd->u.create_shader_module.builtin_variant;
        const char* family = cmd->u.create_shader_module.builtin_family;
        const char* code = cmd->u.create_shader_module.code;
        point_wboit = point_wboit ||
                      (strcmp(family, "scene.point") == 0 && strstr(variant, "wboit") != NULL);
        plane_wboit = plane_wboit || strcmp(variant, "textured_wboit") == 0;
        lit_wboit = lit_wboit || strstr(code, "lit wboit accumulation fragment") != NULL;
        resolve = resolve || strstr(code, "wboit resolve fragment") != NULL;
        lit_item_state = lit_item_state || strstr(code, "lit_item_state vertex") != NULL;
    }
    AT(modules > 0);
    AT(point_wboit);
    AT(plane_wboit);
    AT(lit_wboit);
    AT(resolve);
    AT(lit_item_state);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Pin textured-plane pipeline facts for MASK and WBOIT in GLSL and WGSL emission.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_textured_pipeline_facts(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    for (uint32_t format = 0; format < 2; format++)
    {
        bool wgsl = format == 1;
        bool depth_write = false;
        bool bind_group = false;

        // MASK keeps the opaque textured pipeline and writes depth.
        AT(_plane_emit_facts(
            suite, DVZ_ALPHA_MASK, wgsl, "_pipe_mesh_textured_t", &depth_write, &bind_group));
        AT(depth_write);
        AT(bind_group);

        // WBOIT uses a distinct accumulation pipeline (`_pipe_mesh_textured_t<topology>_wboit`),
        // depth-tested without depth writes, with the material, texture and sampler bound in the
        // accumulation pass. A WBOIT-only plane emits no opaque textured pipeline.
        AT(_plane_emit_facts(
            suite, DVZ_ALPHA_WBOIT, wgsl, "_pipe_mesh_textured_t", &depth_write, &bind_group));
        AT(!depth_write);
        AT(bind_group);
    }
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Render an opaque green backdrop and one masked red plane, and capture it.
 *
 * @param suite active test context
 * @param pixels 2x2 RGBA8 texture
 * @param vertex_alpha vertex alpha
 * @param opacity material opacity
 * @param base_alpha material base-color alpha
 * @param cutoff alpha-mask cutoff
 * @return the capture
 */
static TstScientificCapture _mask_capture(
    TstContext* suite, const uint8_t* pixels, uint8_t vertex_alpha, float opacity,
    float base_alpha, float cutoff)
{
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzScene* scene = _plane_scene(&figure, &panel);
    PlaneDesc desc = _plane_desc(pixels, 2, 2, 0.2f);
    desc.alpha_mode = DVZ_ALPHA_MASK;
    desc.vertex_alpha = vertex_alpha;
    desc.opacity = opacity;
    desc.base_alpha = base_alpha;
    desc.cutoff = cutoff;
    if (_opaque_quad_add(scene, panel, -1.0f, 1.0f, 0.8f, (DvzColor){0, 255, 0, 255}) == NULL ||
        _plane_add(scene, panel, &desc) == NULL)
        return _plane_setup_failed(scene);
    return _plane_capture(suite, scene, figure);
}



/**
 * MASK keeps fragments at or above the cutoff as opaque and discards the rest.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_textured_mask_cutoff(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    // Quadrant alphas: zero, below (96/255), above (255), above (160/255) for cutoff 0.5.
    static const uint8_t pixels[2 * 2 * 4] = {
        255, 0, 0, 0,   255, 0, 0, 96,  //
        255, 0, 0, 255, 255, 0, 0, 160, //
    };
    TstScientificCapture cap = _mask_capture(suite, pixels, 255, 1.0f, 1.0f, 0.5f);
    if (cap.skipped)
        return 0;
    AT(cap.rgba != NULL);
    AT(_px_near(_quadrant(&cap, 0, 0), 0, 255, 0, 8));
    AT(_px_near(_quadrant(&cap, 1, 0), 0, 255, 0, 8));
    AT(_px_near(_quadrant(&cap, 0, 1), 255, 0, 0, 8));
    AT(_px_near(_quadrant(&cap, 1, 1), 255, 0, 0, 8));
    _test_scientific_capture_release(&cap);

    // Vertex alpha 128/255 scales the effective alpha: 255 texels stay, 160 texels drop.
    cap = _mask_capture(suite, pixels, 128, 1.0f, 1.0f, 0.5f);
    if (cap.skipped)
        return 0;
    AT(cap.rgba != NULL);
    AT(_px_near(_quadrant(&cap, 0, 0), 0, 255, 0, 8));
    AT(_px_near(_quadrant(&cap, 1, 0), 0, 255, 0, 8));
    AT(_px_near(_quadrant(&cap, 0, 1), 255, 0, 0, 8));
    AT(_px_near(_quadrant(&cap, 1, 1), 0, 255, 0, 8));
    _test_scientific_capture_release(&cap);

    // Zero alpha never survives, even with a zero cutoff.
    cap = _mask_capture(suite, pixels, 255, 1.0f, 1.0f, 0.0f);
    if (cap.skipped)
        return 0;
    AT(cap.rgba != NULL);
    AT(_px_near(_quadrant(&cap, 0, 0), 0, 255, 0, 8));
    AT(_px_near(_quadrant(&cap, 1, 0), 255, 0, 0, 8));
    _test_scientific_capture_release(&cap);
    return 0;
}



/**
 * MASK keeps alpha equal to the cutoff, including material opacity and base-alpha factors.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_textured_mask_cutoff_equality(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    static const uint8_t pixels[2 * 2 * 4] = {
        255, 0, 0, 255, 255, 0, 0, 255, //
        255, 0, 0, 255, 255, 0, 0, 255, //
    };
    // Effective alpha 1 x 1 x 0.5 equals the cutoff: kept as an opaque full-color surface.
    TstScientificCapture cap = _mask_capture(suite, pixels, 255, 0.5f, 1.0f, 0.5f);
    if (cap.skipped)
        return 0;
    AT(cap.rgba != NULL);
    AT(_px_near(_quadrant(&cap, 0, 0), 255, 0, 0, 8));
    AT(_px_near(_quadrant(&cap, 1, 1), 255, 0, 0, 8));
    _test_scientific_capture_release(&cap);

    // Base-color alpha is part of the effective alpha too.
    cap = _mask_capture(suite, pixels, 255, 1.0f, 0.5f, 0.5f);
    if (cap.skipped)
        return 0;
    AT(cap.rgba != NULL);
    AT(_px_near(_quadrant(&cap, 0, 0), 255, 0, 0, 8));
    _test_scientific_capture_release(&cap);

    // A cutoff just above the effective alpha discards the plane.
    cap = _mask_capture(suite, pixels, 255, 0.5f, 1.0f, 0.5f + 1.0f / 256.0f);
    if (cap.skipped)
        return 0;
    AT(cap.rgba != NULL);
    AT(_px_near(_quadrant(&cap, 0, 0), 0, 255, 0, 8));
    AT(_px_near(_quadrant(&cap, 1, 1), 0, 255, 0, 8));
    _test_scientific_capture_release(&cap);
    return 0;
}



/**
 * A masked plane writes depth only where kept: it hides an opaque backdrop and a later WBOIT
 * plane there, and lets both show through where discarded.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_textured_mask_depth(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    // Left texel kept, right texel discarded.
    static const uint8_t mask_pixels[2 * 1 * 4] = {255, 0, 0, 255, 255, 0, 0, 0};
    static const uint8_t blue_pixels[4] = {0, 0, 255, 128};

    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzScene* scene = _plane_scene(&figure, &panel);
    AT(_opaque_quad_add(scene, panel, -1.0f, 1.0f, 0.8f, (DvzColor){0, 255, 0, 255}) != NULL);
    PlaneDesc mask = _plane_desc(mask_pixels, 2, 1, 0.2f);
    mask.alpha_mode = DVZ_ALPHA_MASK;
    AT(_plane_add(scene, panel, &mask) != NULL);
    PlaneDesc oit = _plane_desc(blue_pixels, 1, 1, 0.4f);
    oit.alpha_mode = DVZ_ALPHA_WBOIT;
    AT(_plane_add(scene, panel, &oit) != NULL);

    TstScientificCapture cap = _plane_capture(suite, scene, figure);
    if (cap.skipped)
        return 0;
    AT(cap.rgba != NULL);
    // Kept: the masked plane occludes both the backdrop and the transparent plane behind it.
    AT(_px_near(_quadrant(&cap, 0, 0), 255, 0, 0, 8));
    AT(_px_near(_quadrant(&cap, 0, 1), 255, 0, 0, 8));
    // Discarded: the backdrop and the transparent plane both contribute.
    const uint8_t* right = _quadrant(&cap, 1, 0);
    AT(right[0] < 16);
    AT(right[1] > 40);
    AT(right[2] > 40);
    _test_scientific_capture_release(&cap);
    return 0;
}



/**
 * Render two intersecting WBOIT textured planes with an opaque quad covering the right half.
 *
 * @param suite active test context
 * @param reverse whether the blue plane is attached before the red plane
 * @return the capture
 */
static TstScientificCapture _wboit_intersect_capture(TstContext* suite, bool reverse)
{
    static const uint8_t red[4] = {255, 0, 0, 128};
    static const uint8_t blue[4] = {0, 0, 255, 128};
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzScene* scene = _plane_scene(&figure, &panel);

    PlaneDesc a = _plane_desc(red, 1, 1, 0.0f);
    a.alpha_mode = DVZ_ALPHA_WBOIT;
    a.z0 = 0.2f;
    a.z1 = 0.8f;
    PlaneDesc b = _plane_desc(blue, 1, 1, 0.0f);
    b.alpha_mode = DVZ_ALPHA_WBOIT;
    b.z0 = 0.8f;
    b.z1 = 0.2f;
    if (_plane_add(scene, panel, reverse ? &b : &a) == NULL ||
        _plane_add(scene, panel, reverse ? &a : &b) == NULL ||
        // Opaque quad in front of both planes over the right quarter.
        _opaque_quad_add(scene, panel, 0.5f, 1.0f, 0.1f, (DvzColor){0, 255, 0, 255}) == NULL)
        return _plane_setup_failed(scene);
    return _plane_capture(suite, scene, figure);
}



/**
 * Two intersecting WBOIT textured planes are attachment-order independent and both contribute.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_textured_wboit_intersecting(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TstScientificCapture forward = _wboit_intersect_capture(suite, false);
    if (forward.skipped)
        return 0;
    TstScientificCapture reverse = _wboit_intersect_capture(suite, true);
    if (reverse.skipped)
    {
        _test_scientific_capture_release(&forward);
        return 0;
    }
    bool captured = forward.rgba != NULL && reverse.rgba != NULL;
    if (!captured)
    {
        _test_scientific_capture_release(&forward);
        _test_scientific_capture_release(&reverse);
    }
    AT(captured);

    const uint32_t xs[3] = {8, 24, 40};
    for (uint32_t i = 0; i < 3; i++)
    {
        const uint8_t* f = _test_scientific_pixel(&forward, xs[i], PLANE_SIZE / 2);
        const uint8_t* r = _test_scientific_pixel(&reverse, xs[i], PLANE_SIZE / 2);
        AT(_px_diff(f, r) <= 6);
        // Both planes contribute on both sides of the intersection line.
        AT(f[0] > 20);
        AT(f[2] > 20);
        AT(f[1] < 16);
    }

    // The opaque quad in front hides both transparent planes.
    AT(_px_near(_test_scientific_pixel(&forward, 56, PLANE_SIZE / 2), 0, 255, 0, 8));
    AT(_px_near(_test_scientific_pixel(&reverse, 56, PLANE_SIZE / 2), 0, 255, 0, 8));

    _test_scientific_capture_release(&forward);
    _test_scientific_capture_release(&reverse);
    return 0;
}



/**
 * Render one red WBOIT textured plane and return its center red channel.
 *
 * @param suite active test context
 * @param opacity material opacity
 * @param base_alpha material base-color alpha
 * @param out_pixel output RGB pixel
 * @param out_ok cleared when the scene could not be built or captured
 * @return false when the GPU case was skipped
 */
static bool _wboit_material_pixel(
    TstContext* suite, float opacity, float base_alpha, uint8_t out_pixel[3], bool* out_ok)
{
    static const uint8_t red[4] = {255, 0, 0, 255};
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzScene* scene = _plane_scene(&figure, &panel);
    PlaneDesc desc = _plane_desc(red, 1, 1, 0.5f);
    desc.alpha_mode = DVZ_ALPHA_WBOIT;
    desc.opacity = opacity;
    desc.base_alpha = base_alpha;
    TstScientificCapture cap = _plane_add(scene, panel, &desc) != NULL
                                   ? _plane_capture(suite, scene, figure)
                                   : _plane_setup_failed(scene);
    if (cap.skipped)
        return false;
    if (cap.rgba == NULL)
    {
        out_pixel[0] = out_pixel[1] = out_pixel[2] = 0;
        *out_ok = false;
        return true;
    }
    const uint8_t* px = _test_scientific_pixel(&cap, PLANE_SIZE / 2, PLANE_SIZE / 2);
    out_pixel[0] = px[0];
    out_pixel[1] = px[1];
    out_pixel[2] = px[2];
    _test_scientific_capture_release(&cap);
    return true;
}



/**
 * Material opacity and base alpha scale the WBOIT contribution; zero contributes nothing.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_textured_wboit_material_alpha(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    uint8_t full[3] = {0}, half[3] = {0}, half_base[3] = {0}, zero[3] = {0};
    bool ok = true;
    if (!_wboit_material_pixel(suite, 1.0f, 1.0f, full, &ok))
        return 0;
    AT(_wboit_material_pixel(suite, 0.5f, 1.0f, half, &ok));
    AT(_wboit_material_pixel(suite, 1.0f, 0.5f, half_base, &ok));
    AT(_wboit_material_pixel(suite, 0.0f, 1.0f, zero, &ok));
    AT(ok);

    AT(full[0] > 240);
    AT(half[0] > 20);
    AT(full[0] > half[0] + 20);
    AT(_px_diff(half, half_base) <= 3);
    AT(_px_near(zero, 0, 0, 0, 2));
    return 0;
}



/**
 * Linear and nearest sampling both render the expected color at texel centers.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_planes_textured_sampling_filters(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    // Row 0 (top): red, green; row 1 (bottom): blue, white.
    static const uint8_t pixels[2 * 2 * 4] = {
        255, 0, 0, 255, 0,   255, 0,   255, //
        0,   0, 255, 255, 255, 255, 255, 255, //
    };
    const DvzFieldFilter filters[2] = {DVZ_FIELD_FILTER_NEAREST, DVZ_FIELD_FILTER_LINEAR};
    for (uint32_t i = 0; i < 2; i++)
    {
        DvzFigure* figure = NULL;
        DvzPanel* panel = NULL;
        DvzScene* scene = _plane_scene(&figure, &panel);
        PlaneDesc desc = _plane_desc(pixels, 2, 2, 0.5f);
        desc.filter = filters[i];
        AT(_plane_add(scene, panel, &desc) != NULL);
        TstScientificCapture cap = _plane_capture(suite, scene, figure);
        if (cap.skipped)
            return 0;
        AT(cap.rgba != NULL);
        // Pixel centers sit half a pixel off the texel centers; linear filtering then mixes in
        // about 1.5% of the neighbor texel, which the sRGB output encoding magnifies.
        int tol = filters[i] == DVZ_FIELD_FILTER_LINEAR ? 48 : 8;
        AT(_px_near(_quadrant(&cap, 0, 0), 255, 0, 0, tol));
        AT(_px_near(_quadrant(&cap, 1, 0), 0, 255, 0, tol));
        AT(_px_near(_quadrant(&cap, 0, 1), 0, 0, 255, tol));
        AT(_px_near(_quadrant(&cap, 1, 1), 255, 255, 255, tol));
        _test_scientific_capture_release(&cap);
    }
    return 0;
}



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

void _test_scientific_planes_register(TstSuite* suite, const char* tags)
{
    TstCaseDesc mixed = tst_case_desc(
        "scientific_planes_mixed_wboit_wgsl_emission",
        "test_scientific_planes_mixed_wboit_wgsl_emission",
        test_scientific_planes_mixed_wboit_wgsl_emission);
    mixed.tags = tags;
    tst_suite_add_case(suite, mixed);

    ANN(suite);

    TstCaseDesc desc = tst_case_desc(
        "scientific_planes_textured_pipeline_facts",
        "test_scientific_planes_textured_pipeline_facts",
        test_scientific_planes_textured_pipeline_facts);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);

    _test_scientific_add_gpu_case(
        suite, "scientific_planes_textured_mask_cutoff",
        test_scientific_planes_textured_mask_cutoff, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_planes_textured_mask_cutoff_equality",
        test_scientific_planes_textured_mask_cutoff_equality, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_planes_textured_mask_depth",
        test_scientific_planes_textured_mask_depth, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_planes_textured_wboit_intersecting",
        test_scientific_planes_textured_wboit_intersecting, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_planes_textured_wboit_material_alpha",
        test_scientific_planes_textured_wboit_material_alpha, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_planes_textured_sampling_filters",
        test_scientific_planes_textured_sampling_filters, tags);
}
