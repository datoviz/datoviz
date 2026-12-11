/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Primitive scaled geometry: dense chords and DATA-interpolated triangle fills                 */
/*************************************************************************************************/

/*
 * A primitive attached to a projected panel with CHORD interpolation projects its vertices only
 * (dense build). With DATA interpolation, a triangle primitive is a fill: every triangle is split
 * on the CPU in float64 until its projected edges stay within the tessellation tolerance of the
 * zoom bucket (XA4). The derived variant replaces the positions, colors, normals and indices with
 * an indexed triangle list. The public representation stays a triangle list.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "primitive/internal.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/coord_transform_internal.h"
#include "registry/registry.h"
#include "scene_emit/scale_build.h"



/*************************************************************************************************/
/*  Source triangles                                                                             */
/*************************************************************************************************/

const char* _scene_primitive_fill_refusal(const DvzVisual* visual)
{
    ANN(visual);
    const DvzVisualFamilyState* state = _visual_family_state(visual);
    switch (state->topology)
    {
    case DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
    case DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
    case DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
        break;
    default:
        return "only triangle primitives are filled with DATA interpolation; draw lines as a "
               "path, or attach with CHORD interpolation";
    }
    if (state->item_state_bank != NULL)
        return "a primitive with item state has no DATA-interpolated fill yet; attach it with "
               "CHORD interpolation";
    const DvzSceneBuffer* index = state->buffer;
    if (index != NULL && index->desc.byte_size > 0 &&
        (index->data == NULL || (index->desc.stride != 2 && index->desc.stride != 4)))
        return "a DATA-interpolated fill needs a retained 16- or 32-bit CPU index buffer";
    return NULL;
}


/* Source row of draw vertex k, through the index buffer when one is bound. */
static bool _primitive_source_row(const DvzVisual* visual, uint64_t k, uint32_t* out)
{
    const DvzSceneBuffer* index = _visual_family_state(visual)->buffer;
    if (index == NULL || index->desc.byte_size == 0)
    {
        if (k > UINT32_MAX)
            return false;
        *out = (uint32_t)k;
        return true;
    }
    const uint32_t stride = index->desc.stride;
    const uint8_t* data = (const uint8_t*)index->data;
    if (stride == 2)
    {
        uint16_t v = 0;
        memcpy(&v, data + 2 * k, sizeof(v));
        *out = v;
    }
    else
    {
        memcpy(out, data + 4 * k, sizeof(uint32_t));
    }
    return true;
}


/*
 * Expand the primitive into source triangles: three source rows per triangle, in the draw order
 * of the topology (strips alternate their winding like the GPU).
 */
