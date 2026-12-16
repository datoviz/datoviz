/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene axis internals                                                                         */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "core/generated_visual_policy.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define AXIS_EPS 1e-12
#define AXIS_TEXT_TICK_SIZE 11.0f
#define AXIS_TEXT_LABEL_SIZE 13.0f
#define AXIS_TEXT_TICK_GAP 6.0f
#define AXIS_TEXT_LABEL_GAP 16.0f
#define AXIS_TEXT_Y_LABEL_ANGLE +1.57079632679f
#define AXIS_ROTATED_OVERHANG_PAD_PX 4.0f



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzAxisTickPolicy _axis_default_tick_policy(void);

DvzAxisStyle _axis_default_style(void);

void _axis_tick_span(
    DvzAxisTickDirection direction, float length, float* out_outward, float* out_inward);

float _axis_tick_outward_px(const DvzAxis* axis);

float _axis_mark_outward_px(const DvzAxis* axis);

float _axis_mark_outward_drawn_px(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, float x0, float x1, float y0,
    float y1);

// Axis mark roles grouped by dash onto shared guide path visuals (see _axis_mark_groups()).
typedef enum
{
    AXIS_MARK_ROLE_MAJOR = 0,
    AXIS_MARK_ROLE_MINOR,
    AXIS_MARK_ROLE_SPINE,
    AXIS_MARK_ROLE_COUNT,
} AxisMarkRole;



bool _axis_dim_supported(DvzDim dim);

void _axis_mark_dirty(DvzAxis* axis);
void _axis_mark_view_dirty(DvzAxis* axis);

DvzAxis* _panel_axis_slot(DvzPanel* panel, DvzDim dim);

void _axis_init(DvzAxis* axis, DvzPanel* panel, DvzDim dim);

void _axis_plot_interval(const DvzAxis* axis, float* out_min, float* out_max);

float _axis_data_to_visual(
    double value, double min, double max, float visual_min, float visual_max);

float _axis_scaled_data_to_visual(
    const DvzAxis* axis, double value, double min, double max, float visual_min,
    float visual_max);

float _axis_inverse_panzoom_coord(
    const float extent[4], uint32_t lo_idx, uint32_t hi_idx, float value);

float _axis_forward_panzoom_coord(
    const float extent[4], uint32_t lo_idx, uint32_t hi_idx, float value);

float _axis_data_to_source_visual(const DvzAxis* axis, double value);

float _axis_panzoom_scale(const float extent[4], DvzDim dim);

bool _axis_visible_domain(const DvzAxis* axis, double* out_min, double* out_max);
DvzAxisSide _axis_resolved_side(const DvzAxis* axis);
bool _axis_side_valid(DvzDim dim, DvzAxisSide side);
bool _axis_far_side(const DvzAxis* axis);
DvzAxisSide _axis_opposite_side(const DvzAxis* axis);
bool _axis_committed_mode(const DvzAxis* axis);
bool _axis_maxn_axis_supported(const DvzAxis* axis);
int _axis_percent_auto_decimals(double xmax, double vmin, double vmax);
bool _axis_format_label(
    const DvzAxisTickPolicy* policy, double value, double vmin, double vmax,
    char out[DVZ_AXIS_MAJOR_LABEL_SIZE]);
void _axis_maxn_reset(DvzAxis* axis);
bool _axis_maxn_resolve(DvzAxis* axis, double start, double end);
const DvzAxis* _scene_panel_axis_on_side(const DvzPanel* panel, DvzAxisSide side);
float _axis_side_band_px(const DvzAxis* axis);
bool _axis_label_room(const DvzAxis* axis, float* out_across, float* out_lo, float* out_hi);
bool _axis_tick_labels_fit(DvzAxis* axis, bool replacement);
bool _axis_convert_valid(const DvzAxisConvertDesc* desc);
double _axis_convert_apply(const DvzAxisConvertDesc* desc, double x, bool inverse);
bool _axis_secondary_visible(const DvzAxis* axis, double* out_min, double* out_max);
bool _axis_secondary_visible_ex(
    const DvzAxis* axis, double* out_min, double* out_max, bool* out_partial);
bool _axis_secondary_to_parent(
    const DvzAxis* axis, double value, const DvzAxis** out_parent, double* out_value);

bool _axis_visible_sorted_interval(const DvzAxis* axis, double* out_min, double* out_max);
const DvzAxisScaleDesc* _axis_tick_scale(const DvzAxis* axis);

void _axis_compute_ticks(DvzAxis* axis);
void _axis_calendar_compute(DvzAxis* axis);
void _axis_compute_log_ticks(DvzAxis* axis, double vmin, double vmax, double base);
void _axis_compute_symlog_ticks(
    DvzAxis* axis, double vmin, double vmax, const DvzAxisScaleDesc* scale);

void _axis_hide_text(DvzAxis* axis);

void _axis_update_text(
    DvzAxis* axis, const DvzPanelFrameResolved* snapshot, float x0, float x1, float y0, float y1,
    double visible_min, double visible_max);

void _axis_update_visual(DvzAxis* axis);

uint32_t _axis_mark_groups(const DvzAxisStyle* style, uint32_t out_group[AXIS_MARK_ROLE_COUNT]);

void _axis_hide_guides(DvzAxis* axis);

DvzVisual* _axis_guide_path(DvzPanel* panel, DvzGeneratedVisualRole role);

bool _axis_ensure_mark_visuals(DvzAxis* axis);

/* Infinite lines (infinite_line.c): Matplotlib's AxLine segment for given view limits. */
void _infinite_line_segment(
    const DvzInfiniteLineDesc* line, const double vx[2], const double vy[2],
    DvzInfiniteLineState* out);
