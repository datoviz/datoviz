/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  RC4 scientific 3D tests: cross-visual query arbitration (T05)                                */
/*************************************************************************************************/

/* Behavior cases render through an offscreen app view and resolve `dvz_panel_query_px()` with the
 * GPU identity pass. Visuals are stacked along the camera axis at the panel centre; each case is
 * repeated with reversed attachment order so the answer must come from depth, not order. The
 * token-range and WGSL-emission cases are unit checks that do not resolve a GPU query. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "../query/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/geom.h"
#include "datoviz/scene.h"
#include "frame_plan/emit.h"
#include "scientific.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define SQ_SIZE   64
#define SQ_CENTER 32.0
#define SQ_NEAR   0.5f
#define SQ_MID    0.0f
#define SQ_FAR    -0.5f

/* Semantic link keys exercising sign and high-bit round trips. */
#define SQ_KEY_NEG315   ((uint64_t)(int64_t)-315)
#define SQ_KEY_INT64MIN ((uint64_t)INT64_MIN)
#define SQ_KEY_HIGHBIT  UINT64_C(0x8000000000000001)



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * The frozen token map encodes compact ranges, one blocker token and explicit overflow errors.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_token_ranges(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    /* Outside an identity pass, family IDs are untouched. */
    DvzSceneQueryBuildContext ctx = {0};
    uint32_t ids[3] = {1, 0, 3};
    AT(_dvz_scene_query_encode_ids(&ctx, ids, 3));
    AT(ids[0] == 1 && ids[1] == 0 && ids[2] == 3);
    AT(_dvz_scene_query_encode_draw_index(&ctx, UINT64_C(1) << 40));

    /* Selectable range: [base, base + max_id), zero stays a miss. */
    DvzSceneQueryIdentity identity = {.token_base = 10};
    ctx.identity = &identity;
    AT(_dvz_scene_query_encode_ids(&ctx, ids, 3));
    AT(ids[0] == 10 && ids[1] == 0 && ids[2] == 12);
    AT(identity.token_count == 3);
    AT(!identity.draw_index_tokens);

    /* Blocker: every covered element maps to one reserved token. */
    uint32_t blocker_ids[3] = {1, 2, 0};
    identity = (DvzSceneQueryIdentity){.token_base = 5, .blocker = true};
    AT(_dvz_scene_query_encode_ids(&ctx, blocker_ids, 3));
    AT(blocker_ids[0] == 5 && blocker_ids[1] == 5 && blocker_ids[2] == 0);
    AT(identity.token_count == 1);

    /* u32 token range overflow is reported, never wrapped. */
    uint32_t big_ids[2] = {1, 2};
    identity = (DvzSceneQueryIdentity){.token_base = UINT32_MAX};
    AT(!_dvz_scene_query_encode_ids(&ctx, big_ids, 2));
    AT(identity.overflow);

    /* Draw-index families: the shader offset holds 24 bits. */
    identity = (DvzSceneQueryIdentity){.token_base = DVZ_SCENE_QUERY_TOKEN_MAX_OFFSET + 1u};
    AT(_dvz_scene_query_encode_draw_index(&ctx, 4));
    AT(identity.draw_index_tokens && identity.token_count == 4);
    identity = (DvzSceneQueryIdentity){.token_base = DVZ_SCENE_QUERY_TOKEN_MAX_OFFSET + 2u};
    AT(!_dvz_scene_query_encode_draw_index(&ctx, 1));
    AT(identity.overflow);
    identity = (DvzSceneQueryIdentity){.token_base = 2};
    AT(!_dvz_scene_query_encode_draw_index(&ctx, UINT32_MAX));
    AT(identity.overflow);
    return 0;
}



/**
 * Add a visual to a panel with item queries enabled.
 *
 * @param panel destination panel
 * @param visual visual
 * @return the visual, or NULL on failure
 */
static DvzVisual* _sq_wgsl_attach(DvzPanel* panel, DvzVisual* visual)
{
    if (visual == NULL)
        return NULL;
    dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
    return dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK ? visual : NULL;
}



/**
 * Add mesh, textured mesh, path and segment visuals to a world panel for query emission.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @return 0 on success
 */
static int _sq_wgsl_visuals(DvzScene* scene, DvzPanel* panel)
{
    vec3 tri[3] = {{-0.5f, -0.5f, 0.0f}, {0.5f, -0.5f, 0.0f}, {0.0f, 0.5f, 0.0f}};
    vec3 normals[3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    vec2 uv[3] = {{0, 1}, {1, 1}, {0.5f, 0}};
    DvzColor colors[3] = {{200, 80, 40, 255}, {200, 80, 40, 255}, {200, 80, 40, 255}};

    DvzVisual* mesh = dvz_mesh(scene, 0);
    AT(mesh != NULL);
    AT(dvz_visual_set_data(mesh, "position", tri, 3) == DVZ_OK);
    AT(dvz_visual_set_data(mesh, "color", colors, 3) == DVZ_OK);
    AT(_sq_wgsl_attach(panel, mesh) != NULL);

    static const uint8_t pixels[2 * 2 * 4] = {
        255, 255, 255, 0, 255, 255, 255, 255, 255, 255, 255, 0, 255, 255, 255, 255};
    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    field_desc.color_role = DVZ_COLOR_ROLE_LINEAR_COLOR;
    field_desc.width = 2;
    field_desc.height = 2;
    DvzSampledField* field = dvz_sampled_field(scene, &field_desc);
    AT(field != NULL);
    DvzFieldDataView view = dvz_field_data_view();
    view.data = pixels;
    view.bytes_per_row = 2 * 4;
    view.rows_per_image = 2;
    AT(dvz_sampled_field_set_data(field, &view) == DVZ_OK);
    DvzVisual* plane = dvz_mesh(scene, 0);
    AT(plane != NULL);
    AT(dvz_visual_set_data(plane, "position", tri, 3) == DVZ_OK);
    AT(dvz_visual_set_data(plane, "color", colors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(plane, "normal", normals, 3) == DVZ_OK);
    AT(dvz_visual_set_data(plane, "texcoords", uv, 3) == DVZ_OK);
    AT(dvz_visual_set_field(plane, "texture", field) == DVZ_OK);
    AT(dvz_visual_set_alpha_mode(plane, DVZ_ALPHA_MASK) == DVZ_OK);
    AT(_sq_wgsl_attach(panel, plane) != NULL);

    DvzVisual* path = dvz_path(scene, 0);
    AT(path != NULL);
    vec3 ppos[3] = {{-0.8f, 0.0f, 0.2f}, {0.0f, 0.2f, 0.2f}, {0.8f, 0.0f, 0.2f}};
    float widths[3] = {8.0f, 8.0f, 8.0f};
    AT(dvz_visual_set_data(path, "position", ppos, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "line_width", widths, 3) == DVZ_OK);
    AT(_sq_wgsl_attach(panel, path) != NULL);

    DvzVisual* segment = dvz_segment(scene, 0);
    AT(segment != NULL);
    vec3 start[1] = {{-0.6f, -0.2f, 0.1f}};
    vec3 end[1] = {{0.6f, -0.2f, 0.1f}};
    float width[1] = {6.0f};
    AT(dvz_visual_set_data(segment, "position_start", start, 1) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "position_end", end, 1) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "color", colors, 1) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "line_width", width, 1) == DVZ_OK);
    AT(_sq_wgsl_attach(panel, segment) != NULL);
    return 0;
}



