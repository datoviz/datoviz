/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

/*************************************************************************************************/
/*  Includes                                                                                    */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_compat.h"
#include "_visual_internal.h"
#include "core/scene_notify_internal.h"
#include "marker/stock_internal.h"


/*************************************************************************************************/
/*  Functions                                                                                   */
/*************************************************************************************************/

/** Check a bounded aligned address range without dereferencing it.
 * @param p address
 * @param bytes accessible byte count required by the caller contract
 * @param alignment required natural alignment
 * @return whether the range arithmetic is valid
 */
bool _stock_range(const void* p, uint64_t bytes, size_t alignment)
{
    return p && bytes && bytes <= SIZE_MAX && (uintptr_t)p % alignment == 0 &&
           bytes <= UINTPTR_MAX - (uintptr_t)p;
}



/** Check a span before payload traversal.
 * @param p address
 * @param bytes declared bytes
 * @param expected exact required length
 * @param alignment element alignment
 * @return whether the span has the required representation
 */
bool _stock_span(const void* p, uint64_t bytes, uint64_t expected, size_t alignment)
{
    return expected ? bytes == expected && _stock_range(p, bytes, alignment) : !p && !bytes;
}



/** Initialize a complete style header and canonical defaults.
 * @return DISC with source offset and enabled AA
 */
DvzStockMarkerStyleV1 dvz_stock_marker_style_v1(void)
{
    DvzStockMarkerStyleV1 s = {0};
    s.struct_size = sizeof(s);
    s.abi_version = 1;
    s.profile = DVZ_STOCK_MARKER_PROFILE_V1_DISC;
    s.origin = DVZ_STOCK_MARKER_ORIGIN_V1_SOURCE_OFFSET;
    s.antialiased = 1;
    return s;
}



/** Initialize an empty descriptor.
 * @return descriptor with versioned headers and unit adapter scale
 */
DvzStockMarkerDescV1 dvz_stock_marker_desc_v1(void)
{
    DvzStockMarkerDescV1 d = {0};
    d.struct_size = sizeof(d);
    d.abi_version = 1;
    d.style = dvz_stock_marker_style_v1();
    d.canvas_to_logical_scale = 1;
    return d;
}



/** Validate all headers and spans before traversing any payload.
 * @param d readable descriptor
 * @return DVZ_OK for a complete supported profile
 */
