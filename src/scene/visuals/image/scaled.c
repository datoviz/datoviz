/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Image scaled geometry on nonlinear 2D axes                                                   */
/*************************************************************************************************/

/*
 * A generated image quad is placed at its scaled corners and carries an "image_warp" row per
 * vertex, so the fragment shader inverts the axis scales and samples the texture uniformly in
 * DATA. Explicit-vertex and pixel-space images have no scaled form.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "image/internal.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "core/axis_scale_internal.h"
#include "image/cache.h"
#include "query/internal.h"
#include "scene_emit/scale_build.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/* Fill the inverse-sampling warp of one axis: kind, linthresh, symlog slope, log10(base). */
static void _image_warp_axis(const DvzAxisScaleDesc* scale, float out[4])
{
    out[0] = 0.0f;
    out[1] = 0.0f;
    out[2] = 0.0f;
    out[3] = 0.0f;
    if (_axis_scale_is_linear(scale))
        return;
    out[0] = scale->kind == DVZ_AXIS_SCALE_LOG ? 1.0f : 2.0f;
    out[3] = (float)log10(scale->base);
    if (scale->kind == DVZ_AXIS_SCALE_SYMLOG)
    {
        out[1] = (float)scale->linthresh;
        out[2] = (float)_axis_scale_symlog_slope(scale);
    }
}


static bool _image_axis_drawable(const DvzAxisScaleDesc* scale, double a, double b)
{
    if (!isfinite(a) || !isfinite(b))
        return false;
    if (scale->kind == DVZ_AXIS_SCALE_LOG)
        return a > 0.0 && b > 0.0;
    return true;
}


/**
 * Return whether one generated image quad is drawn on axes with the given scales.
 *
 * The render and the item query share this rule: an item whose extent reaches a nonpositive
 * value on a log axis, or collapses, is not drawn and cannot be hit.
 *
 * @param visual the image visual (local transform)
 * @param scales the x and y scales
 * @param quad the 6 source vertices of the item (vertex 0 is (x0, y0), vertex 5 is (x1, y1))
 * @param out_rect optional output DATA rectangle after the local transform: x0, x1, y0, y1
 * @return whether the item is drawn
 */
bool _image_scaled_item_drawable(
    const DvzVisual* visual, const DvzAxisScaleDesc scales[2], const float* quad,
    double out_rect[4])
{
    const DvzAxisScaleDesc identity[2] = {dvz_axis_scale_desc(), dvz_axis_scale_desc()};
    const float corners[6] = {quad[0], quad[1], quad[2], quad[15], quad[16], quad[17]};
    float local[6] = {0};
    _scaled_build_apply(visual, identity, corners, local, 2, 3);
    const double x0 = local[0], y0 = local[1], x1 = local[3], y1 = local[4];
    if (out_rect != NULL)
    {
        out_rect[0] = x0;
        out_rect[1] = x1;
        out_rect[2] = y0;
        out_rect[3] = y1;
    }
    return _image_axis_drawable(&scales[0], x0, x1) && _image_axis_drawable(&scales[1], y0, y1) &&
           x0 != x1 && y0 != y1;
}


/**
 * Return whether an image's local transform keeps quads axis-aligned in DATA.
 *
 * Inverse sampling, and so drawing and querying on a nonlinear axis, needs it.
 *
 * @param visual the image visual
 * @return whether the local transform is absent or axis-aligned
 */
bool _image_scaled_axis_aligned(const DvzVisual* visual)
{
    if (!visual->has_local_transform)
        return true;
    return visual->local_transform[0][1] == 0.0f && visual->local_transform[1][0] == 0.0f &&
           visual->local_transform[0][3] == 0.0f && visual->local_transform[1][3] == 0.0f &&
           visual->local_transform[2][3] == 0.0f && visual->local_transform[3][3] == 1.0f;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether an image has a scaled form: generated quads outside pixel space.
 *
 * @param visual the image visual
 * @param lowering the resolved lowering
 * @return whether the image can draw on a nonlinear axis
 */
bool _scene_image_scaled_supported(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    (void)lowering;
    return _image_uses_generated_quads(visual) &&
           !_visual_family_state(visual)->image_gpu.pixel_space &&
           _image_scaled_axis_aligned(visual);
}


/**
 * Fold the generated quad cache into a variant stamp.
 *
 * @param figure the figure
 * @param visual the image visual
 * @param lowering the resolved lowering
 * @param h the current stamp
 * @return the new stamp
 */
uint64_t _scene_image_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h)
{
    (void)figure;
    (void)lowering;
    const DvzImageGpuCache* cache = &_visual_family_state(visual)->image_gpu;
    const uint64_t values[4] = {
        cache->item_count,
        cache->vertex_count,
        (uint64_t)(uintptr_t)cache->position,
        (uint64_t)(uintptr_t)cache->texcoords,
    };
    return _scaled_build_hash(h, values, sizeof(values));
}


/**
 * Build the scaled quads and inverse-sampling rows of an image.
 *
 * An item whose extent reaches a nonpositive value on a log axis gets a zero-area quad, so the
 * other items still draw.
 *
 * @param visual the image visual
 * @param lowering the resolved lowering
 * @param build the build handle
 * @return false on allocation failure
 */