/**
 * Each production single-visual query plan for mesh, textured mesh, path and segment emits
 * self-contained WGSL for its query stages. This is a shader-emission unit check: it does not
 * resolve a query; picking behavior is covered by the GPU cases and the browser smoke.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_wgsl_emission(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[2] = 4.0f;
    camera.view.up[1] = 1.0f;
    camera.projection.fov_y = 0.66f;
    camera.projection.near_clip = 0.05f;
    camera.projection.far_clip = 100.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
    AT(_sq_wgsl_visuals(scene, panel) == 0);
    AT(panel->visual_count == 4);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_readback = true;
    caps.shader_format_wgsl = true;
    caps.shader_format_glsl = false;
    DvzPendingQueryRequest pending = {
        .panel = panel,
        .x = 32.0,
        .y = 32.0,
        .request =
            {DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 1,
             .target = DVZ_SCENE_TARGET_ITEM},
    };
    vec2 ndc = {0};
    AT(_scene_query_request_ndc(figure, panel, pending.x, pending.y, ndc));
    uint32_t target_width = 0;
    uint32_t target_height = 0;
    AT(_dvz_scene_query_target_extent(figure, panel, &target_width, &target_height));

    // Build each family's production single-visual plan (the route browser query packets use)
    // and emit it as WGSL. The multi-visual identity pass is covered by the GPU cases below.
    DvzFramePlanEmitter* emitter = dvz_frame_plan_emitter();
    ANN(emitter);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    cfg.target_width = target_width;
    cfg.target_height = target_height;
    cfg.color_target_format = DVZ_FORMAT_R32_UINT;
    uint32_t modules = 0;
    bool path_vert = false, path_frag = false, segment_vert = false, segment_frag = false;
    bool textured_vert = false, textured_frag = false, primitive_frag = false;
    for (uint32_t v = 0; v < panel->visual_count; v++)
    {
        DvzVisual* visual = panel->visuals[v].visual;
        const DvzSceneQueryFamilyOps* ops =
            _dvz_scene_query_family_ops_for_visual(panel, visual, &pending.request);
        AT(ops != NULL && ops->build != NULL);
        DvzSceneQueryBuildContext build = {
            .figure = figure,
            .panel = panel,
            .visual = visual,
            .executor = &scene->query_executor,
            .pending = &pending,
            .caps = &caps,
            .profile = DVZ_QUERY_PROFILE_U32_R32,
        };
        build.request_ndc[0] = ndc[0];
        build.request_ndc[1] = ndc[1];
        DvzSceneQueryPlan query_plan = {0};
        AT(ops->build(&build, &query_plan));
        ANN(query_plan.scratch.plan);
        AT(dvz_frame_plan_render_metadata_complete(query_plan.scratch.plan));

        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = dvz_frame_plan_emitter_emit_drp2(
            emitter, query_plan.scratch.plan, &caps, &report, &cfg);
        for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
            log_warn("wgsl query emission diagnostic: %s", dvz_diagnostic_report_get(&report, i));
        AT(stream != NULL);
        AT(dvz_diagnostic_report_count(&report) == 0);
        for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
        {
            const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
            if (cmd->type != DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE)
                continue;
            modules++;
            const char* code = cmd->u.create_shader_module.code;
            AT(strcmp(cmd->u.create_shader_module.format, "wgsl") == 0);
            AT(code != NULL && code[0] != '\0');
            AT(strstr(code, "#include") == NULL);
            path_vert = path_vert || strstr(code, "scene.path query_u32 vertex") != NULL;
            path_frag = path_frag || strstr(code, "scene.path query_u32 fragment") != NULL;
            segment_vert = segment_vert || strstr(code, "scene.segment query_u32 vertex") != NULL;
            segment_frag =
                segment_frag || strstr(code, "scene.segment query_u32 fragment") != NULL;
            textured_vert =
                textured_vert || strstr(code, "scene.mesh textured_query_u32 vertex") != NULL;
            textured_frag =
                textured_frag || strstr(code, "scene.mesh textured_query_u32 fragment") != NULL;
            primitive_frag = primitive_frag ||
                             strstr(code, "scene.primitive query_u32 fragment") != NULL ||
                             strstr(code, "scene.primitive query_valid_u32 fragment") != NULL;
        }
        dvz_drp2_stream_destroy(stream);
        _scene_query_scratch_destroy(&query_plan.scratch);
    }
    AT(modules >= 8);
    AT(path_vert && path_frag);
    AT(segment_vert && segment_frag);
    AT(textured_vert && textured_frag);
    AT(primitive_frag);

    dvz_frame_plan_emitter_destroy(emitter);
    dvz_scene_destroy(scene);
    return 0;
}



/* Textured-mesh inputs the query may be unable to mirror (gap cases of the coverage query). */
typedef enum
{
    SQ_FALLBACK_EXTERNAL,
    SQ_FALLBACK_NO_TEXCOORDS,
    SQ_FALLBACK_UNLIT_NO_NORMALS,
    SQ_FALLBACK_LIMB_NO_NORMALS,
    SQ_FALLBACK_COUNT,
} SqFallback;



/**
 * Create a textured quad whose texture column 1 (under the panel centre) is fully transparent.
 *
 * The quad matches `_sq_mesh()`. The variant removes one rendering input or backs the field with
 * an external scene buffer holding the same texels.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @param variant gap case
 * @return the textured mesh, or NULL on failure
 */
static DvzVisual* _sq_fallback_plane(DvzScene* scene, DvzPanel* panel, SqFallback variant)
{
    DvzVisual* plane = dvz_mesh(scene, 0);
    if (plane == NULL)
        return NULL;
    dvz_visual_set_query_capabilities(plane, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 pos[6] = {
        {-1.0f, -1.0f, SQ_NEAR}, {-1.0f, 0.6f, SQ_NEAR}, {0.6f, -1.0f, SQ_NEAR},
        {0.6f, -1.0f, SQ_NEAR},  {-1.0f, 0.6f, SQ_NEAR}, {0.6f, 0.6f, SQ_NEAR},
    };
    DvzColor color[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
        color[i] = (DvzColor){200, 120, 40, 255};
    vec3 normals[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    vec2 uv[6] = {{0, 1}, {0, 0}, {1, 1}, {1, 1}, {0, 0}, {1, 0}};
    uint8_t pixels[2 * 2 * 4] = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        pixels[4 * i + 0] = 90;
        pixels[4 * i + 1] = 200;
        pixels[4 * i + 2] = 90;
        pixels[4 * i + 3] = (i % 2) == 1 ? 0 : 255;
    }

    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    field_desc.color_role = DVZ_COLOR_ROLE_LINEAR_COLOR;
    field_desc.width = 2;
    field_desc.height = 2;
    DvzSampledField* field = dvz_sampled_field(scene, &field_desc);
    if (field == NULL)
        return NULL;
    if (variant == SQ_FALLBACK_EXTERNAL)
    {
        DvzSceneBuffer* buffer = dvz_scene_buffer(
            scene, &(DvzSceneBufferDesc){
                       DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                       .usage = DVZ_SCENE_BUFFER_USAGE_COPY_SRC, .stride = 4,
                       .byte_size = sizeof(pixels)});
        if (buffer == NULL ||
            dvz_scene_buffer_set_data(buffer, pixels, sizeof(pixels)) != DVZ_OK ||
            dvz_sampled_field_set_buffer(field, buffer) != DVZ_OK)
        {
            return NULL;
        }
    }
    else
    {
        DvzFieldDataView view = dvz_field_data_view();
        view.data = pixels;
        view.bytes_per_row = 2 * 4;
        view.rows_per_image = 2;
        if (dvz_sampled_field_set_data(field, &view) != DVZ_OK)
            return NULL;
    }

    bool with_normals =
        variant != SQ_FALLBACK_UNLIT_NO_NORMALS && variant != SQ_FALLBACK_LIMB_NO_NORMALS;
    DvzMaterialDesc material = dvz_material_desc();
    material.model = variant == SQ_FALLBACK_LIMB_NO_NORMALS ? DVZ_MATERIAL_MODEL_LIMB
                                                            : DVZ_MATERIAL_MODEL_UNLIT;
    DvzFieldSamplingDesc sampling = dvz_field_sampling_desc();
    sampling.min_filter = DVZ_FIELD_FILTER_NEAREST;
    sampling.mag_filter = DVZ_FIELD_FILTER_NEAREST;
    if (dvz_visual_set_data(plane, "position", pos, 6) != DVZ_OK ||
        dvz_visual_set_data(plane, "color", color, 6) != DVZ_OK ||
        (with_normals && dvz_visual_set_data(plane, "normal", normals, 6) != DVZ_OK) ||
        (variant != SQ_FALLBACK_NO_TEXCOORDS &&
         dvz_visual_set_data(plane, "texcoords", uv, 6) != DVZ_OK) ||
        dvz_visual_set_field(plane, "texture", field) != DVZ_OK ||
        dvz_visual_set_field_sampling(plane, "texture", &sampling) != DVZ_OK ||
        dvz_visual_set_material(plane, &material) != DVZ_OK ||
        dvz_panel_add_visual(panel, plane, NULL) != DVZ_OK)
    {
        return NULL;
    }
    return plane;
}



/**
 * Return whether a frame plan uploads a texture resource.
 *
 * @param plan frame plan
 * @return true when one upload node carries texture dimensions
 */
static bool _sq_plan_uploads_texture(const DvzFramePlan* plan)
{
    for (uint32_t i = 0; plan != NULL && i < plan->count; i++)
    {
        const DvzFramePlanNode* node = &plan->nodes[i];
        if (node->type == DVZ_FRAME_PLAN_NODE_UPLOAD && node->u.upload.texture_width > 0)
            return true;
    }
    return false;
}



/**
 * A textured mesh whose coverage the query cannot evaluate never reports a geometry-only hit.
 *
 * An externally backed field, missing texcoords and missing normals (unlit or limb) draw the
 * geometry with no texture and turn a frontmost token into an explicit unsupported result for
 * the plane, with a warning naming the missing input. Rendering rejects a textured mesh without
 * texcoords or normals too, so the query never claims coverage for a mesh that cannot render.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_textured_fallback(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t v = 0; v < SQ_FALLBACK_COUNT; v++)
    {
        SqFallback variant = (SqFallback)v;
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, SQ_SIZE, SQ_SIZE, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzCameraDesc camera = dvz_camera_desc();
        camera.view.eye[2] = 4.0f;
        camera.view.up[1] = 1.0f;
        camera.projection.fov_y = 0.66f;
        camera.projection.near_clip = 0.05f;
        camera.projection.far_clip = 100.0f;
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        DvzVisual* plane = _sq_fallback_plane(scene, panel, variant);
        AT(plane != NULL);

        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.supports_readback = true;
        if (variant == SQ_FALLBACK_NO_TEXCOORDS || variant == SQ_FALLBACK_UNLIT_NO_NORMALS)
        {
            // Rendering rejects a textured mesh without texcoords or normals.
            DvzDiagnosticReport report;
            dvz_diagnostic_report_init(&report);
            tst_expect_error_begin(suite);
            DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, NULL);
            (void)tst_expect_error_end(suite);
            AT(artifact == NULL);
            bool texcoords_reported = false;
            for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
            {
                texcoords_reported =
                    texcoords_reported ||
                    strstr(dvz_diagnostic_report_get(&report, i), "normal/texcoords") != NULL;
            }
            AT(texcoords_reported);
        }

        DvzPendingQueryRequest pending = {
            .panel = panel,
            .x = SQ_CENTER,
            .y = SQ_CENTER,
            .request =
                {DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 1,
                 .target = DVZ_SCENE_TARGET_ITEM},
        };
        const DvzSceneQueryFamilyOps* ops =
            _dvz_scene_query_family_ops_for_visual(panel, plane, &pending.request);
        AT(ops != NULL && ops->build != NULL && ops->decode != NULL);
        DvzSceneQueryBuildContext build = {
            .figure = figure,
            .panel = panel,
            .visual = plane,
            .executor = &scene->query_executor,
            .pending = &pending,
            .caps = &caps,
            .profile = DVZ_QUERY_PROFILE_U32_R32,
        };
        AT(_scene_query_request_ndc(figure, panel, pending.x, pending.y, build.request_ndc));
        DvzSceneQueryPlan plan = {0};
        AT(ops->build(&build, &plan));
        // Unevaluable coverage draws geometry only, without uploading the texture.
        AT(!_sq_plan_uploads_texture(plan.scratch.plan));

        // A miss stays a miss: the family yields to the next candidate.
        uint32_t token = 0;
        DvzSceneQueryDecodeContext decode = {
            .build = &build,
            .plan = &plan,
            .bytes = (const uint8_t*)&token,
            .byte_size = sizeof(token),
        };
        DvzQueryResult result = {0};
        AT(!ops->decode(&decode, &result));

        token = 1;
        result = (DvzQueryResult){0};
        AT_EXPECTED_LOG_STRICT(suite, LOG_WARN, ops->decode(&decode, &result));
        AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
        AT(!result.hit);
        AT(result.visual_id == _scene_visual_public_id(scene, plane));
        AT(result.visual_family == DVZ_SCENE_VISUAL_FAMILY_MESH);
        _scene_query_scratch_destroy(&plan.scratch);
        dvz_scene_destroy(scene);
    }
    return 0;
}



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef enum
{
    SQ_MESH,
    SQ_POINT,
    SQ_SPHERE,
    SQ_PATH,
} SqKind;

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    uint64_t request_id;
} SqFixture;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Create a scene with one perspective world panel looking down -z from z = 4.
 *
 * @param fx output fixture
 * @return 0 on success
 */
static int _sq_scene(SqFixture* fx)
{
    ANN(fx);
    *fx = (SqFixture){0};
    fx->scene = dvz_scene();
    ANN(fx->scene);
    fx->figure = dvz_figure(fx->scene, SQ_SIZE, SQ_SIZE, 0);
    ANN(fx->figure);
    fx->panel = dvz_panel_full(fx->figure);
    ANN(fx->panel);
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[0] = 0.0f;
    camera.view.eye[1] = 0.0f;
    camera.view.eye[2] = 4.0f;
    camera.view.target[0] = 0.0f;
    camera.view.target[1] = 0.0f;
    camera.view.target[2] = 0.0f;
    camera.view.up[0] = 0.0f;
    camera.view.up[1] = 1.0f;
    camera.view.up[2] = 0.0f;
    camera.projection.fov_y = 0.66f;
    camera.projection.near_clip = 0.05f;
    camera.projection.far_clip = 100.0f;
    AT(dvz_panel_set_camera_desc(fx->panel, &camera) == DVZ_OK);
    fx->request_id = 1;
    return 0;
}



/**
 * Open the offscreen app view after all visuals are attached.
 *
 * @param suite active test context
 * @param fx fixture
 * @param out_opened output: false after a GPU-fixture skip
 * @return 0 on success
 */
static int _sq_open(TstContext* suite, SqFixture* fx, bool* out_opened)
{
    ANN(suite);
    ANN(fx);
    ANN(out_opened);
    *out_opened = false;
    fx->app = _test_scientific_app(suite, fx->scene);
    if (fx->app == NULL)
        return 0;
    fx->view = dvz_view_offscreen(fx->app, fx->figure, SQ_SIZE, SQ_SIZE);
    AT(fx->view != NULL);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    *out_opened = true;
    return 0;
}



/**
 * Release the app and scene.
 *
 * @param fx fixture
 */
static void _sq_close(SqFixture* fx)
{
    ANN(fx);
    if (fx->app != NULL)
        dvz_app_destroy(fx->app);
    dvz_scene_destroy(fx->scene);
    *fx = (SqFixture){0};
}



/**
 * Query one panel pixel through the app frame loop and return the single result.
 *
 * @param fx fixture
 * @param x panel x coordinate in pixels
 * @param y panel y coordinate in pixels
 * @param target query target
 * @param out output query result
 * @return 0 on success
 */
static int
_sq_query_px(SqFixture* fx, double x, double y, DvzSceneTargetKind target, DvzQueryResult* out)
{
    ANN(fx);
    ANN(out);
    uint64_t request_id = fx->request_id++;
    AT(dvz_panel_query_px(
           fx->panel, x, y,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
               .target = target}) == DVZ_OK);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(fx->scene, &result));
    AT(result.request_id == request_id);
    DvzQueryResult extra = {0};
    AT(!dvz_scene_poll_query(fx->scene, &extra));
    *out = result;
    return 0;
}



