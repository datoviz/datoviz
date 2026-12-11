/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scaled geometry builders: family-facing API of the axis-scale stage                         */
/*************************************************************************************************/

/*
 * A visual family that can draw on a panel with a log or symlog axis provides `scaled_build` in
 * its family ops (optionally `scaled_supported`, `scaled_stamp` and `scaled_free`). The stage
 * calls the builder with a transient build handle when the variant stamp changes; the builder
 * adds the payloads that depend on positions, computed from the retained source with
 * `_scaled_build_apply()`, and never modifies the source.
 */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "_scene.h"
#include "core/coord_transform_internal.h"
#include "upload.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

/* Floats per vertex of the image inverse-sampling payload "image_warp": x warp (kind, linthresh,
 * slope, log10 base), y warp, data rect (x0, x1, y0, y1), texture rect (u0, v0, u1, v1). */
#define DVZ_SCALE_IMAGE_WARP_FLOATS 16



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzScaledBuild DvzScaledBuild;
typedef struct DvzVisualLowering DvzVisualLowering;



/*************************************************************************************************/
/*  Build handle                                                                                 */
/*************************************************************************************************/

/**
 * Return the x and y scales of the variant being built.
 *
 * @param build the build handle
 * @return two scale descriptors, x then y
 */
const DvzAxisScaleDesc* _scaled_build_scales(const DvzScaledBuild* build);


/**
 * Return the coordinate chain (scales, then projection) of the variant being built.
 *
 * @param build the build handle
 * @return the chain
 */
const DvzCoordChain* _scaled_build_chain(const DvzScaledBuild* build);


/**
 * Map rows through the visual local transform, the axis scales and the panel projection, in
 * float64, and store them as float32. Rows outside the projection's validity domain become NaN.
 *
 * @param visual the visual (local transform)
 * @param chain the coordinate chain
 * @param src source rows
 * @param dst destination rows, may alias `src`
 * @param count row count
 * @param components floats per row, 2 or 3 (Z is copied)
 */
void _scaled_build_apply_chain(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* src, float* dst,
    uint64_t count, uint32_t components);


/**
 * Map rows through the visual local transform, then the axis scales, in float64.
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
    uint64_t count, uint32_t components);


/**
 * Add one payload to the variant.
 *
 * @param build the build handle
 * @param name the payload name, matching the source payload
 * @param owned rows allocated with dvz_calloc and owned by the variant from now on, or NULL
 * @param data borrowed rows when `owned` is NULL; they must outlive the variant build
 * @param item_size row size in bytes
 * @param item_count row count
 * @return the added payload, for optional fields, or NULL on overflow (`owned` is freed)
 */
DvzVisualUploadPayload* _scaled_build_add(
    DvzScaledBuild* build, const char* name, void* owned, const void* data, uint32_t item_size,
    uint64_t item_count);


/**
 * Override the draw vertex count of the attachment.
 *
 * @param build the build handle
 * @param count the vertex count
 */
void _scaled_build_set_vertex_count(DvzScaledBuild* build, uint64_t count);


/**
 * Override the draw index count of the attachment.
 *
 * @param build the build handle
 * @param count the index count
 */
void _scaled_build_set_index_count(DvzScaledBuild* build, uint64_t count);


/**
 * Set the position topology passed with the uploads.
 *
 * @param build the build handle
 * @param topology the topology, 0 for none
 */
void _scaled_build_set_topology(DvzScaledBuild* build, uint32_t topology);


/**
 * Mark the variant as an inverse-sampled image (its draw binds the "image_warp" payload).
 *
 * @param build the build handle
 */
void _scaled_build_set_image(DvzScaledBuild* build);


/**
 * Mark the variant as a projected inverse-sampled image: its "image_warp" rows invert the panel
 * projection (see image_projected.frag).
 *
 * @param build the build handle
 */
void _scaled_build_set_image_projected(DvzScaledBuild* build);


/**
 * Record the tessellation diagnostics of the variant being built.
 *
 * @param build the build handle
 * @param report the diagnostics
 */
void _scaled_build_set_tess(DvzScaledBuild* build, const DvzCoordTessReport* report);


/**
 * Record how many items of the build are not drawn (hidden image items).
 *
 * @param build the build
 * @param count hidden item count
 */
void _scaled_build_set_hidden_items(DvzScaledBuild* build, uint32_t count);



/**
 * Mark the current source as unusable: the attachment is not drawn until the source changes.
 *
 * @param build the build handle
 */
void _scaled_build_unusable(DvzScaledBuild* build);


/**
 * Return whether the build was marked unusable.
 *
 * @param build the build handle
 * @return whether the attachment will not be drawn
 */
bool _scaled_build_is_unusable(const DvzScaledBuild* build);


/**
 * Return the family-owned slot of the variant, released with the family `scaled_free` op.
 *
 * @param build the build handle
 * @return the slot, NULL until the family stores something
 */
void** _scaled_build_family_data(DvzScaledBuild* build);


/**
 * Return true the first time a visual asks, so a family warning is logged once per visual.
 *
 * @param build the build handle
 * @return whether to log the warning
 */
bool _scaled_build_warn_once(DvzScaledBuild* build);


/**
 * Fold bytes into a variant stamp (FNV-1a).
 *
 * @param h the current stamp
 * @param data the bytes
 * @param size the byte count
 * @return the new stamp
 */
uint64_t _scaled_build_hash(uint64_t h, const void* data, size_t size);



/*************************************************************************************************/
/*  Dense position attributes                                                                    */
/*************************************************************************************************/

/**
 * Return whether every position-like attribute is a retained CPU vec2 or vec3 array.
 *
 * @param visual the visual
 * @param lowering the resolved lowering
 * @return whether the dense attributes can be scaled
 */
bool _scene_scaled_supported_dense(const DvzVisual* visual, const DvzVisualLowering* lowering);


/**
 * Scale every position-like attribute of a dense visual.
 *
 * @param visual the visual
 * @param lowering the resolved lowering
 * @param build the build handle
 * @return false on allocation failure
 */
bool _scene_scaled_build_dense(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build);
