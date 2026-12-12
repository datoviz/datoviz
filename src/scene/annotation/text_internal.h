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
#include "annotation/text_visual_bridge.h"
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

/* Validate a caller style and copy it into `out` at the current size. A style whose struct_size
 * is DVZ_TEXT_STYLE_SIZE_V0 is read up to that size only and gets plain markup. */
bool _text_style_read(const DvzTextStyle* style, DvzTextStyle* out);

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

bool _text_visual_measure_plain(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, float* out_width, float* out_height);

bool _text_visual_measure_line_box_plain(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, DvzTextLineBox* out_box);

/* Measure with an explicit markup (DvzTextMarkup) instead of the visual's own. */
bool _text_visual_measure_markup(
    const DvzFigure* figure, DvzVisual* visual, const char* string, uint32_t markup,
    float size_px, float spec_size_px, float* out_width, float* out_height);

bool _text_visual_measure_line_box_markup(
    const DvzFigure* figure, DvzVisual* visual, const char* string, uint32_t markup,
    float size_px, float spec_size_px, DvzTextLineBox* out_box);

/* Shared glyph-visual helpers of text_glyph_realize.c. */
bool _text_sync_glyph_visual_attach(
    DvzPanel* panel, DvzVisual* glyph_visual, const DvzVisualAttachDesc* desc,
    const DvzPanelAttach* source_attach);

void _text_write_glyph_vertex(
    const float anchor_position[3], const float bounds_rect[4], const float uv_rect[4],
    const uint8_t color[4], float angle, uint32_t vertex_index, float* positions, float* bounds,
    float* texcoords, uint8_t* colors, float* angles);

const DvzVisualAttr* _text_visual_attr(const DvzVisual* visual, const char* name);

uint64_t _text_visual_version(const DvzVisual* visual);

uint64_t _text_visual_layout_version(const DvzVisual* visual);

/* Formula items (text_formula.c). */

/* Whether a string with this markup is drawn by the formula engine. */
bool _text_markup_is_formula(const char* string, uint32_t markup);

/* Effective markup (DvzTextMarkup) of one string of a text visual. */
uint32_t _text_visual_item_markup(const DvzVisual* visual, uint32_t index);

/* Whether one string of a text visual is drawn by the formula engine. */
bool _text_visual_item_is_formula(const DvzVisual* visual, uint32_t index);

/* Realize the formula items of a text visual into its formula glyph visual. */
bool _text_visual_prepare_formula(
    DvzFigure* figure, DvzPanel* panel, const DvzPanelAttach* attach, DvzVisual* visual,
    const DvzVisualAttachDesc* glyph_attach, uint64_t version);

/* Formula extent in em: width, ascent and descent of the run, and of its layout box. */
typedef struct
{
    float width;
    float ascent;
    float descent;
    float box_ascent;
    float box_descent;
} DvzTextFormulaExtent;

struct DvzMathFontSet;
struct DvzGlyphRun;
struct DvzMathError;

/*
 * Write the quads of one laid-out formula (glyphs, then rules) from `first_vertex`. Positions are
 * physical pixels: `origin_x` is the run's left edge and `baseline_y` its baseline (y down).
 * `recipe` is the DvzMathAtlasRecipe page holding the glyph slots. Returns the number of vertices
 * written, or UINT32_MAX when a glyph has no atlas slot.
 */
uint32_t _text_formula_emit(
    DvzScene* scene, const struct DvzMathFontSet* fonts, const struct DvzGlyphRun* run,
    uint32_t recipe, const float anchor_position[3], float origin_x, float baseline_y, float size,
    const uint8_t color[4], float angle, uint32_t first_vertex, float* positions, float* bounds,
    float* texcoords, uint8_t* colors, float* angles);

/*
 * Line ascent and descent (em of the text size) that plain text with this font and renderer
 * reserves at `px` output pixels: the floor of a formula's box, so a short formula reserves the
 * same line as plain text. Falls back to the regular math face's line when the font has no metrics.
 */
void _text_formula_line_em(
    DvzScene* scene, DvzFont* font, DvzTextRenderer renderer, float px,
    const struct DvzMathFontSet* fonts, float* out_ascent, float* out_descent);

/*
 * Formula extent in em of the run size. `px_per_em` is the drawn size in output pixels (size times
 * the figure's screen scale); an explicit \genfrac rule and the plain line floor depend on it. The
 * box is the formula run's own extent, raised to the plain-text line of `font` and `renderer`. On
 * refusal, `out_err` (optional) receives the engine error: code, construct, byte offset, message.
 */
bool _text_formula_extent(
    DvzScene* scene, DvzFont* font, DvzTextRenderer renderer, const char* string, float px_per_em,
    DvzTextFormulaExtent* out, struct DvzMathError* out_err);

bool _scalebar_prepare_visual(DvzFigure* figure, DvzAnnotation* annotation);

DvzFont* _text_sdf_font(DvzScene* scene, const DvzTextStyle* style);

DvzTextAtlas* _text_font_atlas(DvzFont* font, const DvzTextAtlasSpec* spec);

uint64_t _text_scene_font_version_sum(const DvzScene* scene);
