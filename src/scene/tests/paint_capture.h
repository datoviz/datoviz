/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Paint-order test capture: source-over reference math and 64x64 stream readback               */
/*************************************************************************************************/

/* Shared by the panel paint-order tests and the log-scale + paint-order intersection tests.
 * Defined in paint_order.c. */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "datoviz/drp2.h"
#include "datoviz/scene.h"
#include "datoviz/vk/gpu_ctx.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define PO_SIZE  64
#define PO_BYTES (PO_SIZE * PO_SIZE * 4)
#define PO_TOL   2



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef struct
{
    double rgb[3]; /* working-space value: linear light, or encoded for the legacy pipeline */
} PoWork;



/*************************************************************************************************/
/*  Source-over reference                                                                        */
/*************************************************************************************************/

void _po_over(bool legacy, PoWork* dst, DvzColor src);

int _po_byte(bool legacy, const PoWork* work, uint32_t channel);

bool _po_match(const uint8_t* pixel, bool legacy, const PoWork* expected, const char* label);

bool _po_distinct(bool la, const PoWork* a, bool lb, const PoWork* b);

bool _po_emits(DvzFigure* figure, DvzDiagnosticReport* report);

bool _po_report_contains(const DvzDiagnosticReport* report, const char* needle);



#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
/*************************************************************************************************/
/*  GPU capture                                                                                  */
/*************************************************************************************************/

typedef struct
{
    DvzGpuCtx* ctx;
    DvzDrp2Runtime* runtime;
    uint32_t serial;
    bool keep_runtime; /* reuse the runtime: later captures continue the same figure's frames */
    /* WGSL export mode: emit WebGPU streams with a readback instead of rendering natively. */
    bool wgsl;
    const char* export_dir; /* optional output directory for streams and expectations */
    FILE* manifest;         /* expectation lines, one JSON object per probe */
    char name[64];          /* current stream name */
} PoCapture;

DvzGpuCtx* _po_gpu(TstContext* suite);

void _po_expect(
    PoCapture* capture, bool legacy, uint32_t x, uint32_t y, const PoWork* expected,
    const PoWork* reject, const char* label);

bool _po_capture(PoCapture* capture, DvzFigure* figure, bool legacy, uint8_t* pixels);

void _po_capture_destroy(PoCapture* capture);

const uint8_t* _po_brightest(const uint8_t* pixels);
#endif