DvzResult dvz_stock_marker_validate_v1(const DvzStockMarkerDescV1* d)
{
    if (!_stock_range(d, sizeof(uint32_t), _Alignof(DvzStockMarkerDescV1)) ||
        d->struct_size != sizeof(*d) ||
        !_stock_range(d, sizeof(*d), _Alignof(DvzStockMarkerDescV1)))
        return DVZ_ERROR;
    const DvzStockMarkerStyleV1* s = &d->style;
    const uint64_t n = d->item_count;
    const bool face = d->face_rgba8.data != NULL;
    const bool edge = d->edge_rgba8.data != NULL;
    if (d->abi_version != 1 || d->flags || d->reserved[0] || d->reserved[1] || d->reserved[2] ||
        s->struct_size != sizeof(*s) || s->abi_version != 1 || s->reserved[0] || s->reserved[1] ||
        s->antialiased != 1 || s->origin != DVZ_STOCK_MARKER_ORIGIN_V1_SOURCE_OFFSET ||
        s->profile < DVZ_STOCK_MARKER_PROFILE_V1_DISC ||
        s->profile > DVZ_STOCK_MARKER_PROFILE_V1_TRIANGLE_MITER || s->quarter_turns > 3 ||
        (s->profile <= 2 && s->quarter_turns) || !n || n > DVZ_STOCK_MARKER_MAX_ITEMS ||
        n > d->source_count || d->revision > INT64_MAX || !isfinite(d->canvas_to_logical_scale) ||
        d->canvas_to_logical_scale <= 0 || !isfinite(s->stroke_width_px) ||
        s->stroke_width_px < 0 || edge != (s->stroke_width_px > 0) ||
        (s->profile == DVZ_STOCK_MARKER_PROFILE_V1_OPEN_PLUS ? face || !edge : !face) ||
        !_stock_span(d->positions.data, d->positions.byte_size, 16 * n, _Alignof(double)) ||
        !_stock_span(
            d->source_indices.data, d->source_indices.byte_size, 4 * n, _Alignof(uint32_t)) ||
        !_stock_span(
            d->nominal_sizes_px.data, d->nominal_sizes_px.byte_size, 8 * n, _Alignof(double)) ||
        !_stock_span(d->face_rgba8.data, d->face_rgba8.byte_size, face ? 4 * n : 0, 1) ||
        !_stock_span(d->edge_rgba8.data, d->edge_rgba8.byte_size, edge ? 4 * n : 0, 1))
        return DVZ_ERROR;
    double w = s->stroke_width_px * d->canvas_to_logical_scale;
    if (!isfinite(w) || w > FLT_MAX || (edge && (float)(w * .5) < FLT_MIN))
        return DVZ_ERROR;
    for (uint32_t i = 0; i < n; i++)
    {
        double z = d->nominal_sizes_px.data[i] * d->canvas_to_logical_scale;
        if (!isfinite(d->positions.data[2 * i]) || !isfinite(d->positions.data[2 * i + 1]) ||
            !isfinite(z) || z <= 0 || z > FLT_MAX || (float)(z * .5) < FLT_MIN ||
            z * .5 + 2 * w + 2 > sqrt((double)FLT_MAX) / 16 ||
            !isfinite(d->nominal_sizes_px.data[i]) ||
            d->source_indices.data[i] >= d->source_count ||
            (i && d->source_indices.data[i - 1] >= d->source_indices.data[i]))
            return DVZ_ERROR;
        float radius = (float)(z * .5), half_width = (float)(w * .5);
        if (edge && s->profile != DVZ_STOCK_MARKER_PROFILE_V1_OPEN_PLUS &&
            (radius + half_width == fabsf(radius - half_width)))
            return DVZ_ERROR;
    }
    return DVZ_OK;
}



/** Determine whether two already bounded byte ranges overlap.
 * @param a first address
 * @param an first size
 * @param b second address
 * @param bn second size
 * @return whether any byte is shared
 */
static bool _stock_overlap(const void* a, uint64_t an, const void* b, uint64_t bn)
{
    return an && bn && (uintptr_t)a < (uintptr_t)b + bn && (uintptr_t)b < (uintptr_t)a + an;
}



/** Check an output against the scene and a versioned descriptor before reading the descriptor.
 * @param out output candidate, cleared here only when it is valid and the descriptor is NULL
 * @param scene scene owner, or NULL
 * @param desc descriptor whose first member is its uint32_t struct_size, or NULL
 * @param desc_size complete descriptor size of this version
 * @param alignment descriptor alignment
 * @return whether the complete descriptor may be read
 */
bool _stock_output_header(
    DvzVisual** out, const DvzScene* scene, const void* desc, uint32_t desc_size, size_t alignment)
{
    if (!_stock_range(out, sizeof(*out), _Alignof(DvzVisual*)) ||
        (scene && _stock_overlap(out, sizeof(*out), scene, sizeof(*scene))) ||
        (desc && _stock_overlap(out, sizeof(*out), desc, desc_size)))
        return false;
    if (desc == NULL)
    {
        *out = NULL;
        return false;
    }
    return _stock_range(desc, sizeof(uint32_t), alignment) &&
           *(const uint32_t*)desc == desc_size && _stock_range(desc, desc_size, alignment);
}



/** Clear an output once it is known to be disjoint from every declared input span.
 * @param out output accepted by _stock_output_header()
 * @param inputs span addresses
 * @param lengths declared span sizes in bytes
 * @param count span count
 * @return whether every span is bounded and disjoint; the output is written only in that case
 */
