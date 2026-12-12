/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 3D axes internals                                                                      */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Constants (axes3d_far_panes_v1, with the prototype amendments A-D)                           */
/*************************************************************************************************/

#define DVZ_AXES3D_LABEL_FOLD_LO_DEG  (-75.0) /* label angle folded into (-75, 105] */
#define DVZ_AXES3D_PX_PER_TICK        45.0    /* auto tick target: one tick per 45 px */
#define DVZ_AXES3D_TICK_TARGET_MIN    2u
#define DVZ_AXES3D_TICK_TARGET_MAX    6u
#define DVZ_AXES3D_MIN_LABEL_EDGE_PX  40.0  /* hide tick labels on a shorter tick edge */
#define DVZ_AXES3D_COLLINEAR_MIN_Z_PX 100.0 /* X/Y edge rejection needs a Z edge this long */
#define DVZ_AXES3D_COLLINEAR_MAX_DEG  30.0
#define DVZ_AXES3D_OUTWARD_MIN_PX     1e-3
#define DVZ_AXES3D_LABEL_CULL_GROW_PX 2.0f

/* Selection status, as reported by DvzAxes3DSelection.status. */
#define DVZ_AXES3D_STATUS_OK            0u
#define DVZ_AXES3D_STATUS_BEHIND_CAMERA 1u
#define DVZ_AXES3D_STATUS_DEGENERATE    2u
#define DVZ_AXES3D_STATUS_NO_DATA_BOX   3u

#define DVZ_AXES3D_MAX_TICKS  64u
#define DVZ_AXES3D_LABEL_SIZE 128u
#define DVZ_AXES3D_PARTS_ALL  0x07u



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

/* Camera-side input of the selection rule. Matrices are float64, column-major (cglm layout). */
typedef struct DvzAxes3DRuleInput
{
    double limits[3][2];       /* DATA limits, lo < hi */
    double data_to_eye[4][4];  /* DATA -> eye space; camera looks down -z */
    double data_to_clip[4][4]; /* DATA -> clip space */
    double viewport_px[2];     /* width, height of the drawn viewport, logical pixels */
} DvzAxes3DRuleInput;


/* Per-axis result of the selection rule. */
typedef struct DvzAxes3DRuleAxis
{
    uint32_t far_side;     /* 0 lo, 1 hi */
    uint32_t edge_side[2]; /* sides of the tick edge on the other two axes (b < c) */
    uint32_t tick_edge;    /* edge_side[0] | edge_side[1] << 1 */
    double outward_px[2];  /* unit screen vector, y down */
    double edge_px[2][2];  /* projected tick-edge endpoints, lo then hi, y down */
    double edge_length_px;
    double label_angle_deg; /* counter-clockwise, folded into (-75, 105] */
    uint32_t tick_target;
    bool labels_hidden;
} DvzAxes3DRuleAxis;



/* Ticks of one axis for one frame. */
typedef struct DvzAxes3DTicks
{
    uint32_t count;
    double values[DVZ_AXES3D_MAX_TICKS];
    char labels[DVZ_AXES3D_MAX_TICKS][DVZ_AXES3D_LABEL_SIZE];
    char offset_label[DVZ_AXES3D_LABEL_SIZE]; /* "" unless the labels are offset residuals */
} DvzAxes3DTicks;


/* Panel-owned 3D axes. Visuals are scene-owned generated visuals attached to the panel. */
struct DvzAxes3D
{
    DvzPanel* panel;
    bool visible;
    uint32_t parts[3];
    char labels[3][DVZ_AXES3D_LABEL_SIZE];
    uint8_t label_markup[3];
    DvzAxisTickPolicy tick_policy[3];
    bool explicit_ticks[3];
    bool explicit_labels[3];
    uint32_t explicit_count[3];
    double explicit_values[3][DVZ_AXES3D_MAX_TICKS];
    char explicit_text[3][DVZ_AXES3D_MAX_TICKS][DVZ_AXES3D_LABEL_SIZE];
    DvzAxes3DStyle style;

    DvzVisual* pane;  /* primitive triangles, DATA, opaque phase below the data */
    DvzVisual* grid;  /* stroked path, DATA, opaque phase below the data, GPU dash */
    DvzVisual* lines; /* segments, PANEL_PIXEL, overlay phase */
    DvzVisual* text;  /* adornment text, PANEL_PIXEL, overlay phase */

    /* Change detection: the overlay is rebuilt when the camera-side input changes, the panes and
     * grids only when the geometry key changes. */
    bool dirty;
    bool input_valid;
    DvzAxes3DRuleInput input;
    float plot_offset_px[2];
    float user_scale;
    float screen_scale;
    bool key_valid;
    uint32_t key_far[3];
    double key_limits[3][2];
    double key_aspect[3];
    uint8_t key_pane[3][4];
    uint32_t key_tick_count[3];
    double key_ticks[3][DVZ_AXES3D_MAX_TICKS];

    bool has_selection;
    uint64_t camera_revision;
    DvzAxes3DSelection selection[3];
    DvzAxes3DTicks ticks[3];
    DvzAxis* label_axis; /* zeroed shadow axis for the 2D tick formatter (owned) */

    /* Union of the drawn text boxes of the last prepared frame, panel pixels (x0, y0, x1, y1). */
    bool has_text_bounds;
    float text_bounds[4];

    /* Internal counters for tests: prepared camera revisions and pane/grid rebuilds. */
    uint64_t overlay_rebuilds;
    uint64_t geometry_rebuilds;
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

double _axes3d_fold_label_angle(double deg);

void _axes3d_tick_label_anchor(const double outward[2], float out[2]);

void _axes3d_counter_rotate_offset(const double offset[2], double angle_deg, double out[2]);

double _axes3d_axis_label_distance(
    const double outward[2], double angle_deg, double label_w, double label_h, double tick_label_w,
    double tick_label_h, double tick_length, double tick_gap, double label_gap);

bool _axes3d_project_px(const DvzAxes3DRuleInput* input, const double p[3], double out[2]);

double _axes3d_depth(const DvzAxes3DRuleInput* input, const double p[3]);

bool _axes3d_perspective_eye(const DvzAxes3DRuleInput* input, double out[3]);

uint32_t _axes3d_rule_select(const DvzAxes3DRuleInput* input, DvzAxes3DRuleAxis out[3]);

uint32_t
_axes3d_cull_boxes(const float (*boxes)[4], const bool* candidate, uint32_t count, bool* kept);

uint32_t _axes3d_tick_target(const DvzAxisTickPolicy* policy, double edge_length_px);

void _axes3d_auto_ticks(double lo, double hi, uint32_t target, DvzAxes3DTicks* out);