/**
 * Query the panel centre through the app frame loop and return the single result.
 *
 * @param fx fixture
 * @param target query target
 * @param out output query result
 * @return 0 on success
 */
static int _sq_query(SqFixture* fx, DvzSceneTargetKind target, DvzQueryResult* out)
{
    return _sq_query_px(fx, SQ_CENTER, SQ_CENTER, target, out);
}



/**
 * Return the public id of a visual.
 *
 * @param fx fixture
 * @param visual visual
 * @return scene-local public visual id
 */
static uint64_t _sq_id(const SqFixture* fx, const DvzVisual* visual)
{
    return _scene_visual_public_id(fx->scene, visual);
}



/**
 * Create a two-triangle quad at depth z; the panel centre lies inside face 1.
 *
 * @param fx fixture
 * @param z quad depth (larger is nearer the camera)
 * @param caps query capabilities
 * @param alpha vertex color alpha
 * @return the mesh
 */
static DvzVisual* _sq_mesh(SqFixture* fx, float z, uint32_t caps, uint8_t alpha)
{
    DvzVisual* mesh = dvz_mesh(fx->scene, 0);
    ANN(mesh);
    bool ok = true;
    dvz_visual_set_query_capabilities(mesh, caps);
    vec3 pos[6] = {
        {-1.0f, -1.0f, z}, {-1.0f, 0.6f, z}, {0.6f, -1.0f, z},
        {0.6f, -1.0f, z},  {-1.0f, 0.6f, z}, {0.6f, 0.6f, z},
    };
    DvzColor color[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
        color[i] = (DvzColor){200, 120, 40, alpha};
    ok = ok && (dvz_visual_set_data(mesh, "position", pos, 6) == 0);
    ok = ok && (dvz_visual_set_data(mesh, "color", color, 6) == 0);
    return ok ? mesh : NULL;
}



/**
 * Create one visual of a family centred on the camera axis at depth z.
 *
 * @param fx fixture
 * @param kind family
 * @param z depth (larger is nearer the camera)
 * @param caps query capabilities
 * @param alpha color alpha
 * @return the visual
 */
static DvzVisual* _sq_visual(SqFixture* fx, SqKind kind, float z, uint32_t caps, uint8_t alpha)
{
    DvzColor color = {40, 160, 220, alpha};
    DvzVisual* visual = NULL;
    bool ok = true;
    switch (kind)
    {
    case SQ_MESH:
        return _sq_mesh(fx, z, caps, alpha);
    case SQ_POINT:
    {
        visual = dvz_point(fx->scene, 0);
        ANN(visual);
        vec3 pos[1] = {{0.0f, 0.0f, z}};
        float size[1] = {24.0f};
        ok = ok && (dvz_visual_set_data(visual, "position", pos, 1) == 0);
        ok = ok && (dvz_visual_set_data(visual, "color", &color, 1) == 0);
        ok = ok && (dvz_visual_set_data(visual, "size", size, 1) == 0);
        break;
    }
    case SQ_SPHERE:
    {
        visual = dvz_sphere(fx->scene, 0);
        ANN(visual);
        vec3 pos[1] = {{0.0f, 0.0f, z}};
        float radius[1] = {0.3f};
        ok = ok && (dvz_visual_set_data(visual, "position", pos, 1) == 0);
        ok = ok && (dvz_visual_set_data(visual, "color", &color, 1) == 0);
        ok = ok && (dvz_visual_set_data(visual, "radius", radius, 1) == 0);
        break;
    }
    case SQ_PATH:
    {
        visual = dvz_path(fx->scene, 0);
        ANN(visual);
        vec3 pos[3] = {{-0.8f, 0.0f, z}, {0.4f, 0.0f, z}, {0.8f, 0.0f, z}};
        DvzColor colors[3] = {color, color, color};
        float width[3] = {16.0f, 16.0f, 16.0f};
        ok = ok && (dvz_visual_set_data(visual, "position", pos, 3) == 0);
        ok = ok && (dvz_visual_set_data(visual, "color", colors, 3) == 0);
        ok = ok && (dvz_visual_set_data(visual, "line_width", width, 3) == 0);
        break;
    }
    default:
        break;
    }
    ANN(visual);
    dvz_visual_set_query_capabilities(visual, caps);
    return ok ? visual : NULL;
}



/**
 * Create an opaque-textured, alpha-masked plane covering the panel centre at depth z.
 *
 * @param fx fixture
 * @param z plane depth (larger is nearer the camera)
 * @param caps query capabilities
 * @return the textured mesh, or NULL on failure
 */
static DvzVisual* _sq_textured_plane(SqFixture* fx, float z, uint32_t caps)
{
    DvzVisual* plane = _sq_mesh(fx, z, caps, 255);
    if (plane == NULL)
        return NULL;
    vec3 normals[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    vec2 uv[6] = {{0, 1}, {0, 0}, {1, 1}, {1, 1}, {0, 0}, {1, 0}};
    uint8_t pixels[2 * 2 * 4] = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        pixels[4 * i + 0] = 90;
        pixels[4 * i + 1] = 200;
        pixels[4 * i + 2] = 90;
        pixels[4 * i + 3] = 255;
    }
    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    field_desc.color_role = DVZ_COLOR_ROLE_LINEAR_COLOR;
    field_desc.width = 2;
    field_desc.height = 2;
    DvzSampledField* field = dvz_sampled_field(fx->scene, &field_desc);
    if (field == NULL)
        return NULL;
    DvzFieldDataView view = dvz_field_data_view();
    view.data = pixels;
    view.bytes_per_row = 2 * 4;
    view.rows_per_image = 2;
    if (dvz_sampled_field_set_data(field, &view) != DVZ_OK ||
        dvz_visual_set_data(plane, "normal", normals, 6) != DVZ_OK ||
        dvz_visual_set_data(plane, "texcoords", uv, 6) != DVZ_OK ||
        dvz_visual_set_field(plane, "texture", field) != DVZ_OK ||
        dvz_visual_set_alpha_mode(plane, DVZ_ALPHA_MASK) != DVZ_OK ||
        dvz_visual_set_alpha_cutoff(plane, 0.5f) != DVZ_OK)
    {
        return NULL;
    }
    return plane;
}



/**
 * Create a triangle at depth z whose first corner (bottom left) has zero vertex alpha.
 *
 * At z = SQ_NEAR the corners project to about (16, 48), (48, 48) and (32, 16) pixels.
 *
 * @param fx fixture
 * @param z triangle depth (larger is nearer the camera)
 * @param caps query capabilities
 * @param mode alpha mode
 * @return the mesh, or NULL on failure
 */
static DvzVisual* _sq_corner_triangle(SqFixture* fx, float z, uint32_t caps, DvzAlphaMode mode)
{
    DvzVisual* tri = dvz_mesh(fx->scene, 0);
    ANN(tri);
    dvz_visual_set_query_capabilities(tri, caps);
    vec3 pos[3] = {{-0.6f, -0.6f, z}, {0.6f, -0.6f, z}, {0.0f, 0.6f, z}};
    DvzColor color[3] = {{220, 40, 40, 0}, {220, 40, 40, 255}, {220, 40, 40, 255}};
    if (dvz_visual_set_data(tri, "position", pos, 3) != DVZ_OK ||
        dvz_visual_set_data(tri, "color", color, 3) != DVZ_OK ||
        dvz_visual_set_alpha_mode(tri, mode) != DVZ_OK)
    {
        return NULL;
    }
    return tri;
}



/* One textured-plane coverage case for the cutout query test. */
typedef struct
{
    const char* label;
    DvzAlphaMode mode;
    uint8_t center_alpha;
    uint8_t vertex_alpha;
    float opacity;
    float cutoff;
    bool covered;
} SqCutout;



/**
 * Create a textured plane whose texel under the panel centre has its own alpha.
 *
 * The quad matches `_sq_mesh()`, so the panel centre samples u = 0.625, v = 0.375. Texture
 * column 1 (both rows) carries `center_alpha` and column 0 is opaque, so the result depends on
 * the sampled texel, not on the whole visual. Sampling is nearest and the material unlit.
 *
 * @param fx fixture
 * @param z plane depth (larger is nearer the camera)
 * @param caps query capabilities
 * @param cutout coverage case
 * @return the textured mesh, or NULL on failure
 */
static DvzVisual* _sq_cutout_plane(SqFixture* fx, float z, uint32_t caps, const SqCutout* cutout)
{
    DvzVisual* plane = _sq_mesh(fx, z, caps, cutout->vertex_alpha);
    if (plane == NULL)
        return NULL;
    vec3 normals[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    vec2 uv[6] = {{0, 1}, {0, 0}, {1, 1}, {1, 1}, {0, 0}, {1, 0}};
    uint8_t pixels[2 * 2 * 4] = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        pixels[4 * i + 0] = 90;
        pixels[4 * i + 1] = 200;
        pixels[4 * i + 2] = 90;
        pixels[4 * i + 3] = (i % 2) == 1 ? cutout->center_alpha : 255;
    }
    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    field_desc.color_role = DVZ_COLOR_ROLE_LINEAR_COLOR;
    field_desc.width = 2;
    field_desc.height = 2;
    DvzSampledField* field = dvz_sampled_field(fx->scene, &field_desc);
    if (field == NULL)
        return NULL;
    DvzFieldDataView view = dvz_field_data_view();
    view.data = pixels;
    view.bytes_per_row = 2 * 4;
    view.rows_per_image = 2;
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.opacity = cutout->opacity;
    DvzFieldSamplingDesc sampling = dvz_field_sampling_desc();
    sampling.min_filter = DVZ_FIELD_FILTER_NEAREST;
    sampling.mag_filter = DVZ_FIELD_FILTER_NEAREST;
    if (dvz_sampled_field_set_data(field, &view) != DVZ_OK ||
        dvz_visual_set_data(plane, "normal", normals, 6) != DVZ_OK ||
        dvz_visual_set_data(plane, "texcoords", uv, 6) != DVZ_OK ||
        dvz_visual_set_field(plane, "texture", field) != DVZ_OK ||
        dvz_visual_set_field_sampling(plane, "texture", &sampling) != DVZ_OK ||
        dvz_visual_set_material(plane, &material) != DVZ_OK ||
        dvz_visual_set_alpha_mode(plane, cutout->mode) != DVZ_OK ||
        dvz_visual_set_alpha_cutoff(plane, cutout->cutoff) != DVZ_OK)
    {
        return NULL;
    }
    return plane;
}


/**
 * Return the query result family of one test kind.
 *
 * @param kind test kind
 * @return public visual family
 */
static DvzSceneVisualFamily _sq_family(SqKind kind)
{
    switch (kind)
    {
    case SQ_POINT:
        return DVZ_SCENE_VISUAL_FAMILY_POINT;
    case SQ_SPHERE:
        return DVZ_SCENE_VISUAL_FAMILY_SPHERE;
    case SQ_PATH:
        return DVZ_SCENE_VISUAL_FAMILY_PATH;
    case SQ_MESH:
    default:
        return DVZ_SCENE_VISUAL_FAMILY_MESH;
    }
}



/**
 * Attach two visuals in the requested order.
 *
 * @param fx fixture
 * @param a first visual
 * @param b second visual
 * @param reversed whether b is attached first
 * @return 0 on success
 */
static int _sq_attach(SqFixture* fx, DvzVisual* a, DvzVisual* b, bool reversed)
{
    AT(a != NULL && b != NULL);
    AT(dvz_panel_add_visual(fx->panel, reversed ? b : a, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(fx->panel, reversed ? a : b, NULL) == DVZ_OK);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Two overlapping meshes: FACE and ITEM resolve the nearer mesh in both attachment orders and
 * keep its signed and high-bit semantic link keys.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_two_meshes_nearest(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t order = 0; order < 2; order++)
    {
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        uint32_t caps = DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE;
        DvzVisual* near_mesh = _sq_mesh(&fx, SQ_NEAR, caps, 255);
        DvzVisual* far_mesh = _sq_mesh(&fx, SQ_FAR, caps, 255);
        DvzLinkChannel* channel = dvz_link_channel(fx.scene, "regions");
        ANN(channel);
        uint64_t near_item[1] = {SQ_KEY_NEG315};
        uint64_t near_faces[2] = {SQ_KEY_HIGHBIT, SQ_KEY_INT64MIN};
        uint64_t far_item[1] = {7};
        uint64_t far_faces[2] = {11, 12};
        AT(dvz_visual_set_link_keys(near_mesh, channel, near_item, 1) == DVZ_OK);
        AT(dvz_visual_set_target_link_keys(
               near_mesh, DVZ_SCENE_TARGET_FACE, channel, near_faces, 2) == DVZ_OK);
        AT(dvz_visual_set_link_keys(far_mesh, channel, far_item, 1) == DVZ_OK);
        AT(dvz_visual_set_target_link_keys(
               far_mesh, DVZ_SCENE_TARGET_FACE, channel, far_faces, 2) == DVZ_OK);
        AT(_sq_attach(&fx, near_mesh, far_mesh, order == 1) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }

        DvzQueryResult face = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.hit);
        AT(face.visual_id == _sq_id(&fx, near_mesh));
        AT(face.visual_family == DVZ_SCENE_VISUAL_FAMILY_MESH);
        AT(face.resolved_target == DVZ_SCENE_TARGET_FACE);
        AT(face.face_id == 1);
        AT(face.link_key == SQ_KEY_INT64MIN);
        AT((int64_t)face.link_key == INT64_MIN);
        AT(face.link_channel == dvz_link_channel_id(channel));

        DvzQueryResult hit = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT);
        AT(hit.visual_id == _sq_id(&fx, near_mesh));
        AT(hit.item_id == 0);
        AT((int64_t)hit.link_key == -315);

        /* Moving the far mesh in front swaps the winner without changing identities. */
        vec3 pos[6] = {
            {-1.0f, -1.0f, 1.0f}, {-1.0f, 0.6f, 1.0f}, {0.6f, -1.0f, 1.0f},
            {0.6f, -1.0f, 1.0f},  {-1.0f, 0.6f, 1.0f}, {0.6f, 0.6f, 1.0f},
        };
        AT(dvz_visual_set_data(far_mesh, "position", pos, 6) == 0);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.visual_id == _sq_id(&fx, far_mesh));
        AT(face.face_id == 1);
        AT(face.link_key == 12);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.visual_id == _sq_id(&fx, far_mesh));
        AT(hit.link_key == 7);
        _sq_close(&fx);
    }
    return 0;
}



