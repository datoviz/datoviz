/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

#pragma once

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene/types.h"

/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

/* Largest internal raster extent; every edge up to it is exact in float and safe to convert. */
#define DVZ_SCENE_RASTER_MAX_EXTENT (UINT32_C(1) << 24)

/* Physical target extent used when an emission configuration leaves a dimension unset. */
#define DVZ_SCENE_RASTER_DEFAULT_TARGET_EXTENT 4u

/*
 * The actual attachment, independent of the logical panel rectangle.
 *
 * PANEL and PLOT rectangles are snapped in the global framebuffer grid, then translated by the
 * attachment origin and bounded by its extent. TARGET is the whole attachment. A zero global
 * extent means the attachment is itself the global grid, which requires a zero origin.
 */
typedef struct DvzSceneRasterTarget
{
    uint32_t width;         /* actual attachment width                                    */
    uint32_t height;        /* actual attachment height                                   */
    bool panel_local;       /* owned allocation rather than the figure-sized target       */
    int32_t origin_x;       /* global framebuffer column of attachment texel zero         */
    int32_t origin_y;       /* global framebuffer row of attachment texel zero            */
    uint32_t global_width;  /* global framebuffer grid used to snap PANEL and PLOT        */
    uint32_t global_height; /* global framebuffer grid used to snap PANEL and PLOT        */
} DvzSceneRasterTarget;



/*
 * Placement of one concrete texture in the global framebuffer grid.
 *
 * A texel at local coordinate p covers global coordinate origin + p * scale. Borrowed and
 * figure-sized textures have a zero origin and unit scale.
 */
typedef struct DvzSceneRasterPlacement
{
    uint32_t width;   /* concrete texture width                                         */
    uint32_t height;  /* concrete texture height                                        */
    int32_t origin_x; /* global framebuffer column of texel zero                        */
    int32_t origin_y; /* global framebuffer row of texel zero                           */
    float scale_x;    /* global pixels per local texel                                  */
    float scale_y;    /* global pixels per local texel                                  */
    bool borrowed;    /* figure-sized or borrowed texture                               */
} DvzSceneRasterPlacement;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the effective physical target extent of one emission configuration.
 *
 * Planning, raster commands and effective-column status share this one fallback. A missing or
 * zero dimension uses the fixture default.
 *
 * @param cfg optional emission configuration
 * @param out_width output physical target width
 * @param out_height output physical target height
 */
static inline void _scene_raster_emit_extent(
    const DvzFramePlanEmitConfig* cfg, uint32_t* out_width, uint32_t* out_height)
{
    *out_width = cfg != NULL && cfg->target_width > 0 ? cfg->target_width
                                                      : DVZ_SCENE_RASTER_DEFAULT_TARGET_EXTENT;
    *out_height = cfg != NULL && cfg->target_height > 0
                      ? cfg->target_height
                      : DVZ_SCENE_RASTER_DEFAULT_TARGET_EXTENT;
}



/**
 * Normalize one finite positive interval to attachment-bounded nearest integer edges.
 *
 * @param start interval origin
 * @param size positive interval length
 * @param extent attachment extent
 * @param out_start output first pixel edge
 * @param out_end output exclusive final pixel edge
 * @return whether the interval covers a drawable pixel extent
 */
static inline bool _scene_raster_interval(
    double start, double size, uint32_t extent, uint32_t* out_start, uint32_t* out_end)
{
    *out_start = *out_end = 0;
    if (!isfinite(start) || !isfinite(size) || !(size > 0) || extent == 0)
        return false;
    double end = start + size;
    if (!isfinite(end) || !(end > 0) || !(start < (double)extent))
        return false;
    start = fmax(0, start);
    end = fmin((double)extent, end);
    if (!(end > start))
        return false;
    uint32_t lo = (uint32_t)floor(start + .5);
    uint32_t hi = (uint32_t)floor(end + .5);
    // Preserve native Scene's one-pixel treatment of a positive subpixel interval.
    // Empty and fully outside intervals have already returned; never invent their coverage.
    if (hi <= lo && lo < extent)
        hi = lo + 1;
    if (hi <= lo)
        return false;
    *out_start = lo;
    *out_end = hi;
    return true;
}



