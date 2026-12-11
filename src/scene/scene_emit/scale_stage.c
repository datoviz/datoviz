/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene axis-scale stage: per-attachment scaled geometry of nonlinear 2D axes                 */
/*************************************************************************************************/

/*
 * Stage A of the transform pipeline for nonlinear axes. A visual attached in DATA coordinates
 * to a panel with a log or symlog axis draws from scaled geometry: f(local * p) per axis, in
 * float32, computed on the CPU from the retained source, which is never modified. The scaled
 * geometry is a variant of the visual keyed by the panel's scale signature, so one visual can be
 * attached to linear and nonlinear panels at once: linear attachments keep the source
 * resources, and every nonlinear attachment with the same scales shares one variant.
 *
 * Each variant owns the payloads that depend on positions: the dense position attributes, the
 * whole stroke bundle of stroked paths (finite runs, flags and distances follow the scaled
 * positions, so a masked value breaks a run like a NaN source value), the scaled positions and
 * finite-run index of thin paths, the pulled position rows of segments, and the scaled corners
 * and inverse-sampling rows of generated image quads. Variant resources use the source keys
 * followed by `_s<signature>`; uploads carry a producer stamp of the variant content, so a
 * resident variant is not uploaded again. The draw metadata of the attachment is rewritten to
 * the variant keys before the dash scan, the envelope planner and the draw read it.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_emit/scale_stage.h"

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
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "core/panel_layout_internal.h"
#include "frame_plan/emit.h"
#include "frame_plan/frame_plan.h"
#include "registry/registry.h"
#include "scene_emit/internal.h"
#include "scene_emit/scale_build.h"
#include "scene_emit/visual_lowering.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define SCALE_VARIANT_MAX_PAYLOADS 12u
#define SCALE_SUFFIX_SIZE          24u



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzScaleVariant
{
    uint64_t signature;
    DvzCoordChain chain; /* scales then projection, resolved when the variant was created */
    bool image; /* inverse-sampled image: the draw binds "image_warp" */
    bool image_projected;    /* its "image_warp" rows invert the panel projection */
    DvzCoordTessReport tess; /* tessellation diagnostics of the last build */
    uint64_t stamp;          /* content stamp of the built payloads, 0 before the first build */
    uint64_t staged_attempt; /* emission attempt that appended the uploads, 0 when none */
    uint32_t staged_visual_index;
    bool unsupported; /* the source cannot be scaled now: the attachment is not drawn */
    uint32_t payload_count;
    DvzVisualUploadPayload payloads[SCALE_VARIANT_MAX_PAYLOADS];
    void* owned[SCALE_VARIANT_MAX_PAYLOADS];
    uint32_t position_topology;
    void* family_data; /* family-owned build state, e.g. a stroke bundle borrowed by payloads */
    DvzVisualFamilyScaledFreeFn family_free;
    bool has_vertex_count;
    bool has_index_count;
    uint64_t vertex_count;
    uint64_t index_count;
} DvzScaleVariant;


struct DvzScaleStage
{
    DvzScaleVariant* items;
    uint32_t count;
    uint32_t capacity;
    bool warned_unsupported;
    bool warned_family;
};


struct DvzScaledBuild
{
    DvzScaleVariant* variant;
    DvzScaleStage* stage;
    bool unusable;
};



/*************************************************************************************************/
/*  Hashing                                                                                      */
/*************************************************************************************************/

