/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Marker query policy                                                                          */
/*************************************************************************************************/

/*
 * Ordinary markers (built-in, atlas and framed MSDF symbols), V1 stock markers and stock symbol
 * batches share one item query region: a disc around each visible row, drawn by the GPU with the
 * row identity. The disc ignores rotation, holes and outlines. An ordinary marker keeps its
 * original square footprint until dvz_marker_set_pick_radius() is called.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "../../query/internal.h"
#include "_assertions.h"
#include "_visual_internal.h"
#include "core/panel_layout_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "marker/stock_internal.h"
#include "query_point_like.h"
#include "registry/registry.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

/* Far beyond any viewport, and small enough for the shader to square without overflow. */
#define MARKER_QUERY_MAX_RADIUS_PX 1e8



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

/* Colors that make a row visible. Any positive alpha among them makes its disc answer. */
typedef struct MarkerQueryPaint
{
    const DvzColor* faces; /* per-row fill, NULL when the batch does not fill */
    const DvzColor* edges; /* per-row stroke, NULL when the batch has none */
    bool uniform;          /* a color shared by the batch paints every row */
} MarkerQueryPaint;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether a visual draws the circular query region.
 *
 * @param visual ordinary or stock marker visual
 * @return whether dvz_marker_set_pick_radius() configured the visual
 */
static bool _marker_query_circular(const DvzVisual* visual)
{
    ANN(visual);
    return visual->family_state != NULL && _visual_family_state(visual)->marker_pick.enabled;
}



/**
 * Return the retained RGBA8 rows of one attribute.
 *
 * @param visual the visual
 * @param name attribute name
 * @param count required row count
 * @return the rows, or NULL when the attribute does not cover every row
 */
static const DvzColor*
_marker_query_colors(const DvzVisual* visual, const char* name, uint32_t count)
{
    const DvzVisualAttr* attr = NULL;
    if (!_dvz_scene_query_dense_attr(visual, name, sizeof(DvzColor), &attr) ||
        attr->item_count < count)
        return NULL;
    return (const DvzColor*)attr->data;
}



/**
 * Resolve the colors an ordinary marker paints with.
 *
 * @param visual ordinary marker visual
 * @param count row count
 * @return the paint sources
 */
static MarkerQueryPaint _marker_query_paint(const DvzVisual* visual, uint32_t count)
{
    const DvzVisualFamilyState* state = _visual_family_state(visual);
    if (visual->type == DVZ_VISUAL_TYPE_POINT)
        return (MarkerQueryPaint){.faces = _marker_query_colors(visual, "color", count)};
    const DvzPointStyleDesc* style = &visual->material.point_style;
    const bool atlas = state->symbol_source_kind != DVZ_SYMBOL_SOURCE_NONE &&
                       state->symbol_source_kind != DVZ_SYMBOL_SOURCE_BUILTIN;
    // Atlas symbols always fill with the item color; only framed outlines add a uniform edge.
    const bool filled = atlas || style->aspect != DVZ_SHAPE_ASPECT_STROKE;
    const bool stroked = atlas
                             ? state->marker_framed && style->aspect == DVZ_SHAPE_ASPECT_OUTLINE &&
                                   style->stroke_width_px > 0 &&
                                   (style->flags & DVZ_MARKER_STYLE_FLAGS_EDGE_FROM_FACE) == 0
                             : style->aspect != DVZ_SHAPE_ASPECT_FILLED;
    return (MarkerQueryPaint){
        .faces = filled ? _marker_query_colors(visual, "color", count) : NULL,
        .uniform = stroked && style->edge_color.a > 0,
    };
}



/**
 * Resolve the colors a stock batch paints with.
 *
 * @param visual stock marker or stock symbol batch
 * @param count row count
 * @return the paint sources
 */