/**
 * Run one mesh-versus-family overlap in both depth arrangements and attachment orders.
 *
 * @param suite test context
 * @param kind non-mesh family
 * @return 0 on success
 */
static int _sq_mixed_case(TstContext* suite, SqKind kind)
{
    for (uint32_t config = 0; config < 4; config++)
    {
        bool family_front = (config & 1u) != 0;
        bool reversed = (config & 2u) != 0;
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzVisual* mesh = _sq_mesh(&fx, SQ_MID, DVZ_QUERY_CAPABILITY_ITEM, 255);
        DvzVisual* other = _sq_visual(
            &fx, kind, family_front ? SQ_NEAR : SQ_FAR - 0.5f, DVZ_QUERY_CAPABILITY_ITEM, 255);
        DvzLinkChannel* channel = dvz_link_channel(fx.scene, "items");
        uint64_t mesh_key[1] = {SQ_KEY_HIGHBIT};
        AT(dvz_visual_set_link_keys(mesh, channel, mesh_key, 1) == DVZ_OK);
        AT(_sq_attach(&fx, mesh, other, reversed) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        DvzQueryResult hit = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT);
        AT(hit.hit);
        if (family_front)
        {
            AT(hit.visual_id == _sq_id(&fx, other));
            AT(hit.visual_family == _sq_family(kind));
            AT(hit.item_id == 0);
        }
        else
        {
            AT(hit.visual_id == _sq_id(&fx, mesh));
            AT(hit.visual_family == DVZ_SCENE_VISUAL_FAMILY_MESH);
            AT(hit.link_key == SQ_KEY_HIGHBIT);
        }
        _sq_close(&fx);
    }
    return 0;
}



