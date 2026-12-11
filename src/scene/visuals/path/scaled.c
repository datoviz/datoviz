/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path scaled geometry on nonlinear 2D axes                                                    */
/*************************************************************************************************/

/*
 * Stroked paths rebuild their whole stroke bundle from scaled positions, so finite runs, flags
 * and distances follow the scaled geometry and a masked value breaks a run like a NaN source
 * value. Thin paths scale their positions and rebuild the finite-run index.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/internal.h"

#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_scene.h"
#include "core/panel_layout_internal.h"
#include "path/line_mode.h"
#include "registry/registry.h"
#include "scene_emit/scale_build.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/cache.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether the current path lowering has a scaled form (thin or stroked).
 *
 * @param visual the path visual
 * @param lowering the resolved lowering
 * @return whether the path can draw on a nonlinear axis
 */
bool _scene_path_scaled_supported(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    (void)visual;
    ANN(lowering);
    return lowering->path_thin_cache != NULL ||
           lowering->renderable_kind == DVZ_RENDERABLE_PATH_STROKE;
}


/**
 * Fold the path inputs of the scaled build into a variant stamp.
 *
 * @param figure the figure (screen scale of path distances)
 * @param visual the path visual
 * @param lowering the resolved lowering
 * @param h the current stamp
 * @return the new stamp
 */
uint64_t _scene_path_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h)
{
    (void)lowering;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    h = _scaled_build_hash(h, &path->line.subpaths_version, sizeof(path->line.subpaths_version));
    h = _scaled_build_hash(h, &path->subpath_count, sizeof(path->subpath_count));
    if (path->subpath_lengths != NULL)
        h = _scaled_build_hash(h, path->subpath_lengths, path->subpath_count * sizeof(uint32_t));
    h = _scaled_build_hash(h, &path->gap_start_px, sizeof(float));
    h = _scaled_build_hash(h, &path->gap_end_px, sizeof(float));
    float screen = _scene_screen_scale(figure);
    return _scaled_build_hash(h, &screen, sizeof(screen));
}


static bool _path_scaled_stroke(DvzVisual* visual, DvzScaledBuild* build)
{
    const float* position = NULL;
    uint64_t count = 0;
    if (!_path_line_position(visual, &position, &count) || !_path_stroke_source_usable(visual))
    {
        _scaled_build_unusable(build);
        return true;
    }
    void** slot = _scaled_build_family_data(build);
    if (*slot == NULL)
    {
        *slot = dvz_calloc(1, sizeof(DvzPathGpuCache));
        if (*slot == NULL)
            return false;
    }
    DvzPathGpuCache* cache = (DvzPathGpuCache*)*slot;

    float* scaled = (float*)dvz_calloc(count * 3, sizeof(float));
    if (scaled == NULL)
        return false;
    _scaled_build_apply(visual, _scaled_build_scales(build), position, scaled, count, 3);
    bool ok = _path_stroke_cache_build(visual, cache, scaled);
    dvz_free(scaled);
    if (!ok)
    {
        // Unusable attributes set invalid_skip; an allocation failure leaves the cache dirty.
        if (cache->invalid_skip)
            _scaled_build_unusable(build);
        return cache->invalid_skip;
    }

    // The bundle payloads borrow the family cache, which lives as long as the variant.
    uint32_t payload_count = 0;
    DvzVisualUploadPayload payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
    if (!_path_stroke_bundle_payloads(cache, payloads, &payload_count))
        return false;
    for (uint32_t i = 0; i < payload_count; i++)
    {
        DvzVisualUploadPayload* out = _scaled_build_add(
            build, payloads[i].name, NULL, payloads[i].data, payloads[i].item_size,
            payloads[i].item_count);
        if (out == NULL)
            return false;
        *out = payloads[i];
    }
    _scaled_build_set_vertex_count(build, cache->vertex_count);
    _scaled_build_set_index_count(build, cache->index_count);
    return true;
}


static bool _path_scaled_thin(DvzVisual* visual, DvzScaledBuild* build)
{
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const float* position = NULL;
    uint64_t count = 0;
    if (!_path_line_position(visual, &position, &count) || count == 0 || count > UINT32_MAX)
    {
        _scaled_build_unusable(build);
        return true;
    }
    float* scaled = (float*)dvz_calloc(count * 3, sizeof(float));
    if (scaled == NULL)
        return false;
    _scaled_build_apply(visual, _scaled_build_scales(build), position, scaled, count, 3);
    if (_scaled_build_add(build, "position", scaled, NULL, 3 * sizeof(float), count) == NULL)
        return false;

    DvzPathFiniteScan scan = {0};
    if (!_path_finite_scan(
            scaled, count, path->subpath_lengths, path->subpath_count, NULL, NULL, &scan))
    {
        _scaled_build_unusable(build);
        return true;
    }
    uint64_t pairs = scan.finite_segment_count > 0 ? scan.finite_segment_count : 1;
    if (2 * pairs > UINT32_MAX)
        return false;
    uint32_t* indices = (uint32_t*)dvz_calloc(2 * pairs, sizeof(uint32_t));
    if (indices == NULL)
        return false;
    if (scan.finite_segment_count > 0)
    {
        DvzPathFiniteScan filled = {0};
        if (!_path_finite_scan(
                scaled, count, path->subpath_lengths, path->subpath_count, indices, NULL,
                &filled))
        {
            dvz_free(indices);
            return false;
        }
    }
    else
    {
        // Same inert pair as the source thin index: no finite edge rasterizes nothing.
        uint64_t row = scan.first_finite_row != UINT64_MAX ? scan.first_finite_row : 0;
        indices[0] = (uint32_t)row;
        indices[1] = (uint32_t)row;
    }
    DvzVisualUploadPayload* index =
        _scaled_build_add(build, "index", indices, NULL, sizeof(uint32_t), 2 * pairs);
    if (index == NULL)
        return false;
    index->index = true;
    _scaled_build_set_index_count(build, 2 * pairs);
    if (visual->ops != NULL && visual->ops->upload_position_topology)
        _scaled_build_set_topology(build, _scene_visual_lowering_position_topology(visual));
    return true;
}


/**
 * Build the scaled payloads of a path for its current lowering.
 *
 * @param visual the path visual
 * @param lowering the resolved lowering
 * @param build the build handle
 * @return false on allocation failure
 */
bool _scene_path_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build)
{
    ANN(visual);
    ANN(lowering);
    if (lowering->path_thin_cache != NULL)
        return _path_scaled_thin(visual, build);
    return _path_scaled_stroke(visual, build);
}


/**
 * Release the stroke bundle a scaled path variant owns.
 *
 * @param family_data the DvzPathGpuCache slot, or NULL
 */
void _scene_path_scaled_free(void* family_data)
{
    if (family_data == NULL)
        return;
    _path_stroke_gpu_cache_free((DvzPathGpuCache*)family_data);
    dvz_free(family_data);
}