static MarkerQueryPaint _stock_query_paint(const DvzVisual* visual, uint32_t count)
{
    MarkerQueryPaint paint = {0};
    const DvzStockMarkerOwned* owned = _visual_family_state(visual)->stock_marker;
    if (owned == NULL)
        return paint;
    if (owned->desc.style.stroke_width_px > 0)
        paint.edges = _marker_query_colors(visual, "edge_rgba8", count);
    if (owned->symbol)
    {
        // The shared outline row tells whether the symbol has an area, and its split color.
        const DvzVisualAttr* shape = NULL;
        if (!_dvz_scene_query_dense_attr(visual, "shape", sizeof(uint32_t), &shape) ||
            shape->item_count < DVZ_STOCK_SYMBOL_ROW_WORDS)
            return paint;
        const uint32_t* words = (const uint32_t*)shape->data;
        const uint32_t topology = words[0] & 15u;
        const uint32_t split = (words[0] >> 12) & 15u;
        if (topology == DVZ_STOCK_SYMBOL_TOPOLOGY_V1_OPEN ||
            topology == DVZ_STOCK_SYMBOL_TOPOLOGY_V1_SEGMENTS)
            return paint;
        paint.uniform = split != DVZ_STOCK_SYMBOL_SPLIT_V1_NONE && (words[1] >> 24) > 0;
    }
    paint.faces = _marker_query_colors(visual, "color", count);
    return paint;
}



/**
 * Resolve the query discs of a marker or stock batch.
 *
 * The query target has logical pixels, so display density plays no part in the radius. A row is
 * absent when it has no positive drawn diameter, no visible color, or a hiding item state; the
 * minimum radius never revives it.
 *
 * @param ctx build context
 * @param sizes retained diameters
 * @param count row count
 * @param out_sizes disc diameters in query target pixels
 * @param out_rows row identities whose alpha is resolved
 */
static void _marker_query_discs(
    const DvzSceneQueryBuildContext* ctx, const float* sizes, uint32_t count, float* out_sizes,
    DvzSceneQueryIdPayload* out_rows)
{
    ANN(ctx);
    ANN(sizes);
    ANN(out_sizes);
    ANN(out_rows);
    const DvzVisual* visual = ctx->visual;
    const DvzMarkerPickState* region = &_visual_family_state(visual)->marker_pick;
    const double user_scale = _scene_scale_or_one(ctx->figure->user_scale);
    const bool has_state = _scene_query_has_item_state(visual);
    const MarkerQueryPaint paint = visual->type == DVZ_VISUAL_TYPE_STOCK_MARKER
                                       ? _stock_query_paint(visual, count)
                                       : _marker_query_paint(visual, count);
    for (uint32_t i = 0; i < count; i++)
    {
        const double drawn =
            (double)sizes[i] * (has_state ? _scene_query_item_state_scale(visual, i) : 1.0f);
        const bool visible = paint.uniform || (paint.faces != NULL && paint.faces[i].a > 0) ||
                             (paint.edges != NULL && paint.edges[i].a > 0);
        out_sizes[i] = 0;
        out_rows[i].alpha = 0;
        if (!isfinite(drawn) || drawn <= 0 || !visible ||
            (has_state && !(_scene_query_item_state_alpha(visual, i) > 0)))
            continue;
        const double radius =
            fmax(0.5 * drawn * region->diameter_scale * user_scale, region->min_radius_px);
        out_sizes[i] = (float)(2 * fmin(radius, MARKER_QUERY_MAX_RADIUS_PX));
        out_rows[i].alpha = 1;
    }
}



/**
 * Return whether a marker visual can answer one query request.
 *
 * @param panel the panel
 * @param visual the visual
 * @param request query request
 * @return true when the family should try the request
 */
static bool _marker_query_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    ANN(panel);
    return _dvz_scene_query_item_target_eligible(visual, request, DVZ_VISUAL_TYPE_MARKER);
}



/**
 * Return whether a stock batch can answer one query request.
 *
 * @param panel the panel
 * @param visual the visual
 * @param request query request
 * @return true when the family should try the request
 */
static bool _stock_query_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    ANN(panel);
    return _marker_query_circular(visual) &&
           _dvz_scene_query_item_target_eligible(visual, request, DVZ_VISUAL_TYPE_STOCK_MARKER);
}



/**
 * Return whether the ordered paint pass can draw the rows of one marker attachment.
 *
 * @param panel the panel
 * @param attach marker or stock marker attachment
 * @return whether the region is configured and the family accepts the attachment
 */
static bool _marker_query_paint_items(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    ANN(panel);
    ANN(attach);
    const DvzVisual* visual = attach->visual;
    if (visual == NULL || !_marker_query_circular(visual))
        return false;
    return visual->ops == NULL || visual->ops->validate_attach == NULL ||
           visual->ops->validate_attach(panel, attach);
}



