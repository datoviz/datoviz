/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene visual family registry                                                                 */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "core/raster_rect.h"
#include "_shader_registry.h"
#include "_visual_family.h"
#include "_visual_pipeline.h"



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct DvzVisualFamilyOps DvzVisualFamilyOps;

/* How a family's edges follow DATA interpolation on a projected panel (ARCH-XFORM-1 X2). */
typedef enum
{
    /* Anchors or sampled images: no edges, interpolation has no effect. */
    DVZ_COORD_EDGES_NONE = 0,
    /* Polylines tessellated on the CPU in the zoom bucket. */
    DVZ_COORD_EDGES_TESSELLATED = 1,
    /* Straight edges only: DATA interpolation is refused on projected panels. */
    DVZ_COORD_EDGES_CHORD_ONLY = 2,
} DvzCoordEdges;
typedef struct DvzVisualLowering DvzVisualLowering;

typedef bool (*DvzVisualFamilyLoweringFn)(
    const DvzVisual* visual, DvzVisualLowering* out);

typedef bool (*DvzVisualFamilyBoundsFn)(
    const DvzVisual* visual, DvzBounds* out, bool* out_force_3d);

typedef bool (*DvzVisualFamilyPassCapsFn)(
    const DvzVisual* visual, const DvzPanelAttach* attach, const DvzVisualLowering* lowering,
    DvzSceneVisualPassCaps* out);

typedef bool (*DvzVisualFamilyBindDescFn)(
    const DvzSceneVisualDesc* visual, DvzControllerMode controller_mode,
    DvzSceneVisualBindDesc* out);

typedef bool (*DvzVisualFamilyPipelineDescFn)(
    const DvzSceneVisualDesc* visual, bool picking, bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, DvzControllerMode controller_mode,
    DvzSceneShaderFormat shader_format, DvzSceneVisualPipelineDesc* out);

typedef bool (*DvzVisualFamilyShaderDescFn)(
    const DvzSceneVisualDesc* visual, bool picking, bool wboit_accumulation,
    const char* format_tag, DvzSceneVisualShaderDesc* out);

typedef bool (*DvzVisualFamilyDrawDescFn)(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out);

typedef bool (*DvzVisualFamilyDescFn)(
    DvzFramePlanEmitter* emitter, const DvzFramePlanVisualMeta* meta, DvzSceneVisualDesc* out,
    const char** error);

typedef bool (*DvzVisualFamilyMetadataFn)(
    const DvzVisual* visual, const DvzVisualLowering* lowering,
    DvzFramePlanVisualMeta* metadata);
typedef void (*DvzVisualFamilyInitFn)(DvzVisual* visual);
typedef void (*DvzVisualFamilyResetFn)(DvzVisual* visual);
typedef void (*DvzVisualFamilyMaterialSyncFn)(DvzVisual* visual);
typedef void (*DvzVisualFamilyCommitAttachFn)(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach);

/* Draw facts of one attachment, resolved while an emission attempt plans its draw. */
typedef struct DvzVisualAttachDrawFacts
{
    uint64_t columns; /* physical pixel columns inside the draw's viewport and scissor */
    uint64_t max_buffer_size; /* effective render capability, zero means portable default */
    uint32_t target_width;  /* physical emission target */
    uint32_t target_height;
    DvzSceneRasterTarget raster; /* actual attachment the draw rasterizes into */
} DvzVisualAttachDrawFacts;

typedef bool (*DvzVisualFamilyStageAttachFn)(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzVisualAttachDrawFacts* facts);
/* Plan the representation of one attachment once per emission attempt, after its draws are
 * in the FramePlan. The hook may append upload and compute nodes and rewrite the attachment's
 * draw metadata in every render node; it must not keep pointers into the plan. */
typedef bool (*DvzVisualFamilyPlanAttachFn)(
    DvzFigure* figure, DvzFramePlan* plan, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzFramePlanEmitConfig* cfg);
typedef bool (*DvzVisualFamilyPendingFn)(const DvzVisual* visual);
typedef bool (*DvzVisualFamilyValidateAttrFn)(
    const DvzVisual* visual, const char* attr_name, const void* data, uint32_t item_count);
typedef bool (*DvzVisualFamilyAfterAttrFn)(
    DvzVisual* visual, const char* attr_name, uint32_t item_count);
/* Called by a dense range update after validation, right before the rows are overwritten. */
typedef void (*DvzVisualFamilyBeforeRangeFn)(
    DvzVisual* visual, const char* attr_name, uint32_t first_item, uint32_t item_count);
typedef const char* (*DvzVisualFamilyAttrStorageNameFn)(const char* attr_name);
typedef bool (*DvzVisualFamilyQueryTargetCountFn)(
    const DvzVisual* visual, DvzSceneTargetKind target, uint32_t* out_count);
