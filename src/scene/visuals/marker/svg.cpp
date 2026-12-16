/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Marker SVG symbol import                                                                     */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <limits.h>
#include <math.h>
#include <stdint.h>

#include "datoviz/scene.h"

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"

#if defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wswitch-default"
#endif
#include <msdfgen-ext.h>
#include <msdfgen.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#endif



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define SVG_FRAME_MAX_SIZE 4096u

#define SVG_IMAGE_DESC_KNOWN_FLAGS 0u
#define SVG_DEFAULT_RANGE_PX 4.0f



/*************************************************************************************************/
/*  Function prototypes                                                                          */
/*************************************************************************************************/

extern "C" {

// Defined in api.c.
DvzSymbolId _scene_symbol_mtsdf(
    DvzSymbolSet* symbols, const char* name, const void* mtsdf, uint32_t width, uint32_t height,
    const DvzSymbolImageDesc* desc);

}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Validate and resolve the image options of a generated symbol.
 *
 * The generated payload is tightly packed, so the row stride is ignored.
 *
 * @param desc caller options, or NULL for the defaults
 * @param out resolved options with a finite positive distance range
 * @return whether the options are valid
 */
static bool _svg_image_desc(const DvzSymbolImageDesc* desc, DvzSymbolImageDesc* out)
{
    ANN(out);
    if (desc != NULL && !DVZ_STRUCT_VALID(desc, DvzSymbolImageDesc, SVG_IMAGE_DESC_KNOWN_FLAGS))
    {
        log_error("invalid DvzSymbolImageDesc ABI prologue");
        return false;
    }
    *out = desc != NULL ? *desc : dvz_symbol_image_desc();
    if (!isfinite(out->distance_range_px))
    {
        log_error("symbol SVG path distance range must be finite");
        return false;
    }
    if (out->distance_range_px <= 0.0f)
        out->distance_range_px = SVG_DEFAULT_RANGE_PX;
    out->row_stride = 0;
    return true;
}



#if defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
/**
 * Return whether a projection is usable and maps every control point to finite coordinates.
 *
 * @param shape shape to project
 * @param scale uniform scale in texels per shape unit
 * @param translate translation in shape units
 * @return whether all derived coordinates are finite
 */
static bool
_msdf_projection_finite(const msdfgen::Shape& shape, double scale, msdfgen::Vector2 translate)
{
    if (!isfinite(scale) || !(scale > 0.0) || !isfinite(translate.x) || !isfinite(translate.y))
        return false;
    for (const msdfgen::Contour& contour : shape.contours)
    {
        for (const msdfgen::EdgeHolder& edge : contour.edges)
        {
            // The edge type is the polynomial degree.
            const msdfgen::Point2* points = edge->controlPoints();
            for (int i = 0; i <= edge->type(); i++)
            {
                if (!isfinite(scale * (points[i].x + translate.x)) ||
                    !isfinite(scale * (points[i].y + translate.y)))
                    return false;
            }
        }
    }
    return true;
}



/**
 * Convert one normalized floating-point MSDF channel to unorm8.
 *
 * @param value floating-point distance-field channel
 * @return clamped 8-bit channel value, or zero for NaN
 */
static uint8_t _msdf_float_to_u8(float value)
{
    if (!(value > 0.0f))
        return 0;
    if (value >= 1.0f)
        return 255;
    return (uint8_t)lrintf(value * 255.0f);
}



/**
 * Orient contours so that msdfgen fills the shape as the nonzero winding rule does.
 *
 * Outer boundaries become positive and holes negative. A contour that bounds nothing is removed.
 *
 * @param shape shape to orient in place
 * @return whether the shape has at least one contour and none of them is degenerate
 */