bool _scene_image_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build)
{
    (void)lowering;
    const DvzImageGpuCache* cache = &_visual_family_state(visual)->image_gpu;
    if (cache->position == NULL || cache->texcoords == NULL || cache->item_count == 0 ||
        cache->vertex_count != 6 * cache->item_count)
    {
        _scaled_build_unusable(build);
        return true;
    }

    const DvzAxisScaleDesc* scales = _scaled_build_scales(build);
    uint64_t n = cache->vertex_count;
    float* position = (float*)dvz_calloc(n * 3, sizeof(float));
    float* warp = (float*)dvz_calloc(n * DVZ_SCALE_IMAGE_WARP_FLOATS, sizeof(float));
    if (position == NULL || warp == NULL)
    {
        dvz_free(position);
        dvz_free(warp);
        return false;
    }
    float axis_warp[2][4];
    _image_warp_axis(&scales[0], axis_warp[0]);
    _image_warp_axis(&scales[1], axis_warp[1]);
    bool hidden_any = false;
    for (uint64_t item = 0; item < cache->item_count; item++)
    {
        const float* src = &cache->position[3 * 6 * item];
        double rect[4] = {0};
        bool drawable = _image_scaled_item_drawable(visual, scales, src, rect);
        const double x0 = rect[0], x1 = rect[1], y0 = rect[2], y1 = rect[3];
        _scaled_build_apply(visual, scales, src, &position[3 * 6 * item], 6, 3);
        if (!drawable)
        {
            // Zero-area quad: nothing rasterizes, the other items still draw.
            dvz_memset(&position[3 * 6 * item], 18 * sizeof(float), 0, 18 * sizeof(float));
            hidden_any = true;
        }
        const float* uv0 = &cache->texcoords[2 * 6 * item];
        const float* uv5 = &cache->texcoords[2 * (6 * item + 5)];
        for (uint32_t j = 0; j < 6; j++)
        {
            float* w = &warp[DVZ_SCALE_IMAGE_WARP_FLOATS * (6 * item + j)];
            dvz_memcpy(&w[0], 4 * sizeof(float), axis_warp[0], 4 * sizeof(float));
            dvz_memcpy(&w[4], 4 * sizeof(float), axis_warp[1], 4 * sizeof(float));
            w[8] = (float)x0;
            w[9] = (float)x1;
            w[10] = (float)y0;
            w[11] = (float)y1;
            w[12] = uv0[0];
            w[13] = uv0[1];
            w[14] = uv5[0];
            w[15] = uv5[1];
        }
    }
    if (hidden_any && _scaled_build_warn_once(build))
        log_warn("image on a log axis: an image extent reaching a non-positive value is not "
                 "drawn");
    if (_scaled_build_add(build, "position", position, NULL, 3 * sizeof(float), n) == NULL)
    {
        dvz_free(warp);
        return false;
    }
    if (_scaled_build_add(
            build, "image_warp", warp, NULL, DVZ_SCALE_IMAGE_WARP_FLOATS * sizeof(float), n) ==
        NULL)
        return false;
    _scaled_build_set_topology(build, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    _scaled_build_set_image(build);
    return true;
}



/**
 * Scale generated image query quads for one attachment like the render draws them.
 *
 * Items the render does not draw on a nonlinear axis get zero-area quads, so a query never hits
 * them. Linear attachments are left unchanged.
 *
 * @param panel the panel
 * @param visual the image visual
 * @param routed the queried attachment, or NULL for the visual's first
 * @param rows the query positions, 6 vertices per item, scaled in place
 * @param vertex_count the vertex count
 * @return false on allocation failure
 */
bool _scene_image_query_scale(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* routed, float* rows,
    uint64_t vertex_count)
{
    ANN(panel);
    ANN(visual);
    if (rows == NULL || vertex_count == 0 || !_scene_query_attach_scaled(panel, visual, routed))
        return true;
    const DvzAxisScaleDesc linear = dvz_axis_scale_desc();
    const DvzPanelAttach* attach = _scene_query_resolve_attach(panel, visual, routed);
    const DvzAxisScaleDesc* sx = _attach_axis_scale(panel, attach, DVZ_DIM_X);
    const DvzAxisScaleDesc* sy = _attach_axis_scale(panel, attach, DVZ_DIM_Y);
    const DvzAxisScaleDesc scales[2] = {sx != NULL ? *sx : linear, sy != NULL ? *sy : linear};
    const uint64_t item_count = vertex_count % 6 == 0 ? vertex_count / 6 : 0;
    bool* hidden = item_count > 0 ? (bool*)dvz_calloc(item_count, sizeof(bool)) : NULL;
    if (item_count > 0 && hidden == NULL)
        return false;
    for (uint64_t i = 0; i < item_count; i++)
        hidden[i] = !_image_scaled_item_drawable(visual, scales, &rows[3 * 6 * i], NULL);
    bool ok = _scene_query_scale_inplace(panel, visual, attach, rows, vertex_count, 3);
    for (uint64_t i = 0; ok && i < item_count; i++)
        if (hidden[i])
            dvz_memset(&rows[3 * 6 * i], 18 * sizeof(float), 0, 18 * sizeof(float));
    dvz_free(hidden);
    return ok;
}
