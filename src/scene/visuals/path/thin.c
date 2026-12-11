/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Thin path line list                                                                          */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/line_mode.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "datoviz/math/_cglm.h"
#include "frame_plan/frame_plan.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"
#include "_visual_internal.h"
#include "_visual_pipeline.h"
#include "path/internal.h"
#include "registry/registry.h"
#include "../../query/internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether the thin index must be rebuilt.
 *
 * @param visual the path visual
 * @return whether the cache is stale
 */
static bool _path_thin_cache_stale(const DvzVisual* visual)
{
    ANN(visual);
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const DvzPathThinGpuCache* cache = &path->line.thin;
    int idx = _attr_index(visual, "position");
    uint64_t version = idx >= 0 ? visual->attrs[idx].version : 0;
    return cache->dirty || cache->index_count == 0 || cache->position_version != version ||
           cache->subpaths_version != path->line.subpaths_version;
}



/**
 * Return whether one finite thin segment is fully transparent.
 *
 * Both endpoint colors at alpha zero make the interpolated alpha zero everywhere, which the
 * render shader discards; the query then reports no identity for it.
 *
 * @param color the color attribute, or NULL
 * @param color_count color row count
 * @param r0 first row
 * @param r1 second row
 * @return whether the segment renders no covered fragment
 */
