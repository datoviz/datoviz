/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Stroke visual internals                                                                      */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "_visual_pipeline.h"
#include "stroke/cache.h"
#include "stroke/derived_upload.h"
#include "stroke/state.h"
#include "upload.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

typedef struct DvzSceneQueryBuildContext DvzSceneQueryBuildContext;
typedef struct DvzSceneQueryPlan DvzSceneQueryPlan;
typedef struct DvzSceneQueryReadoutContext DvzSceneQueryReadoutContext;

typedef bool (*DvzStrokeQueryGeometryFn)(
    const DvzVisual* visual, DvzSceneQueryScratch* scratch, uint64_t* out_vertex_count,
    uint64_t* out_index_count);

typedef struct
{
    const char* label;
    const char* plan_id;
    DvzVisualType metadata_visual_type;
    uint32_t renderable_kind;
    DvzSceneVisualDescKind desc_kind;
    bool path_stroke;
    DvzStrokeQueryGeometryFn geometry;
} DvzStrokeQueryDesc;

bool _stroke_cap_valid(DvzSegmentCap cap);
bool _stroke_join_valid(DvzPathJoin join);

bool _stroke_quad_segment_cache_rebuild(DvzVisual* visual);
bool _stroke_quad_vector_cache_rebuild(DvzVisual* visual);
bool _path_stroke_subpath_closed(const float* position, uint64_t offset, uint32_t length);
bool _path_stroke_edge_topology(
    const float* position, uint64_t offset, uint32_t length, bool closed, uint32_t i,
    uint64_t out_rows[4], bool* out_run_start);
void _path_stroke_endpoint_disks(
    const float* position, uint64_t offset, uint32_t length, float start_px, float end_px,
    float out_disks[8]);
void _path_stroke_link_neighbours(
    float* widths, uint32_t* flags, uint64_t first_segment, uint64_t end_segment, bool closed);
bool _path_stroke_cache_rebuild(DvzVisual* visual);
bool _stroke_quad_segment_upload_payloads(
    DvzVisual* visual, DvzVisualUploadPayload* out_payloads, uint32_t* out_count);
bool _stroke_quad_vector_upload_payloads(
    DvzVisual* visual, DvzVisualUploadPayload* out_payloads, uint32_t* out_count);
bool _path_stroke_upload_payloads(
    DvzVisual* visual, DvzVisualUploadPayload* out_payloads, uint32_t* out_count);
bool _stroke_query_attr(
    const DvzVisual* visual, const char* attr_name, uint32_t item_size,
    const DvzVisualAttr** out_attr);
bool _stroke_query_alloc(
    const char* label, void** out_ptr, uint64_t count, uint64_t item_size);
bool _stroke_query_target_extent(
    const DvzFigure* figure, const DvzPanel* panel, uint32_t* out_target_width,
    uint32_t* out_target_height);
void _stroke_query_apply_render_state(
    DvzFramePlan* plan, const DvzPanel* panel, const DvzVisual* visual,
    const float* request_ndc, uint32_t target_width, uint32_t target_height);
void _stroke_query_mark_last_upload_index(DvzFramePlan* plan, uint32_t stride);
void _stroke_query_mark_last_upload_uniform(DvzFramePlan* plan);
bool _stroke_quad_query_geometry(
    const DvzVisual* visual, DvzSceneQueryScratch* scratch, uint64_t* out_vertex_count,
    uint64_t* out_index_count);
bool _path_stroke_query_geometry(
    const DvzVisual* visual, DvzSceneQueryScratch* scratch, uint64_t* out_vertex_count,
    uint64_t* out_index_count);
bool _stroke_query_build(
    const DvzSceneQueryBuildContext* ctx, const DvzStrokeQueryDesc* desc,
    DvzSceneQueryPlan* out_plan);
bool _stroke_query_readout(const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result);

int _stroke_set_path_subpaths(
    DvzVisual* visual, uint32_t subpath_count, const uint32_t* lengths, const char* label,
    uint32_t** out_lengths, uint32_t* out_count, DvzPathGpuCache* cache);

// Packed private path-distance payload: distance + two xyz/radius endpoint disks.
#define DVZ_PATH_VERTEX_DATA_FLOATS 9u

// Packed private path width payload: the segment's start and end widths, then the previous
// segment's joint and far widths, then the next segment's joint and far widths. The join shader
// needs the neighbours' actual coverage to decide pixel ownership at a joint.
#define DVZ_PATH_VERTEX_WIDTH_FLOATS 6u

// Private path vertex flags shared by the render cache and the query request.
#define DVZ_PATH_VERTEX_SIDE_NEGATIVE 0x01u
#define DVZ_PATH_VERTEX_ENDPOINT_END  0x02u
#define DVZ_PATH_VERTEX_HAS_PREV      0x04u
#define DVZ_PATH_VERTEX_HAS_NEXT      0x08u
#define DVZ_PATH_VERTEX_SUBPATH_START 0x10u
#define DVZ_PATH_VERTEX_SUBPATH_END   0x20u
// The start (end) joint closes a ring: the neighbour across it has the higher segment index.
#define DVZ_PATH_VERTEX_WRAP_START 0x40u
#define DVZ_PATH_VERTEX_WRAP_END   0x80u
