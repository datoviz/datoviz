/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query internals                                                                        */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "_scene.h"
#include "_visual_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_SCENE_QUERY_PAYLOAD_WORDS 4
/* Private rectangle query convention: original render MVP plus a physical sample in material. */
#define DVZ_SCENE_QUERY_PIXEL_FRAME_BIT 0x02u

/* Identity-pass token offset carried in the query MVP `flags` uniform for families whose query
 * shaders derive identity from the draw index (point, sphere). Bits 0..6 keep their MVP meaning,
 * bit 7 marks a blocker contribution (every covered fragment writes one reserved token) and bits
 * 8..31 hold `token_base - 1`. Families uploading explicit IDs encode tokens on the CPU instead. */
#define DVZ_SCENE_QUERY_TOKEN_FLAGS_MASK  0x7Fu
#define DVZ_SCENE_QUERY_TOKEN_BLOCKER_BIT 0x80u
#define DVZ_SCENE_QUERY_TOKEN_SHIFT       8u
#define DVZ_SCENE_QUERY_TOKEN_MAX_OFFSET  0x00FFFFFFu



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef struct DvzSceneQueryFamilyOps DvzSceneQueryFamilyOps;
typedef struct DvzSceneQueryIdentity DvzSceneQueryIdentity;
typedef struct DvzSceneQueryBuildContext DvzSceneQueryBuildContext;
typedef struct DvzSceneQueryDecodeContext DvzSceneQueryDecodeContext;
typedef struct DvzSceneQueryReadoutContext DvzSceneQueryReadoutContext;
typedef struct DvzSceneQueryPlan DvzSceneQueryPlan;
typedef struct DvzSceneQuerySchema DvzSceneQuerySchema;
typedef struct DvzPathEnvelopeLayoutScope DvzPathEnvelopeLayoutScope;

typedef bool (*DvzSceneQueryEligible)(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request);
typedef bool (*DvzSceneQuerySupportsProfile)(
    const DvzSceneQueryBuildContext* ctx, DvzQueryProfile profile);
typedef bool (*DvzSceneQueryBuild)(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan);
typedef bool (*DvzSceneQueryExecute)(
    const DvzSceneQueryBuildContext* ctx, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzSceneQueryPlan* plan, uint8_t* bytes,
    uint32_t byte_size, bool* out_executed);
typedef bool (*DvzSceneQueryRejectUnsupported)(
    const DvzVisual* visual, const DvzQueryRequest* request, DvzQueryStatus* out_status);
typedef bool (*DvzSceneQueryDecode)(
    const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result);
typedef bool (*DvzSceneQueryReadout)(
    const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result);
typedef bool (*DvzSceneQueryIdentitySupported)(const DvzVisual* visual);
/* Whether the family can draw the rows of one attachment in the ordered paint pass. */
typedef bool (*DvzSceneQueryPaintItems)(const DvzPanel* panel, const DvzPanelAttach* attach);
/* Whether an attachment draws a representation without item identity; `out_status` is the
 * status a hit on it reports. */
typedef bool (*DvzSceneQueryRepresentationStatus)(
    const DvzSceneQueryBuildContext* ctx, DvzQueryStatus* out_status);



/*************************************************************************************************/
/*  Enums                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DVZ_SCENE_QUERY_SCHEMA_FIELD_NONE         = 0,
    DVZ_SCENE_QUERY_SCHEMA_FIELD_VISUAL_ID    = 1u << 0,
    DVZ_SCENE_QUERY_SCHEMA_FIELD_ITEM_ID      = 1u << 1,
    DVZ_SCENE_QUERY_SCHEMA_FIELD_SAMPLE_VALUE = 1u << 2,
    DVZ_SCENE_QUERY_SCHEMA_FIELD_LABEL_ID     = 1u << 3,
    DVZ_SCENE_QUERY_SCHEMA_FIELD_UVW          = 1u << 4,
    DVZ_SCENE_QUERY_SCHEMA_FIELD_VOXEL_COORD  = 1u << 5,
    DVZ_SCENE_QUERY_SCHEMA_FIELD_DISPLAY_RGBA = 1u << 6,
} DvzSceneQuerySchemaField;



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

struct DvzSceneQuerySchema
{
    uint32_t fields;
    DvzQueryValueKind value_kind;
    DvzQueryProfile profile;
    uint32_t format;
    uint32_t byte_size;
    DvzColorRole color_role;
};

/* One family contribution to a request-centred identity pass. When a build context carries this
 * record, the family appends its uniquely prefixed uploads to the shared plan, encodes tokens in
 * `[token_base, token_base + token_count)` and returns its render metadata instead of creating a
 * plan, render node and readback of its own. */