static bool _msdf_orient_nonzero(msdfgen::Shape& shape)
{
    const msdfgen::Shape source = shape;
    for (size_t i = 0; i < source.contours.size(); i++)
    {
        msdfgen::Contour& contour = shape.contours[i];
        const int own = contour.winding();
        if (own == 0)
            return false;

        // An irrational parameter avoids corners of the other contours.
        const msdfgen::Point2 p = source.contours[i].edges[0]->point(0.6180339887);
        msdfgen::Shape others = source;
        others.contours.erase(others.contours.begin() + (ptrdiff_t)i);
        msdfgen::Scanline line;
        others.scanline(line, p.y);
        const int outside = line.sumIntersections(p.x);

        int target = 0;
        if (outside == 0 || (outside > 0) == (own > 0))
            target = +1;
        else if (outside + own == 0)
            target = -1;
        if (target == 0)
            contour.edges.clear();
        else if (target != own)
            contour.reverse();
    }
    for (size_t i = shape.contours.size(); i-- > 0;)
    {
        if (shape.contours[i].edges.empty())
            shape.contours.erase(shape.contours.begin() + (ptrdiff_t)i);
    }
    return !shape.contours.empty();
}



/**
 * Compare the nonzero fill before and after contour orientation, independently of
 * distance estimation. At touching corners an equidistant edge can give either sign.
 *
 * @param source original shape
 * @param oriented shape with holes facing inwards
 * @param projection mapping from shape to bitmap coordinates
 * @param width field width
 * @param height field height
 * @return whether the winding change preserves the filled region
 */
static bool _msdf_matches_nonzero(
    const msdfgen::Shape& source, const msdfgen::Shape& oriented,
    const msdfgen::Projection& projection, uint32_t width, uint32_t height)
{
    for (uint32_t y = 0; y < height; y++)
    {
        msdfgen::Scanline before, after;
        const double row = projection.unprojectY(y + 0.5);
        source.scanline(before, row);
        oriented.scanline(after, row);
        for (uint32_t x = 0; x < width; x++)
        {
            const double col = projection.unprojectX(x + 0.5);
            if (before.filled(col, msdfgen::FILL_NONZERO) !=
                after.filled(col, msdfgen::FILL_NONZERO))
                return false;
        }
    }
    return true;
}



/**
 * Generate and register a framed symbol.
 *
 * @param symbols the symbol set
 * @param name optional diagnostic name
 * @param svg_path SVG path data string
 * @param frame left, top, right and bottom of a finite nonempty frame
 * @param width source width in texels
 * @param height source height in texels
 * @param desc resolved image options
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 * @note Allocation failures in msdfgen are thrown.
 */
static DvzSymbolId _svg_path_frame_symbol(
    DvzSymbolSet* symbols, const char* name, const char* svg_path, const double frame[4],
    uint32_t width, uint32_t height, const DvzSymbolImageDesc* desc)
{
    // The marker samples from the first to the last texel center, so the frame spans those.
    const double scale = (double)(width - 1u) / (frame[2] - frame[0]);
    const double scale_y = (double)(height - 1u) / (frame[3] - frame[1]);
    const double range_px = (double)desc->distance_range_px;
    const double range = range_px / scale;
    if (!isfinite(scale) || !isfinite(scale_y) || !isfinite(range) || !(range > 0.0))
    {
        log_error("symbol SVG path frame scale and distance range must be representable");
        return DVZ_SYMBOL_ID_INVALID;
    }
    if (fabs(scale_y - scale) > 1e-6 * scale)
    {
        log_error("symbol SVG path frame and dimensions must have the same aspect ratio");
        return DVZ_SYMBOL_ID_INVALID;
    }

    msdfgen::Shape shape;
    if (!msdfgen::buildShapeFromSvgPath(shape, svg_path))
    {
        log_error("failed to parse symbol SVG path");
        return DVZ_SYMBOL_ID_INVALID;
    }
    // msdfgen takes the translation and the range in shape units. Row 0 is the SVG top.
    const msdfgen::Vector2 translate(0.5 / scale - frame[0], 0.5 / scale - frame[1]);
    if (!_msdf_projection_finite(shape, scale, translate))
    {
        log_error("symbol SVG path coordinates must be finite");
        return DVZ_SYMBOL_ID_INVALID;
    }
    const msdfgen::Shape source = shape;
    if (!_msdf_orient_nonzero(shape))
    {
        log_error("symbol SVG path has an empty contour");
        return DVZ_SYMBOL_ID_INVALID;
    }
    const msdfgen::Projection projection(msdfgen::Vector2(scale, scale), translate);
    if (!_msdf_matches_nonzero(source, shape, projection, width, height))
    {
        log_error("symbol SVG path has intersecting contours of opposite directions");
        return DVZ_SYMBOL_ID_INVALID;
    }
    shape.normalize();
    msdfgen::edgeColoringSimple(shape, 3.0);
    msdfgen::Bitmap<float, 4> bitmap((int)width, (int)height);
    msdfgen::generateMTSDF(bitmap, shape, projection, msdfgen::Range(range));
    msdfgen::distanceSignCorrection(bitmap, source, projection, 0.5f, msdfgen::FILL_NONZERO);
    const msdfgen::BitmapConstRef<float, 4> field = bitmap;

    const size_t count = (size_t)width * height * 4u;
    uint8_t* rgba = (uint8_t*)dvz_calloc((DvzSize)count, 1);
    if (rgba == NULL)
    {
        log_error("symbol SVG path MTSDF allocation failed");
        return DVZ_SYMBOL_ID_INVALID;
    }
    for (size_t i = 0; i < count; i++)
        rgba[i] = _msdf_float_to_u8(field.pixels[i]);
    const DvzSymbolId id = _scene_symbol_mtsdf(symbols, name, rgba, width, height, desc);
    dvz_free(rgba);
    return id;
}



