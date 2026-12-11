/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene path-stroke cache builders                                                             */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"
#include "_visual_internal.h"
#include "stroke/internal.h"


/*************************************************************************************************/
/*  Macros                                                                                       */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether one path visual has dense attributes for stroked lowering.
 *
 * @param visual the path visual
 * @param out_count output point count
 * @return whether all stroked path attributes are present
 */
static bool _path_stroke_required_attrs(const DvzVisual* visual, uint64_t* out_count)
{
    ANN(visual);
    ANN(out_count);
    *out_count = 0;
    const char* names[] = {"position", "color", "line_width"};
    uint64_t count = 0;
    for (uint32_t i = 0; i < 3; i++)
    {
        int idx = _attr_index(visual, names[i]);
        if (idx < 0 || visual->attrs[idx].data == NULL || visual->attrs[idx].item_count == 0)
            return false;
        if (i == 0)
            count = visual->attrs[idx].item_count;
        else if (visual->attrs[idx].item_count != count)
            return false;
    }
    *out_count = count;
    return true;
}



/**
 * Compare authored coordinates exactly without a squared-distance underflow tolerance.
 *
 * @param position flat vec3 position array
 * @param i0 first point index
 * @param i1 second point index
 * @return whether the coordinates are equal
 */
static bool _path_stroke_same_point(const float* position, uint64_t i0, uint64_t i1)
{
    return position[3 * i0 + 0] == position[3 * i1 + 0] &&
           position[3 * i0 + 1] == position[3 * i1 + 1] &&
           position[3 * i0 + 2] == position[3 * i1 + 2];
}



/**
 * Return whether every coordinate of one authored path row is finite.
 *
 * @param position flat vec3 position array
 * @param i point index
 * @return whether the row can take part in stroked lowering
 */
static bool _path_stroke_point_finite(const float* position, uint64_t i)
{
    return isfinite(position[3 * i + 0]) && isfinite(position[3 * i + 1]) &&
           isfinite(position[3 * i + 2]);
}



/**
 * Return the Euclidean distance between two path points.
 *
 * @param position flat vec3 position array
 * @param i0 first point index
 * @param i1 second point index
 * @return the point distance in visual coordinates
 */
