/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

/*************************************************************************************************/
/*  Includes                                                                                    */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdint.h>

#include "_alloc.h"
#include "_compat.h"
#include "_visual_internal.h"
#include "core/scene_notify_internal.h"
#include "marker/stock_internal.h"


/*************************************************************************************************/
/*  Constants                                                                                   */
/*************************************************************************************************/

#define STOCK_SYMBOL_ATTRS 7
#define STOCK_SYMBOL_QUAD  6


/*************************************************************************************************/
/*  Helpers                                                                                     */
/*************************************************************************************************/

/** Check the vertices of one outline as the shader will read them.
 * @param s style with a known topology
 * @return whether the count matches the topology and no drawn segment is degenerate
 */
static bool _symbol_outline_valid(const DvzStockSymbolStyleV1* s)
{
    const uint32_t n = s->vertex_count;
    const bool closed = s->topology == DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED;
    const bool pairs = s->topology == DVZ_STOCK_SYMBOL_TOPOLOGY_V1_SEGMENTS;
    if (s->topology == DVZ_STOCK_SYMBOL_TOPOLOGY_V1_DISC)
        return n == 0;
    const bool area = closed || s->topology == DVZ_STOCK_SYMBOL_TOPOLOGY_V1_OPEN_POLYGON;
    if (n < (area ? 3u : 2u) || n > DVZ_STOCK_SYMBOL_VERTICES || (pairs && n % 2 != 0))
        return false;
    for (uint32_t i = 0; i < 2 * n; i++)
        if (!isfinite(s->vertices[i]) || fabs(s->vertices[i]) > 1)
            return false;
    for (uint32_t i = 0; i < (closed ? n : n - 1); i += pairs ? 2 : 1)
    {
        const double* a = &s->vertices[2 * i];
        const double* b = &s->vertices[2 * ((i + 1) % n)];
        if ((float)a[0] == (float)b[0] && (float)a[1] == (float)b[1])
            return false;
    }
    return true;
}



/** Check one complete style.
 * @param s readable style
 * @return whether the style is supported
 */
static bool _symbol_style_valid(const DvzStockSymbolStyleV1* s)
{
    const double w = s->stroke_width_px;
    return s->struct_size == sizeof(*s) && s->abi_version == 1 &&
           s->topology <= DVZ_STOCK_SYMBOL_TOPOLOGY_V1_OPEN_POLYGON &&
           s->join <= DVZ_STOCK_SYMBOL_JOIN_V1_BEVEL && s->cap <= DVZ_STOCK_SYMBOL_CAP_V1_ROUND &&
           s->split <= DVZ_STOCK_SYMBOL_SPLIT_V1_BOTTOM &&
           (s->split == DVZ_STOCK_SYMBOL_SPLIT_V1_NONE ||
            s->topology == DVZ_STOCK_SYMBOL_TOPOLOGY_V1_DISC) &&
           isfinite(w) && w >= 0 && w <= FLT_MAX && (w == 0 || (float)w * .5f >= FLT_MIN) &&
           _symbol_outline_valid(s);
}



/** Fill the six identical vertex-rate rows read by the quad corners.
 * @param s validated style
 * @param words output of STOCK_SYMBOL_QUAD rows
 */
static void _symbol_rows(const DvzStockSymbolStyleV1* s, uint32_t* words)
{
    uint32_t row[DVZ_STOCK_SYMBOL_ROW_WORDS] = {0};
    row[0] = s->topology | s->join << 4 | s->cap << 8 | s->split << 12 | s->vertex_count << 16;
    for (uint32_t k = 0; k < 4; k++)
        row[1] |= (uint32_t)s->alternate_rgba8[k] << (8 * k);
    for (uint32_t i = 0; i < 2 * s->vertex_count; i++)
    {
        const float value = (float)s->vertices[i];
        dvz_memcpy(&row[2 + i], sizeof(row[0]), &value, sizeof(value));
    }
    for (uint32_t k = 0; k < STOCK_SYMBOL_QUAD; k++)
        dvz_memcpy(words + k * DVZ_STOCK_SYMBOL_ROW_WORDS, sizeof(row), row, sizeof(row));
}


/*************************************************************************************************/
/*  Functions                                                                                   */
/*************************************************************************************************/

/** Initialize a complete style header and canonical defaults.
 * @return undivided disc without stroke
 */
DvzStockSymbolStyleV1 dvz_stock_symbol_style_v1(void)
{
    DvzStockSymbolStyleV1 s = {0};
    s.struct_size = sizeof(s);
    s.abi_version = 1;
    return s;
}