/**
 * Resolve a framebuffer rectangle to the integer domain consumed by Scene rasterization.
 *
 * @param input rectangle before snapping, already in attachment coordinates
 * @param target actual attachment dimensions and coordinate convention
 * @return snapped rectangle, or a zero rectangle when empty or invalid
 */
static inline DvzPanelDesc _scene_raster_rect(DvzPanelDesc input, DvzSceneRasterTarget target)
{
    uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    if (!_scene_raster_interval(input.x, input.width, target.width, &x0, &x1) ||
        !_scene_raster_interval(input.y, input.height, target.height, &y0, &y1))
        return (DvzPanelDesc){0};
    return (DvzPanelDesc){
        .x = (float)x0, .y = (float)y0, .width = (float)(x1 - x0),
        .height = (float)(y1 - y0)};
}



/**
 * Count columns in the intersection of separately normalized viewport and scissor rectangles.
 *
 * @param viewport effective snapped viewport
 * @param scissor effective snapped scissor
 * @return covered physical columns, or zero when either axis is empty
 */
static inline uint64_t _scene_raster_columns(DvzPanelDesc viewport, DvzPanelDesc scissor)
{
    double x0 = fmax(viewport.x, scissor.x), y0 = fmax(viewport.y, scissor.y);
    double x1 = fmin((double)viewport.x + viewport.width, (double)scissor.x + scissor.width);
    double y1 = fmin((double)viewport.y + viewport.height, (double)scissor.y + scissor.height);
    return x1 > x0 && y1 > y0 ? (uint64_t)(x1 - x0) : 0;
}



/**
 * Convert one snapped raster edge or extent to an unsigned integer.
 *
 * @param value finite raster value
 * @param out output integer, set to zero on failure
 * @return whether the value is finite, nonnegative, and within the supported raster extent
 */
static inline bool _scene_raster_edge_u32(float value, uint32_t* out)
{
    *out = 0;
    if (!isfinite(value) || !(value >= 0) || !((double)value <= DVZ_SCENE_RASTER_MAX_EXTENT))
        return false;
    *out = (uint32_t)floor((double)value + .5);
    return true;
}



/**
 * Return whether an internal raster target is resolved and within the supported extent.
 *
 * @param target actual attachment facts
 * @return whether its extents and origin can be used by the float raster path
 */
static inline bool _scene_raster_target_supported(DvzSceneRasterTarget target)
{
    const uint32_t global_width = target.global_width != 0 ? target.global_width : target.width;
    const uint32_t global_height =
        target.global_height != 0 ? target.global_height : target.height;
    const int64_t max_extent = DVZ_SCENE_RASTER_MAX_EXTENT;
    if (target.width == 0 || target.height == 0 || target.width > max_extent ||
        target.height > max_extent || global_width > max_extent || global_height > max_extent)
        return false;
    if ((target.global_width == 0 && target.origin_x != 0) ||
        (target.global_height == 0 && target.origin_y != 0))
        return false;
    return target.origin_x >= -max_extent && target.origin_x <= max_extent &&
           target.origin_y >= -max_extent && target.origin_y <= max_extent;
}



/**
 * Snap one global interval in the framebuffer grid and express it in attachment pixels.
 *
 * @param start global interval origin
 * @param size positive global interval length
 * @param global_extent global framebuffer extent
 * @param origin global framebuffer pixel of attachment texel zero
 * @param extent actual attachment extent
 * @param out_start output first attachment pixel edge
 * @param out_end output exclusive final attachment pixel edge
 * @return whether the interval covers a drawable attachment pixel
 */
static inline bool _scene_raster_domain_interval(
    double start, double size, uint32_t global_extent, int32_t origin, uint32_t extent,
    uint32_t* out_start, uint32_t* out_end)
{
    *out_start = *out_end = 0;
    uint32_t global_start = 0, global_end = 0;
    if (!_scene_raster_interval(start, size, global_extent, &global_start, &global_end))
        return false;
    // Translate exact integer edges; never re-snap a translated fractional rectangle.
    int64_t lo = (int64_t)global_start - origin;
    int64_t hi = (int64_t)global_end - origin;
    if (lo < 0)
        lo = 0;
    if (hi > (int64_t)extent)
        hi = (int64_t)extent;
    if (hi <= lo)
        return false;
    *out_start = (uint32_t)lo;
    *out_end = (uint32_t)hi;
    return true;
}