static bool
_path_thin_segment_transparent(const DvzColor* color, uint64_t color_count, uint64_t r0, uint64_t r1)
{
    if (color == NULL || r0 >= color_count || r1 >= color_count)
        return false;
    return color[r0].a == 0 && color[r1].a == 0;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Release one thin index cache.
 *
 * @param cache the cache
 */
void _path_thin_cache_free(DvzPathThinGpuCache* cache)
{
    if (cache == NULL)
        return;
    dvz_free(cache->indices);
    dvz_memset(cache, sizeof(DvzPathThinGpuCache), 0, sizeof(DvzPathThinGpuCache));
}



/**
 * Rebuild the LINE_LIST index of one thin path from its retained positions.
 *
 * Each finite authored segment contributes one index pair. A path without finite segments
 * uploads one zero-length pair on its first finite row, or on row zero when every row is a gap,
 * because draw validation rejects empty index buffers. On failure the cache is left empty and
 * dirty.
 *
 * @param visual the path visual
 * @return whether the index is ready for upload
 */
bool _path_thin_cache_rebuild(DvzVisual* visual)
{
    ANN(visual);
    DvzPathState* path = &_visual_family_state(visual)->path;
    DvzPathThinGpuCache* cache = &path->line.thin;
    // Until a rebuild succeeds the cache is empty, so frame-plan metadata refuses to draw it.
    cache->index_count = 0;
    cache->dirty = true;
    const float* position = NULL;
    uint64_t point_count = 0;
    if (!_path_line_position(visual, &position, &point_count) || point_count == 0)
    {
        log_error("thin path lines need retained CPU vec3 positions");
        return false;
    }
    if (visual->has_item_range)
    {
        log_error("thin path lines do not support item ranges");
        return false;
    }

    DvzPathFiniteScan scan = {0};
    if (!_path_finite_scan(
            position, point_count, path->subpath_lengths, path->subpath_count, NULL, NULL,
            &scan))
        return false;

    uint64_t pair_count = scan.finite_segment_count > 0 ? scan.finite_segment_count : 1;
    uint64_t index_count = 0;
    uint64_t bytes = 0;
    if (_dvz_mul_u64_overflows(pair_count, 2, &index_count) ||
        _dvz_mul_u64_overflows(index_count, sizeof(uint32_t), &bytes) || bytes > SIZE_MAX ||
        index_count > UINT32_MAX)
    {
        log_error("thin path index is too large");
        return false;
    }
    uint32_t* indices = (uint32_t*)dvz_realloc(cache->indices, (size_t)bytes);
    if (indices == NULL)
    {
        log_error("failed to allocate the thin path index");
        return false;
    }
    cache->indices = indices;

    if (scan.finite_segment_count > 0)
    {
        DvzPathFiniteScan filled = {0};
        if (!_path_finite_scan(
                position, point_count, path->subpath_lengths, path->subpath_count, indices, NULL,
                &filled))
            return false;
        ASSERT(filled.finite_segment_count == scan.finite_segment_count);
    }
    else
    {
        uint64_t row = scan.first_finite_row != UINT64_MAX ? scan.first_finite_row : 0;
        indices[0] = (uint32_t)row;
        indices[1] = (uint32_t)row;
    }

    int idx = _attr_index(visual, "position");
    cache->index_count = index_count;
    cache->segment_count = scan.finite_segment_count;
    cache->run_count = scan.run_count;
    cache->point_count = point_count;
    cache->position_version = idx >= 0 ? visual->attrs[idx].version : 0;
    cache->subpaths_version = path->line.subpaths_version;
    cache->dirty = false;
    // New content: whatever the GPU holds is now stale until an emission commits these.
    cache->content_serial++;
    return true;
}



/**
 * Return whether a thin path still needs an emission to upload its index.
 *
 * The index is pending while the CPU indices are stale or while the last successful emission
 * did not upload the current ones, including after a failed emission or an emitter reset. A
 * path without retained positions has nothing to upload.
 *
 * @param visual the thin path visual
 * @return whether an index upload is pending
 */
bool _path_thin_upload_pending(const DvzVisual* visual)
{
    ANN(visual);
    const float* position = NULL;
    uint64_t point_count = 0;
    if (!_path_line_position(visual, &position, &point_count) || point_count == 0)
        return false;
    const DvzPathThinGpuCache* cache = &_visual_family_state(visual)->path.line.thin;
    return _path_thin_cache_stale(visual) || cache->committed_serial == 0 ||
           cache->committed_serial != cache->content_serial;
}



/**
 * Stage the thin index after the current attempt appended it to its plan.
 *
 * @param visual the thin path visual
 */
void _path_thin_upload_stage(DvzVisual* visual)
{
    ANN(visual);
    DvzPathThinGpuCache* cache = &_visual_family_state(visual)->path.line.thin;
    cache->staged_serial = cache->content_serial;
    cache->staged_attempt = visual->scene != NULL ? visual->scene->emit_attempt_serial : 0;
}



/**
 * Commit the thin index staged by the emission attempt that just succeeded.
 *
 * An index staged by an earlier, failed attempt is not committed: that attempt's resources
 * were discarded, so the index stays pending.
 *
 * @param visual the path visual
 */
void _path_thin_upload_commit(DvzVisual* visual)
{
    ANN(visual);
    DvzPathThinGpuCache* cache = &_visual_family_state(visual)->path.line.thin;
    if (visual->scene == NULL || cache->staged_attempt == 0 ||
        cache->staged_attempt != visual->scene->emit_attempt_serial)
        return;
    cache->committed_serial = cache->staged_serial;
    cache->staged_attempt = 0;
}



/**
 * Fill the derived index upload payload of one thin path while its upload is pending.
 *
 * Positions and colors are the retained dense attributes uploaded by the generic path. The
 * index is rebuilt only when stale, but re-emitted until a successful emission commits it, so
 * a failed attempt cannot consume it. The caller stages the index with
 * `_path_thin_upload_stage()` once it is appended to the plan; an index already staged by this
 * attempt, for another attachment, is not emitted twice.
 *
 * @param visual the thin path visual
 * @param attrs_dirty whether retained attributes have a pending dirty range
 * @param out_payloads output payload descriptors
 * @param out_count output payload count, zero when no upload is needed
 * @return whether the payload decision succeeded
 */
bool _path_thin_derived_upload_payloads(
    DvzVisual* visual, bool attrs_dirty, DvzVisualUploadPayload* out_payloads, uint32_t* out_count)
{
    ANN(visual);
    ANN(out_payloads);
    ANN(out_count);
    *out_count = 0;
    // Retained attribute ranges upload through the generic path; the index has its own state.
    (void)attrs_dirty;
    if (_path_thin_cache_stale(visual) && !_path_thin_cache_rebuild(visual))
        return false;
    DvzPathThinGpuCache* cache = &_visual_family_state(visual)->path.line.thin;
    if (cache->committed_serial != 0 && cache->committed_serial == cache->content_serial)
        return true;
    uint64_t attempt = visual->scene != NULL ? visual->scene->emit_attempt_serial : 0;
    if (attempt != 0 && cache->staged_attempt == attempt &&
        cache->staged_serial == cache->content_serial)
        return true;
    out_payloads[0] = (DvzVisualUploadPayload){
        .name = "index",
        .data = cache->indices,
        .item_size = sizeof(uint32_t),
        .item_count = cache->index_count,
        .index = true,
    };
    *out_count = 1;
    return true;
}



/**
 * Build the r32uint query plan of one thin path.
 *
 * The query draws the same one-pixel line list as the render, one vertex pair per finite
 * authored segment, with the one-based authored segment ID on both vertices.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
bool _path_thin_query_build(const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    ANN(ctx);
    ANN(ctx->figure);
    ANN(ctx->panel);
    ANN(ctx->visual);
    ANN(ctx->pending);
    ANN(out_plan);
    const DvzVisual* visual = ctx->visual;
    const DvzPathState* path = &_visual_family_state(visual)->path;

    const float* source = NULL;
    uint64_t point_count = 0;
    if (!_path_line_position(visual, &source, &point_count) || point_count == 0)
        return false;
    // Nonlinear axes: the render pairs only segments whose scaled endpoints are finite (a masked
    // sample ends a run), so the query scans the same scaled positions.
    float* scaled = NULL;
    if (!_dvz_scene_query_alloc("path", (void**)&scaled, point_count, sizeof(vec3)))
        return false;
    dvz_memcpy(scaled, point_count * sizeof(vec3), source, point_count * sizeof(vec3));
    if (!_scene_query_scale_inplace(ctx->panel, visual, ctx->attach, scaled, point_count, 3))
    {
        dvz_free(scaled);
        return false;
    }
    const float* position = scaled;
    DvzPathFiniteScan scan = {0};
    if (!_path_finite_scan(
            position, point_count, path->subpath_lengths, path->subpath_count, NULL, NULL,
            &scan))
    {
        dvz_free(scaled);
        return false;
    }

    uint64_t pair_count = scan.finite_segment_count > 0 ? scan.finite_segment_count : 1;
    uint64_t vertex_count = 2 * pair_count;
    uint32_t* pairs = NULL;
    uint32_t* segment_ids = NULL;
    if (vertex_count > UINT32_MAX ||
        !_dvz_scene_query_alloc("path", (void**)&pairs, vertex_count, sizeof(uint32_t)) ||
        !_dvz_scene_query_alloc("path", (void**)&segment_ids, pair_count, sizeof(uint32_t)) ||
        !_dvz_scene_query_alloc(
            "path", (void**)&out_plan->scratch.query_positions, vertex_count, sizeof(vec3)) ||
        !_dvz_scene_query_alloc(
            "path", (void**)&out_plan->scratch.query_ids, vertex_count, sizeof(uint32_t)))
    {
        dvz_free(scaled);
        dvz_free(pairs);
        dvz_free(segment_ids);
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    if (scan.finite_segment_count > 0)
    {
        DvzPathFiniteScan filled = {0};
        if (!_path_finite_scan(
                position, point_count, path->subpath_lengths, path->subpath_count, pairs,
                segment_ids, &filled))
        {
            dvz_free(scaled);
            dvz_free(pairs);
            dvz_free(segment_ids);
            _scene_query_scratch_destroy(&out_plan->scratch);
            return false;
        }
    }

    const DvzVisualAttr* color_attr = NULL;
    const DvzColor* color = NULL;
    uint64_t color_count = 0;
    if (_dvz_scene_query_dense_attr(visual, "color", sizeof(DvzColor), &color_attr))
    {
        color = (const DvzColor*)color_attr->data;
        color_count = color_attr->item_count;
    }
    if (scan.finite_segment_count == 0)
    {
        // One inert, finite, zero-length pair with no identity keeps the draw valid.
        dvz_memset(out_plan->scratch.query_positions, 2 * sizeof(vec3), 0, 2 * sizeof(vec3));
        out_plan->scratch.query_ids[0] = 0;
        out_plan->scratch.query_ids[1] = 0;
    }
    for (uint64_t s = 0; s < scan.finite_segment_count; s++)
    {
        uint64_t r0 = pairs[2 * s + 0];
        uint64_t r1 = pairs[2 * s + 1];
        dvz_memcpy(
            out_plan->scratch.query_positions[2 * s + 0], sizeof(vec3), &position[3 * r0],
            sizeof(vec3));
        dvz_memcpy(
            out_plan->scratch.query_positions[2 * s + 1], sizeof(vec3), &position[3 * r1],
            sizeof(vec3));
        uint32_t id = _path_thin_segment_transparent(color, color_count, r0, r1)
                          ? 0u
                          : segment_ids[s] + 1u;
        out_plan->scratch.query_ids[2 * s + 0] = id;
        out_plan->scratch.query_ids[2 * s + 1] = id;
    }
    dvz_free(scaled);
    dvz_free(pairs);
    dvz_free(segment_ids);

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    if (!_dvz_scene_query_target_extent(ctx->figure, ctx->panel, &target_width, &target_height))
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }
    if (!_dvz_scene_query_encode_ids(ctx, out_plan->scratch.query_ids, vertex_count))
    {
        log_error("thin path query identity token range overflow");
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    char position_id[DVZ_SCENE_LABEL_SIZE];
    char id_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(ctx, "position", position_id, sizeof(position_id));
    _dvz_scene_query_resource_id(ctx, "id", id_id, sizeof(id_id));

    bool owned = _dvz_scene_query_plan_owned(ctx);
    DvzFramePlan* plan = _dvz_scene_query_plan_open(ctx, "figure.query.path_thin");
    out_plan->scratch.plan = owned ? plan : NULL;
    // The pair positions were copied from the scaled rows above.
    bool ok = plan != NULL;
    DvzFramePlanUploadDesc position_upload = dvz_frame_plan_upload_desc();
    position_upload.resource_id = position_id;
    position_upload.byte_size = vertex_count * sizeof(vec3);
    position_upload.data_tag = "position";
    position_upload.data = out_plan->scratch.query_positions;
    position_upload.topology = DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST;
    ok = ok && dvz_frame_plan_upload_ex(plan, &position_upload);
    ok = ok && dvz_frame_plan_upload_bytes(
                   plan, id_id, 0, vertex_count * sizeof(uint32_t), "query_id",
                   out_plan->scratch.query_ids);

    // The query draw is an ordinary primitive line list, as the thin render is.
    DvzFramePlanVisualMeta metadata = {0};
    metadata.has_metadata = true;
    metadata.visual_type = (uint32_t)DVZ_VISUAL_TYPE_PRIMITIVE;
    metadata.renderable_kind = (uint32_t)DVZ_RENDERABLE_INDEXED_MESH;
    metadata.desc_kind = (uint32_t)_scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_PRIMITIVE);
    metadata.topology = DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST;
    metadata.alpha_mode = DVZ_ALPHA_OPAQUE;
    metadata.depth_test_enabled = visual->depth_test_enabled;
    metadata.depth_compare_op = visual->depth_compare_op;
    metadata.vertex_count = (uint32_t)vertex_count;
    dvz_strlcpy(metadata.position_id, position_id, sizeof(metadata.position_id));
    dvz_strlcpy(metadata.color_id, id_id, sizeof(metadata.color_id));

    ok = ok && _dvz_scene_query_plan_close(ctx, plan, &metadata, target_width, target_height);
    if (!ok)
    {
        log_error(
            "thin path query request %" PRIu64 " failed to assemble the GPU readback plan",
            ctx->pending->request.request_id);
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    out_plan->target_width = target_width;
    out_plan->target_height = target_height;
    out_plan->format = DVZ_FORMAT_R32_UINT;
    out_plan->byte_size = sizeof(uint32_t);
    return true;
}
