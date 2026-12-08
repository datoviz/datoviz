/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path line modes                                                                              */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "upload.h"



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct DvzPathFiniteScan DvzPathFiniteScan;

/* Result of one walk over a path's finite authored segments. */
struct DvzPathFiniteScan
{
    uint64_t point_count;
    uint64_t finite_segment_count; /* authored edges whose two rows are finite */
    uint64_t run_count;            /* maximal finite runs of at least two rows */
    uint64_t first_finite_row;     /* UINT64_MAX when every row is non-finite */
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _path_line_row_finite(const float* position, uint64_t row);

bool _path_finite_scan(
    const float* position, uint64_t point_count, const uint32_t* subpath_lengths,
    uint32_t subpath_count, uint32_t* out_pairs, uint32_t* out_segment_ids,
    DvzPathFiniteScan* out);

bool _path_line_position(const DvzVisual* visual, const float** out_position, uint64_t* out_count);

bool _path_thin_cache_rebuild(DvzVisual* visual);

void _path_thin_cache_free(DvzPathThinGpuCache* cache);

bool _path_thin_derived_upload_payloads(
    DvzVisual* visual, bool attrs_dirty, DvzVisualUploadPayload* out_payloads,
    uint32_t* out_count);

bool _path_thin_upload_pending(const DvzVisual* visual);

void _path_thin_upload_stage(DvzVisual* visual);

void _path_thin_upload_commit(DvzVisual* visual);

void _path_line_state_free(DvzPathLineState* state);

bool _path_line_query_is_thin(const DvzVisual* visual);

typedef struct DvzSceneQueryBuildContext DvzSceneQueryBuildContext;
typedef struct DvzSceneQueryPlan DvzSceneQueryPlan;

bool _path_thin_query_build(const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan);