/* Whether the retained source of the representation `lowering` describes can be lowered now;
 * see _scene_visual_source_usable(). Read-only: no logging, upload or cache change. */
typedef bool (*DvzVisualFamilySourceUsableFn)(
    const DvzVisual* visual, const DvzVisualLowering* lowering);

// Scaled geometry of nonlinear 2D axes; see scene_emit/scale_build.h.
typedef struct DvzScaledBuild DvzScaledBuild;
typedef bool (*DvzVisualFamilyScaledSupportedFn)(
    const DvzVisual* visual, const DvzVisualLowering* lowering);
typedef uint64_t (*DvzVisualFamilyScaledStampFn)(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t stamp);
typedef bool (*DvzVisualFamilyScaledBuildFn)(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build);
typedef void (*DvzVisualFamilyScaledFreeFn)(void* family_data);

/** Which source geometry, if any, can use a mixed 2D attachment. */
typedef enum
{
    DVZ_MIXED_GEOMETRY_NONE = 0,
    DVZ_MIXED_GEOMETRY_PATH,
    DVZ_MIXED_GEOMETRY_RECTANGLE,
} DvzMixedGeometry;



struct DvzVisualFamilyOps
{
    DvzVisualType type;
    DvzSceneVisualFamily family;
    const char* name;
    DvzRenderableKind renderable_kind;
    DvzSceneVisualDescKind desc_kind;
    DvzSceneVisualLayer baseline_layer;
    uint32_t baseline_product_caps;
    uint32_t baseline_phase_participation;
    DvzMaterialKind default_material_kind;
    DvzMaterialModel default_material_model;
    const DvzVisualFamilyAttrDesc* attrs;
    uint32_t attr_count;
    const char* expected_attrs;
    const char* attr_alias_public;
    const char* attr_alias_storage;
    const char* item_range_attr_name;
    DvzMixedGeometry mixed_geometry;
    DvzVisualFamilyLoweringFn resolve_lowering;
    DvzVisualFamilyBoundsFn resolve_bounds;
    DvzVisualFamilyPassCapsFn resolve_pass_caps;
    DvzVisualFamilyBindDescFn resolve_bind_desc;
    DvzVisualFamilyPipelineDescFn resolve_pipeline_desc;
    DvzVisualFamilyShaderDescFn resolve_shader_desc;
    DvzVisualFamilyDrawDescFn resolve_draw_desc;
    DvzVisualFamilyDescFn resolve_desc;
    DvzVisualFamilyMetadataFn fill_metadata;
    DvzVisualFamilyInitFn init_state;
    DvzVisualFamilyMaterialSyncFn sync_material_params;
    DvzVisualFamilyResetFn reset_state;
    // Called once per visible attachment after a successful figure emission.
    DvzVisualFamilyCommitAttachFn commit_attach;
    // Called for each planned draw of an attachment; commit_attach commits it on success.
    DvzVisualFamilyStageAttachFn stage_attach;
    bool (*validate_attach)(const DvzPanel*, const DvzPanelAttach*);
    const double* (*data_origin)(const DvzVisual*);
    // Called once per attachment and attempt, after stage_attach; see the typedef.
    DvzVisualFamilyPlanAttachFn plan_attach;
    // Whether family-derived GPU data still needs an emission. Replaces the generic check of
    // the family caches, so a family can ignore the cache of an inactive representation.
    DvzVisualFamilyPendingFn derived_upload_pending;
    DvzVisualFamilyValidateAttrFn validate_attr;
    // A semantic constructor may seal a visual after copying all of its source attributes.
    bool (*attrs_sealed)(const DvzVisual* visual);
    // Retain the constructor's alpha, depth, blend, occlusion and local transform state.
    bool (*fixed_style)(const DvzVisual* visual);
    bool interaction_sealed;
    bool alpha_cutoff_sealed;
    const char* (*eligibility_error)(const DvzVisual* visual);
    DvzVisualFamilyAfterAttrFn after_attr_set;
    DvzVisualFamilyBeforeRangeFn before_attr_range_set;
    DvzVisualFamilyAttrStorageNameFn attr_storage_name;
    DvzVisualFamilyQueryTargetCountFn query_target_count;
    // A derived representation that may skip an unusable source checks it here. NULL means the
    // source is always usable.
    DvzVisualFamilySourceUsableFn source_usable;
    // Scaled geometry on panels with a log or symlog axis. A NULL builder means the family is
    // not drawn there; `scaled_supported` refines the current lowering, `scaled_stamp` folds
    // family inputs of the build into the variant stamp, `scaled_free` releases the family slot.
    DvzVisualFamilyScaledSupportedFn scaled_supported;
    DvzVisualFamilyScaledStampFn scaled_stamp;
    DvzVisualFamilyScaledBuildFn scaled_build;
    DvzVisualFamilyScaledFreeFn scaled_free;
    // The family draws through generated visuals whose own attachments follow the coordinate
    // chain (text realised as glyph anchors), so it needs no scaled build of its own.
    bool scaled_via_generated;
    DvzCoordEdges coord_edges;
    // Why a DATA-interpolated attachment of this visual has no tessellated form on a projected
    // panel (a family with coord_edges TESSELLATED that tessellates only some sources), or NULL.
    const char* (*coord_data_refusal)(const DvzVisual* visual);
    bool upload_position_topology;
    bool upload_material_params;
    bool skip_visual_uploads;
    bool panel_clip_rect;
    bool data_coord_uses_plot_clip_rect;
    bool sampled_field_texture_upload;
    bool supports_scale;
    bool supports_scalar_color_scale;
    bool categorical_scale;
    bool supports_material;
    bool supports_depth_cue;
    bool sync_point_style_material;
    bool bounds_resolves_local_transform;
    bool size_attr_is_data_space;
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _scene_visual_item_state_alpha_supported(DvzSceneVisualDescKind kind, DvzAlphaMode alpha_mode);

const char* _scene_visual_alpha_eligibility_error(
    DvzSceneVisualDescKind kind, DvzAlphaMode alpha_mode);

const char* _scene_visual_technique_eligibility_error(const DvzVisual* visual);

const char* _scene_attach_technique_eligibility_error(
    const DvzVisual* visual, const DvzPanelAttach* attach);

const DvzVisualFamilyOps* _scene_visual_family_ops(DvzVisualType type);

void _scene_visual_pass_caps_apply_generated_role(
    DvzGeneratedVisualRole role, DvzSceneVisualPassCaps* caps);

const DvzVisualFamilyOps* _scene_visual_family_ops_for_family(DvzSceneVisualFamily family);

DvzSceneVisualFamily _scene_visual_family_from_type(DvzVisualType type);

uint32_t _scene_visual_family_ops_count(void);

const DvzVisualFamilyOps* _scene_visual_family_ops_at(uint32_t index);

bool _scene_visual_family_ops_registered(DvzVisualType type);

bool _scene_visual_style_fixed(const DvzVisual* visual);

bool _scene_visual_family_query_target_count(
    const DvzVisual* visual, DvzSceneTargetKind target, uint32_t* out_count);

DvzRenderableKind _scene_visual_family_renderable_kind(DvzVisualType type);

DvzSceneVisualDescKind _scene_visual_family_desc_kind(DvzVisualType type);

DvzVisualType _scene_visual_family_desc_default_type(DvzSceneVisualDescKind kind);

bool _scene_visual_default_pass_caps(
    const DvzVisual* visual, const DvzPanelAttach* attach, const DvzVisualLowering* lowering,
    DvzSceneVisualPassCaps* out);

bool _scene_visual_shader_desc_resolve(
    const DvzSceneVisualDesc* visual, bool picking, bool wboit_accumulation,
    const char* format_tag, DvzSceneVisualShaderDesc* out);

void _scene_shader_desc_set_builtin(
    DvzSceneVisualShaderDesc* out, DvzSceneBuiltinShader shader);

void _scene_shader_desc_set_identity(
    DvzSceneVisualShaderDesc* out, const char* family, const char* variant);

bool _scene_visual_default_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out);