struct DvzSceneQueryIdentity
{
    const DvzQueryGeometrySlot* retained_geometry;
    DvzFramePlan* plan;
    char prefix[DVZ_SCENE_LABEL_SIZE / 2];
    uint32_t token_base;
    bool blocker;
    DvzFramePlanVisualMeta* metadata;
    uint64_t token_count;
    bool draw_index_tokens;
    bool contributed;
    bool overflow;
    bool physical_pixel_frame;
    DvzMVP pixel_mvp;
};


struct DvzSceneQueryBuildContext
{
    DvzFigure* figure;
    DvzPanel* panel;
    DvzVisual* visual;
    DvzSceneRequestExecutor* executor;
    const DvzPendingQueryRequest* pending;
    const DvzCapabilitySnapshot* caps;
    DvzQueryProfile profile;
    vec2 request_ndc;
    /* The attachment being queried: a visual attached several times to one panel is drawn,
     * queried and inverted once per attachment. NULL resolves to the visual's first one. */
    const DvzPanelAttach* attach;
    DvzSceneQueryIdentity* identity;
    /* Request-scoped render context and panel layouts, borrowed from the request for the
     * duration of its selection and build; NULL in any copy kept beyond them. */
    DvzPathEnvelopeLayoutScope* layouts;
    /* Family-qualified raster ownership frame; independent of the original inverse pointer. */
    bool physical_pixel_frame;
    DvzMVP pixel_mvp;
    vec4 pixel_frame;
};


/* Explicit query identity payload: one encoded token and the effective coverage alpha. Shaders
 * discard fragments whose alpha is not positive, so hidden and transparent content contributes
 * neither identity nor depth. */
typedef struct DvzSceneQueryIdPayload
{
    uint32_t id;
    float alpha;
} DvzSceneQueryIdPayload;



struct DvzSceneQueryScratch
{
    DvzFramePlan* plan;
    vec3* query_positions;
    vec2* query_texcoords;
    vec2* query_fragment_clip;
    DvzColor* query_colors;
    float* query_size;
    uint32_t* query_ids;
    DvzSceneQueryIdPayload* query_identity;
    float* query_alpha;
    float* query_position_start;
    float* query_position_curr;
    float* query_position_end;
    float* query_position_next;
    float* query_line_width;
    uint32_t* query_path_flags;
    float* query_path_distance;
    uint32_t* query_indices;
    /* Scaled position copies of a nonlinear-axis attachment (log/symlog), uploaded instead of
     * the retained positions so the query draws the same geometry as the render. */
    float* query_scaled[4];
    uint32_t query_scaled_count;
};


struct DvzSceneQueryPlan
{
    DvzSceneQueryScratch scratch;
    /* A real build failure is terminal for the request. UNKNOWN retains the established
     * empty/declined contribution behavior when a family returns false. */
    DvzQueryStatus failure_status;
    DvzSampledField* field;
    uint32_t target_width;
    uint32_t target_height;
    uint32_t format;
    uint32_t byte_size;
    DvzSceneQuerySchema schema;
    double uvw[3];
    bool mark_static_cache_uploaded;
    DvzSceneVisualFamily static_cache_family;
    DvzVisual* static_cache_visual;
    uint64_t static_cache_keys[DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT];
    uint32_t static_cache_key_count;
    uint64_t derived_vertex_count;
    uint64_t static_upload_bytes;
    uint64_t retained_resource_bytes;
    /* The plan draws a representation blocker: a hit decodes to the representation status
     * and skips readout. */
    bool representation_blocker;
};