/**
 * Resolve a global PANEL or PLOT rectangle in an actual attachment.
 *
 * @param global rectangle in global framebuffer pixels, before snapping
 * @param target actual attachment facts
 * @return attachment-space snapped rectangle, or a zero rectangle when empty or unsupported
 */
static inline DvzPanelDesc
_scene_raster_domain_rect(DvzPanelDesc global, DvzSceneRasterTarget target)
{
    if (!_scene_raster_target_supported(target))
        return (DvzPanelDesc){0};
    const uint32_t global_width = target.global_width != 0 ? target.global_width : target.width;
    const uint32_t global_height =
        target.global_height != 0 ? target.global_height : target.height;
    uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    if (!_scene_raster_domain_interval(
            global.x, global.width, global_width, target.origin_x, target.width, &x0, &x1) ||
        !_scene_raster_domain_interval(
            global.y, global.height, global_height, target.origin_y, target.height, &y0, &y1))
        return (DvzPanelDesc){0};
    return (DvzPanelDesc){
        .x = (float)x0, .y = (float)y0, .width = (float)(x1 - x0),
        .height = (float)(y1 - y0)};
}



/**
 * Resolve the retained allocation interval of one physical panel interval.
 *
 * The allocation starts at the floor of the panel origin. It ends at the larger of the ordinary
 * outward ceiling and the end of the globally snapped raster interval. The second term matters
 * only for a positive subpixel panel whose forced native pixel lies past the outward ceiling, so
 * the allocation only grows to the right or bottom. A globally empty interval keeps the outward
 * footprint and gains no forced pixel.
 *
 * @param start physical interval origin, computed as the runtime computes raster rectangles
 * @param size physical interval length
 * @param global_extent global framebuffer extent, or zero when no forced pixel applies
 * @param out_origin output allocation origin in global pixels
 * @param out_extent output allocation extent, zero for an empty interval
 * @return whether the interval is finite and within the supported raster extent
 */
static inline bool _scene_raster_allocation_interval(
    double start, double size, uint32_t global_extent, int32_t* out_origin, uint32_t* out_extent)
{
    *out_origin = 0;
    *out_extent = 0;
    const double limit = DVZ_SCENE_RASTER_MAX_EXTENT;
    if (!isfinite(start) || !isfinite(size))
        return false;
    const double end = start + size;
    if (!isfinite(end) || !(fabs(start) <= limit) || !(fabs(end) <= limit))
        return false;
    const int64_t lo = (int64_t)floor(start);
    int64_t hi = (int64_t)ceil(end);
    uint32_t snapped_start = 0, snapped_end = 0;
    if (global_extent > 0 &&
        _scene_raster_interval(start, size, global_extent, &snapped_start, &snapped_end) &&
        (int64_t)snapped_end > hi)
        hi = (int64_t)snapped_end;
    if (hi - lo > (int64_t)DVZ_SCENE_RASTER_MAX_EXTENT)
        return false;
    *out_origin = (int32_t)lo;
    *out_extent = hi > lo ? (uint32_t)(hi - lo) : 0;
    return true;
}



/**
 * Return whether a texture placement is resolved and within the supported raster extent.
 *
 * @param placement texture placement
 * @return whether it has a positive extent, finite positive scale and bounded origin
 */
static inline bool _scene_raster_placement_supported(DvzSceneRasterPlacement placement)
{
    const int64_t max_extent = DVZ_SCENE_RASTER_MAX_EXTENT;
    return placement.width > 0 && placement.height > 0 && placement.width <= max_extent &&
           placement.height <= max_extent && isfinite(placement.scale_x) &&
           isfinite(placement.scale_y) && placement.scale_x > 0 && placement.scale_y > 0 &&
           placement.origin_x >= -max_extent && placement.origin_x <= max_extent &&
           placement.origin_y >= -max_extent && placement.origin_y <= max_extent;
}