/** Initialize an empty descriptor.
 * @return descriptor with versioned headers
 */
DvzStockSymbolDescV1 dvz_stock_symbol_desc_v1(void)
{
    DvzStockSymbolDescV1 d = {0};
    d.struct_size = sizeof(d);
    d.abi_version = 1;
    d.style = dvz_stock_symbol_style_v1();
    return d;
}



/** Validate all headers and spans before traversing any payload.
 * @param d readable descriptor
 * @return DVZ_OK for a complete supported batch
 */
DvzResult dvz_stock_symbol_validate_v1(const DvzStockSymbolDescV1* d)
{
    if (!_stock_range(d, sizeof(uint32_t), _Alignof(DvzStockSymbolDescV1)) ||
        d->struct_size != sizeof(*d) ||
        !_stock_range(d, sizeof(*d), _Alignof(DvzStockSymbolDescV1)))
        return DVZ_ERROR;
    const uint64_t n = d->item_count;
    if (d->abi_version != 1 || d->flags || !n || n > DVZ_STOCK_SYMBOL_MAX_ITEMS ||
        !_symbol_style_valid(&d->style))
        return DVZ_ERROR;
    const double w = d->style.stroke_width_px;
    if (!_stock_span(d->positions.data, d->positions.byte_size, 16 * n, _Alignof(double)) ||
        !_stock_span(
            d->nominal_sizes_px.data, d->nominal_sizes_px.byte_size, 8 * n, _Alignof(double)) ||
        !_stock_span(d->angles_rad.data, d->angles_rad.byte_size, 8 * n, _Alignof(double)) ||
        !_stock_span(d->face_rgba8.data, d->face_rgba8.byte_size, 4 * n, 1) ||
        !_stock_span(d->edge_rgba8.data, d->edge_rgba8.byte_size, w > 0 ? 4 * n : 0, 1))
        return DVZ_ERROR;
    for (uint32_t i = 0; i < n; i++)
    {
        const double size = d->nominal_sizes_px.data[i];
        if (!isfinite(d->positions.data[2 * i]) || !isfinite(d->positions.data[2 * i + 1]) ||
            fabs(d->positions.data[2 * i] - d->positions.data[0]) > FLT_MAX ||
            fabs(d->positions.data[2 * i + 1] - d->positions.data[1]) > FLT_MAX ||
            !isfinite(d->angles_rad.data[i]) || !isfinite(size) || size < 0 ||
            2 * size + 2 * w + 2 > sqrt((double)FLT_MAX) / 16)
            return DVZ_ERROR;
    }
    return DVZ_OK;
}



/** Pack validated inputs into preallocated storage. No operation here can fail.
 * @param owned destination batch
 * @param attrs ordered symbol buffers
 * @param d validated descriptor
 */
static void
_symbol_pack(DvzStockMarkerOwned* owned, DvzStockMarkerAttr* attrs, const DvzStockSymbolDescV1* d)
{
    const uint32_t n = d->item_count;
    owned->max_size_px = 0;
    dvz_memcpy(owned->snapshot, d->positions.byte_size, d->positions.data, d->positions.byte_size);
    owned->symbol = true;
    owned->desc.item_count = n;
    owned->desc.positions.data = owned->snapshot;
    owned->desc.positions.byte_size = d->positions.byte_size;
    owned->desc.style.stroke_width_px = d->style.stroke_width_px;

    float* positions = attrs[0].data;
    float* sizes = attrs[2].data;
    float* widths = attrs[3].data;
    float* angles = attrs[6].data;
    for (uint32_t k = 0; k < 2; k++)
    {
        owned->origin[k] = d->positions.data[k];
        for (uint32_t i = 0; i < n; i++)
        {
            const double p = d->positions.data[2 * i + k] - owned->origin[k];
            positions[3 * i + k] = (float)p;
        }
    }
    for (uint32_t i = 0; i < n; i++)
    {
        sizes[i] = (float)d->nominal_sizes_px.data[i];
        widths[i] = (float)d->style.stroke_width_px;
        angles[i] = (float)remainder(d->angles_rad.data[i], 6.283185307179586);
        owned->max_size_px = fmax(owned->max_size_px, d->nominal_sizes_px.data[i]);
    }
    const uint64_t color_bytes = 4 * (uint64_t)n;
    dvz_memcpy(attrs[1].data, color_bytes, d->face_rgba8.data, color_bytes);
    if (d->edge_rgba8.data)
        dvz_memcpy(attrs[5].data, color_bytes, d->edge_rgba8.data, color_bytes);
    else
        dvz_memset(attrs[5].data, color_bytes, 0, color_bytes);
    _symbol_rows(&d->style, attrs[4].data);
}