/**
 * Generate and register a symbol fitted to its path bounds.
 *
 * @param symbols the symbol set
 * @param name optional diagnostic name
 * @param svg_path SVG path data string
 * @param width source width in texels
 * @param height source height in texels
 * @param desc resolved image options
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 * @note Allocation failures in msdfgen are thrown.
 */
static DvzSymbolId _svg_path_symbol(
    DvzSymbolSet* symbols, const char* name, const char* svg_path, uint32_t width, uint32_t height,
    const DvzSymbolImageDesc* desc)
{
    // msdfgen computes the bitmap float count as an int.
    if ((uint64_t)width * height > (uint64_t)INT_MAX / 3u)
    {
        log_error("symbol SVG path dimensions %ux%u are too large", width, height);
        return DVZ_SYMBOL_ID_INVALID;
    }
    const float range_px = desc->distance_range_px;

    msdfgen::Shape shape;
    if (!msdfgen::buildShapeFromSvgPath(shape, svg_path))
    {
        log_error("failed to parse symbol SVG path");
        return DVZ_SYMBOL_ID_INVALID;
    }
    if (!_msdf_projection_finite(shape, 1.0, msdfgen::Vector2(0.0, 0.0)))
    {
        log_error("symbol SVG path coordinates must be finite");
        return DVZ_SYMBOL_ID_INVALID;
    }
    shape.setYAxisOrientation(msdfgen::Y_DOWNWARD);
    shape.orientContours();
    shape.normalize();
    msdfgen::edgeColoringSimple(shape, 3.0);

    msdfgen::Shape::Bounds bounds = shape.getBounds();
    double shape_width = bounds.r - bounds.l;
    double shape_height = bounds.t - bounds.b;
    if (!(shape_width > 0.0) || !(shape_height > 0.0) || !isfinite(shape_width) ||
        !isfinite(shape_height))
    {
        log_error("symbol SVG path has empty bounds");
        return DVZ_SYMBOL_ID_INVALID;
    }

    const double frame_margin =
        fmax((double)range_px + 2.0, 0.125 * fmin((double)width, (double)height));
    const double margin_x = (double)width > 2.0 * frame_margin ? frame_margin : 0.0;
    const double margin_y = (double)height > 2.0 * frame_margin ? frame_margin : 0.0;
    const double inner_width = (double)width - 2.0 * margin_x;
    const double inner_height = (double)height - 2.0 * margin_y;
    const double scale = fmin(inner_width / shape_width, inner_height / shape_height);
    const msdfgen::Vector2 translate(
        margin_x + 0.5 * (inner_width - shape_width * scale) - bounds.l * scale,
        margin_y + 0.5 * (inner_height - shape_height * scale) - bounds.b * scale);
    if (!_msdf_projection_finite(shape, scale, translate))
    {
        log_error("symbol SVG path scale must be representable");
        return DVZ_SYMBOL_ID_INVALID;
    }
    msdfgen::Bitmap<float, 3> bitmap((int)width, (int)height);
    msdfgen::generateMSDF(
        bitmap, shape, (double)range_px, msdfgen::Vector2(scale, scale), translate);

    uint8_t* rgb = (uint8_t*)dvz_calloc((DvzSize)width * height * 3u, 1);
    if (rgb == NULL)
    {
        log_error("symbol SVG path MSDF allocation failed");
        return DVZ_SYMBOL_ID_INVALID;
    }

    msdfgen::BitmapConstRef<float, 3> source = bitmap;
    for (uint32_t y = 0; y < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            uint64_t src = ((uint64_t)y * width + x) * 3u;
            uint64_t dst = ((uint64_t)(height - 1u - y) * width + x) * 3u;
            rgb[dst + 0] = _msdf_float_to_u8(source.pixels[src + 0]);
            rgb[dst + 1] = _msdf_float_to_u8(source.pixels[src + 1]);
            rgb[dst + 2] = _msdf_float_to_u8(source.pixels[src + 2]);
        }
    }

    DvzSymbolId id = dvz_symbol_msdf(symbols, name, rgb, width, height, desc);
    dvz_free(rgb);
    return id;
}
#endif