/**
 * Mesh versus point overlap resolves the nearer visual in both orders.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_mesh_point(TstContext* suite, const TstCase* item)
{
    (void)item;
    return _sq_mixed_case(suite, SQ_POINT);
}



/**
 * Mesh versus analytic sphere overlap resolves the nearer visual in both orders.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_mesh_sphere(TstContext* suite, const TstCase* item)
{
    (void)item;
    return _sq_mixed_case(suite, SQ_SPHERE);
}



/**
 * Mesh versus path overlap resolves the nearer visual in both orders.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_mesh_path(TstContext* suite, const TstCase* item)
{
    (void)item;
    return _sq_mixed_case(suite, SQ_PATH);
}



/**
 * Point, sphere, path and mesh stacked together: the nearest wins and each removal reveals the
 * next one, independently of attachment order.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_stack_reveals(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t order = 0; order < 2; order++)
    {
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        uint32_t caps = DVZ_QUERY_CAPABILITY_ITEM;
        DvzVisual* visuals[4] = {
            _sq_visual(&fx, SQ_POINT, 1.2f, caps, 255),
            _sq_visual(&fx, SQ_SPHERE, 0.5f, caps, 255),
            _sq_visual(&fx, SQ_PATH, -0.2f, caps, 255),
            _sq_visual(&fx, SQ_MESH, -0.6f, caps, 255),
        };
        for (uint32_t i = 0; i < 4; i++)
        {
            DvzVisual* visual = visuals[order == 0 ? i : 3 - i];
            AT(dvz_panel_add_visual(fx.panel, visual, NULL) == DVZ_OK);
        }
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        for (uint32_t i = 0; i < 4; i++)
        {
            DvzQueryResult hit = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
            AT(hit.status == DVZ_QUERY_STATUS_HIT);
            AT(hit.visual_id == _sq_id(&fx, visuals[i]));
            AT(dvz_visual_set_visible(visuals[i], false) == DVZ_OK);
        }
        DvzQueryResult miss = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &miss) == 0);
        AT(miss.status != DVZ_QUERY_STATUS_HIT);
        AT(!miss.hit);
        _sq_close(&fx);
    }
    return 0;
}



/**
 * A nonselectable opaque plane or path in front of a selectable mesh blocks the query with an
 * explicit unsupported-target status; a transparent nonselectable plane does not block.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_blockers(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    SqKind kinds[2] = {SQ_MESH, SQ_PATH};
    for (uint32_t config = 0; config < 4; config++)
    {
        SqKind kind = kinds[config & 1u];
        bool reversed = (config & 2u) != 0;
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzVisual* target = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
        DvzVisual* blocker = _sq_visual(&fx, kind, SQ_NEAR, 0, 255);
        AT(_sq_attach(&fx, target, blocker, reversed) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        DvzQueryResult result = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &result) == 0);
        AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
        AT(!result.hit);
        AT(result.visual_id == _sq_id(&fx, blocker));
        AT(result.item_id == 0);
        AT(result.link_key == 0);

        /* Behind the target, the same blocker is hidden by depth. */
        AT(dvz_visual_set_visible(blocker, false) == DVZ_OK);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &result) == 0);
        AT(result.status == DVZ_QUERY_STATUS_HIT);
        AT(result.visual_id == _sq_id(&fx, target));

        /* Transparent nonselectable content writes no depth and does not block (D04). */
        if (kind == SQ_MESH)
        {
            AT(dvz_visual_set_visible(blocker, true) == DVZ_OK);
            AT(dvz_visual_set_alpha_mode(blocker, DVZ_ALPHA_WBOIT) == DVZ_OK);
            AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &result) == 0);
            AT(result.status == DVZ_QUERY_STATUS_HIT);
            AT(result.visual_id == _sq_id(&fx, target));
        }
        _sq_close(&fx);
    }

    /* A FACE query sees a nearer item-only sphere as a blocker, not a background face. */
    SqFixture fx = {0};
    AT(_sq_scene(&fx) == 0);
    DvzVisual* mesh = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_FACE, 255);
    DvzVisual* sphere = _sq_visual(&fx, SQ_SPHERE, SQ_NEAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
    AT(_sq_attach(&fx, sphere, mesh, false) == 0);
    bool opened = false;
    AT(_sq_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _sq_close(&fx);
        return 0;
    }
    DvzQueryResult face = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
    AT(face.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
    AT(!face.hit);
    AT(face.visual_id == _sq_id(&fx, sphere));
    _sq_close(&fx);
    return 0;
}



/**
 * An alpha-masked textured plane takes part in depth arbitration: nonselectable, it blocks the
 * deeper mesh; selectable, it is the hit; behind the mesh, it is hidden.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_masked_plane(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t config = 0; config < 4; config++)
    {
        bool selectable = (config & 1u) != 0;
        bool reversed = (config & 2u) != 0;
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzVisual* mesh = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
        DvzVisual* plane =
            _sq_textured_plane(&fx, SQ_NEAR, selectable ? DVZ_QUERY_CAPABILITY_ITEM : 0);
        AT(_sq_attach(&fx, mesh, plane, reversed) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        DvzQueryResult result = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &result) == 0);
        AT(result.visual_id == _sq_id(&fx, plane));
        if (selectable)
        {
            AT(result.status == DVZ_QUERY_STATUS_HIT);
            AT(result.hit);
        }
        else
        {
            AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
            AT(!result.hit);
        }

        /* Moved behind the mesh, the plane is hidden by depth. */
        vec3 pos[6] = {
            {-1.0f, -1.0f, -1.5f}, {-1.0f, 0.6f, -1.5f}, {0.6f, -1.0f, -1.5f},
            {0.6f, -1.0f, -1.5f},  {-1.0f, 0.6f, -1.5f}, {0.6f, 0.6f, -1.5f},
        };
        AT(dvz_visual_set_data(plane, "position", pos, 6) == 0);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &result) == 0);
        AT(result.status == DVZ_QUERY_STATUS_HIT);
        AT(result.visual_id == _sq_id(&fx, mesh));
        _sq_close(&fx);
    }
    return 0;
}