void _scene_visual_init_point_style(DvzVisual* visual);
void _scene_point_visual_init_state(DvzVisual* visual);
void _scene_segment_visual_init_state(DvzVisual* visual);
void _scene_path_visual_init_state(DvzVisual* visual);
void _scene_vector_visual_init_state(DvzVisual* visual);
void _scene_labels_visual_init_state(DvzVisual* visual);
void _scene_volume_visual_init_state(DvzVisual* visual);
void _scene_text_visual_reset_state(DvzVisual* visual);
void _scene_path_visual_reset_state(DvzVisual* visual);
void _scene_path_visual_commit_attach(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach);
bool _scene_path_visual_stage_attach(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzVisualAttachDrawFacts* facts);
bool _scene_path_visual_derived_upload_pending(const DvzVisual* visual);
bool _scene_path_visual_plan_attach(
    DvzFigure* figure, DvzFramePlan* plan, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzFramePlanEmitConfig* cfg);
bool _scene_path_visual_after_attr_set(
    DvzVisual* visual, const char* attr_name, uint32_t item_count);
void _scene_path_visual_before_attr_range_set(
    DvzVisual* visual, const char* attr_name, uint32_t first_item, uint32_t item_count);
bool _scene_splat_visual_validate_attr(
    const DvzVisual* visual, const char* attr_name, const void* data, uint32_t item_count);
bool _scene_mesh_visual_after_attr_set(DvzVisual* visual, const char* attr_name, uint32_t item_count);
bool _scene_stroke_visual_after_attr_set(
    DvzVisual* visual, const char* attr_name, uint32_t item_count);