extern "C" {

DvzSymbolId dvz_symbol_svg_path_frame(
    DvzSymbolSet* symbols, const char* name, const char* svg_path, const double frame[4],
    uint32_t width, uint32_t height, const DvzSymbolImageDesc* desc)
{
    ANN(symbols);
    ANN(svg_path);
    ANN(frame);
    DvzSymbolImageDesc image_desc = {};
    if (!_svg_image_desc(desc, &image_desc))
        return DVZ_SYMBOL_ID_INVALID;
    if (width < 2 || height < 2 || width > SVG_FRAME_MAX_SIZE || height > SVG_FRAME_MAX_SIZE)
    {
        log_error("framed symbol SVG path dimensions must be within 2..%u", SVG_FRAME_MAX_SIZE);
        return DVZ_SYMBOL_ID_INVALID;
    }
    const double frame_width = frame[2] - frame[0];
    const double frame_height = frame[3] - frame[1];
    if (!(frame_width > 0.0) || !(frame_height > 0.0) || !isfinite(frame_width) ||
        !isfinite(frame_height))
    {
        log_error("symbol SVG path frame must be finite and nonempty");
        return DVZ_SYMBOL_ID_INVALID;
    }

#if defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
    try
    {
        return _svg_path_frame_symbol(symbols, name, svg_path, frame, width, height, &image_desc);
    }
    catch (...)
    {
        log_error("symbol SVG path generation failed, probably out of memory");
        return DVZ_SYMBOL_ID_INVALID;
    }
#else
    log_error("symbol SVG path import requires DVZ_HAS_MSDF_SVG");
    return DVZ_SYMBOL_ID_INVALID;
#endif
}



DvzSymbolId dvz_symbol_svg_path(
    DvzSymbolSet* symbols, const char* name, const char* svg_path, uint32_t width, uint32_t height,
    const DvzSymbolImageDesc* desc)
{
    ANN(symbols);
    ANN(svg_path);
    DvzSymbolImageDesc image_desc = {};
    if (!_svg_image_desc(desc, &image_desc))
        return DVZ_SYMBOL_ID_INVALID;
    if (width == 0 || height == 0)
    {
        log_error("symbol SVG path dimensions must be nonzero");
        return DVZ_SYMBOL_ID_INVALID;
    }

#if defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
    try
    {
        return _svg_path_symbol(symbols, name, svg_path, width, height, &image_desc);
    }
    catch (...)
    {
        log_error("symbol SVG path generation failed, probably out of memory");
        return DVZ_SYMBOL_ID_INVALID;
    }
#else
    log_error("symbol SVG path import requires DVZ_HAS_MSDF_SVG");
    return DVZ_SYMBOL_ID_INVALID;
#endif
}

}
