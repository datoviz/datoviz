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
#include "core/coord_transform_internal.h"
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
/*  Projected panels                                                                             */
/*************************************************************************************************/

#define IMG_TWO_PI     6.28318530717958647692
#define IMG_HALF_PI    1.57079632679489661923
#define IMG_SECTOR_MAX 4096u /* query sector pieces per item */


/* One generated image item on a POLAR panel: its DATA rectangle and projected radii. */
typedef struct
{
    double x0, x1;       /* DATA angles of the texture's left and right edges */
    double y0, y1;       /* DATA radii of its bottom and top edges */
    double rho_a, rho_b; /* projected radii f_r(y) - f_r(r_origin) of y0 and y1 */
    double z;
} ImgPolarItem;


/**
 * Resolve one generated image item on a POLAR chain.
 *
 * Not drawn: a collapsed or non-finite extent, a log radius reaching a non-positive value, an
 * angle beyond 1e6 or an angle extent above one turn (float32 rounding of 2 pi is accepted), or
 * an item entirely below r_origin. The part of an item below r_origin is not drawn, like points
 * there.
 *
 * @param visual the image visual (local transform)
 * @param chain the attachment chain
 * @param quad the 6 source vertices of the item
 * @param out the resolved item
 * @return whether the item is drawn
 */
static bool _image_polar_item(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* quad, ImgPolarItem* out)
{
    double rect[4] = {0};
    if (!_image_scaled_item_drawable(visual, chain->scales, quad, rect))
        return false;
    const DvzAxisScaleDesc identity[2] = {dvz_axis_scale_desc(), dvz_axis_scale_desc()};
    float local[3] = {0};
    _scaled_build_apply(visual, identity, quad, local, 1, 3);
    out->x0 = rect[0];
    out->x1 = rect[1];
    out->y0 = rect[2];
    out->y1 = rect[3];
    out->z = local[2];
    const double rho0 = chain->projection.rho0;
    out->rho_a = _axis_scale_forward(&chain->scales[1], out->y0) - rho0;
    out->rho_b = _axis_scale_forward(&chain->scales[1], out->y1) - rho0;
    return chain->projection.kind == DVZ_COORD_TRANSFORM_POLAR && isfinite(rho0) &&
           isfinite(out->rho_a) && isfinite(out->rho_b) && fmax(out->rho_a, out->rho_b) > 0.0 &&
           fabs(out->x0) <= DVZ_COORD_POLAR_THETA_MAX &&
           fabs(out->x1) <= DVZ_COORD_POLAR_THETA_MAX &&
           fabs(out->x1 - out->x0) <= IMG_TWO_PI * (1.0 + 1e-6);
}


/* Bounding box (umin, umax, vmin, vmax) of an item's projected sector. */
static void _image_polar_bbox(const ImgPolarItem* item, double out[4])
{
    const double t0 = fmin(item->x0, item->x1), t1 = fmax(item->x0, item->x1);
    const double lo = fmax(0.0, fmin(item->rho_a, item->rho_b));
    const double hi = fmax(item->rho_a, item->rho_b);
    out[0] = out[2] = INFINITY;
    out[1] = out[3] = -INFINITY;
    double angles[8] = {t0, t1};
    uint32_t n = 2;
    for (double k = ceil(t0 / IMG_HALF_PI); k * IMG_HALF_PI <= t1 && n < 8; k += 1.0)
        angles[n++] = k * IMG_HALF_PI;
    for (uint32_t i = 0; i < n; i++)
    {
        const double c = cos(angles[i]), sn = sin(angles[i]);
        const double radii[2] = {lo, hi};
        for (uint32_t j = 0; j < 2; j++)
        {
            out[0] = fmin(out[0], radii[j] * c);
            out[1] = fmax(out[1], radii[j] * c);
            out[2] = fmin(out[2], radii[j] * sn);
            out[3] = fmax(out[3], radii[j] * sn);
        }
    }
    // Margin for float32 rows: the fragment test, not the quad, bounds the item.
    const double m = 1e-6 * hi;
    out[0] -= m;
    out[1] += m;
    out[2] -= m;
    out[3] += m;
}


/**
 * Build the covering quads and inverse-projection rows of an image on a POLAR panel.
 *
 * @param visual the image visual
 * @param build the build handle
 * @param cache the generated quad cache
 * @return false on allocation failure
 */
