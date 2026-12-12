/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  3D record layout probe table                                                                 */
/*************************************************************************************************/

/*
 * Field offsets and sizes of the public 3D records named by stage 3D-4 (`DvzPanelDataBox3D`,
 * `DvzAxes3DStyle`, `DvzAxes3DSelection`) plus their nested or related records. The table is
 * computed by the compiler from the public headers. The WASM module exports it through
 * `dvz_wasm_api_layout_probe()` and `tools/wasm_layout_probe_native.c` prints the same table for
 * the host ABI, so the two can be compared with each other and with the generated ctypes
 * bindings. This is a diagnostic, not a browser contract: browser wrappers pass scalars.
 */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stddef.h>
#include <stdint.h>

#include "datoviz/scene/types.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct
{
    const char* name;
    uint32_t offset;
    uint32_t size;
} DvzWasmLayoutField;

typedef struct
{
    const char* name;
    uint32_t size;
    uint32_t align;
    uint32_t field_count;
    const DvzWasmLayoutField* fields;
} DvzWasmLayoutRecord;



/*************************************************************************************************/
/*  Table                                                                                        */
/*************************************************************************************************/

#define DVZ_WASM_LAYOUT_FIELD(T, f)                                                               \
    {                                                                                             \
        #f, (uint32_t)offsetof(T, f), (uint32_t)sizeof(((T*)0)->f)                                \
    }

#define DVZ_WASM_LAYOUT_RECORD(T, fields)                                                         \
    {                                                                                             \
        #T, (uint32_t)sizeof(T), (uint32_t) _Alignof(T),                                          \
            (uint32_t)(sizeof(fields) / sizeof(fields[0])), fields                                \
    }

static const DvzWasmLayoutField DVZ_WASM_LAYOUT_DATA_BOX3D[] = {
    DVZ_WASM_LAYOUT_FIELD(DvzPanelDataBox3D, struct_size),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelDataBox3D, flags),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelDataBox3D, limits),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelDataBox3D, box_aspect),
};

static const DvzWasmLayoutField DVZ_WASM_LAYOUT_STROKE_DASH[] = {
    DVZ_WASM_LAYOUT_FIELD(DvzStrokeDash, count),
    DVZ_WASM_LAYOUT_FIELD(DvzStrokeDash, pattern_px),
    DVZ_WASM_LAYOUT_FIELD(DvzStrokeDash, offset_px),
    DVZ_WASM_LAYOUT_FIELD(DvzStrokeDash, cap),
};

static const DvzWasmLayoutField DVZ_WASM_LAYOUT_AXES3D_STYLE[] = {
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, struct_size),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, flags),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, pane_color),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, grid_color),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, axis_color),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, grid_width_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, axis_width_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, tick_length_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, tick_width_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, tick_label_size_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, tick_label_gap_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, axis_label_size_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, axis_label_gap_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DStyle, grid_dash),
};

static const DvzWasmLayoutField DVZ_WASM_LAYOUT_AXES3D_SELECTION[] = {
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, struct_size),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, flags),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, camera_revision),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, status),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, far_side),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, tick_edge),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, outward_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, edge_length_px),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, label_angle_deg),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, tick_target),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, labels_hidden),
    DVZ_WASM_LAYOUT_FIELD(DvzAxes3DSelection, culled_labels),
};

static const DvzWasmLayoutField DVZ_WASM_LAYOUT_VIEW3D_STATE[] = {
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, struct_size),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, flags),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, view_id),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, revision),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, enabled),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, view),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, projection),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, has_explicit_orthographic_bounds),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, orthographic_bounds),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, model_matrix),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, view_matrix),
    DVZ_WASM_LAYOUT_FIELD(DvzPanelView3DState, projection_matrix),
};

static const DvzWasmLayoutRecord DVZ_WASM_LAYOUT_RECORDS[] = {
    DVZ_WASM_LAYOUT_RECORD(DvzPanelDataBox3D, DVZ_WASM_LAYOUT_DATA_BOX3D),
    DVZ_WASM_LAYOUT_RECORD(DvzAxes3DStyle, DVZ_WASM_LAYOUT_AXES3D_STYLE),
    DVZ_WASM_LAYOUT_RECORD(DvzAxes3DSelection, DVZ_WASM_LAYOUT_AXES3D_SELECTION),
    DVZ_WASM_LAYOUT_RECORD(DvzStrokeDash, DVZ_WASM_LAYOUT_STROKE_DASH),
    DVZ_WASM_LAYOUT_RECORD(DvzPanelView3DState, DVZ_WASM_LAYOUT_VIEW3D_STATE),
};

#define DVZ_WASM_LAYOUT_RECORD_COUNT                                                              \
    ((uint32_t)(sizeof(DVZ_WASM_LAYOUT_RECORDS) / sizeof(DVZ_WASM_LAYOUT_RECORDS[0])))