/**
 * Textured-mesh identity and blocker draws evaluate the rendered coverage (D03/D04): a query
 * through a transparent texel reaches the mesh behind, a covered texel hits (selectable) or
 * blocks (nonselectable), the mask cutoff keeps equality, and zero alpha never hits.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_textured_cutout(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const SqCutout cases[] = {
        {"mask hole", DVZ_ALPHA_MASK, 0, 255, 1.0f, 0.5f, false},
        {"mask opaque texel", DVZ_ALPHA_MASK, 255, 255, 1.0f, 0.5f, true},
        // Effective alpha 1 x 1 x 0.5 equals the cutoff: covered.
        {"mask cutoff equality", DVZ_ALPHA_MASK, 255, 255, 0.5f, 0.5f, true},
        {"mask below cutoff", DVZ_ALPHA_MASK, 255, 255, 0.5f, 0.5f + 1.0f / 256.0f, false},
        // Vertex alpha 100/255 times an opaque texel stays below the cutoff.
        {"mask vertex alpha", DVZ_ALPHA_MASK, 255, 100, 1.0f, 0.5f, false},
        // A zero cutoff still never covers a zero-alpha texel.
        {"mask zero cutoff zero alpha", DVZ_ALPHA_MASK, 0, 255, 1.0f, 0.0f, false},
        {"opaque zero alpha", DVZ_ALPHA_OPAQUE, 0, 255, 1.0f, 0.5f, false},
        {"opaque texel", DVZ_ALPHA_OPAQUE, 255, 255, 1.0f, 0.5f, true},
        {"wboit zero alpha", DVZ_ALPHA_WBOIT, 0, 255, 1.0f, 0.5f, false},
        {"wboit translucent texel", DVZ_ALPHA_WBOIT, 128, 255, 1.0f, 0.5f, true},
    };
    for (uint32_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
    {
        const SqCutout* cutout = &cases[c];
        for (uint32_t config = 0; config < 4; config++)
        {
            bool selectable = (config & 1u) != 0;
            bool reversed = (config & 2u) != 0;
            SqFixture fx = {0};
            AT(_sq_scene(&fx) == 0);
            DvzVisual* mesh = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
            DvzVisual* plane = _sq_cutout_plane(
                &fx, SQ_NEAR, selectable ? DVZ_QUERY_CAPABILITY_ITEM : 0, cutout);
            AT(_sq_attach(&fx, mesh, plane, reversed) == 0);
            bool opened = false;
            AT(_sq_open(suite, &fx, &opened) == 0);
            if (!opened)
            {
                _sq_close(&fx);
                return 0;
            }
            DvzQueryResult result = {0};
            AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &result) == 0);

            // WBOIT content never occludes, so only a selectable translucent plane answers.
            bool plane_answers =
                cutout->covered && (selectable || cutout->mode != DVZ_ALPHA_WBOIT);
            if (!plane_answers)
            {
                if (result.status != DVZ_QUERY_STATUS_HIT ||
                    result.visual_id != _sq_id(&fx, mesh))
                {
                    log_error(
                        "textured cutout '%s' (selectable=%d reversed=%d): status %d visual %llu",
                        cutout->label, selectable, reversed, (int)result.status,
                        (unsigned long long)result.visual_id);
                }
                AT(result.status == DVZ_QUERY_STATUS_HIT);
                AT(result.hit);
                AT(result.visual_id == _sq_id(&fx, mesh));
            }
            else
            {
                if (result.visual_id != _sq_id(&fx, plane))
                {
                    log_error(
                        "textured cutout '%s' (selectable=%d reversed=%d): status %d visual %llu",
                        cutout->label, selectable, reversed, (int)result.status,
                        (unsigned long long)result.visual_id);
                }
                AT(result.visual_id == _sq_id(&fx, plane));
                AT(result.status == (selectable ? DVZ_QUERY_STATUS_HIT
                                                : DVZ_QUERY_STATUS_UNSUPPORTED_TARGET));
                AT(result.hit == selectable);
            }
            _sq_close(&fx);
        }
    }
    return 0;
}



/**
 * Zero-alpha and hidden item-state content in front reveals the deeper item; so does a fully
 * transparent path.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_transparent_hidden_reveal(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    SqKind kinds[3] = {SQ_MESH, SQ_POINT, SQ_SPHERE};
    for (uint32_t config = 0; config < 6; config++)
    {
        SqKind kind = kinds[config % 3];
        bool reversed = config >= 3;

        /* Zero vertex color alpha: no identity and no depth. */
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzVisual* back = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
        DvzVisual* front = _sq_visual(&fx, kind, SQ_NEAR, DVZ_QUERY_CAPABILITY_ITEM, 0);
        AT(_sq_attach(&fx, back, front, reversed) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        DvzQueryResult hit = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT);
        AT(hit.visual_id == _sq_id(&fx, back));
        _sq_close(&fx);

        /* Hidden item state: the hovered front item is styled with alpha zero. */
        AT(_sq_scene(&fx) == 0);
        back = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
        front = _sq_visual(&fx, kind, SQ_NEAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
        AT(_sq_attach(&fx, back, front, reversed) == 0);
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT);
        AT(hit.visual_id == _sq_id(&fx, front));
        DvzHover* hover = dvz_hover(fx.scene, NULL);
        ANN(hover);
        DvzItemStateVisualStyle style = dvz_item_state_visual_style();
        style.visual_flags = DVZ_ITEM_STATE_VISUAL_ALPHA;
        style.alpha = 0.0f;
        AT(dvz_hover_set_visual_style(hover, &style) == DVZ_OK);
        AT(dvz_hover_apply_query(hover, &hit) == DVZ_OK);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT);
        AT(hit.visual_id == _sq_id(&fx, back));
        AT(dvz_hover_clear(hover) == DVZ_OK);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.visual_id == _sq_id(&fx, front));
        _sq_close(&fx);
    }

    /* A path whose segments have fully transparent endpoint colors renders nothing, so it
     * neither answers nor occludes, even where its stroke geometry covers the pixel. */
    for (uint32_t reversed = 0; reversed < 2; reversed++)
    {
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzVisual* back = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
        DvzVisual* front = _sq_visual(&fx, SQ_PATH, SQ_NEAR, DVZ_QUERY_CAPABILITY_ITEM, 0);
        AT(_sq_attach(&fx, back, front, reversed != 0) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        DvzQueryResult hit = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT);
        AT(hit.visual_id == _sq_id(&fx, back));
        _sq_close(&fx);
    }
    return 0;
}



/**
 * Per-fragment vertex alpha near a transparent corner (D03): the interpolated alpha is positive
 * everywhere inside a triangle with one opaque corner, so rendering covers the pixels next to the
 * zero-alpha corner and the query reports the triangle there, in both attachment orders and for
 * opaque and WBOIT rendering. Outside the triangle the mesh behind answers.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_vertex_alpha_corner(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    /* Pixels inside the triangle next to the zero-alpha corner, and one over the mesh only. */
    const uint32_t corner_px[2][2] = {{16, 47}, {17, 46}};
    const uint32_t mesh_px[2] = {14, 32};
    const DvzAlphaMode modes[2] = {DVZ_ALPHA_OPAQUE, DVZ_ALPHA_WBOIT};
    for (uint32_t config = 0; config < 4; config++)
    {
        DvzAlphaMode mode = modes[config & 1u];
        bool reversed = (config & 2u) != 0;

        if (mode == DVZ_ALPHA_OPAQUE)
        {
            /* Rendering: the opaque pass writes the triangle color next to the corner. */
            SqFixture rx = {0};
            AT(_sq_scene(&rx) == 0);
            DvzVisual* back = _sq_mesh(&rx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
            DvzVisual* tri = _sq_corner_triangle(&rx, SQ_NEAR, DVZ_QUERY_CAPABILITY_ITEM, mode);
            AT(_sq_attach(&rx, back, tri, reversed) == 0);
            TstScientificCapture capture =
                _test_scientific_capture(suite, rx.scene, rx.figure, SQ_SIZE, SQ_SIZE, 3);
            if (capture.skipped)
            {
                _sq_close(&rx);
                return 0;
            }
            AT(capture.rgba != NULL);
            for (uint32_t i = 0; i < 2; i++)
            {
                const uint8_t* px =
                    _test_scientific_pixel(&capture, corner_px[i][0], corner_px[i][1]);
                // Triangle red (220, 40, 40), not the mesh orange (200, 120, 40).
                AT(px[0] > 180 && px[1] < 80);
            }
            const uint8_t* px = _test_scientific_pixel(&capture, mesh_px[0], mesh_px[1]);
            AT(px[1] > 80);
            _test_scientific_capture_release(&capture);
            _sq_close(&rx);
        }

        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzVisual* back = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM, 255);
        DvzVisual* tri = _sq_corner_triangle(&fx, SQ_NEAR, DVZ_QUERY_CAPABILITY_ITEM, mode);
        AT(_sq_attach(&fx, back, tri, reversed) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        DvzQueryResult result = {0};
        for (uint32_t i = 0; i < 2; i++)
        {
            AT(_sq_query_px(
                   &fx, corner_px[i][0] + 0.5, corner_px[i][1] + 0.5, DVZ_SCENE_TARGET_ITEM,
                   &result) == 0);
            if (result.visual_id != _sq_id(&fx, tri))
            {
                log_error(
                    "vertex alpha corner (mode=%d reversed=%d px=%u,%u): status %d visual %llu",
                    (int)mode, reversed, corner_px[i][0], corner_px[i][1], (int)result.status,
                    (unsigned long long)result.visual_id);
            }
            AT(result.status == DVZ_QUERY_STATUS_HIT);
            AT(result.visual_id == _sq_id(&fx, tri));
        }
        AT(_sq_query_px(&fx, mesh_px[0] + 0.5, mesh_px[1] + 0.5, DVZ_SCENE_TARGET_ITEM, &result) ==
           0);
        AT(result.status == DVZ_QUERY_STATUS_HIT);
        AT(result.visual_id == _sq_id(&fx, back));
        _sq_close(&fx);
    }
    return 0;
}


/**
 * Create the bank-bound front mesh: the `_sq_mesh` quad as two triangles with separate vertices,
 * indexed, with one state-bank slot per triangle and signed FACE link keys.
 *
 * @param fx fixture
 * @param z quad depth
 * @param mode alpha mode
 * @param channel FACE link channel
 * @param faces FACE link keys of faces 0 and 1
 * @param out_bank output state bank
 * @return the mesh
 */
static DvzVisual* _sq_bank_mesh(
    SqFixture* fx, float z, DvzAlphaMode mode, DvzLinkChannel* channel, const uint64_t faces[2],
    DvzItemStateBuffer** out_bank)
{
    DvzVisual* mesh = dvz_mesh(fx->scene, 0);
    ANN(mesh);
    DvzGeometry* geometry = dvz_geometry(6, 6);
    ANN(geometry);
    const double pos[6][2] = {{-1.0, -1.0}, {-1.0, 0.6}, {0.6, -1.0},
                              {0.6, -1.0},  {-1.0, 0.6}, {0.6, 0.6}};
    for (uint32_t i = 0; i < 6; i++)
    {
        geometry->positions[i][0] = pos[i][0];
        geometry->positions[i][1] = pos[i][1];
        geometry->positions[i][2] = z;
        geometry->normals[i][2] = 1.0;
        geometry->colors[i] = (DvzColor){60, 200, 90, 255};
        geometry->indices[i] = i;
    }
    bool ok = dvz_mesh_set_geometry(mesh, geometry) == DVZ_OK;
    dvz_geometry_destroy(geometry);
    ok = ok && dvz_visual_set_query_capabilities(
                   mesh, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE) == DVZ_OK;
    ok = ok && dvz_visual_set_alpha_mode(mesh, mode) == DVZ_OK;
    ok = ok &&
         dvz_visual_set_target_link_keys(mesh, DVZ_SCENE_TARGET_FACE, channel, faces, 2) == DVZ_OK;
    DvzItemStateBufferDesc desc = dvz_item_state_buffer_desc();
    desc.slot_count = 2;
    DvzItemStateBuffer* bank = dvz_item_state_buffer(fx->scene, &desc);
    ok = ok && bank != NULL;
    const uint32_t slots[6] = {0, 0, 0, 1, 1, 1};
    ok = ok && dvz_visual_set_item_state_buffer(mesh, bank, slots, 6) == DVZ_OK;
    *out_bank = bank;
    return ok ? mesh : NULL;
}