/** Replace one whole batch without exposing partial writes to validation or emission.
 * @param visual retained stock symbol
 * @param d stable inputs
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DvzResult dvz_stock_symbol_update_v1(DvzVisual* visual, const DvzStockSymbolDescV1* d)
{
    if (!visual || visual->type != DVZ_VISUAL_TYPE_STOCK_MARKER ||
        visual->attr_count != STOCK_SYMBOL_ATTRS || !visual->family_state ||
        !_scene_visual_mutation_allowed(visual->scene, "update stock symbol"))
        return DVZ_ERROR;
    DvzStockMarkerOwned* owned = _visual_family_state(visual)->stock_marker;
    if (!owned || !owned->symbol || dvz_stock_symbol_validate_v1(d) != DVZ_OK ||
        d->item_count != owned->desc.item_count)
        return DVZ_ERROR;
    DvzStockMarkerAttr attrs[STOCK_SYMBOL_ATTRS] = {0};
    for (uint32_t k = 0; k < STOCK_SYMBOL_ATTRS; k++)
        attrs[k].data = visual->attrs[k].data;
    _symbol_pack(owned, attrs, d);
    for (uint32_t k = 0; k < STOCK_SYMBOL_ATTRS; k++)
    {
        DvzVisualAttr* attr = &visual->attrs[k];
        attr->dirty_first_item = 0;
        attr->dirty_item_count = attr->item_count;
        attr->version++;
    }
    _scene_notify_visual_changed(visual);
    return DVZ_OK;
}



/** Copy one symbol batch before taking a lifetime scene slot.
 * @param scene live scene owner
 * @param d readable stable input
 * @param out writable output disjoint from all input and scene storage
 * @return DVZ_OK with one owned visual, otherwise DVZ_ERROR
 */
DvzResult dvz_stock_symbol_v1(DvzScene* scene, const DvzStockSymbolDescV1* d, DvzVisual** out)
{
    if (!_stock_output_header(out, scene, d, sizeof(*d), _Alignof(DvzStockSymbolDescV1)))
        return DVZ_ERROR;
    const void* inputs[] = {
        d->positions.data, d->nominal_sizes_px.data, d->angles_rad.data, d->face_rgba8.data,
        d->edge_rgba8.data};
    const uint64_t lengths[] = {
        d->positions.byte_size, d->nominal_sizes_px.byte_size, d->angles_rad.byte_size,
        d->face_rgba8.byte_size, d->edge_rgba8.byte_size};
    if (!_stock_output_clear(out, inputs, lengths, 5))
        return DVZ_ERROR;
    if (!scene || !_scene_visual_mutation_allowed(scene, "construct stock symbol") ||
        scene->visual_count >= DVZ_SCENE_MAX_VISUALS || dvz_stock_symbol_validate_v1(d) != DVZ_OK)
        return DVZ_ERROR;
    const uint32_t n = d->item_count;
    const uint64_t limit = scene->caps.max_buffer_size;
    DvzStockMarkerAttr attrs[STOCK_SYMBOL_ATTRS] = {
        {"position", NULL, 12, n},
        {"color", NULL, 4, n},
        {"size", NULL, 4, n},
        {"line_width", NULL, 4, n},
        {"shape", NULL, 4, STOCK_SYMBOL_QUAD * DVZ_STOCK_SYMBOL_ROW_WORDS},
        {"edge_rgba8", NULL, 4, n},
        {"angle", NULL, 4, n},
    };
    DvzStockMarkerOwned* owned = dvz_calloc(1, sizeof(*owned));
    if (!owned)
        return DVZ_ERROR;
    owned->snapshot = dvz_calloc(n, 2 * sizeof(double));
    if (!owned->snapshot)
        goto fail;
    for (uint32_t k = 0; k < STOCK_SYMBOL_ATTRS; k++)
    {
        if (limit && (uint64_t)attrs[k].item_count * attrs[k].item_size > limit)
            goto fail;
        attrs[k].data = dvz_calloc(attrs[k].item_count, attrs[k].item_size);
        if (!attrs[k].data)
            goto fail;
    }
    _symbol_pack(owned, attrs, d);
    *out = _stock_marker_publish(scene, owned, attrs, STOCK_SYMBOL_ATTRS);
    if (*out)
        return DVZ_OK;
fail:
    for (uint32_t k = 0; k < STOCK_SYMBOL_ATTRS; k++)
        dvz_free(attrs[k].data);
    dvz_free(owned->snapshot);
    dvz_free(owned);
    return DVZ_ERROR;
}
