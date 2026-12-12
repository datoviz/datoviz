/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene text                                                                                   */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "datoviz/common/macros.h"
#include "datoviz/common/types.h"
#include "datoviz/scene/types.h"



EXTERN_C_ON

/*************************************************************************************************/
/*  Fonts and text                                                                               */
/*************************************************************************************************/

/**
 * Return the default retained text style.
 *
 * The returned style leaves `size_px` unresolved as 0.0f; retained text resolves that value from
 * the owning scene font defaults. It also leaves `font` as NULL so font-backed renderers resolve
 * the owning scene sans default lazily. Set a positive `size_px` or an explicit scene-owned `font`
 * to override those defaults.
 *
 * @return default text style
 */
DVZ_EXPORT DvzTextStyle dvz_text_style(void);


/**
 * Return the default retained text placement.
 *
 * The default is panel-local screen placement. Use `DVZ_TEXT_PLACEMENT_DATA` when text should stay
 * anchored to panel data coordinates; `DvzTextPlacement::offset` remains a logical-pixel offset in
 * every placement mode.
 *
 * With `DVZ_TEXT_PLACEMENT_SCREEN` and `DVZ_SCENE_ANCHOR_PLOT`, `position[0..1]` are fractions of
 * the panel's current plot rectangle: (0, 0) is its bottom-left corner and (1, 1) its top-right
 * corner, with y pointing up. The resolved position follows the plot rectangle when panel reserves
 * or the figure size change. Fractions outside [0, 1] are allowed; non-finite ones are rejected.
 *
 * With `DVZ_TEXT_PLACEMENT_DATA`, setting `DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP` in `flags` clips
 * the glyphs to the panel rectangle instead of the plot rectangle, like Matplotlib text with
 * `clip_on=False`. Anchors still follow the panel data domain, pan/zoom and layout changes, and
 * may lie outside the plot rectangle. The flag is ignored by the other placement modes and on
 * panels without a resolvable 2D data view, where DATA text keeps the plot clip.
 *
 * @return default text placement
 */
DVZ_EXPORT DvzTextPlacement dvz_text_placement(void);


/**
 * Return the default retained text layout.
 *
 * @return default text layout
 */
DVZ_EXPORT DvzTextLayout dvz_text_layout(void);


/**
 * Create a scene-owned font resource.
 *
 * Descriptor strings are copied before return. A nonempty `path` selects the font file; `family`
 * and `style` provide identity and diagnostics but do not perform platform font discovery. The
 * scene owns the returned resource.
 *
 * @param scene the scene
 * @param desc the font descriptor
 * @return the font
 */
DVZ_EXPORT DvzFont* dvz_font(DvzScene* scene, const DvzFontDesc* desc);


/**
 * Destroy a font resource.
 *
 * The caller must first destroy or detach every text object, annotation, text block, atlas, and
 * glyph visual that borrows the font or one of its atlases. Destroying the scene releases all
 * remaining fonts after dependent scene objects.
 *
 * @param font the font
 */
DVZ_EXPORT void dvz_font_destroy(DvzFont* font);


/**
 * Resolve a text atlas specification from a renderer and rendered text size.
 *
 * @param renderer requested text renderer
 * @param size_px rendered text size in logical pixels
 * @return atlas generation spec
 */
DVZ_EXPORT DvzTextAtlasSpec dvz_text_atlas_spec(DvzTextRenderer renderer, float size_px);


/**
 * Ensure a font has an atlas for Datoviz's default text glyph set.
 *
 * @param font the font
 * @param spec requested atlas spec
 * @return true when the atlas is available
 */
DVZ_EXPORT bool dvz_font_atlas_ensure(DvzFont* font, const DvzTextAtlasSpec* spec);


/**
 * Ensure a font has an atlas that covers one UTF-8 string.
 *
 * @param font the font
 * @param spec requested atlas spec
 * @param string the UTF-8 string
 * @return true when the atlas is available
 */
DVZ_EXPORT bool
dvz_font_atlas_ensure_string(DvzFont* font, const DvzTextAtlasSpec* spec, const char* string);