static uint64_t _hash_bytes(uint64_t h, const void* data, size_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (size_t i = 0; i < size; i++)
    {
        h ^= bytes[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t _hash_u64(uint64_t h, uint64_t value) { return _hash_bytes(h, &value, sizeof(value)); }

static uint64_t _hash_str(uint64_t h, const char* text)
{
    return _hash_u64(_hash_bytes(h, text, text != NULL ? strlen(text) : 0), 0);
}



/*************************************************************************************************/
/*  Classification                                                                               */
/*************************************************************************************************/

static bool _position_like(const char* name)
{
    return strcmp(name, "position") == 0 || strcmp(name, "position_start") == 0 ||
           strcmp(name, "position_end") == 0 || strcmp(name, "position_next") == 0;
}


/**
 * Return the family ops that build the scaled form of a visual's current lowering.
 *
 * @param visual the visual
 * @param lowering the resolved lowering
 * @return the family ops, NULL when the visual cannot draw on a nonlinear panel
 */
static const DvzVisualFamilyOps*
_scaled_ops(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    const DvzVisualFamilyOps* ops = visual->ops;
    if (ops == NULL || ops->scaled_build == NULL)
        return NULL;
    if (ops->scaled_supported != NULL && !ops->scaled_supported(visual, lowering))
        return NULL;
    return ops;
}


/**
 * Return whether a visual type can draw on a panel with a nonlinear axis.
 *
 * @param visual the visual
 * @return whether a scaled variant can be built for its current lowering
 */
bool _scene_scale_stage_attach_supported(const DvzVisual* visual)
{
    ANN(visual);
    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering))
        return false;
    return _scaled_ops(visual, &lowering) != NULL;
}



/**
 * Return whether the color fragments of a visual descriptor kind all have a polar clip variant.
 *
 * Keep this in sync with _scene_builtin_shader_polar_clip(): the 2D families below select only
 * fragments from that list, in every color pass a POLAR panel can plan.
 *
 * @param kind the lowered visual descriptor kind
 * @return whether the kind can draw clipped on a POLAR panel
 */
static bool _polar_clip_desc_kind(DvzSceneVisualDescKind kind)
{
    switch (kind)
    {
    case DVZ_SCENE_VISUAL_DESC_POINT:
    case DVZ_SCENE_VISUAL_DESC_PIXEL:
    case DVZ_SCENE_VISUAL_DESC_MARKER:
    case DVZ_SCENE_VISUAL_DESC_SEGMENT:
    case DVZ_SCENE_VISUAL_DESC_PATH:
    case DVZ_SCENE_VISUAL_DESC_PRIMITIVE:
    case DVZ_SCENE_VISUAL_DESC_IMAGE:
    case DVZ_SCENE_VISUAL_DESC_GLYPH:
        return true;
    default:
        return false;
    }
}



/**
 * Return why a projected panel refuses an attachment's family, or NULL.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param visual the visual
 * @return a warning text, or NULL when the family has a projected form for this attachment
 */
static const char*
_projected_refusal(const DvzPanel* panel, const DvzPanelAttach* attach, const DvzVisual* visual)
{
    if (!_panel_projected(panel) || visual->ops == NULL)
        return NULL;
    // A DATA draw on a POLAR panel discards outside the drawn region in its polar clip fragment.
    // Visual types whose fragments have no polar variant, and depth peeling, are refused here,
    // before draw planning, so the frame keeps its planned draws (PA1).
    if (_panel_attach_polar_clipped(panel, attach))
    {
        DvzVisualLowering lowering = {0};
        if (_scene_visual_lowering_resolve(visual, &lowering) &&
            !_polar_clip_desc_kind(lowering.desc_kind))
            return "has no polar clip shader for its visual type";
        if (!_scene_attach_paints(visual, attach) && visual->alpha_mode == DVZ_ALPHA_DEPTH_PEEL)
            return "uses depth peeling, which has no polar clip shader; use WBOIT or blending";
    }
    // DATA interpolation needs a family that tessellates its edges; the others only have chords.
    if (attach->coord_space == DVZ_VISUAL_COORD_DATA &&
        attach->interpolation == DVZ_COORD_INTERPOLATION_DATA &&
        visual->ops->coord_edges == DVZ_COORD_EDGES_CHORD_ONLY)
        return "cannot follow the projection between vertices (DATA interpolation); attach it "
               "with CHORD interpolation";
    // A tessellating family may refuse some sources (primitives fill triangles only, XA4).
    if (attach->coord_space == DVZ_VISUAL_COORD_DATA &&
        attach->interpolation == DVZ_COORD_INTERPOLATION_DATA &&
        visual->ops->coord_data_refusal != NULL)
        return visual->ops->coord_data_refusal(visual);
    return NULL;
}



/**
 * Return whether one attachment draws through its coordinate chain.
 *
 * Identity chains and non-DATA attachments always do. A non-identity chain needs a resolved
 * binding and a family that builds the derived (scaled or anchor) form of the current lowering.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param visual the visual
 * @return whether the attachment is drawn and queryable
 */
bool _scene_scale_stage_coord_supported(
    const DvzPanel* panel, const DvzPanelAttach* attach, const DvzVisual* visual)
{
    ANN(panel);
    ANN(attach);
    ANN(visual);
    if (!_attach_scaled(panel, attach))
        return true;
    if (!_attach_binding_resolved(panel, attach))
        return false;
    // Text draws through its generated glyph visual, whose anchors take the derived form.
    if (visual->ops != NULL && visual->ops->scaled_via_generated)
        return true;
    if (_projected_refusal(panel, attach, visual) != NULL)
        return false;
    return _scene_scale_stage_attach_supported(visual);
}



/*************************************************************************************************/
/*  Geometry                                                                                     */
/*************************************************************************************************/

/**
 * Map positions through the visual local transform, then the axis scales.
 *
 * @param visual the visual (local transform)
 * @param scales the x and y scales
 * @param src source rows
 * @param dst destination rows, may alias `src`
 * @param count row count
 * @param components floats per row, 2 or 3
 */
void _scaled_build_apply(
    const DvzVisual* visual, const DvzAxisScaleDesc scales[2], const float* src, float* dst,
    uint64_t count, uint32_t components)
{
    ASSERT(components == 2 || components == 3);
    for (uint64_t i = 0; i < count; i++)
    {
        double p[3] = {src[components * i + 0], src[components * i + 1], 0.0};
        if (components == 3)
            p[2] = src[components * i + 2];
        if (visual->has_local_transform)
        {
            double q[4] = {0};
            for (uint32_t r = 0; r < 4; r++)
                q[r] = (double)visual->local_transform[0][r] * p[0] +
                       (double)visual->local_transform[1][r] * p[1] +
                       (double)visual->local_transform[2][r] * p[2] +
                       (double)visual->local_transform[3][r];
            double w = q[3] != 0.0 ? q[3] : 1.0;
            p[0] = q[0] / w;
            p[1] = q[1] / w;
            p[2] = q[2] / w;
        }
        dst[components * i + 0] = (float)_axis_scale_forward(&scales[0], p[0]);
        dst[components * i + 1] = (float)_axis_scale_forward(&scales[1], p[1]);
        if (components == 3)
            dst[components * i + 2] = (float)p[2];
    }
}


/**
 * Map positions through the visual local transform, the axis scales and the projection.
 *
 * @param visual the visual (local transform)
 * @param chain the coordinate chain
 * @param src source rows
 * @param dst destination rows, may alias `src`
 * @param count row count
 * @param components floats per row, 2 or 3
 */
void _scaled_build_apply_chain(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* src, float* dst,
    uint64_t count, uint32_t components)
{
    ANN(chain);
    if (chain->projection.kind == DVZ_COORD_TRANSFORM_NONE)
    {
        _scaled_build_apply(visual, chain->scales, src, dst, count, components);
        return;
    }
    ASSERT(components == 2 || components == 3);
    for (uint64_t i = 0; i < count; i++)
    {
        double p[3] = {src[components * i + 0], src[components * i + 1], 0.0};
        if (components == 3)
            p[2] = src[components * i + 2];
        if (visual->has_local_transform)
        {
            double q[4] = {0};
            for (uint32_t r = 0; r < 4; r++)
                q[r] = (double)visual->local_transform[0][r] * p[0] +
                       (double)visual->local_transform[1][r] * p[1] +
                       (double)visual->local_transform[2][r] * p[2] +
                       (double)visual->local_transform[3][r];
            double w = q[3] != 0.0 ? q[3] : 1.0;
            p[0] = q[0] / w;
            p[1] = q[1] / w;
            p[2] = q[2] / w;
        }
        double xy[2] = {p[0], p[1]};
        _coord_chain_forward(chain, xy, xy);
        dst[components * i + 0] = (float)xy[0];
        dst[components * i + 1] = (float)xy[1];
        if (components == 3)
            dst[components * i + 2] = (float)p[2];
    }
}


/**
 * Return newly allocated scaled positions of one attachment, or NULL.
 *
 * Used by queries and hit tests, which must read the same geometry as the draw.
 *
 * @param panel the panel
 * @param attach the attachment whose bound domains give the scales
 * @param visual the visual
 * @param position the source rows
 * @param count row count
 * @param components floats per row, 2 or 3
 * @return owned scaled rows (dvz_free), or NULL on allocation failure
 */
float* _scene_scale_stage_positions(
    const DvzPanel* panel, const DvzPanelAttach* attach, const DvzVisual* visual,
    const float* position, uint64_t count, uint32_t components)
{
    ANN(panel);
    ANN(attach);
    ANN(visual);
    if (position == NULL || count == 0 || (components != 2 && components != 3))
        return NULL;
    float* out = (float*)dvz_calloc(count * components, sizeof(float));
    if (out == NULL)
        return NULL;
    DvzCoordChain chain = {0};
    _attach_coord_chain(panel, attach, &chain);
    _scaled_build_apply_chain(visual, &chain, position, out, count, components);
    return out;
}



/*************************************************************************************************/
/*  Variant storage                                                                              */
/*************************************************************************************************/

static void _variant_clear_payloads(DvzScaleVariant* v)
{
    for (uint32_t i = 0; i < SCALE_VARIANT_MAX_PAYLOADS; i++)
    {
        dvz_free(v->owned[i]);
        v->owned[i] = NULL;
    }
    dvz_memset(v->payloads, sizeof(v->payloads), 0, sizeof(v->payloads));
    v->payload_count = 0;
    v->has_vertex_count = false;
    v->has_index_count = false;
    v->vertex_count = 0;
    v->index_count = 0;
    v->position_topology = 0;
    v->image = false;
    v->image_projected = false;
}


static void _variant_free(DvzScaleVariant* v)
{
    _variant_clear_payloads(v);
    if (v->family_data != NULL && v->family_free != NULL)
        v->family_free(v->family_data);
    dvz_memset(v, sizeof(*v), 0, sizeof(*v));
}


static DvzScaleVariant* _variant_find(const DvzVisual* visual, uint64_t signature)
{
    DvzScaleStage* stage = visual->scale_stage;
    if (stage == NULL)
        return NULL;
    for (uint32_t i = 0; i < stage->count; i++)
        if (stage->items[i].signature == signature)
            return &stage->items[i];
    return NULL;
}


static DvzScaleVariant* _variant_get(
    DvzVisual* visual, const DvzPanel* panel, const DvzPanelAttach* attach, uint64_t signature)
{
    DvzScaleVariant* found = _variant_find(visual, signature);
    if (found != NULL)
        return found;
    DvzScaleStage* stage = visual->scale_stage;
    if (stage == NULL)
    {
        stage = (DvzScaleStage*)dvz_calloc(1, sizeof(DvzScaleStage));
        if (stage == NULL)
            return NULL;
        visual->scale_stage = stage;
    }
    if (stage->count == stage->capacity)
    {
        uint32_t capacity = stage->capacity > 0 ? 2 * stage->capacity : 2;
        DvzScaleVariant* items =
            (DvzScaleVariant*)dvz_realloc(stage->items, capacity * sizeof(DvzScaleVariant));
        if (items == NULL)
            return NULL;
        dvz_memset(
            items + stage->capacity, (capacity - stage->capacity) * sizeof(DvzScaleVariant), 0,
            (capacity - stage->capacity) * sizeof(DvzScaleVariant));
        stage->items = items;
        stage->capacity = capacity;
    }
    DvzScaleVariant* v = &stage->items[stage->count++];
    dvz_memset(v, sizeof(*v), 0, sizeof(*v));
    v->signature = signature;
    _attach_coord_chain(panel, attach, &v->chain);
    return v;
}


/**
 * Return how many derived variants a visual holds (introspection for tests and diagnostics).
 *
 * @param visual the visual
 * @return the variant count
 */
uint32_t _scene_scale_stage_variant_count(const DvzVisual* visual)
{
    return visual != NULL && visual->scale_stage != NULL ? visual->scale_stage->count : 0;
}



/**
 * Return the signature, content stamp and support state of one derived variant.
 *
 * @param visual the visual
 * @param index the variant index
 * @param out_signature optional output signature
 * @param out_stamp optional output content stamp
 * @param out_unsupported optional output: whether the attachment is not drawn
 * @return whether the variant exists
 */
bool _scene_scale_stage_variant_info(
    const DvzVisual* visual, uint32_t index, uint64_t* out_signature, uint64_t* out_stamp,
    bool* out_unsupported)
{
    if (visual == NULL || visual->scale_stage == NULL || index >= visual->scale_stage->count)
        return false;
    const DvzScaleVariant* v = &visual->scale_stage->items[index];
    if (out_signature != NULL)
        *out_signature = v->signature;
    if (out_stamp != NULL)
        *out_stamp = v->stamp;
    if (out_unsupported != NULL)
        *out_unsupported = v->unsupported;
    return true;
}



/**
 * Return the tessellation diagnostics of the variant with a signature.
 *
 * @param visual the visual
 * @param signature the attachment coordinate signature
 * @param out output diagnostics
 * @return whether the variant exists
 */
bool _scene_scale_stage_tess_report(
    const DvzVisual* visual, uint64_t signature, DvzCoordTessReport* out)
{
    ANN(out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    const DvzScaleVariant* v = _variant_find(visual, signature);
    if (v == NULL)
        return false;
    *out = v->tess;
    return true;
}



/**
 * Return the build state of the variant an attachment draws with now (XA2).
 *
 * @param panel the panel
 * @param attach the attachment
 * @param visual the attached visual
 * @param out_report the diagnostics of the last build of that variant (zero when none)
 * @return DVZ_COORD_ATTACH_* status
 */
uint32_t _scene_scale_stage_attach_state(
    const DvzPanel* panel, const DvzPanelAttach* attach, const DvzVisual* visual,
    DvzCoordTessReport* out_report)
{
    ANN(out_report);
    dvz_memset(out_report, sizeof(*out_report), 0, sizeof(*out_report));
    if (!_scene_scale_stage_coord_supported(panel, attach, visual))
        return DVZ_COORD_ATTACH_UNSUPPORTED;
    if (!_attach_scaled(panel, attach) || (visual->ops != NULL && visual->ops->scaled_via_generated))
        return DVZ_COORD_ATTACH_DRAWN;
    const DvzScaleVariant* v = _variant_find(visual, _attach_coord_signature(panel, attach));
    if (v == NULL || v->stamp == 0)
        return DVZ_COORD_ATTACH_PENDING;
    *out_report = v->tess;
    if (v->tess.budget_exceeded)
        return DVZ_COORD_ATTACH_BUDGET_EXCEEDED;
    if (v->unsupported)
        return DVZ_COORD_ATTACH_UNSUPPORTED;
    return DVZ_COORD_ATTACH_DRAWN;
}



/**
 * Free every scaled variant of a visual. Resident variant buffers are retired by the sweep.
 *
 * @param visual the visual
 */
void _scene_scale_stage_free(DvzVisual* visual)
{
    if (visual == NULL || visual->scale_stage == NULL)
        return;
    DvzScaleStage* stage = visual->scale_stage;
    for (uint32_t i = 0; i < stage->count; i++)
        _variant_free(&stage->items[i]);
    dvz_free(stage->items);
    dvz_free(stage);
    visual->scale_stage = NULL;
}



/*************************************************************************************************/
/*  Source stamps                                                                                */
/*************************************************************************************************/

/**
 * Return the stamp of everything the scaled payloads of one visual are derived from.
 *
 * @param figure the figure
 * @param visual the visual
 * @param ops the family ops building the variant
 * @param lowering the resolved lowering
 * @param signature the panel scale signature
 * @return a non-zero stamp
 */
static uint64_t _source_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualFamilyOps* ops,
    const DvzVisualLowering* lowering, uint64_t signature)
{
    uint64_t h = UINT64_C(1469598103934665603);
    h = _hash_u64(h, visual->id);
    h = _hash_u64(h, (uint64_t)visual->type);
    h = _hash_u64(h, (uint64_t)lowering->renderable_kind);
    h = _hash_u64(h, lowering->path_thin_cache != NULL ? 1u : 0u);
    h = _hash_u64(h, signature);
    h = _hash_u64(h, visual->has_local_transform ? 1u : 0u);
    h = _hash_u64(h, visual->local_transform_version);
    for (uint32_t ai = 0; ai < visual->attr_count; ai++)
    {
        const DvzVisualAttr* attr = &visual->attrs[ai];
        h = _hash_str(h, attr->name);
        h = _hash_u64(h, attr->version);
        h = _hash_u64(h, attr->item_count);
        h = _hash_u64(h, (uint64_t)(uintptr_t)attr->data);
    }
    if (ops->scaled_stamp != NULL)
        h = ops->scaled_stamp(figure, visual, lowering, h);
    return h != 0 ? h : 1;
}



/*************************************************************************************************/
/*  Build handle                                                                                 */
/*************************************************************************************************/

const DvzAxisScaleDesc* _scaled_build_scales(const DvzScaledBuild* build)
{
    ANN(build);
    return build->variant->chain.scales;
}


const DvzCoordChain* _scaled_build_chain(const DvzScaledBuild* build)
{
    ANN(build);
    return &build->variant->chain;
}


DvzVisualUploadPayload* _scaled_build_add(
    DvzScaledBuild* build, const char* name, void* owned, const void* data, uint32_t item_size,
    uint64_t item_count)
{
    ANN(build);
    DvzScaleVariant* v = build->variant;
    if (v->payload_count >= SCALE_VARIANT_MAX_PAYLOADS)
    {
        dvz_free(owned);
        return NULL;
    }
    uint32_t i = v->payload_count++;
    v->owned[i] = owned;
    v->payloads[i] = (DvzVisualUploadPayload){
        .name = name,
        .data = owned != NULL ? owned : data,
        .item_size = item_size,
        .item_count = item_count,
    };
    return &v->payloads[i];
}


void _scaled_build_set_vertex_count(DvzScaledBuild* build, uint64_t count)
{
    ANN(build);
    build->variant->has_vertex_count = true;
    build->variant->vertex_count = count;
}


void _scaled_build_set_index_count(DvzScaledBuild* build, uint64_t count)
{
    ANN(build);
    build->variant->has_index_count = true;
    build->variant->index_count = count;
}


void _scaled_build_set_topology(DvzScaledBuild* build, uint32_t topology)
{
    ANN(build);
    build->variant->position_topology = topology;
}


void _scaled_build_set_image(DvzScaledBuild* build)
{
    ANN(build);
    build->variant->image = true;
}


void _scaled_build_set_image_projected(DvzScaledBuild* build)
{
    ANN(build);
    build->variant->image = true;
    build->variant->image_projected = true;
}


void _scaled_build_set_tess(DvzScaledBuild* build, const DvzCoordTessReport* report)
{
    ANN(build);
    ANN(report);
    build->variant->tess = *report;
}


void _scaled_build_set_hidden_items(DvzScaledBuild* build, uint32_t count)
{
    ANN(build);
    build->variant->tess.hidden_items = count;
}


void _scaled_build_unusable(DvzScaledBuild* build)
{
    ANN(build);
    build->unusable = true;
}


bool _scaled_build_is_unusable(const DvzScaledBuild* build)
{
    ANN(build);
    return build->unusable;
}


void** _scaled_build_family_data(DvzScaledBuild* build)
{
    ANN(build);
    return &build->variant->family_data;
}


bool _scaled_build_warn_once(DvzScaledBuild* build)
{
    ANN(build);
    if (build->stage == NULL || build->stage->warned_family)
        return false;
    build->stage->warned_family = true;
    return true;
}


uint64_t _scaled_build_hash(uint64_t h, const void* data, size_t size)
{
    return _hash_bytes(h, data, size);
}



/*************************************************************************************************/
/*  Dense position attributes                                                                    */
/*************************************************************************************************/

bool _scene_scaled_supported_dense(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    ANN(visual);
    (void)lowering;
    bool any = false;
    for (uint32_t ai = 0; ai < visual->attr_count; ai++)
    {
        const DvzVisualAttr* attr = &visual->attrs[ai];
        if (!_position_like(attr->name))
            continue;
        if (attr->buffer != NULL)
            return false;
        if (attr->data == NULL || attr->item_count == 0)
            continue;
        if (attr->item_size != 3 * sizeof(float) && attr->item_size != 2 * sizeof(float))
            return false;
        any = true;
    }
    return any;
}


bool _scene_scaled_build_dense(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build)
{
    ANN(visual);
    (void)lowering;
    for (uint32_t ai = 0; ai < visual->attr_count; ai++)
    {
        const DvzVisualAttr* attr = &visual->attrs[ai];
        if (!_position_like(attr->name) || attr->data == NULL || attr->item_count == 0)
            continue;
        uint32_t components = attr->item_size / (uint32_t)sizeof(float);
        float* rows = (float*)dvz_calloc(attr->item_count * components, sizeof(float));
        if (rows == NULL)
            return false;
        _scaled_build_apply_chain(
            visual, _scaled_build_chain(build), (const float*)attr->data, rows, attr->item_count,
            components);
        if (_scaled_build_add(build, attr->name, rows, NULL, attr->item_size, attr->item_count) ==
            NULL)
            return false;
    }
    if (visual->ops != NULL && visual->ops->upload_position_topology)
        _scaled_build_set_topology(build, _scene_visual_lowering_position_topology(visual));
    return true;
}



/**
 * Rebuild the payloads of one variant from the current source.
 *
 * @param visual the visual
 * @param v the variant
 * @param ops the family ops building the variant
 * @param lowering the resolved lowering
 * @return false on allocation failure; an unusable source marks the variant unsupported
 */
static bool _variant_build(
    DvzVisual* visual, DvzScaleVariant* v, const DvzVisualFamilyOps* ops,
    const DvzVisualLowering* lowering)
{
    _variant_clear_payloads(v);
    v->unsupported = false;
    dvz_memset(&v->tess, sizeof(v->tess), 0, sizeof(v->tess));
    if (v->family_data != NULL && v->family_free != ops->scaled_free)
    {
        if (v->family_free != NULL)
            v->family_free(v->family_data);
        v->family_data = NULL;
    }
    v->family_free = ops->scaled_free;
    DvzScaledBuild build = {.variant = v, .stage = visual->scale_stage};
    if (!ops->scaled_build(visual, lowering, &build))
    {
        _variant_clear_payloads(v);
        v->stamp = 0;
        return false;
    }
    if (build.unusable)
    {
        _variant_clear_payloads(v);
        v->unsupported = true;
    }
    return true;
}



/*************************************************************************************************/
/*  Keys                                                                                         */
/*************************************************************************************************/

static void _suffix(uint64_t signature, char out[SCALE_SUFFIX_SIZE])
{
    dvz_snprintf(out, SCALE_SUFFIX_SIZE, "_s%016" PRIx64, signature);
}


static bool _variant_key(
    const DvzFigure* figure, const DvzVisual* visual, uint32_t visual_index, const char* name,
    uint64_t signature, char out[DVZ_SCENE_LABEL_SIZE])
{
    char suffix[SCALE_SUFFIX_SIZE];
    _suffix(signature, suffix);
    if (!_scene_visual_attr_resource_key(
            figure, visual, visual_index, name, out, DVZ_SCENE_LABEL_SIZE))
        return false;
    size_t len = strlen(out);
    if (len + strlen(suffix) >= DVZ_SCENE_LABEL_SIZE)
        return false;
    dvz_strlcpy(out + len, suffix, DVZ_SCENE_LABEL_SIZE - len);
    return true;
}


static uint64_t _payload_stamp(uint64_t stamp, uint32_t index, const char* name)
{
    uint64_t h = _hash_u64(stamp, index);
    h = _hash_str(h, name);
    return h != 0 ? h : 1;
}


static uint64_t _emitter_stamp(const DvzFigure* figure, const char* key)
{
    DvzFramePlanEmitter* emitter = figure->scene != NULL ? figure->scene->emitter : NULL;
    if (emitter == NULL)
        return 0;
    ResourceId* resource = _resource_find(&emitter->resources, key);
    return resource != NULL ? resource->producer_stamp : 0;
}



/*************************************************************************************************/
/*  Emission                                                                                     */
/*************************************************************************************************/

/**
 * Build and upload the scaled variant one attachment draws, when it is not resident.
 *
 * Linear panels and non-DATA attachments need nothing. A visual whose type or current source
 * cannot be scaled is warned about once and its nonlinear attachments are not drawn.
 *
 * @param figure the figure being emitted
 * @param plan the destination frame plan
 * @param panel the panel holding the attachment
 * @param attach the attachment
 * @param visual the visual
 * @param visual_index the scene visual index
 * @return false when a payload could not be built or appended, which fails the emission
 */
bool _scene_scale_stage_emit(
    const DvzFigure* figure, DvzFramePlan* plan, const DvzPanel* panel,
    const DvzPanelAttach* attach, DvzVisual* visual, uint32_t visual_index)
{
    ANN(figure);
    ANN(plan);
    ANN(panel);
    ANN(attach);
    ANN(visual);
    if (!_attach_scaled(panel, attach))
        return true;
    uint64_t signature = _attach_coord_signature(panel, attach);
    DvzScaleVariant* v = _variant_get(visual, panel, attach, signature);
    if (v == NULL)
        return false;
    // The buffer cap belongs to the emitting snapshot (the path stamp folds it in).
    v->chain.max_buffer_size = figure->emit_max_buffer_size;
    uint64_t attempt = figure->scene != NULL ? figure->scene->emit_attempt_serial : 0;
    if (attempt != 0 && v->staged_attempt == attempt && v->staged_visual_index == visual_index)
        return true;

    DvzVisualLowering lowering = {0};
    const DvzVisualFamilyOps* ops = NULL;
    const bool bound = _attach_binding_resolved(panel, attach);
    const char* refusal = bound ? _projected_refusal(panel, attach, visual) : NULL;
    if (bound && refusal == NULL && _scene_visual_lowering_resolve(visual, &lowering))
        ops = _scaled_ops(visual, &lowering);
    if (ops == NULL)
    {
        DvzScaleStage* stage = visual->scale_stage;
        if (!stage->warned_unsupported)
        {
            if (refusal != NULL)
                log_warn(
                    "coord.projection.unsupported: visual %" PRIu64 " (type %d) %s; it is not "
                    "drawn on that projected panel",
                    visual->id, (int)visual->type, refusal);
            else if (!bound)
                log_warn(
                    "visual %" PRIu64 " is bound to a domain the panel does not have; it is not "
                    "drawn on that panel",
                    visual->id);
            else
                log_warn(
                    "visual %" PRIu64 " (type %d) cannot draw on a log, symlog or projected panel "
                    "yet; it is not drawn on that panel",
                    visual->id, (int)visual->type);
        }
        stage->warned_unsupported = true;
        _variant_clear_payloads(v);
        v->unsupported = true;
        v->stamp = 0;
        v->staged_attempt = attempt;
        v->staged_visual_index = visual_index;
        return true;
    }

    uint64_t stamp = _source_stamp(figure, visual, ops, &lowering, signature);
    if (v->stamp != stamp)
    {
        if (!_variant_build(visual, v, ops, &lowering))
            return false;
        v->stamp = stamp;
    }
    v->staged_attempt = attempt;
    v->staged_visual_index = visual_index;
    if (v->unsupported)
        return true;

    // Upload only the payloads whose resident copy does not carry the current content.
    DvzVisualUploadPayload pending[SCALE_VARIANT_MAX_PAYLOADS] = {0};
    uint64_t stamps[SCALE_VARIANT_MAX_PAYLOADS] = {0};
    uint32_t pending_count = 0;
    for (uint32_t i = 0; i < v->payload_count; i++)
    {
        char key[DVZ_SCENE_LABEL_SIZE];
        if (!_variant_key(figure, visual, visual_index, v->payloads[i].name, signature, key))
            return false;
        uint64_t payload_stamp = _payload_stamp(v->stamp, i, v->payloads[i].name);
        if (_emitter_stamp(figure, key) == payload_stamp)
            continue;
        pending[pending_count] = v->payloads[i];
        stamps[pending_count] = payload_stamp;
        pending_count++;
    }
    if (pending_count == 0)
        return true;
    char suffix[SCALE_SUFFIX_SIZE];
    _suffix(signature, suffix);
    return _scene_emit_visual_buffer_payloads_keyed(
        figure, plan, visual, visual_index, pending, pending_count, v->position_topology, suffix,
        stamps);
}



/**
 * Point one nonlinear attachment's draw metadata at its scaled variant.
 *
 * @param figure the figure being emitted
 * @param panel the panel
 * @param attach the attachment
 * @param visual the visual
 * @param visual_index the scene visual index
 * @param meta the draw metadata to rewrite
 * @return LINEAR, SCALED, SKIP (not drawn) or FAILED
 */
DvzScaleStageDraw _scene_scale_stage_apply_meta(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzVisual* visual, uint32_t visual_index, DvzFramePlanVisualMeta* meta)
{
    ANN(figure);
    ANN(panel);
    ANN(attach);
    ANN(visual);
    ANN(meta);
    meta->scale_signature = 0;
    meta->scale_stamp = 0;
    if (!_attach_scaled(panel, attach))
        return DVZ_SCALE_STAGE_DRAW_LINEAR;
    uint64_t signature = _attach_coord_signature(panel, attach);
    DvzScaleVariant* v = _variant_find(visual, signature);
    uint64_t attempt = figure->scene != NULL ? figure->scene->emit_attempt_serial : 0;
    if (v == NULL || v->staged_attempt != attempt || v->staged_visual_index != visual_index)
    {
        log_error("nonlinear axis attachment has no scaled geometry in this emission");
        return DVZ_SCALE_STAGE_DRAW_FAILED;
    }
    if (v->unsupported)
        return DVZ_SCALE_STAGE_DRAW_SKIP;
    // An attachment over its derived-geometry budget draws nothing: it is left out of planning,
    // like an unsupported one, so no empty draw reaches the ordered paint pass (XF1).
    if (v->tess.budget_exceeded)
        return DVZ_SCALE_STAGE_DRAW_SKIP;

    for (uint32_t i = 0; i < v->payload_count; i++)
    {
        const char* name = v->payloads[i].name;
        char* field = NULL;
        if (strcmp(name, "position") == 0)
            field = meta->position_id;
        else if (strcmp(name, "position_start") == 0)
            field = meta->position_start_id;
        else if (strcmp(name, "position_end") == 0)
            field = meta->position_end_id;
        else if (strcmp(name, "position_next") == 0)
            field = meta->position_next_id;
        else if (strcmp(name, "color") == 0)
            field = meta->color_id;
        else if (strcmp(name, "normal") == 0)
            field = meta->normal_id;
        else if (strcmp(name, "line_width") == 0)
            field = meta->line_width_id;
        else if (strcmp(name, "path_flags") == 0)
            field = meta->path_flags_id;
        else if (strcmp(name, "path_distance") == 0)
            field = meta->path_distance_id;
        else if (strcmp(name, "index") == 0)
            field = meta->index_id;
        else if (strcmp(name, "image_warp") == 0)
            field = meta->image_warp_id;
        if (field == NULL)
            continue;
        char key[DVZ_SCENE_LABEL_SIZE];
        if (!_variant_key(figure, visual, visual_index, name, signature, key))
            return DVZ_SCALE_STAGE_DRAW_FAILED;
        dvz_strlcpy(field, key, DVZ_SCENE_LABEL_SIZE);
    }
    if (v->has_vertex_count)
    {
        if (v->vertex_count > UINT32_MAX)
            return DVZ_SCALE_STAGE_DRAW_FAILED;
        meta->vertex_count = (uint32_t)v->vertex_count;
    }
    if (v->has_index_count)
    {
        if (v->index_count > UINT32_MAX)
            return DVZ_SCALE_STAGE_DRAW_FAILED;
        meta->index_count = (uint32_t)v->index_count;
    }
    meta->image_scaled = v->image;
    meta->image_projected = v->image && v->image_projected;
    meta->scale_signature = signature;
    meta->scale_stamp = v->stamp;
    return DVZ_SCALE_STAGE_DRAW_SCALED;
}



/*************************************************************************************************/
/*  Sweep                                                                                        */
/*************************************************************************************************/

/**
 * Return whether a visual is still drawn by some nonlinear attachment with a signature.
 */
static bool _signature_live(const DvzScene* scene, const DvzVisual* visual, uint64_t signature)
{
    if (!visual->visible)
        return false;
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        const DvzFigure* f = &scene->figures[fi];
        if (f->scene != scene)
            continue;
        for (uint32_t pi = 0; pi < f->panel_count; pi++)
        {
            const DvzPanel* panel = &f->panels[pi];
            if (panel->figure == NULL)
                continue;
            for (uint32_t ai = 0; ai < panel->visual_count; ai++)
            {
                const DvzPanelAttach* attach = &panel->visuals[ai];
                if (attach->visual == visual && _attach_scaled(panel, attach) &&
                    _attach_coord_signature(panel, attach) == signature)
                    return true;
            }
        }
    }
    return false;
}