static bool _primitive_triangles(
    const DvzVisual* visual, uint64_t row_count, uint32_t** out_index, uint64_t* out_count)
{
    *out_index = NULL;
    *out_count = 0;
    const DvzVisualFamilyState* state = _visual_family_state(visual);
    uint64_t draw_count = row_count;
    if (state->buffer != NULL && state->buffer->desc.stride > 0)
        draw_count = state->buffer->desc.byte_size / state->buffer->desc.stride;
    uint64_t tri_count = 0;
    if (state->topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        tri_count = draw_count / 3;
    else if (draw_count >= 3)
        tri_count = draw_count - 2;
    if (tri_count == 0)
        return true;
    uint32_t* index = (uint32_t*)dvz_calloc(3 * tri_count, sizeof(uint32_t));
    if (index == NULL)
        return false;
    for (uint64_t t = 0; t < tri_count; t++)
    {
        uint64_t k[3] = {3 * t, 3 * t + 1, 3 * t + 2};
        if (state->topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        {
            k[0] = (t & 1) ? t + 1 : t;
            k[1] = (t & 1) ? t : t + 1;
            k[2] = t + 2;
        }
        else if (state->topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN)
        {
            k[0] = 0;
            k[1] = t + 1;
            k[2] = t + 2;
        }
        for (uint32_t c = 0; c < 3; c++)
        {
            uint32_t row = 0;
            if (!_primitive_source_row(visual, k[c], &row))
            {
                dvz_free(index);
                return false;
            }
            // Out-of-range rows hide their triangle in the tessellation.
            index[3 * t + c] = row;
        }
    }
    *out_index = index;
    *out_count = tri_count;
    return true;
}



/*************************************************************************************************/
/*  Stamp                                                                                        */
/*************************************************************************************************/

uint64_t _scene_primitive_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h)
{
    (void)lowering;
    const DvzVisualFamilyState* state = _visual_family_state(visual);
    const uint32_t topology = (uint32_t)state->topology;
    h = _scaled_build_hash(h, &topology, sizeof(topology));
    const DvzSceneBuffer* index = state->buffer;
    const uint64_t index_key[3] = {
        (uint64_t)(uintptr_t)index,
        index != NULL ? index->content_revision : 0,
        index != NULL ? index->desc.byte_size : 0,
    };
    h = _scaled_build_hash(h, index_key, sizeof(index_key));
    const uint64_t has_state = state->item_state_bank != NULL ? 1 : 0;
    h = _scaled_build_hash(h, &has_state, sizeof(has_state));
    // Fills are budgeted like tessellated paths.
    const uint64_t budget = _coord_tessellation_budget();
    h = _scaled_build_hash(h, &budget, sizeof(budget));
    const uint64_t max_buffer = figure != NULL ? figure->emit_max_buffer_size : 0;
    return _scaled_build_hash(h, &max_buffer, sizeof(max_buffer));
}



/*************************************************************************************************/
/*  Fill build                                                                                   */
/*************************************************************************************************/

/* Barycentric interpolation of a per-row attribute of `components` floats or bytes. */
static const DvzVisualAttr* _primitive_dense_attr(const DvzVisual* visual, const char* name)
{
    const int idx = _attr_index(visual, name);
    if (idx < 0)
        return NULL;
    const DvzVisualAttr* attr = &visual->attrs[idx];
    return attr->data != NULL && attr->item_count > 0 ? attr : NULL;
}


static bool _primitive_fill_payloads(
    const DvzVisual* visual, DvzScaledBuild* build, const DvzCoordTessFill* fill,
    const uint32_t* tri_index, uint64_t row_count)
{
    const uint64_t nv = fill->vertex_count;
    float* position = (float*)dvz_calloc(nv * 3, sizeof(float));
    if (position == NULL)
        return false;
    memcpy(position, fill->position, nv * 3 * sizeof(float));
    if (_scaled_build_add(build, "position", position, NULL, 3 * sizeof(float), nv) == NULL)
        return false;

    const DvzVisualAttr* color = _primitive_dense_attr(visual, "color");
    if (color != NULL && color->item_size == sizeof(DvzColor))
    {
        DvzColor* out = (DvzColor*)dvz_calloc(nv, sizeof(DvzColor));
        if (out == NULL)
            return false;
        const DvzColor* src = (const DvzColor*)color->data;
        const bool per_row = color->item_count >= row_count;
        for (uint64_t v = 0; v < nv; v++)
        {
            const uint64_t t = fill->src_tri[v];
            float acc[4] = {0};
            for (uint32_t c = 0; c < 3; c++)
            {
                const uint64_t r = per_row ? tri_index[3 * t + c] : 0;
                const DvzColor* s = &src[r < color->item_count ? r : 0];
                const float w = fill->weight[3 * v + c];
                acc[0] += w * s->r;
                acc[1] += w * s->g;
                acc[2] += w * s->b;
                acc[3] += w * s->a;
            }
            out[v] = (DvzColor){
                (uint8_t)fminf(255.0f, fmaxf(0.0f, roundf(acc[0]))),
                (uint8_t)fminf(255.0f, fmaxf(0.0f, roundf(acc[1]))),
                (uint8_t)fminf(255.0f, fmaxf(0.0f, roundf(acc[2]))),
                (uint8_t)fminf(255.0f, fmaxf(0.0f, roundf(acc[3]))),
            };
        }
        if (_scaled_build_add(build, "color", out, NULL, sizeof(DvzColor), nv) == NULL)
            return false;
    }

    const DvzVisualAttr* normal = _primitive_dense_attr(visual, "normal");
    if (normal != NULL && normal->item_size == 3 * sizeof(float))
    {
        float* out = (float*)dvz_calloc(nv * 3, sizeof(float));
        if (out == NULL)
            return false;
        const float* src = (const float*)normal->data;
        const bool per_row = normal->item_count >= row_count;
        for (uint64_t v = 0; v < nv; v++)
        {
            const uint64_t t = fill->src_tri[v];
            for (uint32_t c = 0; c < 3; c++)
            {
                const uint64_t r = per_row ? tri_index[3 * t + c] : 0;
                const float* s = &src[3 * (r < normal->item_count ? r : 0)];
                const float w = fill->weight[3 * v + c];
                out[3 * v + 0] += w * s[0];
                out[3 * v + 1] += w * s[1];
                out[3 * v + 2] += w * s[2];
            }
        }
        if (_scaled_build_add(build, "normal", out, NULL, 3 * sizeof(float), nv) == NULL)
            return false;
    }

    uint32_t* index = (uint32_t*)dvz_calloc(fill->index_count, sizeof(uint32_t));
    if (index == NULL)
        return false;
    memcpy(index, fill->index, fill->index_count * sizeof(uint32_t));
    DvzVisualUploadPayload* index_payload =
        _scaled_build_add(build, "index", index, NULL, sizeof(uint32_t), fill->index_count);
    if (index_payload == NULL)
        return false;
    index_payload->index = true; // an index buffer, bound with SetIndexBuffer
    _scaled_build_set_vertex_count(build, nv);
    _scaled_build_set_index_count(build, fill->index_count);
    _scaled_build_set_topology(build, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    return true;
}


/* Derived upload bytes of a fill: position, color and normal per vertex, 32-bit indices. */
static bool
_primitive_fill_bytes(const DvzVisual* visual, const DvzCoordTessFill* fill, uint64_t* out)
{
    uint64_t per_vertex = 3 * sizeof(float) + sizeof(DvzColor);
    if (_primitive_dense_attr(visual, "normal") != NULL)
        per_vertex += 3 * sizeof(float);
    uint64_t vb = 0, ib = 0;
    if (_dvz_mul_u64_overflows(fill->vertex_count, per_vertex, &vb) ||
        _dvz_mul_u64_overflows(fill->index_count, sizeof(uint32_t), &ib) || vb + ib < vb)
        return false;
    *out = vb + ib;
    return true;
}


static bool _primitive_scaled_fill(DvzVisual* visual, DvzScaledBuild* build)
{
    const char* refusal = _scene_primitive_fill_refusal(visual);
    const DvzVisualAttr* pos = _primitive_dense_attr(visual, "position");
    if (refusal == NULL && (pos == NULL || pos->item_size != 3 * sizeof(float)))
        refusal = "a DATA-interpolated fill needs retained vec3 CPU positions";
    if (refusal != NULL)
    {
        if (_scaled_build_warn_once(build))
            log_warn(
                "coord.projection.fill_unsupported: primitive visual %" PRIu64 ": %s", visual->id,
                refusal);
        _scaled_build_unusable(build);
        return true;
    }

    uint32_t* tri_index = NULL;
    uint64_t tri_count = 0;
    if (!_primitive_triangles(visual, pos->item_count, &tri_index, &tri_count))
        return false;
    const DvzCoordChain* chain = _scaled_build_chain(build);
    DvzCoordTessFill fill = {0};
    if (!_coord_tessellate_triangles(
            visual, chain, (const float*)pos->data, pos->item_count, tri_index, tri_count, &fill))
    {
        dvz_free(tri_index);
        return false;
    }

    DvzCoordTessReport report = {
        .tessellated = true,
        .bucket = chain->bucket,
        .source_rows = pos->item_count,
        .rows = fill.vertex_count,
        .budget_exceeded = fill.budget_exceeded,
        .depth_limited = fill.depth_limited,
        .worst_error_px = fill.worst_error_px,
        .hidden_items = (uint32_t)(fill.hidden > UINT32_MAX ? UINT32_MAX : fill.hidden),
    };
    uint64_t bytes = 0;
    if (!report.budget_exceeded)
        report.budget_exceeded = !_primitive_fill_bytes(visual, &fill, &bytes) ||
                                 (chain->max_buffer_size > 0 && bytes > chain->max_buffer_size);
    bool ok = true;
    if (report.budget_exceeded)
    {
        report.rows = 0;
        log_warn(
            "coord.tessellation.budget_exceeded: primitive visual %" PRIu64 " needs more than "
            "%" PRIu64 " derived vertices or %" PRIu64 " upload bytes at this zoom; it is not "
            "drawn on that projected panel",
            visual->id, _coord_tessellation_budget(), chain->max_buffer_size);
        _scaled_build_set_tess(build, &report);
        _scaled_build_unusable(build);
    }
    else if (fill.vertex_count == 0)
    {
        _scaled_build_set_tess(build, &report);
        _scaled_build_unusable(build);
    }
    else
    {
        report.vertices = fill.vertex_count;
        report.bytes = bytes;
        if (report.depth_limited && _scaled_build_warn_once(build))
            log_warn(
                "coord.tessellation.depth_limited: primitive visual %" PRIu64 " keeps edges up to "
                "%.3g px from the projected curve at this zoom (subdivision depth limit)",
                visual->id, report.worst_error_px);
        _scaled_build_set_tess(build, &report);
        ok = _primitive_fill_payloads(visual, build, &fill, tri_index, pos->item_count);
    }
    _coord_tess_fill_free(&fill);
    dvz_free(tri_index);
    return ok;
}



/*************************************************************************************************/
/*  Family hooks                                                                                 */
/*************************************************************************************************/

bool _scene_primitive_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build)
{
    ANN(visual);
    ANN(build);
    if (_scaled_build_chain(build)->tessellate)
        return _primitive_scaled_fill(visual, build);
    return _scene_scaled_build_dense(visual, lowering, build);
}



/*************************************************************************************************/
/*  Queries                                                                                      */
/*************************************************************************************************/

bool _scene_primitive_query_fill(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* positions,
    const uint32_t* ids, uint64_t count, float** out_positions, uint32_t** out_ids,
    uint64_t* out_count)
{
    ANN(visual);
    ANN(chain);
    ANN(out_positions);
    ANN(out_ids);
    ANN(out_count);
    *out_positions = NULL;
    *out_ids = NULL;
    *out_count = 0;
    DvzCoordTessFill fill = {0};
    if (!_coord_tessellate_triangles(visual, chain, positions, count, NULL, count / 3, &fill))
        return false;
    // Not drawn above the budget: the query draws nothing either.
    if (fill.budget_exceeded || fill.index_count == 0)
    {
        _coord_tess_fill_free(&fill);
        return true;
    }
    float* pos = (float*)dvz_calloc(fill.index_count * 3, sizeof(float));
    uint32_t* id = (uint32_t*)dvz_calloc(fill.index_count, sizeof(uint32_t));
    if (pos == NULL || id == NULL)
    {
        dvz_free(pos);
        dvz_free(id);
        _coord_tess_fill_free(&fill);
        return false;
    }
    // De-index the derived triangles; each keeps the id of its source triangle.
    for (uint64_t k = 0; k < fill.index_count; k++)
    {
        const uint32_t v = fill.index[k];
        memcpy(&pos[3 * k], &fill.position[3 * v], 3 * sizeof(float));
        id[k] = ids[3 * (uint64_t)fill.src_tri[v]];
    }
    *out_positions = pos;
    *out_ids = id;
    *out_count = fill.index_count;
    _coord_tess_fill_free(&fill);
    return true;
}