struct DvzSceneQueryDecodeContext
{
    const DvzSceneQueryBuildContext* build;
    const DvzSceneQueryPlan* plan;
    const uint8_t* bytes;
    uint32_t byte_size;
};


struct DvzSceneQueryReadoutContext
{
    const DvzSceneQueryBuildContext* build;
    const DvzSceneQueryPlan* plan;
};


struct DvzSceneQueryFamilyOps
{
    const char* name;
    DvzSceneVisualFamily family;
    DvzSceneQueryEligible eligible;
    // Private GPU depth eligibility is independent of semantic selection capabilities.
    DvzSceneQueryEligible navigation_depth_eligible;
    DvzSceneQuerySupportsProfile supports_profile;
    DvzSceneQueryBuild build;
    DvzSceneQueryExecute execute;
    DvzSceneQueryRejectUnsupported reject_unsupported;
    DvzSceneQueryDecode decode;
    DvzSceneQueryReadout readout;
    DvzSceneQueryIdentitySupported identity_supported;
    // Allow a supported frontmost item query to reuse identity buffers with one visual.
    DvzSceneQueryIdentitySupported single_item_identity;
    // Optional: whether rendered fragments are scaled by material alpha (default true).
    DvzSceneQueryIdentitySupported material_alpha_applies;
    // Optional: an attachment whose drawn representation cannot answer item queries blocks.
    DvzSceneQueryRepresentationStatus representation_status;
    // Optional: the family contributes row tokens to the ordered paint pass.
    DvzSceneQueryPaintItems paint_items;
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

uint64_t _scene_next_request_serial(DvzScene* scene);

bool _scene_query_request_ndc(
    const DvzFigure* figure, const DvzPanel* panel, double x, double y, vec2 out_ndc);

uint64_t _scene_panel_public_id(const DvzFigure* figure, const DvzPanel* panel);

void _scene_request_apply_mvp(const DvzPanel* panel, const vec2 request_ndc, DvzMVP* out);

bool _scene_query_frame_rect(
    const DvzFigure* figure, const DvzPanel* panel, bool plot, DvzPanelDesc* out);

bool _scene_query_rect_ndc(
    const DvzFigure* figure, const DvzPanel* panel, DvzPanelDesc rect, const vec2 panel_ndc,
    vec2 out_ndc);

const DvzPanelAttach* _scene_query_visual_attach(const DvzPanel* panel, const DvzVisual* visual);

const DvzPanelAttach* _scene_query_resolve_attach(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach);

bool _scene_query_attach_drawn_viewport(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach, double out[4]);

void _scene_query_attachment_frame(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    const vec2 request_ndc, DvzMVP* mvp);

void _scene_request_visual_mvp(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    const vec2 request_ndc, DvzMVP* out);

void _scene_request_executor_init(DvzSceneRequestExecutor* executor);

void _scene_request_executor_destroy(DvzSceneRequestExecutor* executor);

bool _scene_request_executor_prepare(
    DvzSceneRequestExecutor* executor, DvzDrp2Runtime* source_runtime);

uint32_t _dvz_scene_query_registry_count(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_registry_get(uint32_t index);

const DvzSceneQueryFamilyOps* _dvz_scene_query_registry_find(DvzSceneVisualFamily family);

const DvzSceneQueryFamilyOps* _dvz_scene_query_registry_find_visual_type(DvzVisualType type);

uint32_t _dvz_scene_query_target_capability(DvzSceneTargetKind target);

DvzQueryProfile _dvz_scene_query_select_profile(
    const DvzQueryRequest* request, const DvzCapabilitySnapshot* caps);

bool _dvz_scene_query_framebuffer_position(
    const DvzFigure* figure, const DvzPanel* panel, double x, double y,
    uint32_t out_position[2]);

DvzVisual* _dvz_scene_query_candidate_visual(const DvzPanel* panel, uint32_t capability);

const DvzSceneQueryFamilyOps* _dvz_scene_query_family_ops_for_visual(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request);

const DvzSceneQueryFamilyOps* _dvz_scene_query_family_ops_for_attach(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    const DvzQueryRequest* request);

bool _dvz_scene_query_attach_draws(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* routed);

bool _dvz_scene_query_polar_outside(
    const DvzFigure* figure, const DvzPanel* panel, double x, double y);

bool _dvz_scene_query_attach_polar_clipped(const DvzPanel* panel, const DvzPanelAttach* attach);

const DvzSceneQueryFamilyOps* _dvz_scene_query_family_ops_for_navigation_depth(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request);

bool _dvz_scene_query_item_target_eligible(
    const DvzVisual* visual, const DvzQueryRequest* request, DvzVisualType type);

bool _dvz_scene_query_execute_family(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzPendingQueryRequest* pending,
    const vec2 request_ndc, DvzQueryProfile profile, DvzVisual* visual,
    const DvzPanelAttach* attach, const DvzSceneQueryFamilyOps* ops,
    DvzPathEnvelopeLayoutScope* layouts, DvzQueryResult* out_result);

void _dvz_scene_query_fill_data_position(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, const DvzPanelAttach* attach,
    DvzQueryResult* result);

bool _dvz_scene_query_process_pending(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps,
    const DvzPendingQueryRequest* pending, DvzQueryResult* out_result);

bool _dvz_scene_query_execute_readback(
    const DvzScene* scene, DvzSceneRequestExecutor* executor, const DvzCapabilitySnapshot* caps,
    DvzFramePlan* plan, uint32_t target_width, uint32_t target_height, uint32_t color_format,
    uint8_t* bytes, uint32_t byte_size, bool* out_executed);

void _dvz_scene_query_timing_enable(DvzScene* scene, bool enabled);

bool _dvz_scene_query_timing_get(const DvzScene* scene, DvzSceneQueryTiming* timing);

void _dvz_scene_query_drop_superseded_results(
    DvzScene* scene, const DvzPanel* panel, uint64_t request_id);

void _scene_query_cancel_panel(DvzPanel* panel);

bool _dvz_scene_query_push_result(
    DvzScene* scene, DvzPanel* panel, uint64_t freshness_serial,
    const DvzQueryResult* result);

bool _dvz_scene_query_decode_item_id(
    const DvzSceneQueryDecodeContext* ctx, DvzSceneVisualFamily family,
    DvzQueryResult* out_result);

bool _dvz_scene_query_decode_target_id(
    const DvzSceneQueryDecodeContext* ctx, DvzSceneVisualFamily family,
    DvzSceneTargetKind target, DvzQueryResult* out_result);

void _scene_query_scratch_destroy(DvzSceneQueryScratch* plan);

bool _scene_query_attach_scaled(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach);

const void* _scene_query_scaled_positions(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    DvzSceneQueryScratch* scratch, const void* rows, uint64_t count, uint32_t item_size);

bool _scene_query_scale_inplace(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach, float* rows,
    uint64_t count, uint32_t components);

bool _dvz_scene_query_alloc(
    const char* label, void** out_ptr, uint64_t count, uint64_t item_size);

bool _dvz_scene_query_dense_attr(
    const DvzVisual* visual, const char* attr_name, uint32_t item_size,
    const DvzVisualAttr** out_attr);

bool _dvz_scene_query_target_extent(
    const DvzFigure* figure, const DvzPanel* panel, uint32_t* out_target_width,
    uint32_t* out_target_height);

bool _dvz_scene_query_pixel_mvp(
    const DvzSceneQueryBuildContext* ctx, DvzMVP* out, vec4 pixel_frame);

void _dvz_scene_query_apply_render_state(
    DvzFramePlan* plan, const DvzPanel* panel, const DvzVisual* visual,
    const DvzPanelAttach* attach, const vec2 request_ndc, uint32_t target_width,
    uint32_t target_height);

void _dvz_scene_query_apply_identity_state(
    DvzFramePlan* plan, const DvzPanel* panel, const DvzVisual* visual,
    const DvzPanelAttach* attach, uint32_t slot,
    const vec2 request_ndc, bool panel_frame, uint32_t target_width, uint32_t target_height,
    uint32_t token_flags);

void _dvz_scene_query_resource_id(
    const DvzSceneQueryBuildContext* ctx, const char* suffix, char* out, size_t out_size);

DvzFramePlan* _dvz_scene_query_plan_open(
    const DvzSceneQueryBuildContext* ctx, const char* plan_id);

bool _dvz_scene_query_plan_owned(const DvzSceneQueryBuildContext* ctx);

bool _dvz_scene_query_plan_append_readback(DvzFramePlan* plan, uint64_t request_id);

bool _dvz_scene_query_plan_append_readback_format(
    DvzFramePlan* plan, uint64_t request_id, uint32_t format);

bool _dvz_scene_query_plan_close(
    const DvzSceneQueryBuildContext* ctx, DvzFramePlan* plan,
    const DvzFramePlanVisualMeta* metadata, uint32_t target_width, uint32_t target_height);

bool _dvz_scene_query_plan_close_format(
    const DvzSceneQueryBuildContext* ctx, DvzFramePlan* plan,
    const DvzFramePlanVisualMeta* metadata, uint32_t target_width, uint32_t target_height,
    uint32_t format);

bool _dvz_scene_query_plan_close_frame(
    const DvzSceneQueryBuildContext* ctx, DvzFramePlan* plan,
    const DvzFramePlanVisualMeta* metadata, uint32_t target_width, uint32_t target_height,
    uint32_t format, bool panel_frame);

bool _dvz_scene_query_reuse_point_geometry(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* plan);
bool _dvz_scene_query_reuse_geometry(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* plan);

bool _dvz_scene_query_encode_ids(
    const DvzSceneQueryBuildContext* ctx, uint32_t* ids, uint64_t count);

bool _dvz_scene_query_encode_payload_ids(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryIdPayload* payloads, uint64_t count);

bool _dvz_scene_query_encode_draw_index(const DvzSceneQueryBuildContext* ctx, uint64_t count);

bool _dvz_scene_query_identity_always(const DvzVisual* visual);

typedef struct DvzQueryIdentitySlot DvzQueryIdentitySlot;

/* Outcome of one identity-pass phase. */
typedef enum
{
    DVZ_SCENE_QUERY_IDENTITY_DECLINED = 0, // the per-family route must answer
    DVZ_SCENE_QUERY_IDENTITY_ANSWERED,     // the result is terminal; no GPU work is needed
    DVZ_SCENE_QUERY_IDENTITY_READY,        // the next phase can run
} DvzSceneQueryIdentityStep;

/* One multi-visual identity pass, from selection to decode. Backend-neutral: the native executor
 * runs its plan synchronously, browser packets run it asynchronously. */
typedef struct DvzSceneQueryIdentityPass
{
    bool retain_geometry_slots;
    DvzFigure* figure;
    DvzPendingQueryRequest pending;
    DvzQueryProfile profile;
    DvzQueryIdentitySlot* slots;
    uint32_t count;
    uint32_t payload_format;
    uint32_t payload_size;
    uint32_t target_width;
    uint32_t target_height;
    DvzFramePlan* plan;
} DvzSceneQueryIdentityPass;

DvzSceneQueryIdentityStep _dvz_scene_query_identity_select(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, DvzQueryProfile profile,
    DvzPathEnvelopeLayoutScope* layouts, DvzQueryResult* out_result,
    DvzSceneQueryIdentityPass* out_pass);

DvzSceneQueryIdentityStep _dvz_scene_query_identity_build(
    DvzSceneQueryIdentityPass* pass, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const vec2 request_ndc,
    DvzPathEnvelopeLayoutScope* layouts, DvzQueryResult* out_result);

void _dvz_scene_query_identity_finish(
    DvzSceneQueryIdentityPass* pass, const uint32_t* payload, uint32_t payload_size,
    DvzQueryResult* out_result, const DvzPanelAttach** out_attach);

void _dvz_scene_query_identity_pass_destroy(DvzSceneQueryIdentityPass* pass);

bool _dvz_scene_query_paint_contributes(const DvzVisual* visual);

bool _dvz_scene_query_paint_capable(const DvzPanel* panel, uint32_t capability);

/* One ordered paint pass, from selection to decode. Backend-neutral like the identity pass:
 * `request_ndc` and the target extent are in the frame of the paint viewport. */
typedef struct DvzSceneQueryPaintPass
{
    DvzFigure* figure;
    DvzPendingQueryRequest pending;
    DvzQueryProfile profile;
    void* slots;
    uint32_t count;
    vec2 request_ndc;
    vec2 sample_px;
    uint32_t target_width;
    uint32_t target_height;
    DvzFramePlan* plan;
} DvzSceneQueryPaintPass;

DvzSceneQueryIdentityStep _dvz_scene_query_paint_select(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, DvzQueryProfile profile,
    const vec2 panel_ndc, DvzQueryResult* out_result, DvzSceneQueryPaintPass* out_pass);

DvzSceneQueryIdentityStep _dvz_scene_query_paint_build(
    DvzSceneQueryPaintPass* pass, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, DvzPathEnvelopeLayoutScope* layouts,
    DvzQueryResult* out_result);

bool _dvz_scene_query_paint_finish(
    DvzSceneQueryPaintPass* pass, uint32_t token, DvzQueryResult* out_result,
    const DvzPanelAttach** out_attach);

void _dvz_scene_query_paint_pass_destroy(DvzSceneQueryPaintPass* pass);

/* Answer a request from the ordered paint of its panel; false when no paint covers it. */
bool _dvz_scene_query_paint_process(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzPendingQueryRequest* pending,
    const vec2 request_ndc, DvzQueryProfile profile, DvzPathEnvelopeLayoutScope* layouts,
    DvzQueryResult* out_result, const DvzPanelAttach** out_attach);

bool _dvz_scene_query_identity_process(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzPendingQueryRequest* pending,
    const vec2 request_ndc, DvzQueryProfile profile, DvzPathEnvelopeLayoutScope* layouts,
    DvzQueryResult* out_result, const DvzPanelAttach** out_attach);

bool _dvz_scene_query_material_contributes(const DvzVisual* visual);

float _scene_query_item_state_alpha(const DvzVisual* visual, uint64_t item_index);

float _scene_query_item_state_scale(const DvzVisual* visual, uint64_t item_index);

bool _scene_query_has_item_state(const DvzVisual* visual);

bool _scene_query_effective_colors(
    const char* label, const DvzVisual* visual, const DvzVisualAttr* color_attr,
    DvzSceneQueryScratch* scratch, const void** out_data);

void _scene_query_primitive_validity(
    const DvzVisual* visual, uint64_t base_vertex_count, uint32_t draw_topology,
    uint32_t* ids, uint64_t vertex_count);

const DvzSceneQueryFamilyOps* _dvz_scene_query_point_ops(void);

bool _point_query_build(const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan);

bool _point_query_decode(const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result);

const DvzSceneQueryFamilyOps* _dvz_scene_query_pixel_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_marker_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_stock_marker_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_sphere_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_vector_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_segment_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_path_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_primitive_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_mesh_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_image_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_labels_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_volume_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_text_ops(void);

const DvzSceneQueryFamilyOps* _dvz_scene_query_glyph_ops(void);

// Prepare retained color alpha; material factors apply only to material-shaded families.
bool _scene_query_color_alpha(
    const DvzVisual* visual, uint64_t count, bool material, float** out_alpha);

bool _scene_query_geometry_empty(const DvzVisual* visual);


bool _scene_query_dense_inputs_supported(
    const DvzVisual* visual, const char* const* names, uint32_t count);