/**
 * Query the panel centre (front face 1) and a pixel inside front face 0, and check which visual
 * and face answer.
 *
 * @param fx fixture
 * @param front bank-bound front mesh
 * @param back mesh behind it
 * @param centre_front whether the front mesh must answer at the centre
 * @param centre_face expected front face id at the centre
 * @param centre_key expected front FACE link key at the centre
 * @param side_face expected front face id at the face-0 pixel
 * @param side_key expected front FACE link key at the face-0 pixel
 * @return 0 on success
 */
static int _sq_bank_expect(
    SqFixture* fx, DvzVisual* front, DvzVisual* back, bool centre_front, uint64_t centre_face,
    uint64_t centre_key, uint64_t side_face, uint64_t side_key)
{
    DvzQueryResult face = {0};
    AT(_sq_query(fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
    AT(face.status == DVZ_QUERY_STATUS_HIT);
    AT(face.visual_id == _sq_id(fx, centre_front ? front : back));
    if (centre_front)
    {
        AT(face.face_id == centre_face);
        AT(face.link_key == centre_key);
    }
    DvzQueryResult hit = {0};
    AT(_sq_query(fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
    AT(hit.status == DVZ_QUERY_STATUS_HIT);
    AT(hit.visual_id == _sq_id(fx, centre_front ? front : back));
    /* Pixel (16.5, 46.5) lies in front face 0 and in the back quad. */
    AT(_sq_query_px(fx, 16.5, 46.5, DVZ_SCENE_TARGET_FACE, &face) == 0);
    AT(face.status == DVZ_QUERY_STATUS_HIT);
    AT(face.visual_id == _sq_id(fx, front));
    AT(face.face_id == side_face);
    AT(face.link_key == side_key);
    return 0;
}



/**
 * Authored coverage of a bank-bound mesh decides what queries hit; bank decoration does not.
 *
 * In front of an opaque mesh, a bank-bound indexed mesh answers FACE/ITEM queries with its signed
 * face keys. Hiding the visual, giving the centre triangle zero authored alpha, or replacing the
 * index buffer without that triangle (with matching face keys) each makes the mesh behind answer
 * at the centre while the remaining triangle keeps answering. A bank word and style that make
 * the centre slot fully transparent are decoration: they change neither the query inputs nor
 * the result. Runs for OPAQUE and WBOIT front meshes in both attachment orders, and alone in the
 * panel for index replacement and a same-cardinality index permutation.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_bank_mesh_coverage(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const DvzAlphaMode modes[2] = {DVZ_ALPHA_OPAQUE, DVZ_ALPHA_WBOIT};
    const uint64_t faces[2] = {SQ_KEY_NEG315, SQ_KEY_HIGHBIT};
    for (uint32_t config = 0; config < 4; config++)
    {
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzLinkChannel* channel = dvz_link_channel(fx.scene, "faces");
        ANN(channel);
        DvzItemStateBuffer* bank = NULL;
        DvzVisual* front = _sq_bank_mesh(&fx, SQ_NEAR, modes[config & 1u], channel, faces, &bank);
        DvzVisual* back =
            _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE, 255);
        AT(_sq_attach(&fx, back, front, (config & 2u) != 0) == 0);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        AT(_sq_bank_expect(&fx, front, back, true, 1, faces[1], 0, faces[0]) == 0);

        /* Bank decoration: the selected centre slot is styled fully transparent. */
        DvzSceneQueryStamp stamp = {0};
        AT(_scene_query_stamp_capture(fx.panel, &stamp));
        const uint64_t revision = fx.figure->query_input_revision;
        DvzSelectionVisualStyle selection = dvz_selection_visual_style();
        selection.selected_visual_flags = DVZ_ITEM_STATE_VISUAL_ALPHA;
        selection.selected_alpha = 0.0f;
        selection.unselected_visual_flags = DVZ_ITEM_STATE_VISUAL_NONE;
        DvzItemStateVisualStyle hovered = dvz_item_state_visual_style();
        AT(dvz_item_state_buffer_style(bank, &selection, &hovered, true) == DVZ_OK);
        const uint32_t slot = 1;
        const uint32_t word = DVZ_ITEM_STATE_SELECTED;
        AT(dvz_item_state_buffer_update(bank, &slot, &word, 1) == DVZ_OK);
        AT(_scene_query_stamp_current(fx.panel, &stamp));
        AT(fx.figure->query_input_revision == revision);
        AT(_sq_bank_expect(&fx, front, back, true, 1, faces[1], 0, faces[0]) == 0);

        /* Authored visibility. */
        AT(dvz_visual_set_visible(front, false) == DVZ_OK);
        DvzQueryResult hit = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT);
        AT(hit.visual_id == _sq_id(&fx, back));
        AT(_sq_query_px(&fx, 16.5, 46.5, DVZ_SCENE_TARGET_ITEM, &hit) == 0);
        AT(hit.visual_id == _sq_id(&fx, back));
        AT(dvz_visual_set_visible(front, true) == DVZ_OK);
        AT(_sq_bank_expect(&fx, front, back, true, 1, faces[1], 0, faces[0]) == 0);

        /* Zero authored alpha on the centre triangle only. */
        DvzColor colors[6] = {0};
        for (uint32_t i = 0; i < 6; i++)
            colors[i] = (DvzColor){60, 200, 90, i < 3 ? 255 : 0};
        AT(dvz_visual_set_data(front, "color", colors, 6) == 0);
        AT(_sq_bank_expect(&fx, front, back, false, 0, 0, 0, faces[0]) == 0);
        for (uint32_t i = 0; i < 6; i++)
            colors[i].a = 255;
        AT(dvz_visual_set_data(front, "color", colors, 6) == 0);
        AT(_sq_bank_expect(&fx, front, back, true, 1, faces[1], 0, faces[0]) == 0);

        /* Index replacement: keep face 0 only, with its key, as downstream region filters do. */
        const DvzIndex kept[3] = {0, 1, 2};
        AT(dvz_visual_set_index_data(front, kept, 3) == DVZ_OK);
        AT(dvz_visual_set_target_link_keys(front, DVZ_SCENE_TARGET_FACE, channel, faces, 1) ==
           DVZ_OK);
        AT(_sq_bank_expect(&fx, front, back, false, 0, 0, 0, faces[0]) == 0);
        /* Keep the centre triangle only: it becomes face 0 with the high-bit key. */
        const DvzIndex centre[3] = {3, 4, 5};
        AT(dvz_visual_set_index_data(front, centre, 3) == DVZ_OK);
        AT(dvz_visual_set_target_link_keys(front, DVZ_SCENE_TARGET_FACE, channel, &faces[1], 1) ==
           DVZ_OK);
        DvzQueryResult face = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.visual_id == _sq_id(&fx, front));
        AT(face.face_id == 0);
        AT(face.link_key == faces[1]);
        AT(_sq_query_px(&fx, 16.5, 46.5, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.visual_id == _sq_id(&fx, back));
        _sq_close(&fx);
    }

    /* Alone in its panel, the mesh takes the single-visual route with cached query geometry:
     * replacing the index buffer must still remove the dropped triangle. */
    for (uint32_t config = 0; config < 2; config++)
    {
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzLinkChannel* channel = dvz_link_channel(fx.scene, "faces");
        ANN(channel);
        DvzItemStateBuffer* bank = NULL;
        DvzVisual* front = _sq_bank_mesh(&fx, SQ_NEAR, modes[config], channel, faces, &bank);
        ANN(front);
        AT(dvz_panel_add_visual(fx.panel, front, NULL) == DVZ_OK);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }
        DvzQueryResult face = {0};
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.face_id == 1);
        AT(face.link_key == faces[1]);
        const DvzIndex kept[3] = {0, 1, 2};
        AT(dvz_visual_set_index_data(front, kept, 3) == DVZ_OK);
        AT(dvz_visual_set_target_link_keys(front, DVZ_SCENE_TARGET_FACE, channel, faces, 1) ==
           DVZ_OK);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_MISS);
        AT(!face.hit);
        AT(_sq_query_px(&fx, 16.5, 46.5, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.visual_id == _sq_id(&fx, front));
        AT(face.face_id == 0);
        AT(face.link_key == faces[0]);

        /* Same-cardinality permutation with unchanged FACE keys: only the index contents move,
         * so each triangle answers with the face id and key of its new draw position. */
        const DvzIndex both[6] = {0, 1, 2, 3, 4, 5};
        AT(dvz_visual_set_index_data(front, both, 6) == DVZ_OK);
        AT(dvz_visual_set_target_link_keys(front, DVZ_SCENE_TARGET_FACE, channel, faces, 2) ==
           DVZ_OK);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.face_id == 1);
        AT(face.link_key == faces[1]);
        const DvzIndex swapped[6] = {3, 4, 5, 0, 1, 2};
        AT(dvz_visual_set_index_data(front, swapped, 6) == DVZ_OK);
        AT(_sq_query(&fx, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.face_id == 0);
        AT(face.link_key == faces[0]);
        AT(_sq_query_px(&fx, 16.5, 46.5, DVZ_SCENE_TARGET_FACE, &face) == 0);
        AT(face.status == DVZ_QUERY_STATUS_HIT);
        AT(face.face_id == 1);
        AT(face.link_key == faces[1]);
        _sq_close(&fx);
    }
    return 0;
}



/**
 * Pick one data-space point at its drawn figure pixel and return the result.
 *
 * @param fx fixture
 * @param data data position
 * @param out query result
 * @return 0 on success
 */