/**
 * Map one global snapped PANEL from a source texture to a destination attachment.
 *
 * The mapped region is the part of the global PANEL covered by both the source texture and the
 * destination attachment. The destination rectangle is always in whole destination pixels, so
 * viewport and scissor commands never carry fractional edges. A scaled source may cover a
 * fractional global extent; its edges are snapped with the same nearest-edge rule as PANEL
 * edges, without the forced minimum pixel. The source rectangle is then the exact preimage of the
 * destination rectangle in source texels, possibly fractional. Where that preimage extends past
 * a partially covered source edge, the presentation shader clamps to the texture extent, so the
 * boundary pixel repeats the edge texel. Padding outside the PANEL is never part of either
 * rectangle.
 *
 * @param global global PANEL rectangle before snapping
 * @param source source texture placement
 * @param destination destination attachment facts
 * @param out_source output source rectangle as x, y, width, height
 * @param out_destination output destination rectangle as x, y, width, height
 * @return whether the mapped content has a positive area
 */
static inline bool _scene_raster_presentation_mapping(
    DvzPanelDesc global, DvzSceneRasterPlacement source, DvzSceneRasterTarget destination,
    float out_source[4], float out_destination[4])
{
    for (uint32_t i = 0; i < 4; i++)
        out_source[i] = out_destination[i] = 0;
    if (!_scene_raster_placement_supported(source) ||
        !_scene_raster_target_supported(destination))
        return false;
    DvzSceneRasterTarget global_target = destination;
    global_target.width =
        destination.global_width != 0 ? destination.global_width : destination.width;
    global_target.height =
        destination.global_height != 0 ? destination.global_height : destination.height;
    global_target.origin_x = global_target.origin_y = 0;
    DvzPanelDesc panel = _scene_raster_domain_rect(global, global_target);
    if (!(panel.width > 0) || !(panel.height > 0))
        return false;

    // Snap the source coverage like a PANEL edge; integer origins stay unchanged.
    const double source_x1 = floor(source.origin_x + (double)source.width * source.scale_x + .5);
    const double source_y1 = floor(source.origin_y + (double)source.height * source.scale_y + .5);
    if (!isfinite(source_x1) || !isfinite(source_y1))
        return false;
    const double x0 = fmax(fmax(panel.x, destination.origin_x), source.origin_x);
    const double y0 = fmax(fmax(panel.y, destination.origin_y), source.origin_y);
    const double x1 = fmin(
        fmin((double)panel.x + panel.width, (double)destination.origin_x + destination.width),
        source_x1);
    const double y1 = fmin(
        fmin((double)panel.y + panel.height, (double)destination.origin_y + destination.height),
        source_y1);
    if (!(x1 > x0) || !(y1 > y0))
        return false;

    out_destination[0] = (float)(x0 - destination.origin_x);
    out_destination[1] = (float)(y0 - destination.origin_y);
    out_destination[2] = (float)(x1 - x0);
    out_destination[3] = (float)(y1 - y0);
    out_source[0] = (float)((x0 - source.origin_x) / source.scale_x);
    out_source[1] = (float)((y0 - source.origin_y) / source.scale_y);
    out_source[2] = (float)((x1 - x0) / source.scale_x);
    out_source[3] = (float)((y1 - y0) / source.scale_y);
    return true;
}



/**
 * Return the sampled-texture origin used by an attachment that reads another texture.
 *
 * A consumer fragment at attachment pixel p covers global pixel p + C. The producer texel for
 * that global pixel is p + C - O, so the shader origin subtracted from p is O - C.
 *
 * @param producer sampled texture placement with unit scale
 * @param consumer consumer attachment facts
 * @param out output origin, zero on failure
 * @return whether both placements share the unit-scale global grid
 */
static inline bool _scene_raster_sampled_origin(
    DvzSceneRasterPlacement producer, DvzSceneRasterTarget consumer, float out[2])
{
    out[0] = out[1] = 0;
    if (!_scene_raster_placement_supported(producer) ||
        !_scene_raster_target_supported(consumer) || producer.scale_x != 1.0f ||
        producer.scale_y != 1.0f)
        return false;
    out[0] = (float)((int64_t)producer.origin_x - consumer.origin_x);
    out[1] = (float)((int64_t)producer.origin_y - consumer.origin_y);
    return true;
}