bool _stock_output_clear(
    DvzVisual** out, const void* const* inputs, const uint64_t* lengths, uint32_t count)
{
    for (uint32_t k = 0; k < count; k++)
        if ((lengths[k] && !_stock_range(inputs[k], lengths[k], 1)) ||
            _stock_overlap(out, sizeof(*out), inputs[k], lengths[k]))
            return false;
    *out = NULL;
    return true;
}



/** Give one fully allocated batch its scene slot and transfer its storage.
 * @param scene live scene owner
 * @param owned batch source, owned by the visual on success
 * @param attrs retained attributes, whose data is owned by the visual on success
 * @param count attribute count, at most DVZ_SCENE_MAX_ITEM_ATTRS
 * @return the visual, or NULL without any ownership transfer
 */
DvzVisual* _stock_marker_publish(
    DvzScene* scene, DvzStockMarkerOwned* owned, const DvzStockMarkerAttr* attrs, uint32_t count)
{
    DvzVisual* v = _scene_alloc_visual(scene, DVZ_VISUAL_TYPE_STOCK_MARKER, 0);
    if (!v)
        return NULL;
    _visual_family_state(v)->stock_marker = owned;
    _visual_family_state(v)->topology = DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    v->alpha_mode = DVZ_ALPHA_BLENDED;
    v->depth_test_enabled = false;
    v->paint = true;
    // All fallible allocation precedes the public scene identity assignment.
    for (uint32_t k = 0; k < count; k++)
    {
        DvzVisualAttr* a = &v->attrs[v->attr_count++];
        dvz_strlcpy(a->name, attrs[k].name, sizeof(a->name));
        a->data = attrs[k].data;
        a->item_size = attrs[k].item_size;
        a->item_count = a->dirty_item_count = attrs[k].item_count;
        a->version = 1;
        a->source = DVZ_VISUAL_ATTR_SOURCE_PER_ITEM;
    }
    _scene_notify_visual_changed(v);
    return v;
}



/** Copy one immutable batch before taking a lifetime scene slot.
 * @param scene live scene owner
 * @param d readable stable input
 * @param out writable aligned output disjoint from all input and scene storage
 * @return DVZ_OK with one owned visual, otherwise DVZ_ERROR
 */
