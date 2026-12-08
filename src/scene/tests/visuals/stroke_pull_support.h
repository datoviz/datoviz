/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Storage-pulled stroke-quad test support                                                      */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "common.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

#define TEST_STROKE_PULL_MAX_DRAWS 16u
#define TEST_STROKE_PULL_PAYLOADS  5u

/* Payload slots of the stream facts and the shadow, in upload order. */
#define TEST_STROKE_PULL_START 0u
#define TEST_STROKE_PULL_END   1u
#define TEST_STROKE_PULL_COLOR 2u
#define TEST_STROKE_PULL_WIDTH 3u
#define TEST_STROKE_PULL_INDEX 4u

/* Emitted DRP2 facts of one stroke-quad (segment or straight-vector) visual. */
typedef struct
{
    uint32_t pipeline_count;
    bool all_pipelines_pulled;
    uint32_t draw_count;
    const DvzDrp2Command* draws[TEST_STROKE_PULL_MAX_DRAWS];
    uint32_t set_vertex_buffer_count;
    /* Set-1 bind groups bound right before each indexed draw. */
    uint64_t draw_set1[TEST_STROKE_PULL_MAX_DRAWS];
    /* Last write of each payload in this stream, or NULL when the payload was not written. */
    const DvzDrp2Command* writes[TEST_STROKE_PULL_PAYLOADS];
    uint32_t write_count;
    /* Buffers created in this stream for each payload, or NULL. */
    const DvzDrp2Command* creates[TEST_STROKE_PULL_PAYLOADS];
} TestStrokePullStream;

/*
 * Bytes the GPU buffers of one stroke-quad visual hold, rebuilt from the writes of every stream
 * emitted so far. Unchanged payloads are not written again, so one stream alone does not hold
 * every row.
 */
typedef struct
{
    uint8_t* bytes[TEST_STROKE_PULL_PAYLOADS];
    uint64_t size[TEST_STROKE_PULL_PAYLOADS];     /* logical bytes of the latest write */
    uint64_t capacity[TEST_STROKE_PULL_PAYLOADS]; /* allocated shadow bytes */
} TestStrokePullShadow;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _test_stroke_pull_layout(const DvzDrp2Command* cmd);

void _test_stroke_pull_scan(
    const DvzDrp2CommandStream* stream, const char* pipeline_prefix, TestStrokePullStream* out);

bool _test_stroke_pull_shadow_apply(TestStrokePullShadow* shadow, const TestStrokePullStream* facts);

void _test_stroke_pull_shadow_destroy(TestStrokePullShadow* shadow);

int _test_stroke_pull_check_draws(
    const TestStrokePullStream* facts, uint64_t item_count, uint64_t window_items,
    bool expect_pipeline);

int _test_stroke_pull_check_rows(
    const TestStrokePullShadow* shadow, const float* start, const float* end,
    const DvzColor* colors, const float* widths, uint64_t count, uint64_t window_items);

const DvzDrp2Command*
_test_stroke_pull_bind_group(const DvzDrp2CommandStream* stream, uint64_t bind_group_id);

DvzDrp2CommandStream* _test_stroke_pull_emit(DvzFigure* figure, DvzSceneShaderFormat format);

DvzDrp2CommandStream* _test_stroke_pull_emit_caps(
    DvzFigure* figure, DvzSceneShaderFormat format, const DvzCapabilitySnapshot* caps);

const DvzDrp2Command*
_test_stroke_pull_find_write(const DvzDrp2CommandStream* stream, const char* suffix);