/**
 * Parse `v<index>_<name>_s<16 hex>` resource keys of scaled variants.
 */
static bool _parse_key(const char* key, uint32_t* out_visual, uint64_t* out_signature)
{
    if (key == NULL || key[0] != 'v')
        return false;
    size_t len = strlen(key);
    if (len < 20 || key[len - 18] != '_' || key[len - 17] != 's')
        return false;
    uint64_t visual = 0;
    const char* p = key + 1;
    if (*p < '0' || *p > '9')
        return false;
    while (*p >= '0' && *p <= '9')
    {
        visual = 10 * visual + (uint64_t)(*p - '0');
        if (visual > UINT32_MAX)
            return false;
        p++;
    }
    if (*p != '_')
        return false;
    uint64_t signature = 0;
    for (size_t i = len - 16; i < len; i++)
    {
        char c = key[i];
        uint64_t d = 0;
        if (c >= '0' && c <= '9')
            d = (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (uint64_t)(c - 'a' + 10);
        else
            return false;
        signature = (signature << 4) | d;
    }
    *out_visual = (uint32_t)visual;
    *out_signature = signature;
    return true;
}


/**
 * Retire scaled variant buffers that no attachment draws any more, and free their CPU copies.
 *
 * Detaching, hiding, destroying a visual, or switching a panel to other scales ends a variant.
 * A failed attempt retires nothing and the next emission sweeps again.
 *
 * @param figure the figure being emitted
 * @param plan the FramePlan
 * @param out_more set when the plan had no room for every retirement
 * @return whether the retirements were appended
 */
bool _scene_scale_stage_sweep(DvzFigure* figure, DvzFramePlan* plan, bool* out_more)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(plan);
    ANN(out_more);
    DvzScene* scene = figure->scene;
    DvzFramePlanEmitter* emitter = scene->emitter;
    if (emitter != NULL)
    {
        const ConverterState* resources = &emitter->resources;
        for (uint32_t i = 0; i < resources->count; i++)
        {
            const char* key = resources->resources[i].key;
            uint32_t visual_index = 0;
            uint64_t signature = 0;
            if (!_parse_key(key, &visual_index, &signature))
                continue;
            if (visual_index < scene->visual_count)
            {
                const DvzVisual* visual = &scene->visuals[visual_index];
                if (visual->scene == scene && _variant_find(visual, signature) != NULL &&
                    _signature_live(scene, visual, signature))
                    continue;
            }
            if (plan->retirement_count >= DVZ_FRAME_PLAN_MAX_RETIREMENTS)
            {
                *out_more = true;
                break;
            }
            if (!_frame_plan_retire_resource(plan, key, DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER, 0))
                return false;
        }
    }
    for (uint32_t vi = 0; vi < scene->visual_count; vi++)
    {
        DvzVisual* visual = &scene->visuals[vi];
        DvzScaleStage* stage = visual->scale_stage;
        if (visual->scene != scene || stage == NULL)
            continue;
        uint32_t kept = 0;
        for (uint32_t k = 0; k < stage->count; k++)
        {
            DvzScaleVariant* v = &stage->items[k];
            if (_signature_live(scene, visual, v->signature))
            {
                if (kept != k)
                    stage->items[kept] = *v;
                kept++;
            }
            else
            {
                _variant_free(v);
            }
        }
        stage->count = kept;
    }
    return true;
}