/**
 * Ensure a font has an atlas that covers a list of UTF-8 strings.
 *
 * @param font the font
 * @param spec requested atlas spec
 * @param strings UTF-8 strings
 * @param count string count
 * @return true when the atlas is available
 */
DVZ_EXPORT bool dvz_font_atlas_ensure_strings(
    DvzFont* font, const DvzTextAtlasSpec* spec, const char* const* strings, uint32_t count);


/**
 * Return the font atlas matching a spec.
 *
 * The returned atlas is owned by the font's scene and remains valid until the font or scene is
 * destroyed. Every text or glyph visual that borrows the atlas must therefore remain within that
 * lifetime. When the requested renderer falls back internally, this function returns the fallback
 * atlas.
 *
 * @param font the font
 * @param spec requested atlas spec
 * @return atlas pointer, or NULL when unavailable
 */
DVZ_EXPORT const DvzTextAtlas*
dvz_font_atlas(const DvzFont* font, const DvzTextAtlasSpec* spec);


/**
 * Return immutable atlas metadata.
 *
 * @param atlas the text atlas
 * @return atlas metadata; zeroed when atlas is NULL
 */
DVZ_EXPORT DvzTextAtlasInfo dvz_text_atlas_info(const DvzTextAtlas* atlas);


/**
 * Return the sampled field containing the atlas texture.
 *
 * The field is owned by the atlas's font scene. It may be bound to glyph visuals but must not be
 * destroyed or mutated by the caller.
 *
 * @param atlas the text atlas
 * @return sampled atlas field, or NULL
 */
DVZ_EXPORT const DvzSampledField* dvz_text_atlas_field(const DvzTextAtlas* atlas);


/**
 * Return one atlas glyph, falling back to '?' for unsupported codepoints.
 *
 * @param atlas the text atlas
 * @param codepoint Unicode codepoint
 * @return glyph metrics, or NULL when unavailable
 */
DVZ_EXPORT const DvzTextAtlasGlyph*
dvz_text_atlas_glyph(const DvzTextAtlas* atlas, uint32_t codepoint);


/**
 * Create a retained text object attached to a panel.
 *
 * The text object owns semantic string, style, placement, and renderer state. Rendering lowers to
 * an internal glyph visual during frame preparation.
 *
 * @param panel the panel
 * @param flags creation flags
 * @return the text object, or NULL on allocation failure
 */
DVZ_EXPORT DvzText* dvz_text(DvzPanel* panel, uint32_t flags);


/**
 * Return the scene-local identity of a text object.
 *
 * @param text the text object
 * @return the scene-local identity, or DVZ_ID_NONE when text is NULL or destroyed
 */
DVZ_EXPORT DvzId dvz_text_id(const DvzText* text);


/**
 * Destroy a retained text object.
 *
 * @param text the text object
 */
DVZ_EXPORT void dvz_text_destroy(DvzText* text);