static float _path_stroke_point_distance(const float* position, uint64_t i0, uint64_t i1)
{
    ANN(position);
    float dx = position[3 * i1 + 0] - position[3 * i0 + 0];
    float dy = position[3 * i1 + 1] - position[3 * i0 + 1];
    float dz = position[3 * i1 + 2] - position[3 * i0 + 2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}



/**
 * Walk from one endpoint to its nearest distinct finite neighbour within a subpath.
 *
 * Non-finite rows break adjacency: the walk stops there instead of crossing them. Closed
 * rings wrap through their repeated first/last sentinel.
 *
 * @param position flat vec3 position array
 * @param point_idx endpoint point index
 * @param offset first point index of the subpath
 * @param length subpath point count
 * @param closed whether the subpath is a closed ring
 * @param forward whether to walk towards the subpath end
 * @param out_anchor output last visited row that coincides with the endpoint
 * @return adjacency point index, or point_idx when the endpoint is open
 */
static uint64_t _path_stroke_walk(
    const float* position, uint64_t point_idx, uint64_t offset, uint32_t length, bool closed,
    bool forward, uint64_t* out_anchor)
{
    uint64_t candidate = point_idx;
    *out_anchor = point_idx;
    for (uint32_t step = 0; step + 1 < length; step++)
    {
        if (forward && candidate + 1 < offset + length)
            candidate++;
        else if (!forward && candidate > offset)
            candidate--;
        else if (closed)
            candidate = forward ? offset + 1 : offset + length - 2;
        else
            return point_idx;
        if (!_path_stroke_point_finite(position, candidate))
            return point_idx;
        if (!_path_stroke_same_point(position, candidate, point_idx))
            return candidate;
        *out_anchor = candidate;
    }
    return point_idx;
}



/**
 * Return packed path vertex flags for one derived stroke vertex.
 *
 * @param side_negative whether the vertex is on the negative normal side
 * @param endpoint_end whether the vertex belongs to the segment end endpoint
 * @param has_prev whether the endpoint has a previous path point
 * @param has_next whether the endpoint has a next path point
 * @param subpath_start whether the endpoint is the first point in an open subpath
 * @param subpath_end whether the endpoint is the last point in an open subpath
 * @return packed path vertex flags
 */
static uint32_t _path_stroke_vertex_flags(
    bool side_negative, bool endpoint_end, bool has_prev, bool has_next, bool subpath_start,
    bool subpath_end)
{
    uint32_t flags = 0;
    flags |= side_negative ? DVZ_PATH_VERTEX_SIDE_NEGATIVE : 0u;
    flags |= endpoint_end ? DVZ_PATH_VERTEX_ENDPOINT_END : 0u;
    flags |= has_prev ? DVZ_PATH_VERTEX_HAS_PREV : 0u;
    flags |= has_next ? DVZ_PATH_VERTEX_HAS_NEXT : 0u;
    flags |= subpath_start ? DVZ_PATH_VERTEX_SUBPATH_START : 0u;
    flags |= subpath_end ? DVZ_PATH_VERTEX_SUBPATH_END : 0u;
    return flags;
}



/**
 * Resize a path-stroke cache array.
 *
 * @param ptr input/output array pointer
 * @param count item count
 * @param item_size byte size of one item
 * @return whether the allocation succeeded
 */
static bool _path_stroke_cache_resize(void** ptr, uint64_t count, uint64_t item_size)
{
    ANN(ptr);
    uint64_t bytes = 0;
    if (_dvz_mul_u64_overflows(count, item_size, &bytes) || bytes > SIZE_MAX)
        return false;
    void* grown = dvz_realloc(*ptr, (size_t)bytes);
    if (grown == NULL && bytes > 0)
        return false;
    *ptr = grown;
    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether one subpath is a closed ring with a finite repeated first/last sentinel.
 *
 * Rings need at least one finite nonzero edge. Non-finite rows inside a ring break it into
 * open finite runs, but runs touching the sentinel still join through it.
 *
 * @param position flat vec3 position array
 * @param offset first point index of the subpath
 * @param length subpath point count
 * @return whether the subpath is lowered as a closed ring
 */
bool _path_stroke_subpath_closed(const float* position, uint64_t offset, uint32_t length)
{
    ANN(position);
    if (length < 3)
        return false;
    const uint64_t last = offset + length - 1;
    if (!_path_stroke_point_finite(position, offset) ||
        !_path_stroke_same_point(position, offset, last))
        return false;
    for (uint64_t i = offset; i < last; i++)
    {
        if (_path_stroke_point_finite(position, i + 1) && _path_stroke_point_finite(position, i) &&
            !_path_stroke_same_point(position, i, i + 1))
            return true;
    }
    return false;
}



/**
 * Resolve one authored path edge against the finite runs of its subpath.
 *
 * Render and query lowering share this helper so they emit the same edges. An edge with a
 * non-finite endpoint emits nothing. Its finite neighbours become open run ends that use the
 * authored caps. A zero-length edge is kept only for an all-finite, point-only authored
 * subpath. A point-only finite run between non-finite rows draws nothing.
 *
 * @param position flat vec3 position array
 * @param offset first point index of the subpath
 * @param length subpath point count
 * @param closed whether the subpath is a closed ring (see _path_stroke_subpath_closed)
 * @param i local edge index, from 0 to length - 2
 * @param out_rows output rows: previous neighbour, start style, end style, next neighbour;
 *                 a missing neighbour equals the edge's own endpoint row
 * @param out_run_start output whether the edge starts a finite run
 * @return whether the edge emits stroke geometry
 */
bool _path_stroke_edge_topology(
    const float* position, uint64_t offset, uint32_t length, bool closed, uint32_t i,
    uint64_t out_rows[4], bool* out_run_start)
{
    ANN(position);
    ANN(out_rows);
    ANN(out_run_start);
    const uint64_t i0 = offset + i;
    const uint64_t i1 = i0 + 1;
    *out_run_start = i == 0 || !_path_stroke_point_finite(position, i0 - 1);
    if (!_path_stroke_point_finite(position, i0) || !_path_stroke_point_finite(position, i1))
        return false;

    uint64_t start_anchor = i0;
    uint64_t end_anchor = i1;
    const uint64_t prev_idx =
        _path_stroke_walk(position, i0, offset, length, closed, false, &start_anchor);
    const uint64_t next_idx =
        _path_stroke_walk(position, i1, offset, length, closed, true, &end_anchor);
    const bool has_prev = prev_idx != i0;
    const bool has_next = next_idx != i1;
    // Keep source rows and endpoint styles intact. Only the derived zero-length edges
    // disappear; a finite point-only subpath keeps one disk.
    const bool point_only_subpath =
        i == 0 && !has_prev && !has_next && end_anchor == offset + length - 1;
    if (_path_stroke_same_point(position, i0, i1) && !point_only_subpath)
        return false;

    // Coincident open endpoints retain the style of the outermost coincident row; interior
    // nonzero edges retain their own endpoint styles.
    out_rows[0] = prev_idx;
    out_rows[1] = has_prev ? i0 : start_anchor;
    out_rows[2] = has_next ? i1 : end_anchor;
    out_rows[3] = next_idx;
    return true;
}



/**
 * Return the endpoint-gap disks of one subpath.
 *
 * Disks sit on the authored first and last rows only, never on finite-run ends created by
 * non-finite rows. A non-finite authored endpoint has no disk.
 *
 * @param position flat vec3 position array
 * @param offset first point index of the subpath
 * @param length subpath point count
 * @param start_px start disk radius, or zero when gaps are disabled
 * @param end_px end disk radius, or zero when gaps are disabled
 * @param out_disks output xyz/radius start disk followed by xyz/radius end disk
 */
void _path_stroke_endpoint_disks(
    const float* position, uint64_t offset, uint32_t length, float start_px, float end_px,
    float out_disks[8])
{
    ANN(position);
    ANN(out_disks);
    ASSERT(length > 0);
    const uint64_t rows[2] = {offset, offset + length - 1};
    const float radii[2] = {start_px, end_px};
    for (uint32_t k = 0; k < 2; k++)
    {
        float* disk = out_disks + 4 * k;
        if (_path_stroke_point_finite(position, rows[k]))
        {
            dvz_memcpy(disk, 3 * sizeof(float), position + 3 * rows[k], 3 * sizeof(float));
            disk[3] = radii[k];
        }
        else
        {
            dvz_memset(disk, 4 * sizeof(float), 0, 4 * sizeof(float));
        }
    }
}



/**
 * Copy each emitted segment's neighbour widths into its packed width payload.
 *
 * The segments of one subpath are emitted in order, four vertices each, and slots 0 and 1 of
 * every vertex already hold the segment's own start and end widths. A segment with a previous
 * neighbour follows it directly, except across the closing joint of a ring, where the previous
 * neighbour is the last segment of the subpath. Both segments of a joint then evaluate the same
 * ownership test with the same widths. The closing joint is flagged on both of its segments so
 * that ties still go to the lower segment index.
 *
 * @param widths packed DVZ_PATH_VERTEX_WIDTH_FLOATS widths per vertex
 * @param flags DVZ_PATH_VERTEX_* flags per vertex
 * @param first_segment first emitted segment of the subpath
 * @param end_segment one past the last emitted segment of the subpath
 * @param closed whether the subpath is a ring
 */
void _path_stroke_link_neighbours(
    float* widths, uint32_t* flags, uint64_t first_segment, uint64_t end_segment, bool closed)
{
    ANN(widths);
    ANN(flags);
    const uint64_t stride = 4 * DVZ_PATH_VERTEX_WIDTH_FLOATS;
    for (uint64_t s = first_segment; s < end_segment; s++)
    {
        const bool has_prev = (flags[4 * s] & DVZ_PATH_VERTEX_HAS_PREV) != 0;
        const bool has_next = (flags[4 * s] & DVZ_PATH_VERTEX_HAS_NEXT) != 0;
        const uint64_t prev = s > first_segment ? s - 1 : end_segment - 1;
        const uint64_t next = s + 1 < end_segment ? s + 1 : first_segment;
        const float* self = &widths[stride * s];
        const float* prev_widths = has_prev ? &widths[stride * prev] : self;
        const float* next_widths = has_next ? &widths[stride * next] : self;
        // Without a neighbour the shader ignores these slots; keep them finite.
        const float link[4] = {
            has_prev ? prev_widths[1] : self[0], has_prev ? prev_widths[0] : self[0],
            has_next ? next_widths[0] : self[1], has_next ? next_widths[1] : self[1]};
        uint32_t wrap = 0;
        wrap |= closed && has_prev && s == first_segment ? DVZ_PATH_VERTEX_WRAP_START : 0u;
        wrap |= closed && has_next && s + 1 == end_segment ? DVZ_PATH_VERTEX_WRAP_END : 0u;
        for (uint32_t j = 0; j < 4; j++)
        {
            float* dst = &widths[stride * s + DVZ_PATH_VERTEX_WIDTH_FLOATS * j];
            dvz_memcpy(dst + 2, sizeof(link), link, sizeof(link));
            flags[4 * s + j] |= wrap;
        }
    }
}



/**
 * Validate the retained source of one path-stroke visual and size its derived cache.
 *
 * Unusable sources are missing or inconsistent attributes, fewer than two points, subpath lengths
 * that do not cover the points, or too many segments. Only `report` logs; nothing is mutated.
 *
 * @param visual the path or curved vector visual
 * @param report whether to log the reason a source is unusable
 * @param out_point_count output point count
 * @param out_vertex_count output derived vertex count
 * @param out_index_count output derived index count
 * @return whether the source can be lowered
 */
static bool _path_stroke_source_counts(
    const DvzVisual* visual, bool report, uint64_t* out_point_count, uint64_t* out_vertex_count,
    uint64_t* out_index_count)
{
    ANN(visual);
    ANN(out_point_count);
    ANN(out_vertex_count);
    ANN(out_index_count);
    *out_point_count = 0;
    *out_vertex_count = 0;
    *out_index_count = 0;
    uint64_t point_count = 0;
    if (!_path_stroke_required_attrs(visual, &point_count) || point_count < 2)
        return false;

    const uint32_t* subpath_lengths = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                          ? _visual_family_state(visual)->vector.subpath_lengths
                                          : _visual_family_state(visual)->path.subpath_lengths;
    uint32_t subpath_count = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                 ? _visual_family_state(visual)->vector.subpath_count
                                 : _visual_family_state(visual)->path.subpath_count;

    uint64_t segment_count = 0;
    uint64_t consumed = 0;
    if (subpath_count > 0)
    {
        for (uint32_t i = 0; i < subpath_count; i++)
        {
            uint32_t length = subpath_lengths[i];
            consumed += length;
            if (length >= 2)
                segment_count += length - 1;
        }
        if (consumed != point_count)
        {
            if (report)
                log_error("path subpath lengths must sum to the path point count");
            return false;
        }
    }
    else
    {
        segment_count = point_count - 1;
    }

    // Reserve one inert placeholder segment for paths without finite edges.
    segment_count = segment_count > 0 ? segment_count : 1;
    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    if (_dvz_mul_u64_overflows(segment_count, 4, &vertex_count) ||
        _dvz_mul_u64_overflows(segment_count, 6, &index_count) || vertex_count > UINT32_MAX)
    {
        if (report)
            log_error("path visual segment count is too large");
        return false;
    }
    *out_point_count = point_count;
    *out_vertex_count = vertex_count;
    *out_index_count = index_count;
    return true;
}



/**
 * Record that a path-stroke rebuild skipped unusable attributes.
 *
 * Retrying cannot succeed until a source edit, which makes the visual pending by itself, so the
 * cache stops being dirty.
 *
 * @param cache the path-stroke cache
 * @return false, for the caller to return
 */
static bool _path_stroke_cache_invalid(DvzPathGpuCache* cache)
{
    ANN(cache);
    cache->invalid_skip = true;
    cache->dirty = false;
    return false;
}



/**
 * Return whether the retained source of a path-stroke visual can be lowered now.
 *
 * Reads the current retained source only: no logging, cache or ownership change. This is the
 * fresh truth that the cache's `invalid_skip` records only as of the last rebuild.
 *
 * @param visual the path or curved vector visual
 * @return whether the source can be lowered
 */
bool _path_stroke_source_usable(const DvzVisual* visual)
{
    ANN(visual);
    uint64_t point_count = 0;
    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    return _path_stroke_source_counts(visual, false, &point_count, &vertex_count, &index_count);
}



/**
 * Rebuild one path visual's derived adjacency-style upload cache.
 *
 * Unusable attributes (missing, inconsistent, fewer than two points, subpath lengths that do not
 * cover the points, too many segments) set `invalid_skip` and clear `dirty`. A failed allocation
 * clears `invalid_skip` and sets `dirty`, so the visual stays pending and the next emission
 * retries the whole rebuild.
 *
 * @param visual the path visual
 * @return whether the cache is ready for upload
 */
bool _path_stroke_cache_rebuild(DvzVisual* visual)
{
    ANN(visual);
    DvzPathGpuCache* cache = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                 ? &_visual_family_state(visual)->vector.path_gpu
                                 : &_visual_family_state(visual)->path.gpu;
    return _path_stroke_cache_build(visual, cache, NULL);
}



/**
 * Build one path-stroke bundle into a given cache from given vec3 positions.
 *
 * The retained visual supplies colors, widths, subpaths and gaps; `position` replaces the
 * retained positions when not NULL (the per-attachment scaled geometry of nonlinear axes) and
 * must hold one vec3 per retained point. Non-finite positions break finite runs exactly like
 * non-finite retained positions.
 *
 * @param visual the path or curved vector visual
 * @param cache the destination bundle cache
 * @param position optional replacement positions, or NULL for the retained ones
 * @return whether the cache is ready for upload
 */
bool _path_stroke_cache_build(DvzVisual* visual, DvzPathGpuCache* cache, const float* position)
{
    ANN(visual);
    ANN(cache);
    uint64_t point_count = 0;
    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    if (!_path_stroke_source_counts(visual, true, &point_count, &vertex_count, &index_count))
        return _path_stroke_cache_invalid(cache);
    const uint32_t* subpath_lengths = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                          ? _visual_family_state(visual)->vector.subpath_lengths
                                          : _visual_family_state(visual)->path.subpath_lengths;
    uint32_t subpath_count = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                 ? _visual_family_state(visual)->vector.subpath_count
                                 : _visual_family_state(visual)->path.subpath_count;

    cache->invalid_skip = false;
    if (!_path_stroke_cache_resize(
            (void**)&cache->position_prev, vertex_count, 3 * sizeof(float)) ||
        !_path_stroke_cache_resize(
            (void**)&cache->position_start, vertex_count, 3 * sizeof(float)) ||
        !_path_stroke_cache_resize(
            (void**)&cache->position_end, vertex_count, 3 * sizeof(float)) ||
        !_path_stroke_cache_resize(
            (void**)&cache->position_next, vertex_count, 3 * sizeof(float)) ||
        !_path_stroke_cache_resize((void**)&cache->color, vertex_count, sizeof(DvzColor)) ||
        !_path_stroke_cache_resize(
            (void**)&cache->line_width, vertex_count,
            DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float)) ||
        !_path_stroke_cache_resize((void**)&cache->path_flags, vertex_count, sizeof(uint32_t)) ||
        !_path_stroke_cache_resize(
            (void**)&cache->path_distance, vertex_count,
            DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float)) ||
        !_path_stroke_cache_resize((void**)&cache->indices, index_count, sizeof(uint32_t)))
    {
        log_error("failed to allocate path visual derived GPU cache");
        // Some arrays may already have their new size: a dirty cache is never emitted before
        // a rebuild succeeds.
        cache->dirty = true;
        return false;
    }

    if (position == NULL)
        position = (const float*)visual->attrs[_attr_index(visual, "position")].data;
    const DvzColor* color = (const DvzColor*)visual->attrs[_attr_index(visual, "color")].data;
    const float* line_width = (const float*)visual->attrs[_attr_index(visual, "line_width")].data;

    uint64_t segment = 0;
    uint64_t offset = 0;
    uint32_t effective_subpath_count = subpath_count > 0 ? subpath_count : 1;
    for (uint32_t sp = 0; sp < effective_subpath_count; sp++)
    {
        uint32_t length = subpath_count > 0 ? subpath_lengths[sp] : (uint32_t)point_count;
        if (length == 0)
            continue;
        bool closed = _path_stroke_subpath_closed(position, offset, length);
        const bool use_gaps = !closed && visual->type == DVZ_VISUAL_TYPE_PATH;
        float disks[8] = {0};
        _path_stroke_endpoint_disks(
            position, offset, length,
            use_gaps ? _visual_family_state(visual)->path.gap_start_px : 0.0f,
            use_gaps ? _visual_family_state(visual)->path.gap_end_px : 0.0f, disks);
        float cumulative = 0.0f;
        const uint64_t first_segment = segment;
        for (uint32_t i = 0; i + 1 < length; i++)
        {
            uint64_t i0 = offset + i;
            uint64_t i1 = i0 + 1;
            uint64_t rows[4] = {0};
            bool run_start = false;
            bool emit =
                _path_stroke_edge_topology(position, offset, length, closed, i, rows, &run_start);
            // Path distance restarts after each break in the finite run.
            if (run_start)
                cumulative = 0.0f;
            if (!emit)
                continue;
            float edge_length = _path_stroke_point_distance(position, i0, i1);
            bool has_prev = rows[0] != i0;
            bool has_next = rows[3] != i1;
            for (uint32_t j = 0; j < 4; j++)
            {
                bool endpoint_end = j >= 2;
                bool side_negative = j == 1 || j == 2;
                uint64_t point_idx = endpoint_end ? rows[2] : rows[1];
                bool subpath_start = !has_prev && !endpoint_end;
                bool subpath_end = !has_next && endpoint_end;
                uint64_t dst = 4 * segment + j;
                dvz_memcpy(
                    &cache->position_prev[3 * dst], 3 * sizeof(float), &position[3 * rows[0]],
                    3 * sizeof(float));
                dvz_memcpy(
                    &cache->position_start[3 * dst], 3 * sizeof(float), &position[3 * i0],
                    3 * sizeof(float));
                dvz_memcpy(
                    &cache->position_end[3 * dst], 3 * sizeof(float), &position[3 * i1],
                    3 * sizeof(float));
                dvz_memcpy(
                    &cache->position_next[3 * dst], 3 * sizeof(float), &position[3 * rows[3]],
                    3 * sizeof(float));
                dvz_memcpy(
                    &cache->color[dst], sizeof(DvzColor), &color[point_idx], sizeof(DvzColor));
                float* widths = &cache->line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * dst];
                widths[0] = line_width[rows[1]];
                widths[1] = line_width[rows[2]];
                cache->path_flags[dst] = _path_stroke_vertex_flags(
                    side_negative, endpoint_end, has_prev, has_next, subpath_start, subpath_end);
                float* endpoint_data = &cache->path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * dst];
                endpoint_data[0] = endpoint_end ? cumulative + edge_length : cumulative;
                dvz_memcpy(endpoint_data + 1, sizeof(disks), disks, sizeof(disks));
            }
            cache->indices[6 * segment + 0] = (uint32_t)(4 * segment + 0);
            cache->indices[6 * segment + 1] = (uint32_t)(4 * segment + 1);
            cache->indices[6 * segment + 2] = (uint32_t)(4 * segment + 2);
            cache->indices[6 * segment + 3] = (uint32_t)(4 * segment + 0);
            cache->indices[6 * segment + 4] = (uint32_t)(4 * segment + 2);
            cache->indices[6 * segment + 5] = (uint32_t)(4 * segment + 3);
            segment++;
            cumulative += edge_length;
        }
        _path_stroke_link_neighbours(
            cache->line_width, cache->path_flags, first_segment, segment, closed);
        offset += length;
    }
    cache->point_count = point_count;
    cache->segment_count = segment;
    cache->vertex_count = 4 * segment;
    cache->index_count = 6 * segment;
    if (segment == 0)
    {
        // Draw validation rejects empty buffers, for example when every row is NaN. Upload
        // finite zero vertices whose triangles all collapse onto vertex 0 and rasterize nothing.
        dvz_memset(cache->position_prev, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(cache->position_start, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(cache->position_end, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(cache->position_next, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(cache->color, 4 * sizeof(DvzColor), 0, 4 * sizeof(DvzColor));
        dvz_memset(
            cache->line_width, 4 * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float), 0,
            4 * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float));
        dvz_memset(cache->path_flags, 4 * sizeof(uint32_t), 0, 4 * sizeof(uint32_t));
        dvz_memset(
            cache->path_distance, 4 * DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float), 0,
            4 * DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float));
        dvz_memset(cache->indices, 6 * sizeof(uint32_t), 0, 6 * sizeof(uint32_t));
        cache->vertex_count = 4;
        cache->index_count = 6;
    }
    // The CPU bundle is current; its upload stays pending until an emission commits it.
    cache->dirty = false;
    cache->content_serial++;
    return true;
}