static bool _image_projected_build(
    const DvzVisual* visual, DvzScaledBuild* build, const DvzImageGpuCache* cache)
{
    const DvzCoordChain* chain = _scaled_build_chain(build);
    const uint64_t n = cache->vertex_count;
    float* position = (float*)dvz_calloc(n * 3, sizeof(float));
    float* warp = (float*)dvz_calloc(n * DVZ_SCALE_IMAGE_WARP_FLOATS, sizeof(float));
    if (position == NULL || warp == NULL)
    {
        dvz_free(position);
        dvz_free(warp);
        return false;
    }
    float warp_r[4];
    _image_warp_axis(&chain->scales[1], warp_r);
    bool hidden_any = false;
    uint32_t hidden_count = 0;
    for (uint64_t item = 0; item < cache->item_count; item++)
    {
        const float* src = &cache->position[3 * 6 * item];
        ImgPolarItem it = {0};
        float* pos = &position[3 * 6 * item];
        if (!_image_polar_item(visual, chain, src, &it))
        {
            // Zero-area quad: nothing rasterizes, the other items still draw.
            hidden_any = true;
            hidden_count++;
            continue;
        }
        double box[4] = {0};
        _image_polar_bbox(&it, box);
        const double corners[6][2] = {{box[0], box[2]}, {box[1], box[2]}, {box[1], box[3]},
                                      {box[0], box[2]}, {box[1], box[3]}, {box[0], box[3]}};
        double start = fmod(fmin(it.x0, it.x1), IMG_TWO_PI);
        if (start < 0.0)
            start += IMG_TWO_PI;
        const float* uv0 = &cache->texcoords[2 * 6 * item];
        const float* uv5 = &cache->texcoords[2 * (6 * item + 5)];
        for (uint32_t j = 0; j < 6; j++)
        {
            pos[3 * j + 0] = (float)corners[j][0];
            pos[3 * j + 1] = (float)corners[j][1];
            pos[3 * j + 2] = (float)it.z;
            float* w = &warp[DVZ_SCALE_IMAGE_WARP_FLOATS * (6 * item + j)];
            w[0] = 3.0f;
            w[1] = (float)start;
            w[2] = (float)(it.x1 - it.x0);
            w[3] = (float)chain->projection.rho0;
            dvz_memcpy(&w[4], 4 * sizeof(float), warp_r, 4 * sizeof(float));
            w[8] = (float)it.rho_a;
            w[9] = (float)it.rho_b;
            w[10] = (float)it.y0;
            w[11] = (float)it.y1;
            w[12] = uv0[0];
            w[13] = uv0[1];
            w[14] = uv5[0];
            w[15] = uv5[1];
        }
    }
    _scaled_build_set_hidden_items(build, hidden_count);
    if (hidden_any && _scaled_build_warn_once(build))
        log_warn("coord.projection.image_item_hidden: an image item with a collapsed extent, an "
                 "angle extent above one turn, a non-positive log radius or no part above "
                 "r_origin is not drawn on a projected panel");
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
    _scaled_build_set_image_projected(build);
    return true;
}



/**
 * Replace generated image query quads with the projected sectors the render draws.
 *
 * Each drawn item becomes annular-sector triangles whose arcs stay within 0.25 device pixel of
 * the drawn arcs in the current zoom bucket, with the item's query id; hidden items get no
 * triangles. Non-projected attachments are left unchanged.
 *
 * @param panel the panel
 * @param visual the image visual
 * @param routed the queried attachment, or NULL for the visual's first
 * @param scratch the query scratch (positions and ids, 6 vertices per item)
 * @param vertex_count in: the generated vertex count; out: the sector vertex count
 * @return false on allocation failure or overflow
 */
