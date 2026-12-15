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
#include "core/coord_transform_internal.h"
#include "stroke/cache.h"
#include "stroke/dash.h"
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

typedef bool (*DvzStrokeQueryGeometryCtxFn)(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryScratch* scratch,
    uint64_t* out_vertex_count, uint64_t* out_index_count);

typedef struct
{
    const char* label;
    const char* plan_id;
    DvzVisualType metadata_visual_type;
    uint32_t renderable_kind;
    DvzSceneVisualDescKind desc_kind;
    bool path_stroke;
    DvzStrokeQueryGeometryFn geometry;
    // Optional: geometry that needs the request (panel, request position); replaces `geometry`.
    DvzStrokeQueryGeometryCtxFn geometry_ctx;
    // Optional: material parameters uploaded instead of the visual's (for example blocker caps).
    const DvzSceneMaterialParams* material_params;
    // The geometry callback already built its rows from the attachment's scaled positions.
    bool scaled_geometry;
    // The geometry callback already mapped its rows from the drawn viewport into the panel query
    // frame (path envelope blockers), so the attachment frame must not be applied again.
    bool query_frame_geometry;
} DvzStrokeQueryDesc;

bool _stroke_cap_valid(DvzSegmentCap cap);
bool _stroke_join_valid(DvzPathJoin join);
void _stroke_dash_material(const DvzStrokeDashResolved* dash, DvzSceneMaterialParams* out);

// Storage-pulled stroke quads (segments and straight vectors): four per-item row arrays
// (start, end, color or query ID, width) are read by the vertex stage from set-1 storage
// windows, and one window-local index payload draws 6 indices per item. The vertex stages derive
// the window-local item from vertex_index >> 2 and the corner from vertex_index & 3. No vertex
// buffer is bound.
#define DVZ_STROKE_PULL_INPUT_COUNT 4u
_Static_assert(
    DVZ_STROKE_PULL_INPUT_COUNT <= DVZ_SCENE_STORAGE_INPUT_MAX,
    "stroke pull inputs exceed the storage input budget");

void _stroke_pull_pipeline_layout(DvzSceneVisualPipelineDesc* out);
bool _stroke_pull_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out);
uint64_t _stroke_pull_window_items(const DvzVisual* visual);
uint64_t _stroke_quad_cache_bytes(const DvzStrokeQuadGpuCache* cache);
bool _stroke_quad_source_usable(const DvzVisual* visual, bool vector_mode);
bool _stroke_quad_cache_update(DvzVisual* visual, bool vector_mode);
bool _path_stroke_subpath_closed(const float* position, uint64_t offset, uint32_t length);
uint32_t _path_rectangle_flags(
    const DvzVisual* visual, const float* position, uint64_t row, uint32_t edge);
bool _path_stroke_edge_topology(
    const float* position, uint64_t offset, uint32_t length, bool closed, uint32_t i,
    uint64_t out_rows[4], bool* out_run_start);
void _path_stroke_endpoint_disks(
    const float* position, uint64_t offset, uint32_t length, float start_px, float end_px,
    float out_disks[8]);
void _path_stroke_link_neighbours(
    float* widths, uint32_t* flags, uint64_t first_segment, uint64_t end_segment, bool closed);
bool _path_stroke_uniform_width(const DvzVisualAttr* attr, uint64_t count, float* value);
bool _path_stroke_source_usable(const DvzVisual* visual);
bool _path_stroke_cache_rebuild(DvzVisual* visual);
bool _path_stroke_cache_build(DvzVisual* visual, DvzPathGpuCache* cache, const float* position);

// A stroke view: the rows a stroked path bundle or query geometry is built from. Untessellated
// views are the retained rows (positions optionally scaled); tessellated views (projected panels
// with DATA interpolation) add rows along each source edge and record the source row starting the
// edge of every row, so query ids stay the authored edge ids.
typedef struct DvzPathStrokeView
{
    const float* position;           // vec3 per row
    const DvzColor* color;           // per row; may be NULL for query geometry
    const float* line_width;         // per row
    uint64_t point_count;            // rows
    const uint32_t* subpath_lengths; // per subpath, summing to point_count
    uint32_t subpath_count;          // 0: one implicit subpath
    const uint64_t* src_row;         // tessellated views: source row starting each row's edge
} DvzPathStrokeView;

// Owned storage of a tessellated stroke view.
typedef struct DvzPathStrokeTess
{
    DvzCoordTessPolyline poly;
    DvzColor* color;
    float* line_width;
} DvzPathStrokeTess;

bool _path_stroke_derived_bytes(uint64_t vertex_count, uint64_t index_count, uint64_t* out_bytes);

bool _path_stroke_view_counts(
    const DvzPathStrokeView* view, uint64_t* out_vertex_count, uint64_t* out_index_count);
bool _path_stroke_view_tessellate(
    const DvzVisual* visual, const DvzCoordChain* chain, DvzPathStrokeTess* tess,
    DvzPathStrokeView* out);
void _path_stroke_tess_free(DvzPathStrokeTess* tess);
bool _path_stroke_cache_build_view(
    DvzVisual* visual, DvzPathGpuCache* cache, const DvzPathStrokeView* view);
bool _path_stroke_bundle_payloads(
    const DvzPathGpuCache* cache, DvzVisualUploadPayload* out_payloads, uint32_t* out_count);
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
bool _path_stroke_query_geometry_scaled(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryScratch* scratch,
    uint64_t* out_vertex_count, uint64_t* out_index_count);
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

// The low ten bits are reserved by the ordinary path vertex and fragment stages.
#define DVZ_PATH_RECT_PAINT      0x400u
#define DVZ_PATH_RECT_HORIZONTAL 0x800u
#define DVZ_PATH_RECT_EDGE_SHIFT 12u
