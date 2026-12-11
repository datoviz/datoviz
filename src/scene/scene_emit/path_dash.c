/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path dash: per-view GPU arc length of dashed stroked paths                                   */
/*************************************************************************************************/

/*
 * Runs once per dashed path attachment and emission attempt, after the attachment's draws are in
 * the FramePlan (from _scene_path_visual_plan_attach).
 *
 * The non-picking draws of the attachment are grouped by view: the MVP the common set will hold
 * and the physical viewport size. Each distinct view k gets four buffers keyed
 * `v<visual>_dash_<role>_p<panel>_a<attach serial>_w<k>`, so two attachments of one visual in one
 * panel never share buffers:
 *   - params: matrices, viewport size, physical dash period, segment and tile counts;
 *   - scratch: per segment, the tile-local exclusive arc and run flags (pass 1);
 *   - blocks: per tile, the aggregate arc and run flag (pass 1), then the carry-in (pass 2);
 *   - flags_arc: per stroke vertex, its path flags and the arc at its segment start (pass 3).
 *
 * The three compute passes read the stroke bundle's `position`, `position_end` and `path_flags`
 * buffers as storage. They run only when the cache key of the view (bundle content stamp,
 * matrices, viewport size, period, segment count) differs from the producer stamp of the
 * flags_arc buffer in the committed emitter. The view's draws then read flags_arc at binding 6
 * and require that stamp, so a skipped or failed producer fails the draw instead of reading
 * stale arcs. Picking draws are left solid: dashes never change the query footprint.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_scene_resource_key.h"
#include "_shader_registry.h"
#include "_visual_internal.h"
#include "core/panel_layout_internal.h"
#include "frame_plan/emit.h"
#include "frame_plan/frame_plan.h"
#include "path/envelope.h"
#include "path/line_mode.h"
#include "scene_emit/internal.h"
#include "scene_emit/path_dash.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DASH_MAX_DRAWS 16u
#define DASH_MAX_GROUPS_X 65535u



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DASH_ROLE_PARAMS = 0,
    DASH_ROLE_SCRATCH,
    DASH_ROLE_BLOCKS,
    DASH_ROLE_FLAGS_ARC,
    DASH_ROLE_COUNT,
} DashRole;

static const char* const DASH_ROLE_NAMES[DASH_ROLE_COUNT] = {
    "params",
    "scratch",
    "blocks",
    "flags_arc",
};

typedef struct
{
    float model[16];
    float view[16];
    float proj[16];
    float width;
    float height;
} DashView;

typedef struct
{
    uint32_t node;
    uint32_t visual;
    uint32_t view;
} DashDraw;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Mix one 64-bit word into an FNV-1a hash.
 *
 * @param hash the running hash
 * @param value the word
 * @return the new hash
 */