static int _sq_pick_data(SqFixture* fx, const double data[2], DvzQueryResult* out)
{
    double figure_px[2] = {0}, panel_px[2] = {0};
    AT(dvz_panel_transform_point(
        fx->panel, DVZ_PANEL_COORD_DATA, DVZ_PANEL_COORD_FIGURE_PX, data, figure_px));
    AT(dvz_panel_transform_point(
        fx->panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX, figure_px, panel_px));
    return _sq_query_px(fx, panel_px[0], panel_px[1], DVZ_SCENE_TARGET_ITEM, out);
}



/**
 * World item queries in a padded panel hit points at their drawn pixels, before and after a
 * pan/zoom, and miss in the padding.
 *
 * Data-space visuals draw in the plot rectangle inside the padding; queries must map through the
 * same attachment viewport (regression for panel-sized query frames).
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_queries_padded_world_points(TstContext* suite, const TstCase* item)
{
    ANN(item);
    SqFixture fx = {0};
    fx.scene = dvz_scene();
    ANN(fx.scene);
    fx.figure = dvz_figure(fx.scene, 2 * SQ_SIZE, 2 * SQ_SIZE, 0);
    ANN(fx.figure);
    fx.panel = dvz_panel_full(fx.figure);
    ANN(fx.panel);
    fx.request_id = 1;
    AT(dvz_panel_set_padding(
           fx.panel,
           &(DvzPanelReserve){
               .left_px = 30.0f, .right_px = 7.0f, .top_px = 5.0f, .bottom_px = 22.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_X, 0.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_Y, 0.0, 10.0) == DVZ_OK);

    DvzVisual* point = dvz_point(fx.scene, 0);
    ANN(point);
    const vec3 positions[3] = {{2.0f, 3.0f, 0.0f}, {5.0f, 7.0f, 0.0f}, {8.0f, 4.0f, 0.0f}};
    const DvzColor colors[3] = {{230, 40, 40, 255}, {40, 230, 40, 255}, {40, 40, 230, 255}};
    const float sizes[3] = {12.0f, 12.0f, 12.0f};
    AT(dvz_visual_set_data(point, "position", positions, 3) == 0);
    AT(dvz_visual_set_data(point, "color", colors, 3) == 0);
    AT(dvz_visual_set_data(point, "diameter_px", sizes, 3) == 0);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(dvz_panel_add_visual(fx.panel, point, &attach) == DVZ_OK);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);

    fx.app = _test_scientific_app(suite, fx.scene);
    if (fx.app == NULL)
    {
        dvz_scene_destroy(fx.scene);
        return 0;
    }
    fx.view = dvz_view_offscreen(fx.app, fx.figure, 2 * SQ_SIZE, 2 * SQ_SIZE);
    AT(fx.view != NULL);
    AT(dvz_view_render_once(fx.view) == DVZ_CANVAS_FRAME_READY);

    for (uint32_t zoom = 0; zoom < 2; zoom++)
    {
        if (zoom == 1)
        {
            AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_X, 1.0, 9.0) == DVZ_OK);
            AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_Y, 1.5, 8.5) == DVZ_OK);
            AT(dvz_view_render_once(fx.view) == DVZ_CANVAS_FRAME_READY);
        }
        for (uint32_t k = 0; k < 3; k++)
        {
            const double data[2] = {positions[k][0], positions[k][1]};
            DvzQueryResult r = {0};
            AT(_sq_pick_data(&fx, data, &r) == 0);
            AT(r.status == DVZ_QUERY_STATUS_HIT && r.hit);
            AT(r.item_id == k);
        }
        // Left padding, level with the first point: nothing is drawn there.
        DvzQueryResult pad = {0};
        AT(_sq_query_px(&fx, 10.0, 2 * SQ_SIZE / 2.0, DVZ_SCENE_TARGET_ITEM, &pad) == 0);
        AT(!pad.hit);
    }
    _sq_close(&fx);
    return 0;
}



/**
 * Check asymmetric projection against independent pixel/depth references in both draw orders.
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
static int test_scientific_queries_perspective_bounds(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t order = 0; order < 2; order++)
    {
        SqFixture fx = {0};
        AT(_sq_scene(&fx) == 0);
        DvzCamera* camera = dvz_panel_camera(fx.panel);
        ANN(camera);
        AT(dvz_camera_set_perspective_bounds(camera, -.08f, .12f, -.06f, .14f, .1f, 10) == DVZ_OK);
        DvzVisual* front = _sq_mesh(&fx, SQ_NEAR, DVZ_QUERY_CAPABILITY_FACE, 255);
        DvzVisual* back = _sq_mesh(&fx, SQ_FAR, DVZ_QUERY_CAPABILITY_FACE, 255);
        ANN(front);
        ANN(back);
        DvzColor front_colors[6], back_colors[6];
        for (uint32_t i = 0; i < 6; i++)
        {
            front_colors[i] = (DvzColor){230, 50, 20, 255};
            back_colors[i] = (DvzColor){20, 50, 230, 255};
        }
        AT(dvz_visual_set_data(front, "color", front_colors, 6) == DVZ_OK);
        AT(dvz_visual_set_data(back, "color", back_colors, 6) == DVZ_OK);
        DvzVisualAttachDesc attach = dvz_visual_attach_desc();
        attach.coord_space = DVZ_VISUAL_COORD_VIEW;
        attach.controller_mode = DVZ_CONTROLLER_APPLY_VIEW_PROJ;
        AT(dvz_panel_add_visual(fx.panel, order ? back : front, &attach) == DVZ_OK);
        AT(dvz_panel_add_visual(fx.panel, order ? front : back, &attach) == DVZ_OK);
        bool opened = false;
        AT(_sq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _sq_close(&fx);
            return 0;
        }

        // The camera-axis landmark has NDC (-.2, -.4), hence pixel (25.6, 44.8).
        const double x = 25.6, y = 44.8;
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = fx.request_id++,
            .target = DVZ_SCENE_TARGET_FACE, .profile = DVZ_QUERY_PROFILE_U64_RG32};
        AT(dvz_panel_query_px(fx.panel, x, y, &request) == DVZ_OK);
        AT(dvz_view_render_once(fx.view) == DVZ_CANVAS_FRAME_READY);
        DvzQueryResult hit = {0};
        AT(dvz_scene_poll_query(fx.scene, &hit));
        AT(hit.request_id == request.request_id);
        AT(hit.status == DVZ_QUERY_STATUS_HIT && hit.hit);
        AT(hit.visual_id == _sq_id(&fx, front));
        AT(hit.has_depth);
        // Forward perspective depth at eye distance 4 - SQ_NEAR, calculated without a matrix.
        const double distance = 4.0 - SQ_NEAR;
        const double expected_depth = 10.0 / 9.9 - 1.0 / (9.9 * distance);
        AC(hit.depth, expected_depth, 2e-6);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(dvz_view_canvas(fx.view), &width, &height, &rgba) == DVZ_OK);
        AT(width == SQ_SIZE && height == SQ_SIZE && rgba != NULL);
        const uint8_t* pixel = rgba + 4 * (44 * width + 25);
        AT(pixel[0] > 200 && pixel[2] < 50);
        dvz_free(rgba);

        // A narrowed depth slab excludes both surfaces without changing the lateral frustum.
        AT(dvz_camera_set_perspective_bounds(camera, -3.28f, 4.92f, -2.46f, 5.74f, 4.1f, 4.4f) == DVZ_OK);
        DvzQueryResult miss = {0};
        AT(_sq_query_px(&fx, x, y, DVZ_SCENE_TARGET_FACE, &miss) == 0);
        AT(miss.status == DVZ_QUERY_STATUS_MISS && !miss.hit);

        AT(dvz_camera_set_perspective_bounds(camera, -.08f, .12f, -.06f, .14f, .1f, 10) == DVZ_OK);
        AT(dvz_view_resize(fx.view, 128, 64) == DVZ_OK);
        AT(_sq_query_px(&fx, 2 * x, y, DVZ_SCENE_TARGET_FACE, &hit) == 0);
        AT(hit.status == DVZ_QUERY_STATUS_HIT && hit.visual_id == _sq_id(&fx, front));
        _sq_close(&fx);
    }
    return 0;
}




#endif



/*************************************************************************************************/
/*  Registration                                                                               */
/*************************************************************************************************/

void _test_scientific_queries_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
    TstCaseDesc desc = tst_case_desc(
        "scientific_queries_token_ranges", "test_scientific_queries_token_ranges",
        test_scientific_queries_token_ranges);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    TstCaseDesc wgsl = tst_case_desc(
        "scientific_queries_wgsl_emission", "test_scientific_queries_wgsl_emission",
        test_scientific_queries_wgsl_emission);
    wgsl.tags = tags;
    tst_suite_add_case(suite, wgsl);
    TstCaseDesc fallback = tst_case_desc(
        "scientific_queries_textured_fallback", "test_scientific_queries_textured_fallback",
        test_scientific_queries_textured_fallback);
    fallback.tags = tags;
    tst_suite_add_case(suite, fallback);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_perspective_bounds", test_scientific_queries_perspective_bounds,
        tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_two_meshes_nearest", test_scientific_queries_two_meshes_nearest,
        tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_mesh_point", test_scientific_queries_mesh_point, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_mesh_sphere", test_scientific_queries_mesh_sphere, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_mesh_path", test_scientific_queries_mesh_path, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_stack_reveals", test_scientific_queries_stack_reveals, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_blockers", test_scientific_queries_blockers, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_masked_plane", test_scientific_queries_masked_plane, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_transparent_hidden_reveal",
        test_scientific_queries_transparent_hidden_reveal, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_textured_cutout", test_scientific_queries_textured_cutout,
        tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_vertex_alpha_corner",
        test_scientific_queries_vertex_alpha_corner, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_bank_mesh_coverage", test_scientific_queries_bank_mesh_coverage,
        tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_queries_padded_world_points",
        test_scientific_queries_padded_world_points, tags);
#endif
}
