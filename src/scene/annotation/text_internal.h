/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene text annotation internals                                                              */
/*************************************************************************************************/

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "text/text_internal.h"

#define DVZ_TEXT_BITMAP_GLYPH_WIDTH  6u
#define DVZ_TEXT_BITMAP_GLYPH_HEIGHT 8u
#define DVZ_TEXT_BITMAP_LINE_HEIGHT  9u
#define DVZ_TEXT_BITMAP_FIRST_CHAR   32u
#define DVZ_TEXT_BITMAP_GLYPH_COUNT  96u
#define DVZ_TEXT_BITMAP_FALLBACK     63u
#define DVZ_TEXT_BITMAP_ATLAS_COLS   16u
#define DVZ_TEXT_BITMAP_ATLAS_ROWS   6u
#define DVZ_TEXT_BITMAP_ATLAS_PAD    1u
#define DVZ_TEXT_BITMAP_ATLAS_CELL_W (DVZ_TEXT_BITMAP_GLYPH_WIDTH + 2u * DVZ_TEXT_BITMAP_ATLAS_PAD)
#define DVZ_TEXT_BITMAP_ATLAS_CELL_H (DVZ_TEXT_BITMAP_GLYPH_HEIGHT + 2u * DVZ_TEXT_BITMAP_ATLAS_PAD)

bool _text_style_is_zero(const DvzTextStyle* style);

bool _text_placement_is_zero(const DvzTextPlacement* placement);

bool _text_style_validate(const DvzTextStyle* style);

bool _text_placement_validate(const DvzTextPlacement* placement);

/** Resolve a caller placement (current or V0 size) to a validated full-size placement. */
bool _text_placement_resolve(const DvzTextPlacement* in, DvzTextPlacement* out);

float _text_style_size_px(const DvzTextStyle* style, float fallback_size_px);

DvzTextAtlasBackend _text_renderer_backend(
    DvzTextRenderer renderer, const DvzTextStyle* style, float fallback_size_px);

void _text_style_color(const DvzTextStyle* style, uint8_t out_color[4]);

bool _text_utf8_next(const char* string, uint32_t* inout_index, uint32_t* out_codepoint);

void _text_measure_cells(
    const char* string, uint32_t* out_columns, uint32_t* out_lines, uint32_t* out_visible);

float _text_bitmap_layout_scale(const DvzTextStyle* style);

DvzSampledField* _text_bitmap_atlas_field(DvzScene* scene);

void _text_bitmap_atlas_uv(uint32_t ascii, float out[4]);

float _text_sdf_layout_scale(const DvzTextStyle* style, const DvzTextAtlas* atlas);

void _text_sdf_measure(
    const char* string, DvzTextAtlas* atlas, float scale, float* out_width, float* out_height,
    uint32_t* out_visible);

void _text_placement_alignment(
    const DvzTextPlacement* placement, float width, float height, float* out_x, float* out_y);

bool _text_prepare_visual(DvzFigure* figure, DvzText* text);

bool _text_visual_prepare(
    DvzFigure* figure, DvzPanel* panel, const DvzPanelAttach* attach, DvzVisual* visual);

bool _text_visual_measure(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, float* out_width, float* out_height);

/**
 * Matplotlib text box of one single-line string, relative to its SDF layout box.
 *
 * The text box has the layout width (the advance width, like Matplotlib's). `baseline` is from
 * the layout box top; `ascent` and `descent` are from the baseline. All in unscaled logical px.
 */
typedef struct
{
    float layout_width;
    float layout_height;
    float baseline;
    float ascent;
    float descent;
} DvzTextLineBox;

bool _text_visual_measure_line_box(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, DvzTextLineBox* out_box);

bool _scalebar_prepare_visual(DvzFigure* figure, DvzAnnotation* annotation);

DvzFont* _text_sdf_font(DvzScene* scene, const DvzTextStyle* style);

DvzTextAtlas* _text_font_atlas(DvzFont* font, const DvzTextAtlasSpec* spec);

uint64_t _text_scene_font_version_sum(const DvzScene* scene);