/**
 * Build the circular r32uint item query plan of a marker or stock batch.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
bool _scene_query_build_discs(const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    const DvzScenePointLikeQueryDesc desc = {
        .label = "marker",
        .plan_id = "figure.query.marker",
        .metadata_visual_type = DVZ_VISUAL_TYPE_MARKER,
        .desc_kind = DVZ_SCENE_VISUAL_DESC_MARKER,
        .point_like_kind = DVZ_SCENE_POINT_LIKE_MARKER,
        .prepare = _marker_query_discs,
    };
    return _scene_query_point_like_build(ctx, &desc, out_plan);
}



/**
 * Build a marker-family r32uint item query plan.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
static bool _marker_query_build(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    ANN(ctx);
    if (_marker_query_circular(ctx->visual))
        return _scene_query_build_discs(ctx, out_plan);
    DvzScenePointLikeQueryDesc desc = {
        .label = "marker",
        .plan_id = "figure.query.marker",
        .metadata_visual_type = DVZ_VISUAL_TYPE_PIXEL,
        .point_like_kind = DVZ_SCENE_POINT_LIKE_PIXEL,
    };
    desc.desc_kind = _scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_PIXEL);
    return _scene_query_point_like_build(ctx, &desc, out_plan);
}



/**
 * Decode a marker-family r32uint item query payload.
 *
 * @param ctx decode context
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
static bool _marker_query_decode(
    const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result)
{
    return _dvz_scene_query_decode_item_id(ctx, DVZ_SCENE_VISUAL_FAMILY_MARKER, out_result);
}



/**
 * Decode a stock batch r32uint item query payload as its batch row.
 *
 * @param ctx decode context
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
static bool _stock_query_decode(const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result)
{
    return _dvz_scene_query_decode_item_id(ctx, DVZ_SCENE_VISUAL_FAMILY_STOCK_MARKER, out_result);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Configure the circular item query region of a point, marker or stock symbol batch.
 *
 * @param visual point, marker or stock marker visual
 * @param min_radius_px nonnegative minimum radius in logical pixels
 * @param diameter_scale positive scale from stored diameter to query diameter, normally 1
 * @return DVZ_OK on success or DVZ_ERROR on invalid input
 */
DvzResult dvz_marker_set_pick_radius(DvzVisual* visual, float min_radius_px, float diameter_scale)
{
    if (visual == NULL ||
        (visual->type != DVZ_VISUAL_TYPE_MARKER && visual->type != DVZ_VISUAL_TYPE_POINT &&
         visual->type != DVZ_VISUAL_TYPE_STOCK_MARKER) ||
        !isfinite(min_radius_px) || min_radius_px < 0 || !isfinite(diameter_scale) ||
        diameter_scale <= 0 ||
        !_scene_visual_mutation_allowed(visual->scene, "set marker query radius"))
        return DVZ_ERROR;
    DvzMarkerPickState* region = &_visual_family_state(visual)->marker_pick;
    if (region->enabled && region->min_radius_px == min_radius_px &&
        region->diameter_scale == diameter_scale)
        return DVZ_OK;
    *region = (DvzMarkerPickState){
        .enabled = true,
        .min_radius_px = min_radius_px,
        .diameter_scale = diameter_scale,
    };
    if (visual->scene != NULL)
        visual->scene->query_content_generation++;
    _scene_notify_visual_changed(visual);
    return DVZ_OK;
}



/**
 * Return marker visual query operations.
 *
 * @return query operation table
 */
const DvzSceneQueryFamilyOps* _dvz_scene_query_marker_ops(void)
{
    static const DvzSceneQueryFamilyOps ops = {
        .name = "marker",
        .family = DVZ_SCENE_VISUAL_FAMILY_MARKER,
        .eligible = _marker_query_eligible,
        .build = _marker_query_build,
        .decode = _marker_query_decode,
        .readout = _scene_query_point_like_readout,
        .identity_supported = _marker_query_circular,
        .single_item_identity = _marker_query_circular,
        .paint_items = _marker_query_paint_items,
    };
    return &ops;
}



/**
 * Return stock marker and stock symbol query operations.
 *
 * @return query operation table
 */
const DvzSceneQueryFamilyOps* _dvz_scene_query_stock_marker_ops(void)
{
    static const DvzSceneQueryFamilyOps ops = {
        .name = "stock_marker",
        .family = DVZ_SCENE_VISUAL_FAMILY_STOCK_MARKER,
        .eligible = _stock_query_eligible,
        .build = _scene_query_build_discs,
        .decode = _stock_query_decode,
        .readout = _scene_query_point_like_readout,
        .single_item_identity = _marker_query_circular,
        .paint_items = _marker_query_paint_items,
    };
    return &ops;
}