DvzResult dvz_stock_marker_v1(DvzScene* scene, const DvzStockMarkerDescV1* d, DvzVisual** out)
{
    if (!_stock_output_header(out, scene, d, sizeof(*d), _Alignof(DvzStockMarkerDescV1)))
        return DVZ_ERROR;
    const void* inputs[] = {
        d->positions.data, d->source_indices.data, d->nominal_sizes_px.data, d->face_rgba8.data,
        d->edge_rgba8.data};
    uint64_t lengths[] = {
        d->positions.byte_size, d->source_indices.byte_size, d->nominal_sizes_px.byte_size,
        d->face_rgba8.byte_size, d->edge_rgba8.byte_size};
    if (!_stock_output_clear(out, inputs, lengths, 5))
        return DVZ_ERROR;
    if (!scene || !_scene_visual_mutation_allowed(scene, "construct stock marker") ||
        scene->visual_count >= DVZ_SCENE_MAX_VISUALS)
        return DVZ_ERROR;
    if (dvz_stock_marker_validate_v1(d) != DVZ_OK)
        return DVZ_ERROR;
    const uint32_t n = d->item_count;
    DvzStockMarkerOwned* owned = dvz_calloc(1, sizeof(*owned));
    void* arrays[6] = {0};
    const uint32_t sizes[] = {12, 4, 4, 4, 4, 4};
    const char* names[] = {"position", "color", "size", "line_width", "shape", "edge_rgba8"};
    if (!owned)
        return DVZ_ERROR;
    uint64_t bytes = 0;
    for (uint32_t k = 0; k < 5; k++)
        bytes += lengths[k];
    owned->snapshot = dvz_calloc(1, (size_t)bytes);
    if (!owned->snapshot)
        goto fail;
    // Copy source binary64 values first; the descriptor's pointers only reference owned storage.
    uint8_t* cursor = owned->snapshot;
    owned->desc = *d;
    owned->desc.positions.data = (const double*)cursor;
    dvz_memcpy(cursor, bytes, inputs[0], lengths[0]);
    cursor += lengths[0];
    owned->desc.nominal_sizes_px.data = (const double*)cursor;
    dvz_memcpy(cursor, lengths[2], inputs[2], lengths[2]);
    cursor += lengths[2];
    owned->desc.source_indices.data = (const uint32_t*)cursor;
    dvz_memcpy(cursor, lengths[1], inputs[1], lengths[1]);
    cursor += lengths[1];
    owned->desc.face_rgba8.data = lengths[3] ? cursor : NULL;
    if (lengths[3])
    {
        dvz_memcpy(cursor, lengths[3], inputs[3], lengths[3]);
        cursor += lengths[3];
    }
    owned->desc.edge_rgba8.data = lengths[4] ? cursor : NULL;
    if (lengths[4])
        dvz_memcpy(cursor, lengths[4], inputs[4], lengths[4]);
    owned->desc.style.stroke_width_px =
        d->style.stroke_width_px == 0 ? 0 : d->style.stroke_width_px;
    owned->origin[0] = d->positions.data[0];
    owned->origin[1] = d->positions.data[1];
    for (uint32_t k = 0; k < 6; k++)
    {
        if (scene->caps.max_buffer_size && (uint64_t)n * sizes[k] > scene->caps.max_buffer_size)
            goto fail;
        arrays[k] = dvz_calloc(n, sizes[k]);
        if (!arrays[k])
            goto fail;
    }
    for (uint32_t i = 0; i < n; i++)
    {
        for (uint32_t k = 0; k < 2; k++)
        {
            double p = d->positions.data[2 * i + k] - owned->origin[k];
            if (!isfinite(p) || fabs(p) > FLT_MAX)
                goto fail;
            ((float*)arrays[0])[3 * i + k] = (float)p;
        }
        if (lengths[3])
            dvz_memcpy((uint8_t*)arrays[1] + 4 * i, 4, (const uint8_t*)inputs[3] + 4 * i, 4);
        ((float*)arrays[2])[i] = (float)(d->nominal_sizes_px.data[i] * d->canvas_to_logical_scale);
        ((float*)arrays[3])[i] = (float)(d->style.stroke_width_px * d->canvas_to_logical_scale);
        ((uint32_t*)arrays[4])[i] = d->style.profile | (d->style.quarter_turns << 8);
        if (lengths[4])
            dvz_memcpy((uint8_t*)arrays[5] + 4 * i, 4, (const uint8_t*)inputs[4] + 4 * i, 4);
    }
    DvzStockMarkerAttr attrs[6] = {0};
    for (uint32_t k = 0; k < 6; k++)
        attrs[k] = (DvzStockMarkerAttr){names[k], arrays[k], sizes[k], n};
    DvzVisual* v = _stock_marker_publish(scene, owned, attrs, 6);
    if (!v)
        goto fail;
    *out = v;
    return DVZ_OK;
fail:
    for (uint32_t k = 0; k < 6; k++)
        dvz_free(arrays[k]);
    dvz_free(owned->snapshot);
    dvz_free(owned);
    return DVZ_ERROR;
}



/** Release the private source snapshot exactly once.
 * @param visual owning stock visual
 */
void _stock_marker_reset(DvzVisual* visual)
{
    DvzStockMarkerOwned* o = _visual_family_state(visual)->stock_marker;
    if (o)
    {
        dvz_free(o->snapshot);
        dvz_free(o);
    }
    _visual_family_state(visual)->stock_marker = NULL;
}



/** Seal every stock attribute and render style.
 * @param visual visual under consideration
 * @return true for this family
 */
bool _stock_marker_sealed(const DvzVisual* visual) { return visual != NULL; }



/** Return the retained binary64 source origin.
 * @param visual stock visual
 * @return two coordinates
 */
const double* _stock_marker_origin(const DvzVisual* visual)
{
    const DvzStockMarkerOwned* o = _visual_family_state(visual)->stock_marker;
    return o ? o->origin : NULL;
}