/**
 * Replace all items in a retained text collection.
 *
 * Strings, positions, offsets, anchors, sizes, colors, and angles are copied before return. Passing
 * `item_count == 0` clears the collection; otherwise `items` must point to `item_count` entries.
 * Use this function when several per-item properties should change atomically.
 *
 * @param text the text object
 * @param items text items to copy, or NULL when `item_count` is 0
 * @param item_count number of text items
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_items(
    DvzText* text, const DvzTextItem* items, uint32_t item_count);


/**
 * Set the UTF-8 content of a retained one-item text collection.
 *
 * @param text the text object
 * @param string the string, or NULL to clear
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_string(DvzText* text, const char* string);


/**
 * Set the position of a retained one-item text collection.
 *
 * @param text the text object
 * @param position the position in the current placement mode
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_position(DvzText* text, const double position[3]);


/**
 * Set the layout of a retained text collection.
 *
 * @param text the text object
 * @param layout the layout descriptor, or NULL for defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_layout(DvzText* text, const DvzTextLayout* layout);


/**
 * Replace the UTF-8 strings of an existing retained text collection.
 *
 * String contents are copied before return. `item_count` must match the current collection item
 * count.
 *
 * @param text the text object
 * @param strings UTF-8 strings to copy
 * @param item_count number of strings
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_text_set_strings(DvzText* text, const char* const* strings, uint32_t item_count);


/**
 * Replace the positions of an existing retained text collection.
 *
 * Positions are copied before return. `item_count` must match the current collection item count.
 *
 * @param text the text object
 * @param positions positions in the current placement mode
 * @param item_count number of positions
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_text_set_positions(DvzText* text, const double (*positions)[3], uint32_t item_count);


/**
 * Replace the logical-pixel offsets of an existing retained text collection.
 *
 * Offsets are copied before return. `item_count` must match the current collection item count.
 *
 * @param text the text object
 * @param offsets logical-pixel offsets
 * @param item_count number of offsets
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_text_set_offsets(DvzText* text, const float (*offsets)[2], uint32_t item_count);


/**
 * Replace the text anchors of an existing retained text collection.
 *
 * Anchors are copied before return. `item_count` must match the current collection item count.
 *
 * @param text the text object
 * @param anchors normalized text anchors
 * @param item_count number of anchors
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_text_set_anchors(DvzText* text, const float (*anchors)[2], uint32_t item_count);


/**
 * Replace the text sizes of an existing retained text collection.
 *
 * Sizes are copied before return. `item_count` must match the current collection item count.
 *
 * @param text the text object
 * @param sizes_px logical-pixel text sizes
 * @param item_count number of sizes
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_sizes(DvzText* text, const float* sizes_px, uint32_t item_count);


/**
 * Replace the colors of an existing retained text collection.
 *
 * Colors are copied before return. `item_count` must match the current collection item count.
 *
 * @param text the text object
 * @param colors text colors
 * @param item_count number of colors
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_colors(DvzText* text, const DvzColor* colors, uint32_t item_count);


/**
 * Replace the rotation angles of an existing retained text collection.
 *
 * Angles are copied before return. `item_count` must match the current collection item count.
 *
 * @param text the text object
 * @param angles rotation angles in radians
 * @param item_count number of angles
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_angles(DvzText* text, const float* angles, uint32_t item_count);


/**
 * Set the style of a retained text object.
 *
 * `style->font`, when non-NULL, is borrowed and must belong to the same scene as `text`. It must
 * remain alive until the text is destroyed or another style is selected. Bold, italic, and
 * underline currently record style intent; they do not discover or synthesize alternate faces.
 *
 * @param text the text object
 * @param style the style descriptor, or NULL for defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_style(DvzText* text, const DvzTextStyle* style);


/**
 * Set the placement of a retained text object.
 *
 * @param text the text object
 * @param placement the placement descriptor, or NULL for defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_placement(DvzText* text, const DvzTextPlacement* placement);


/**
 * Select the renderer used by a retained text object.
 *
 * @param text the text object
 * @param renderer renderer selection
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_text_set_renderer(DvzText* text, DvzTextRenderer renderer);


/**
 * Check whether a string is supported by a text markup, without a scene or a GPU.
 *
 * With `DVZ_TEXT_MARKUP_MATHTEXT`, every `$...$` segment is parsed with the formula engine's
 * Matplotlib mathtext subset and its syntax and construct bounds. The check only parses: it needs
 * no scene, no font and no file. A refused string fills `out->code` with a stable machine code,
 * `out->construct` with the refused construct and `out->byte_offset` with its position. Examples:
 * `text.mathtext.unsupported` with `matrix`, `newcommand` or `unknown_command`;
 * `text.mathtext.limit.length` for strings over 1024 bytes; `text.mathtext.limit.depth` and
 * `text.mathtext.limit.nodes` for nesting and size bounds. Plain strings and strings without an
 * unescaped `$` are always supported.
 *
 * A supported string can still be refused when it is laid out with fonts: a symbol no role font
 * has (`text.mathtext.missing_glyph`, e.g. `\circledS`), too many glyphs, rules or assembly parts
 * (`text.mathtext.limit.*`) or a `\genfrac` rule over 64 em at the drawn size
 * (`text.mathtext.limit.space`). dvz_text_measure_check() reports these with the actual style and
 * fonts, in the same record, and drawing refuses the whole item with the same code. A full glyph
 * atlas (`text.atlas.glyph_slot_full`) depends on what else the scene draws and is reported only
 * when drawing. Check and measure both before accepting a string as renderable.
 *
 * @param string the UTF-8 string
 * @param markup the text markup
 * @param out the check result; `out->struct_size` must be `sizeof(DvzTextMarkupCheck)`
 * @return DVZ_OK when supported, DVZ_ERROR when refused or on invalid arguments
 */