bool _scene_image_query_project(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* routed,
    DvzSceneQueryScratch* scratch, uint64_t* vertex_count)
{
    ANN(panel);
    ANN(visual);
    ANN(scratch);
    ANN(vertex_count);
    if (!_panel_projected(panel) || !_scene_query_attach_scaled(panel, visual, routed))
        return true;
    const DvzPanelAttach* attach = _scene_query_resolve_attach(panel, visual, routed);
    if (attach == NULL || *vertex_count % 6 != 0)
        return false;
    DvzCoordChain chain = {0};
    _attach_coord_chain(panel, attach, &chain);
    int32_t bucket = 0;
    double ppu = 0.0;
    const double tol_px = DVZ_COORD_TESS_TOLERANCE_PX;
    const double max_ppu =
        _panel_coord_bucket(panel, &bucket, &ppu) ? ldexp(1.0, bucket + 1) : 0.0;
    const uint64_t items = *vertex_count / 6;
    const float* rows = (const float*)scratch->query_positions;

    // Count the pieces first.
    uint32_t* pieces = items > 0 ? (uint32_t*)dvz_calloc(items, sizeof(uint32_t)) : NULL;
    if (items > 0 && pieces == NULL)
        return false;
    uint64_t total = 0;
    for (uint64_t i = 0; i < items; i++)
    {
        ImgPolarItem it = {0};
        if (!_image_polar_item(visual, &chain, &rows[3 * 6 * i], &it))
            continue;
        const double hi = fmax(it.rho_a, it.rho_b);
        const double tol = max_ppu > 0.0 ? tol_px / max_ppu : 1e-3 * hi;
        const double ratio = 1.0 - tol / hi;
        const double step = ratio <= -1.0 ? IMG_TWO_PI : 2.0 * acos(ratio);
        double n = ceil(fabs(it.x1 - it.x0) / step);
        n = n < 1.0 ? 1.0 : (n > IMG_SECTOR_MAX ? IMG_SECTOR_MAX : n);
        pieces[i] = (uint32_t)n;
        total += 6 * (uint64_t)pieces[i];
    }
    if (total > UINT32_MAX)
    {
        dvz_free(pieces);
        log_error("image query request buffer size overflow");
        return false;
    }
    // Keep one inert triangle pair when nothing is drawn: empty buffers are not uploaded.
    const uint64_t count = total > 0 ? total : 6;
    vec3* position = (vec3*)dvz_calloc(count, sizeof(vec3));
    uint32_t* ids = (uint32_t*)dvz_calloc(count, sizeof(uint32_t));
    if (position == NULL || ids == NULL)
    {
        dvz_free(pieces);
        dvz_free(position);
        dvz_free(ids);
        return false;
    }
    uint64_t k = 0;
    for (uint64_t i = 0; i < items; i++)
    {
        ImgPolarItem it = {0};
        if (pieces[i] == 0 || !_image_polar_item(visual, &chain, &rows[3 * 6 * i], &it))
            continue;
        const uint32_t id = scratch->query_ids[6 * i];
        const double lo = fmax(0.0, fmin(it.rho_a, it.rho_b));
        const double hi = fmax(it.rho_a, it.rho_b);
        for (uint32_t p = 0; p < pieces[i]; p++)
        {
            const double a0 = it.x0 + (it.x1 - it.x0) * (double)p / (double)pieces[i];
            const double a1 = it.x0 + (it.x1 - it.x0) * (double)(p + 1) / (double)pieces[i];
            // The chords of the outer arc lie inside it: push them out by the sagitta so the
            // footprint covers the drawn arc.
            const double half = 0.5 * fabs(a1 - a0);
            const double out = hi / fmax(cos(half), 1e-6);
            const double quad[4][2] = {
                {lo * cos(a0), lo * sin(a0)},
                {out * cos(a0), out * sin(a0)},
                {out * cos(a1), out * sin(a1)},
                {lo * cos(a1), lo * sin(a1)}};
            const uint32_t order[6] = {0, 1, 2, 0, 2, 3};
            for (uint32_t j = 0; j < 6; j++)
            {
                position[k][0] = (float)quad[order[j]][0];
                position[k][1] = (float)quad[order[j]][1];
                position[k][2] = (float)it.z;
                ids[k] = id;
                k++;
            }
        }
    }
    dvz_free(pieces);
    dvz_free(scratch->query_positions);
    dvz_free(scratch->query_ids);
    scratch->query_positions = position;
    scratch->query_ids = ids;
    *vertex_count = count;
    return true;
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
    // Projected panels invert the projection at each fragment (image_projected.frag).
    if (_scaled_build_chain(build)->projection.kind != DVZ_COORD_TRANSFORM_NONE)
        return _image_projected_build(visual, build, cache);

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
    uint32_t hidden_count = 0;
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
            hidden_count++;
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
    _scaled_build_set_hidden_items(build, hidden_count);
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
    // Projected rows were already replaced by their sectors (_scene_image_query_project).
    if (rows == NULL || vertex_count == 0 || _panel_projected(panel) ||
        !_scene_query_attach_scaled(panel, visual, routed))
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