static uint64_t _dash_hash_u64(uint64_t hash, uint64_t value)
{
    for (uint32_t i = 0; i < 8; i++)
    {
        hash ^= (value >> (8u * i)) & 0xFFu;
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}



/**
 * Mix raw bytes into an FNV-1a hash.
 *
 * @param hash the running hash
 * @param data the bytes
 * @param size the byte count
 * @return the new hash
 */
static uint64_t _dash_hash_bytes(uint64_t hash, const void* data, size_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (size_t i = 0; i < size; i++)
    {
        hash ^= bytes[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}



/**
 * Mix one string into an FNV-1a hash.
 *
 * @param hash the running hash
 * @param text the string
 * @return the new hash
 */
static uint64_t _dash_hash_str(uint64_t hash, const char* text)
{
    return _dash_hash_u64(_dash_hash_bytes(hash, text, text != NULL ? strlen(text) : 0), 0);
}



/**
 * Return the producer stamp of one resource in the committed emitter, or zero.
 *
 * @param emitter the committed emitter, may be NULL
 * @param key the resource key
 * @return the stamp
 */
static uint64_t _dash_emitter_stamp(DvzFramePlanEmitter* emitter, const char* key)
{
    if (emitter == NULL)
        return 0;
    ResourceId* resource = _resource_find(&emitter->resources, key);
    return resource != NULL ? resource->producer_stamp : 0;
}



/**
 * Format the resource key of one per-view dash buffer.
 *
 * @param figure the figure
 * @param visual the path visual
 * @param visual_index the scene visual index
 * @param panel_id the panel id
 * @param attach_serial the attachment serial: two attachments of one visual in one panel have
 *     their own views, so they never share dash buffers
 * @param view the view slot
 * @param role the buffer role
 * @param out the output key
 * @return whether the key fits
 */
static bool _dash_key(
    const DvzFigure* figure, const DvzVisual* visual, uint32_t visual_index, uint64_t panel_id,
    uint64_t attach_serial, uint32_t view, DashRole role, char out[DVZ_SCENE_LABEL_SIZE])
{
    char name[96];
    return dvz_snprintf(
               name, sizeof(name), "dash_%s_p%" PRIu64 "_a%" PRIu64 "_w%u", DASH_ROLE_NAMES[role],
               panel_id, attach_serial, view) > 0 &&
           _scene_visual_attr_resource_key(
               figure, visual, visual_index, name, out, DVZ_SCENE_LABEL_SIZE);
}



/**
 * Resolve the view of one draw exactly as its common set will: same MVP selection, physical
 * viewport size of the draw.
 *
 * @param plan the FramePlan
 * @param render the render node
 * @param vi the metadata index
 * @param cfg the emission configuration
 * @param out output view
 * @return whether the draw has a non-empty viewport
 */
static bool _dash_view(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, uint32_t vi,
    const DvzFramePlanEmitConfig* cfg, DashView* out)
{
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    DvzControllerMode mode = render->u.render.controller_modes != NULL
                                 ? render->u.render.controller_modes[vi]
                                 : DVZ_CONTROLLER_APPLY;
    // Same selection as _resolve_common_set(): per-visual MVP (also the view-projection mode),
    // else identity for FIXED or no MVP, else the panel MVP. The isotropic-local mode only adds
    // a flag that does not change the projected endpoints.
    DvzMVP identity = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        identity.model[i][i] = 1.0f;
        identity.view[i][i] = 1.0f;
        identity.proj[i][i] = 1.0f;
    }
    const DvzMVP* mvp = &render->u.render.apply_mvp;
    if (render->u.render.visual_has_mvp != NULL && render->u.render.visual_has_mvp[vi])
        mvp = &render->u.render.visual_mvp[vi];
    else if (mode == DVZ_CONTROLLER_FIXED || !render->u.render.has_mvp)
        mvp = &identity;
    dvz_memcpy(out->model, sizeof(out->model), mvp->model, sizeof(mvp->model));
    dvz_memcpy(out->view, sizeof(out->view), mvp->view, sizeof(mvp->view));
    dvz_memcpy(out->proj, sizeof(out->proj), mvp->proj, sizeof(mvp->proj));

    DvzPanelDesc viewport = {0};
    DvzPanelDesc scissor = {0};
    if (!_scene_frame_plan_draw_rects(plan, render, vi, cfg, &viewport, &scissor) ||
        !(viewport.width > 0) || !(viewport.height > 0))
        return false;
    out->width = viewport.width;
    out->height = viewport.height;
    return true;
}



/**
 * Return the 2D grid of one workgroup count, x first.
 *
 * @param groups workgroup count
 * @param out output grid
 * @return false when the grid does not fit
 */
static bool _dash_grid(uint64_t groups, uint32_t out[3])
{
    uint64_t gx = groups < DASH_MAX_GROUPS_X ? groups : DASH_MAX_GROUPS_X;
    gx = gx > 0 ? gx : 1;
    uint64_t gy = groups > 0 ? (groups + gx - 1) / gx : 1;
    if (gy > DASH_MAX_GROUPS_X)
        return false;
    out[0] = (uint32_t)gx;
    out[1] = (uint32_t)gy;
    out[2] = 1;
    return true;
}



/**
 * Fill one storage binding.
 *
 * @param binding binding index
 * @param key resource key
 * @param write whether the pass writes it
 * @param size byte size
 * @param usage extra DRP2 usage
 * @return the binding
 */
static DvzFramePlanComputeBinding
_dash_binding(uint32_t binding, const char* key, bool write, uint64_t size, uint32_t usage)
{
    DvzFramePlanComputeBinding out = {0};
    out.binding = binding;
    dvz_strlcpy(out.resource_id, key, sizeof(out.resource_id));
    out.access = write ? DVZ_SCENE_COMPUTE_ACCESS_READ_WRITE : DVZ_SCENE_COMPUTE_ACCESS_READ;
    out.byte_offset = 0;
    out.byte_size = size;
    out.buffer_usage = usage;
    return out;
}



/**
 * Append one dash compute node with its bindings and access declarations.
 *
 * @param plan the FramePlan
 * @param pass the pass
 * @param format the shader format
 * @param grid the workgroup grid
 * @param bindings the bindings
 * @param binding_count binding count
 * @return whether the node was appended
 */
static bool _dash_compute(
    DvzFramePlan* plan, DvzPathDashPass pass, DvzSceneShaderFormat format, const uint32_t grid[3],
    const DvzFramePlanComputeBinding* bindings, uint32_t binding_count)
{
    if (!dvz_frame_plan_compute(plan, _path_dash_compute_key(pass), grid[0], grid[1], grid[2]))
        return false;
    DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
    node->u.compute.shader_format = format;
    if (format == DVZ_SCENE_SHADER_FORMAT_WGSL)
    {
        node->u.compute.shader_source = _path_dash_compute_wgsl(pass);
    }
    else
    {
        node->u.compute.shader_source = _path_dash_compute_glsl(pass);
        node->u.compute.spirv_key = _path_dash_compute_key(pass);
    }
    if (node->u.compute.shader_source == NULL || binding_count > DVZ_SCENE_MAX_NODE_RESOURCES)
        return false;
    for (uint32_t i = 0; i < binding_count; i++)
    {
        node->u.compute.bindings[node->u.compute.binding_count++] = bindings[i];
        if (!dvz_frame_plan_compute_read(plan, bindings[i].resource_id))
            return false;
        if (bindings[i].access == DVZ_SCENE_COMPUTE_ACCESS_READ_WRITE &&
            !dvz_frame_plan_compute_write(plan, bindings[i].resource_id))
            return false;
    }
    return true;
}



/**
 * Append the params upload and the three scan passes of one view.
 *
 * @param figure the figure, for fault injection
 * @param plan the FramePlan
 * @param cfg the emission configuration
 * @param keys the view's buffer keys
 * @param meta the draw metadata naming the stroke bundle buffers
 * @param view the view
 * @param period the physical dash period
 * @param segments segment count
 * @param stamp the cache key, recorded on flags_arc by the last pass
 * @param fault test-only negative controls, 0 in production
 * @return whether the nodes were appended
 */
static bool _dash_compute_nodes(
    const DvzFigure* figure, DvzFramePlan* plan, const DvzFramePlanEmitConfig* cfg,
    char keys[DASH_ROLE_COUNT][DVZ_SCENE_LABEL_SIZE], const DvzFramePlanVisualMeta* meta,
    const DashView* view, float period, uint64_t segments, uint64_t stamp, uint32_t fault)
{
    uint64_t blocks = (segments + DVZ_PATH_DASH_TILE - 1) / DVZ_PATH_DASH_TILE;
    uint32_t grid[3] = {0};
    if (!_dash_grid(blocks, grid))
        return false;

    // Params: std430 layout of DashParams in path_dash_scan_common.glsl.
    uint32_t* params = (uint32_t*)dvz_calloc(1, DVZ_PATH_DASH_PARAMS_BYTES);
    if (params == NULL)
        return false;
    float* f = (float*)params;
    dvz_memcpy(&f[0], 64, view->model, sizeof(view->model));
    dvz_memcpy(&f[16], 64, view->view, sizeof(view->view));
    dvz_memcpy(&f[32], 64, view->proj, sizeof(view->proj));
    f[48] = view->width;
    f[49] = view->height;
    f[50] = period;
    f[51] = 0.0f;
    params[52] = (uint32_t)segments;
    params[53] = (uint32_t)blocks;
    if (_scene_emit_payload_fault(figure, "dash_params") ||
        !dvz_frame_plan_upload_bytes(
            plan, keys[DASH_ROLE_PARAMS], 0, DVZ_PATH_DASH_PARAMS_BYTES, "dash_params", params))
    {
        dvz_free(params);
        return false;
    }
    DvzFramePlanNode* upload = &plan->nodes[plan->count - 1];
    upload->u.upload.owned_data = params;
    upload->u.upload.buffer_usage =
        DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST;

    DvzSceneShaderFormat format = cfg != NULL ? cfg->shader_format : DVZ_SCENE_SHADER_FORMAT_GLSL;
    uint64_t vertices = 4 * segments;
    uint64_t scratch_bytes = 8 * segments;
    uint64_t block_bytes = 16 * blocks;
    DvzFramePlanComputeBinding b[6];

    // Pass 1: projected lengths and the segmented scan inside each tile.
    b[0] = _dash_binding(0, keys[DASH_ROLE_PARAMS], false, DVZ_PATH_DASH_PARAMS_BYTES, 0);
    b[1] = _dash_binding(1, meta->position_id, false, 12 * vertices, 0);
    b[2] = _dash_binding(2, meta->position_end_id, false, 12 * vertices, 0);
    b[3] = _dash_binding(3, meta->path_flags_id, false, 4 * vertices, 0);
    b[4] = _dash_binding(4, keys[DASH_ROLE_SCRATCH], true, scratch_bytes, 0);
    b[5] = _dash_binding(5, keys[DASH_ROLE_BLOCKS], true, block_bytes, 0);
    if (!_dash_compute(plan, DVZ_PATH_DASH_PASS_SCAN, format, grid, b, 6))
        return false;

    // Pass 2: one workgroup scans the tile aggregates into carries.
    const uint32_t one[3] = {1, 1, 1};
    b[0] = _dash_binding(0, keys[DASH_ROLE_PARAMS], false, DVZ_PATH_DASH_PARAMS_BYTES, 0);
    b[1] = _dash_binding(5, keys[DASH_ROLE_BLOCKS], true, block_bytes, 0);
    if ((fault & DVZ_PATH_DASH_FAULT_SKIP_CARRY) == 0 &&
        !_dash_compute(plan, DVZ_PATH_DASH_PASS_CARRY, format, one, b, 2))
        return false;

    // Pass 3: arcs at segment starts, interleaved with the path flags for the draw.
    b[0] = _dash_binding(0, keys[DASH_ROLE_PARAMS], false, DVZ_PATH_DASH_PARAMS_BYTES, 0);
    b[1] = _dash_binding(3, meta->path_flags_id, false, 4 * vertices, 0);
    b[2] = _dash_binding(4, keys[DASH_ROLE_SCRATCH], false, scratch_bytes, 0);
    b[3] = _dash_binding(5, keys[DASH_ROLE_BLOCKS], false, block_bytes, 0);
    b[4] = _dash_binding(
        6, keys[DASH_ROLE_FLAGS_ARC], true, 8 * vertices, DVZ_DRP2_BUFFER_USAGE_VERTEX);
    if (!_dash_compute(plan, DVZ_PATH_DASH_PASS_RESOLVE, format, grid, b, 5))
        return false;
    DvzFramePlanNode* last = &plan->nodes[plan->count - 1];
    last->u.compute.producer_stamp = stamp;
    dvz_strlcpy(
        last->u.compute.stamp_resource_id, keys[DASH_ROLE_FLAGS_ARC],
        sizeof(last->u.compute.stamp_resource_id));
    return true;
}



/**
 * Return the cache key of one view's arcs.
 *
 * Covers what the passes read: the bundle content stamp and buffer keys, the segment count, the
 * matrices, the viewport size and the physical period (which carries the DPR).
 *
 * @param content_stamp the bundle content stamp
 * @param meta the draw metadata
 * @param view the view
 * @param period the physical period
 * @param segments segment count
 * @param keys the view's buffer keys
 * @return a non-zero key
 */
static uint64_t _dash_cache_key(
    uint64_t content_stamp, const DvzFramePlanVisualMeta* meta, const DashView* view,
    float period, uint64_t segments, char keys[DASH_ROLE_COUNT][DVZ_SCENE_LABEL_SIZE])
{
    uint64_t h = UINT64_C(1469598103934665603);
    h = _dash_hash_u64(h, content_stamp);
    h = _dash_hash_u64(h, meta->scale_stamp);
    h = _dash_hash_u64(h, segments);
    h = _dash_hash_bytes(h, view, sizeof(*view));
    h = _dash_hash_bytes(h, &period, sizeof(period));
    h = _dash_hash_str(h, meta->position_id);
    h = _dash_hash_str(h, meta->position_end_id);
    h = _dash_hash_str(h, meta->path_flags_id);
    for (uint32_t r = 0; r < DASH_ROLE_COUNT; r++)
        h = _dash_hash_str(h, keys[r]);
    return h != 0 ? h : 1;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Plan the dash arcs of one dashed path attachment and point its draws at them.
 *
 * @param figure the figure
 * @param plan the FramePlan
 * @param panel the panel
 * @param visual the dashed path visual
 * @param entry the attachment status entry, staged in this attempt
 * @param attach_serial the attachment serial
 * @param cfg the emission configuration
 * @return false on failure, which fails the emission
 */
bool _scene_path_dash_plan_attach(
    DvzFigure* figure, DvzFramePlan* plan, const DvzPanel* panel, DvzVisual* visual,
    DvzPathLineAttachStatus* entry, uint64_t attach_serial, const DvzFramePlanEmitConfig* cfg)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(plan);
    ANN(panel);
    ANN(visual);
    ANN(entry);
    DvzScene* scene = figure->scene;
    DvzPathState* path = &_visual_family_state(visual)->path;
    entry->dash_staged_views = 0;
    if (path->dash.count == 0)
        return true;
    const DvzPathGpuCache* cache = &path->gpu;

    // A new bundle content gets a scene-unique stamp.
    if (path->dash_content_serial != cache->content_serial || path->dash_content_stamp == 0)
    {
        path->dash_content_serial = cache->content_serial;
        path->dash_content_stamp = _path_envelope_next_stamp();
    }

    // Collect the non-picking draws of the attachment and their distinct views.
    DashDraw draws[DASH_MAX_DRAWS];
    DashView views[DVZ_PATH_DASH_MAX_VIEWS];
    uint32_t draw_count = 0;
    uint32_t view_count = 0;
    uint32_t visual_index = UINT32_MAX;
    for (uint32_t ni = 0; ni < plan->count; ni++)
    {
        const DvzFramePlanNode* node = &plan->nodes[ni];
        if (node->type != DVZ_FRAME_PLAN_NODE_RENDER || node->u.render.picking)
            continue;
        for (uint32_t vi = 0; vi < node->u.render.visual_count; vi++)
        {
            const DvzFramePlanVisualMeta* meta = &node->u.render.visual_metadata[vi];
            if (meta->source_attach_serial != attach_serial)
                continue;
            DashView view = {0};
            if (!_dash_view(plan, node, vi, cfg, &view))
                continue;
            uint32_t k = 0;
            while (k < view_count && memcmp(&views[k], &view, sizeof(view)) != 0)
                k++;
            if (k == view_count)
            {
                if (view_count == DVZ_PATH_DASH_MAX_VIEWS)
                {
                    log_error(
                        "dashed path attachment %" PRIu64 ": more than %u distinct views",
                        attach_serial, DVZ_PATH_DASH_MAX_VIEWS);
                    return false;
                }
                views[view_count++] = view;
            }
            if (draw_count == DASH_MAX_DRAWS)
            {
                log_error(
                    "dashed path attachment %" PRIu64 ": more than %u draws", attach_serial,
                    DASH_MAX_DRAWS);
                return false;
            }
            draws[draw_count++] = (DashDraw){ni, vi, k};
            visual_index = meta->visual_index;
        }
    }
    if (draw_count == 0)
        return true;

    float period = path->dash.period * _scene_screen_scale(figure);
    if (!(period > 0.0f) || !isfinite(period))
    {
        log_error("dashed path: the physical dash period is not a positive finite value");
        return false;
    }

    for (uint32_t k = 0; k < view_count; k++)
    {
        char keys[DASH_ROLE_COUNT][DVZ_SCENE_LABEL_SIZE] = {{0}};
        for (uint32_t r = 0; r < DASH_ROLE_COUNT; r++)
            if (!_dash_key(
                    figure, visual, visual_index, panel->id, attach_serial, k, (DashRole)r,
                    keys[r]))
                return false;

        // All draws of one view share one stroke bundle: take its buffer keys from the first.
        const DvzFramePlanVisualMeta* first = NULL;
        for (uint32_t d = 0; d < draw_count && first == NULL; d++)
            if (draws[d].view == k)
                first = &plan->nodes[draws[d].node].u.render.visual_metadata[draws[d].visual];
        ANN(first);
        if (first->position_id[0] == '\0' || first->position_end_id[0] == '\0' ||
            first->path_flags_id[0] == '\0')
        {
            log_error("dashed path: the draw has no stroked bundle to scan");
            return false;
        }

        // A nonlinear-axis attachment scans the bundle of its scaled geometry variant, whose
        // segment count and content stamp are its own; others scan the source bundle.
        uint64_t segments =
            first->scale_signature != 0 ? first->vertex_count / 4 : cache->vertex_count / 4;
        if (segments == 0)
            continue;
        // Every storage binding must fit the portable limit; refuse explicitly rather than draw
        // solid or wrong dashes.
        if (12 * 4 * segments > DVZ_PATH_DASH_MAX_BINDING_BYTES || segments > UINT32_MAX)
        {
            log_error(
                "dashed path: %" PRIu64 " segments exceed the dash scan storage limit of %" PRIu64
                " bytes per binding",
                segments, DVZ_PATH_DASH_MAX_BINDING_BYTES);
            return false;
        }

        uint32_t fault = scene->test.path_dash_fault;
        DashView keyed = views[k];
        if ((fault & DVZ_PATH_DASH_FAULT_STALE_VIEW) != 0)
            dvz_memset(&keyed, sizeof(keyed), 0, sizeof(keyed));
        uint64_t stamp =
            _dash_cache_key(path->dash_content_stamp, first, &keyed, period, segments, keys);
        bool cached = _dash_emitter_stamp(scene->emitter, keys[DASH_ROLE_FLAGS_ARC]) == stamp;
        if (!cached && (fault & DVZ_PATH_DASH_FAULT_SKIP_SCAN) == 0 &&
            !_dash_compute_nodes(
                figure, plan, cfg, keys, first, &views[k], period, segments, stamp, fault))
            return false;

        for (uint32_t d = 0; d < draw_count; d++)
        {
            if (draws[d].view != k)
                continue;
            DvzFramePlanVisualMeta* meta =
                &plan->nodes[draws[d].node].u.render.visual_metadata[draws[d].visual];
            meta->path_dash_stamp = stamp;
            dvz_strlcpy(
                meta->path_dash_flags_arc_id, keys[DASH_ROLE_FLAGS_ARC],
                sizeof(meta->path_dash_flags_arc_id));
        }
    }
    entry->dash_staged_views = view_count;
    return true;
}



/**
 * Parse an unsigned decimal number.
 *
 * @param c input/output cursor, left after the digits
 * @param out output value
 * @return whether at least one digit was read without overflow
 */
static bool _dash_parse_u64(const char** c, uint64_t* out)
{
    const char* p = *c;
    if (*p < '0' || *p > '9')
        return false;
    uint64_t value = 0;
    while (*p >= '0' && *p <= '9')
    {
        uint64_t digit = (uint64_t)(*p++ - '0');
        if (value > (UINT64_MAX - digit) / 10)
            return false;
        value = 10 * value + digit;
    }
    *c = p;
    *out = value;
    return true;
}



/**
 * Parse a dash resource key `v<visual>_dash_<role>_p<panel>_a<attach serial>_w<view>`.
 *
 * @param key the emitter resource key
 * @param out_visual output scene visual index
 * @param out_panel output panel id
 * @param out_attach output attachment serial
 * @param out_view output view slot
 * @return whether the key is a dash key
 */
static bool _dash_parse_key(
    const char* key, uint32_t* out_visual, uint64_t* out_panel, uint64_t* out_attach,
    uint32_t* out_view)
{
    const char* c = key;
    if (c == NULL || *c++ != 'v' || *c < '0' || *c > '9')
        return false;
    uint64_t visual = 0;
    while (*c >= '0' && *c <= '9')
    {
        visual = 10 * visual + (uint64_t)(*c++ - '0');
        if (visual >= DVZ_SCENE_MAX_VISUALS)
            return false;
    }
    const char* prefix = "_dash_";
    size_t prefix_len = strlen(prefix);
    if (strncmp(c, prefix, prefix_len) != 0)
        return false;
    c += prefix_len;
    for (uint32_t r = 0; r < DASH_ROLE_COUNT; r++)
    {
        size_t len = strlen(DASH_ROLE_NAMES[r]);
        if (strncmp(c, DASH_ROLE_NAMES[r], len) != 0)
            continue;
        const char* rest = c + len;
        uint64_t panel = 0, attach = 0, view = 0;
        if (rest[0] != '_' || rest[1] != 'p')
            continue;
        rest += 2;
        if (!_dash_parse_u64(&rest, &panel) || rest[0] != '_' || rest[1] != 'a')
            continue;
        rest += 2;
        if (!_dash_parse_u64(&rest, &attach) || rest[0] != '_' || rest[1] != 'w')
            continue;
        rest += 2;
        if (!_dash_parse_u64(&rest, &view) || view >= DVZ_PATH_DASH_MAX_VIEWS || *rest != '\0')
            continue;
        *out_visual = (uint32_t)visual;
        *out_panel = panel;
        *out_attach = attach;
        *out_view = (uint32_t)view;
        return true;
    }
    return false;
}



/**
 * Return whether one per-view dash buffer still backs a dashed draw.
 *
 * The visual must be a visible dashed path whose attachment with the key's serial is still in
 * the panel. In the emitted figure, that attachment must have planned at least `view + 1` dash
 * views in this attempt; another figure's attachment keeps its buffers while the path stays
 * dashed, as its own emissions decide its views.
 *
 * @param figure the figure being emitted
 * @param visual_index the scene visual index
 * @param panel_id the panel id of the key
 * @param attach_serial the attachment serial of the key
 * @param view the view slot of the key
 * @return whether the buffer is live
 */
static bool _dash_attach_live(
    DvzFigure* figure, uint32_t visual_index, uint64_t panel_id, uint64_t attach_serial,
    uint32_t view)
{
    DvzScene* scene = figure->scene;
    if (visual_index >= scene->visual_count)
        return false;
    DvzVisual* visual = &scene->visuals[visual_index];
    if (visual->scene != scene || !visual->visible || !_path_visual_is_dashed(visual))
        return false;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const DvzPathLineState* line = &path->line;
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        const DvzFigure* f = &scene->figures[fi];
        if (f->scene != scene)
            continue;
        for (uint32_t pi = 0; pi < f->panel_count; pi++)
        {
            const DvzPanel* panel = &f->panels[pi];
            if (panel->figure == NULL || panel->id != panel_id)
                continue;
            for (uint32_t ai = 0; ai < panel->visual_count; ai++)
            {
                const DvzPanelAttach* attach = &panel->visuals[ai];
                if (attach->visual != visual || attach->attach_serial != attach_serial)
                    continue;
                const DvzPathLineAttachStatus* entry =
                    _path_line_status_find(line, attach->attach_serial);
                if (entry == NULL)
                    return false;
                if (f == figure)
                    return entry->staged_attempt == scene->emit_attempt_serial &&
                           entry->decided && view < entry->dash_staged_views;
                return true;
            }
            return false;
        }
    }
    return false;
}



/**
 * Retire every dash buffer that no longer backs a dashed draw.
 *
 * Detach, panel or figure destruction, hiding, undashing, loss of the draw and fewer views all
 * end there. Retirements are deferred DestroyBuffer commands that respect outstanding
 * recordings; a failed attempt retires nothing and the next one sweeps again.
 *
 * @param figure the figure being emitted
 * @param plan the FramePlan
 * @param out_more set when the plan had no room for every retirement
 * @return whether the retirements were appended
 */
bool _scene_path_dash_sweep(DvzFigure* figure, DvzFramePlan* plan, bool* out_more)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(plan);
    ANN(out_more);
    DvzScene* scene = figure->scene;
    DvzFramePlanEmitter* emitter = scene->emitter;
    if (emitter == NULL)
        return true;
    const ConverterState* resources = &emitter->resources;
    for (uint32_t i = 0; i < resources->count; i++)
    {
        const char* key = resources->resources[i].key;
        uint32_t visual_index = 0;
        uint64_t panel_id = 0;
        uint64_t attach_serial = 0;
        uint32_t view = 0;
        if (!_dash_parse_key(key, &visual_index, &panel_id, &attach_serial, &view))
            continue;
        if (_dash_attach_live(figure, visual_index, panel_id, attach_serial, view))
            continue;
        if (plan->retirement_count >= DVZ_FRAME_PLAN_MAX_RETIREMENTS)
        {
            *out_more = true;
            return true;
        }
        if (!_frame_plan_retire_resource(plan, key, DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER, 0))
            return false;
    }
    return true;
}