DVZ_EXPORT DvzResult
dvz_text_markup_check(const char* string, DvzTextMarkup markup, DvzTextMarkupCheck* out);


/**
 * Measure a one-line string as text with this style would draw it, without a GPU.
 *
 * Formulas (`style->markup` is `DVZ_TEXT_MARKUP_MATHTEXT` and the string has an unescaped `$`)
 * report the formula box: its width, its height above the baseline and its depth below. Plain
 * strings report their advance width and ink extent. The result is in logical pixels at
 * `style->size_px` (the scene default size when 0), with one output pixel per logical pixel (an
 * explicit `\genfrac` rule thickness is in output pixels, as in Matplotlib).
 *
 * When `out->struct_size` is `sizeof(DvzTextExtent)`, `out->box_ascent_px` and
 * `out->box_descent_px` also report the line box the text reserves when drawn. For plain text
 * this is the font's line ascent and descent for the style's renderer. For formulas it is the
 * larger of that plain line and the formula's own ascent (descent): a short formula reserves
 * the same line as plain text with this style, and a tall one its own extent. Titles, legends and
 * guide bands reserve this box. Callers built against the 20-byte layout
 * (`DVZ_TEXT_EXTENT_SIZE_V0`) get the first three fields only.
 *
 * A formula refused with the actual style and fonts returns DVZ_ERROR. dvz_text_measure_check()
 * also reports the refusal's code, construct and byte offset.
 *
 * @param scene the scene owning the style font
 * @param style the text style, or NULL for defaults
 * @param string the UTF-8 string
 * @param out the extent; `out->struct_size` must be `sizeof(DvzTextExtent)` or
 *     `DVZ_TEXT_EXTENT_SIZE_V0`
 * @return DVZ_OK on success, DVZ_ERROR when the string is refused or cannot be measured
 */
DVZ_EXPORT DvzResult dvz_text_measure(
    DvzScene* scene, const DvzTextStyle* style, const char* string, DvzTextExtent* out);


/**
 * Measure a one-line string like dvz_text_measure() and report why it cannot be drawn.
 *
 * `out` receives the same extent as dvz_text_measure(). `check`, when not NULL, is filled like
 * dvz_text_markup_check() fills it, but with the actual style and fonts: `check->status` is DVZ_OK
 * when the string can be laid out, else DVZ_ERROR with `check->code`, `check->construct`,
 * `check->byte_offset` and `check->message` set. Syntax refusals carry the codes the check
 * reports. Font and layout refusals carry the code drawing refuses the whole item with, for
 * example `text.mathtext.missing_glyph` with construct `circledS` and the byte offset of
 * `\circledS`, or `text.mathtext.limit.space` with construct `genfrac`. Invalid arguments report
 * `text.markup.invalid_argument`; a plain string whose font or atlas cannot be prepared reports
 * `text.measure.unavailable`. Atlas capacity is reported only when drawing.
 *
 * @param scene the scene owning the style font
 * @param style the text style, or NULL for defaults
 * @param string the UTF-8 string
 * @param out the extent; `out->struct_size` must be `sizeof(DvzTextExtent)` or
 *     `DVZ_TEXT_EXTENT_SIZE_V0`
 * @param check the diagnostic, or NULL; `check->struct_size` must be `sizeof(DvzTextMarkupCheck)`
 * @return DVZ_OK on success, DVZ_ERROR when the string is refused or cannot be measured
 */
DVZ_EXPORT DvzResult dvz_text_measure_check(
    DvzScene* scene, const DvzTextStyle* style, const char* string, DvzTextExtent* out,
    DvzTextMarkupCheck* check);


EXTERN_C_OFF
