/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Visual point-like query helpers                                                              */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>

#include "../query/internal.h"
#include "_visual_pipeline.h"



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

/**
 * Resolve the query coverage of every row: its uploaded size, and its alpha.
 *
 * @param ctx build context
 * @param sizes retained sizes
 * @param count row count
 * @param out_sizes sizes uploaded for the query, in query target pixels
 * @param out_rows identities whose alpha is set positive exactly for the rows that render
 */
typedef void (*DvzScenePointLikeQueryPrepare)(
    const DvzSceneQueryBuildContext* ctx, const float* sizes, uint32_t count, float* out_sizes,
    DvzSceneQueryIdPayload* out_rows);



typedef struct
{
    const char* label;
    const char* plan_id;
    DvzVisualType metadata_visual_type;
    DvzSceneVisualDescKind desc_kind;
    DvzScenePointLikeKind point_like_kind;
    /* Optional: NULL uploads the retained sizes and draws rows with a positive color alpha. */
    DvzScenePointLikeQueryPrepare prepare;
} DvzScenePointLikeQueryDesc;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _scene_query_point_like_build(
    const DvzSceneQueryBuildContext* ctx, const DvzScenePointLikeQueryDesc* desc,
    DvzSceneQueryPlan* out_plan);

bool _scene_query_point_like_readout(
    const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result);


/**
 * Build a circular query for a point, marker or stock symbol with an explicit pick radius.
 *
 * @param ctx build context
 * @param out_plan query plan
 * @return true on success
 */
bool _scene_query_build_discs(const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan);
