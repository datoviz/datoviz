/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  RC4 scientific 3D test harness                                                               */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/app.h"
#include "datoviz/scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct TstScientificCapture TstScientificCapture;

/* One offscreen RGBA capture; `rgba` is owned by the capture and freed by the release helper. */
struct TstScientificCapture
{
    bool skipped;
    uint32_t width;
    uint32_t height;
    uint8_t* rgba;
};



/*************************************************************************************************/
/*  Shared helpers (implemented in app.c)                                                        */
/*************************************************************************************************/

/**
 * Register one GPU case on the shared scene-app GPU fixture with Vulkan validation hooks.
 *
 * @param suite test suite
 * @param name case name and function name
 * @param test case function
 * @param tags case tags
 */
void _test_scientific_add_gpu_case(
    TstSuite* suite, const char* name, TstFunction test, const char* tags);

/**
 * Create an app on the shared GPU fixture, or skip the case when the fixture is unavailable.
 *
 * @param suite active test context
 * @param scene scene borrowed by the app
 * @return app, or NULL after a skip
 */
DvzApp* _test_scientific_app(TstContext* suite, DvzScene* scene);

/**
 * Check whether the app fixture can exercise per-sample shading.
 *
 * @param suite active test context
 * @return true when enabled, otherwise mark the test skipped
 */
bool _test_scientific_sample_shading(TstContext* suite);

/**
 * Borrow the active shared fixture's GPU resources for lifecycle assertions.
 *
 * @param suite active test context
 * @return borrowed resources, or an empty bundle when the fixture is unavailable
 */
DvzAppResources _test_scientific_resources(TstContext* suite);

/**
 * Render a figure offscreen for a number of frames and capture its RGBA pixels.
 *
 * The app is created on the shared GPU fixture and destroyed before returning. `skipped` is set
 * when the GPU fixture is unavailable; the case has then already been marked skipped.
 *
 * @param suite active test context
 * @param scene scene borrowed by the app
 * @param figure figure to render
 * @param width capture width
 * @param height capture height
 * @param frames number of frames to run before capturing (at least 1)
 * @return the capture
 */
TstScientificCapture _test_scientific_capture(
    TstContext* suite, DvzScene* scene, DvzFigure* figure, uint32_t width, uint32_t height,
    uint32_t frames);

/**
 * Release capture pixels.
 *
 * @param capture capture to release
 */
void _test_scientific_capture_release(TstScientificCapture* capture);

/**
 * Return one RGBA pixel of a capture (top-left origin).
 *
 * @param capture capture
 * @param x column
 * @param y row
 * @return pointer to four bytes
 */
const uint8_t* _test_scientific_pixel(const TstScientificCapture* capture, uint32_t x, uint32_t y);



/*************************************************************************************************/
/*  Per-packet registration hooks (one owner per file)                                           */
/*************************************************************************************************/

/* src/scene/tests/scientific_contracts.c (integration owner). */
void _test_scientific_contracts_register(TstSuite* suite, const char* tags);

/* src/scene/tests/scientific_oit.c (T01: WBOIT item-state compatibility). */
void _test_scientific_oit_register(TstSuite* suite, const char* tags);

/* src/scene/tests/scientific_points.c (T02: point WBOIT). */
void _test_scientific_points_register(TstSuite* suite, const char* tags);

/* src/scene/tests/path_rectangle.c (single-paint rectangles). */
void _test_path_rectangle_register(TstSuite* suite, const char* tags);

/* src/scene/tests/scientific_planes.c (T03: textured-plane WBOIT and MASK). */
void _test_stock_marker_register(TstSuite* suite, const char* tags);
void _test_marker_symbols_register(TstSuite* suite, const char* tags);
void _test_surface_quads_register(TstSuite* suite, const char* tags);
void _test_scientific_planes_register(TstSuite* suite, const char* tags);

/* src/scene/tests/marker_query.c (circular marker and stock batch item queries). */
void _test_marker_query_register(TstSuite* suite, const char* tags);

/* src/scene/tests/scientific_queries.c (T05: cross-visual query arbitration). */
void _test_scientific_queries_register(TstSuite* suite, const char* tags);

/* src/scene/tests/paint_queries.c (RC4: ordered paint queries). */
void _test_paint_queries_register(TstSuite* suite, const char* tags);

/* src/scene/tests/scientific_freshness.c (T06: query freshness and stationary refresh). */
void _test_scientific_freshness_register(TstSuite* suite, const char* tags);

/* src/scene/tests/path_envelope_query_gpu.c (CP3: envelope query blockers). */
void _test_path_envelope_query_gpu_register(TstSuite* suite, const char* tags);

/* src/scene/tests/path_envelope_lifecycle_gpu.c (persistent native lifecycle). */
void _test_path_envelope_lifecycle_gpu_register(TstSuite* suite, const char* tags);

void _test_path_dash_gpu_register(TstSuite* suite, const char* tags);
void _test_axis_scale_gpu_register(TstSuite* suite, const char* tags);

/* src/scene/tests/axes3d_gpu.c (ARCH-3D-1 stage 3D-3 real-GPU qualification). */
void _test_axes3d_gpu_register(TstSuite* suite, const char* tags);
