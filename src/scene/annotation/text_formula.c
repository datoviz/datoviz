/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Formula items of text visuals                                                                */
/*************************************************************************************************/

/*
 * A text visual string is a formula item when its markup is DVZ_TEXT_MARKUP_MATHTEXT and it
 * has an unescaped `$`. Formula items are laid out by the formula engine (src/scene/text/math)
 * into em-unit glyph runs and drawn by a second internal glyph visual bound to the scene
 * glyph-id atlas. Fraction bars and radical overbars are quads that the glyph shader covers
 * analytically. Plain items, including every tick label, keep the codepoint atlas path.
 *
 * The formula layout box has the run width; its top lies max(font ascent, run ascent) above the
 * baseline and its bottom max(font descent, run descent) below, so one-line formulas align like
 * text and tall fractions grow the box. A refused item draws nothing and is counted.
 */

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/panel_layout_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "text/math/math_scene.h"
#include "text_internal.h"

#define DVZ_TEXT_FORMULA_RULE_PAD_PX 1.0f



/*************************************************************************************************/
/*  Item classification                                                                          */
/*************************************************************************************************/

bool _text_markup_is_formula(const char* string, uint32_t markup)
{
    if (string == NULL || markup != DVZ_TEXT_MARKUP_MATHTEXT)
        return false;
    uint32_t length = (uint32_t)strnlen(string, DVZ_MATH_MAX_INPUT_BYTES + 1u);
    if (_math_string_has_math(string, length))
        return true;
    // Like Matplotlib, an escaped dollar in a one-line string without math is drawn as `$`.
    return strstr(string, "\\$") != NULL && strchr(string, '\n') == NULL;
}



uint32_t _text_visual_item_markup(const DvzVisual* visual, uint32_t index)
{
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_TEXT)
        return DVZ_TEXT_MARKUP_PLAIN;
    const DvzTextVisualState* text = &_visual_family_state(visual)->text;
    if (text->item_markup != NULL && text->item_markup_count == text->string_count &&
        index < text->item_markup_count)
        return text->item_markup[index];
    return text->markup;
}



bool _text_visual_item_is_formula(const DvzVisual* visual, uint32_t index)
{
    uint32_t markup = _text_visual_item_markup(visual, index);
    if (markup != DVZ_TEXT_MARKUP_MATHTEXT)
        return false;
    const DvzTextVisualState* text = &_visual_family_state(visual)->text;
    if (text->strings == NULL || index >= text->string_count || text->strings[index] == NULL)
        return false;
    return _text_markup_is_formula(text->strings[index], markup);
}



void _text_visual_hide_glyphs(DvzVisual* visual)
{
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_TEXT ||
        _visual_family_state(visual) == NULL)
        return;
    DvzTextVisualState* text = &_visual_family_state(visual)->text;
    if (text->glyph_visual != NULL && text->glyph_visual->visible)
        dvz_visual_set_visible(text->glyph_visual, false);
    if (text->formula_visual != NULL && text->formula_visual->visible)
        dvz_visual_set_visible(text->formula_visual, false);
}



int _scene_text_visual_set_markup(
    DvzVisual* visual, uint32_t markup, const uint8_t* item_markup, uint32_t item_count)
{
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_TEXT)
    {
        log_error("text markup requires a text visual");
        return -1;
    }
    if (markup > DVZ_TEXT_MARKUP_MATHTEXT)
    {
        log_error("unknown text markup %u", markup);
        return -1;
    }
    for (uint32_t i = 0; item_markup != NULL && i < item_count; i++)
    {
        if (item_markup[i] > DVZ_TEXT_MARKUP_MATHTEXT)
        {
            log_error("unknown text markup %u for item %u", item_markup[i], i);
            return -1;
        }
    }
    DvzTextVisualState* text = &_visual_family_state(visual)->text;
    bool same = text->markup == markup;
    if (item_markup == NULL || item_count == 0)
        same = same && text->item_markup == NULL;
    else
        same = same && text->item_markup != NULL && text->item_markup_count == item_count &&
               memcmp(text->item_markup, item_markup, item_count) == 0;
    if (same)
        return 0;
    if (!_scene_visual_mutation_allowed(visual->scene, "mutate text markup"))
        return -1;
    uint8_t* copy = NULL;
    if (item_markup != NULL && item_count > 0)
    {
        copy = (uint8_t*)dvz_malloc(item_count);
        if (copy == NULL)
            return -1;
        memcpy(copy, item_markup, item_count);
    }
    dvz_free(text->item_markup);
    text->item_markup = copy;
    text->item_markup_count = copy != NULL ? item_count : 0;
    text->markup = markup;
    text->markup_version++;
    _scene_notify_visual_changed(visual);
    return 0;
}



/*************************************************************************************************/
/*  Extent                                                                                       */
/*************************************************************************************************/

void _text_formula_line_em(
    DvzScene* scene, DvzFont* font, DvzTextRenderer renderer, float px,
    const DvzMathFontSet* fonts, float* out_ascent, float* out_descent)
{
    ANN(out_ascent);
    ANN(out_descent);
    // The same font, backend and atlas spec as plain text measurement (dvz_text_measure) and
    // plain glyph layout at this size; bitmap renderers measure with the STB SDF line, as there.
    DvzTextStyle style = {
        DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
        .font = font,
        .size_px = px,
        .renderer = renderer,
    };
    float line[2] = {0};
    DvzFont* plain = scene != NULL && px > 0.0f && isfinite(px) ? _text_sdf_font(scene, &style)
                                                                   : NULL;
    if (plain != NULL)
    {
        DvzTextAtlasBackend backend =
            _text_renderer_backend(renderer, &style, scene->font_defaults.text_size_px);
        if (backend == DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP)
            backend = DVZ_TEXT_ATLAS_BACKEND_STB_SDF;
        DvzTextAtlasSpec spec = _scene_text_atlas_spec(backend, px);
        if (_scene_text_atlas_line_metrics_em(plain, &spec, line))
        {
            *out_ascent = line[0];
            *out_descent = line[1];
            return;
        }
    }
    _math_scene_fontset_line(fonts, out_ascent, out_descent);
}



bool _text_formula_extent(
    DvzScene* scene, DvzFont* font, DvzTextRenderer renderer, const char* string, float px_per_em,
    DvzTextFormulaExtent* out, DvzMathError* out_err)
{
    ANN(out);
    memset(out, 0, sizeof(*out));
    DvzMathError local = {0};
    DvzMathError* err = out_err != NULL ? out_err : &local;
    memset(err, 0, sizeof(*err));
    const DvzMathFontSet* fonts = _math_scene_fontset(scene, font);
    if (fonts == NULL)
    {
        _math_error_set(err, DVZ_MATH_INTERNAL, 0, "fonts", "formula fonts unavailable");
        return false;
    }
    const DvzGlyphRun* run = _math_scene_run(scene, fonts, string, px_per_em, err, NULL);
    if (run == NULL)
        return false;
    float line_ascent = 0.0f;
    float line_descent = 0.0f;
    _text_formula_line_em(scene, font, renderer, px_per_em, fonts, &line_ascent, &line_descent);
    out->width = run->width_em;
    out->ascent = run->ascent_em;
    out->descent = run->descent_em;
    out->box_ascent = fmaxf(line_ascent, run->ascent_em);
    out->box_descent = fmaxf(line_descent, run->descent_em);
    return true;
}



// Output pixels per logical pixel for a figure (1 without one), as used when drawing.
static float _formula_screen_scale(const DvzFigure* figure)
{
    float scale = _scene_screen_scale(figure);
    return scale > 0.0f && isfinite(scale) ? scale : 1.0f;
}



static bool _formula_measure_string(
    DvzVisual* visual, const char* string, uint32_t markup)
{
    return visual != NULL && visual->type == DVZ_VISUAL_TYPE_TEXT &&
           _text_markup_is_formula(string, markup);
}



bool _text_visual_measure_markup(
    const DvzFigure* figure, DvzVisual* visual, const char* string, uint32_t markup,
    float size_px, float spec_size_px, float* out_width, float* out_height)
{
    ANN(out_width);
    ANN(out_height);
    if (!_formula_measure_string(visual, string, markup))
        return _text_visual_measure_plain(
            figure, visual, string, size_px, spec_size_px, out_width, out_height);
    *out_width = 0.0f;
    *out_height = 0.0f;
    if (size_px <= 0.0f)
        size_px = visual->scene->font_defaults.text_size_px;
    DvzTextFormulaExtent extent = {0};
    if (!_text_formula_extent(
            visual->scene, _visual_family_state(visual)->text.font,
            _visual_family_state(visual)->text.renderer, string,
            size_px * _formula_screen_scale(figure), &extent, NULL))
        return false;
    *out_width = extent.width * size_px;
    *out_height = (extent.box_ascent + extent.box_descent) * size_px;
    return *out_width > 0.0f && *out_height > 0.0f;
}



bool _text_visual_measure(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, float* out_width, float* out_height)
{
    uint32_t markup = visual != NULL && visual->type == DVZ_VISUAL_TYPE_TEXT
                          ? _visual_family_state(visual)->text.markup
                          : DVZ_TEXT_MARKUP_PLAIN;
    return _text_visual_measure_markup(
        figure, visual, string, markup, size_px, spec_size_px, out_width, out_height);
}



bool _text_visual_measure_line_box_markup(
    const DvzFigure* figure, DvzVisual* visual, const char* string, uint32_t markup,
    float size_px, float spec_size_px, DvzTextLineBox* out_box)
{
    ANN(out_box);
    if (!_formula_measure_string(visual, string, markup))
        return _text_visual_measure_line_box_plain(
            figure, visual, string, size_px, spec_size_px, out_box);
    *out_box = (DvzTextLineBox){0};
    if (size_px <= 0.0f)
        size_px = visual->scene->font_defaults.text_size_px;
    DvzTextFormulaExtent extent = {0};
    if (!_text_formula_extent(
            visual->scene, _visual_family_state(visual)->text.font,
            _visual_family_state(visual)->text.renderer, string,
            size_px * _formula_screen_scale(figure), &extent, NULL))
        return false;
    // The Matplotlib text box of a mathtext string is the formula box itself.
    out_box->layout_width = extent.width * size_px;
    out_box->layout_height = (extent.box_ascent + extent.box_descent) * size_px;
    out_box->baseline = extent.box_ascent * size_px;
    out_box->ascent = extent.ascent * size_px;
    out_box->descent = extent.descent * size_px;
    return out_box->layout_width > 0.0f;
}



bool _text_visual_measure_line_box(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, DvzTextLineBox* out_box)
{
    uint32_t markup = visual != NULL && visual->type == DVZ_VISUAL_TYPE_TEXT
                          ? _visual_family_state(visual)->text.markup
                          : DVZ_TEXT_MARKUP_PLAIN;
    return _text_visual_measure_line_box_markup(
        figure, visual, string, markup, size_px, spec_size_px, out_box);
}



/*************************************************************************************************/
/*  Realization                                                                                  */
/*************************************************************************************************/

uint32_t _text_formula_emit(
    DvzScene* scene, const DvzMathFontSet* fonts, const DvzGlyphRun* run, uint32_t recipe,
    const float anchor_position[3], float origin_x, float baseline_y, float size,
    const uint8_t color[4], float angle, uint32_t first_vertex, float* positions, float* bounds,
    float* texcoords, uint8_t* colors, float* angles)
{
    uint32_t vertex = first_vertex;
    for (uint32_t g = 0; g < run->glyph_count; g++)
    {
        const DvzGlyphRunGlyph* glyph = &run->glyphs[g];
        const DvzMathAtlasSlot* slot =
            _math_scene_atlas_slot(scene, fonts, glyph, (DvzMathAtlasRecipe)recipe);
        if (slot == NULL)
            return UINT32_MAX;
        if (slot->empty)
            continue;
        float gs = glyph->scale * size;
        float rect[4] = {
            origin_x + glyph->x_em * size + slot->plane[0] * gs,
            baseline_y + glyph->y_em * size + slot->plane[1] * gs,
            origin_x + glyph->x_em * size + slot->plane[2] * gs,
            baseline_y + glyph->y_em * size + slot->plane[3] * gs,
        };
        for (uint32_t v = 0; v < 6; v++)
            _text_write_glyph_vertex(
                anchor_position, rect, slot->uv, color, angle, vertex++, positions, bounds,
                texcoords, colors, angles);
    }
    // Rules are quads padded by one pixel; the negative first UV bound selects the shader's
    // analytic box coverage.
    const float pad = DVZ_TEXT_FORMULA_RULE_PAD_PX;
    const float rule_uv[4] = {-1.0f, pad, 0.0f, 0.0f};
    for (uint32_t r = 0; r < run->rule_count; r++)
    {
        const DvzGlyphRunRule* rule = &run->rules[r];
        float rect[4] = {
            origin_x + rule->x_em * size - pad,
            baseline_y + rule->y_em * size - pad,
            origin_x + (rule->x_em + rule->w_em) * size + pad,
            baseline_y + (rule->y_em + rule->h_em) * size + pad,
        };
        for (uint32_t v = 0; v < 6; v++)
            _text_write_glyph_vertex(
                anchor_position, rect, rule_uv, color, angle, vertex++, positions, bounds,
                texcoords, colors, angles);
    }
    return vertex - first_vertex;
}



typedef struct
{
    float* positions;
    float* bounds;
    float* texcoords;
    uint8_t* colors;
    float* angles;
} DvzFormulaBuffers;



static void _buffers_free(DvzFormulaBuffers* b)
{
    dvz_free(b->positions);
    dvz_free(b->bounds);
    dvz_free(b->texcoords);
    dvz_free(b->colors);
    dvz_free(b->angles);
    memset(b, 0, sizeof(*b));
}



static bool _buffers_alloc(DvzFormulaBuffers* b, uint32_t vertex_count)
{
    memset(b, 0, sizeof(*b));
    uint64_t n = vertex_count > 0 ? vertex_count : 1u;
    b->positions = (float*)dvz_calloc((DvzSize)n, 3u * sizeof(float));
    b->bounds = (float*)dvz_calloc((DvzSize)n, 4u * sizeof(float));
    b->texcoords = (float*)dvz_calloc((DvzSize)n, 4u * sizeof(float));
    b->colors = (uint8_t*)dvz_calloc((DvzSize)n, 4u);
    b->angles = (float*)dvz_calloc((DvzSize)n, sizeof(float));
    if (b->positions == NULL || b->bounds == NULL || b->texcoords == NULL || b->colors == NULL ||
        b->angles == NULL)
    {
        _buffers_free(b);
        return false;
    }
    return true;
}



static void _formula_hide(DvzVisual* visual)
{
    DvzTextVisualState* text = &_visual_family_state(visual)->text;
    if (text->formula_visual != NULL && text->formula_visual->visible)
        dvz_visual_set_visible(text->formula_visual, false);
    text->formula_realized = false;
}



bool _text_visual_prepare_formula(
    DvzFigure* figure, DvzPanel* panel, const DvzPanelAttach* attach, DvzVisual* visual,
    const DvzVisualAttachDesc* glyph_attach, uint64_t version)
{
    ANN(figure);
    ANN(panel);
    ANN(attach);
    ANN(visual);
    ANN(glyph_attach);
    DvzTextVisualState* text = &_visual_family_state(visual)->text;
    const uint32_t count = text->string_count;

    uint32_t formula_items = 0;
    for (uint32_t i = 0; i < count; i++)
        formula_items += _text_visual_item_is_formula(visual, i) ? 1u : 0u;
    if (formula_items == 0)
    {
        _formula_hide(visual);
        text->formula_refused = 0;
        return true;
    }

    DvzScene* scene = visual->scene;
    float screen_scale = _scene_screen_scale(figure);
    if (!(screen_scale > 0.0f) || !isfinite(screen_scale))
        screen_scale = 1.0f;
    if (text->formula_realized && text->formula_visual != NULL &&
        text->formula_realized_version == version &&
        text->formula_atlas_generation == _math_scene_atlas_generation(scene) &&
        text->formula_controller_mode == attach->controller_mode &&
        fabsf(text->formula_screen_scale - screen_scale) <= 1e-6f)
    {
        return _text_sync_glyph_visual_attach(panel, text->formula_visual, glyph_attach, attach);
    }

    const DvzMathFontSet* fonts = _math_scene_fontset(scene, text->font);
    if (fonts == NULL)
    {
        _formula_hide(visual);
        return false;
    }

    const DvzVisualAttr* position_attr = _text_visual_attr(visual, "position");
    const DvzVisualAttr* anchor_attr = _text_visual_attr(visual, "anchor");
    const DvzVisualAttr* offset_attr = _text_visual_attr(visual, "offset");
    const DvzVisualAttr* size_attr = _text_visual_attr(visual, "size");
    const DvzVisualAttr* color_attr = _text_visual_attr(visual, "color");
    const DvzVisualAttr* angle_attr = _text_visual_attr(visual, "angle");
    if (position_attr == NULL || position_attr->data == NULL || position_attr->item_count != count)
    {
        _formula_hide(visual);
        return true;
    }

    // Raster recipe: MTSDF when the visual renderer resolves to MSDF (at the largest formula size)
    // and this build can rasterize glyph ids with msdfgen; STB SDF otherwise. Bitmap renderers also
    // realize as SDF, since the glyph-id atlas has no bitmap recipe.
    const float* item_sizes = size_attr != NULL && size_attr->item_count == count
                                  ? (const float*)size_attr->data
                                  : NULL;
    float spec_size = 0.0f;
    for (uint32_t i = 0; i < count; i++)
    {
        if (!_text_visual_item_is_formula(visual, i))
            continue;
        float s = item_sizes != NULL ? item_sizes[i] : scene->font_defaults.text_size_px;
        if (s > spec_size)
            spec_size = s;
    }
    DvzTextRenderer renderer = text->renderer;
    DvzTextStyle backend_style = {
        DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
        .size_px = spec_size * screen_scale,
        .renderer = renderer,
    };
    bool adapted = false;
    DvzMathAtlasRecipe recipe = _math_scene_atlas_recipe(
        _text_renderer_backend(renderer, &backend_style, scene->font_defaults.text_size_px) ==
            DVZ_TEXT_ATLAS_BACKEND_MSDF,
        &adapted);
    if (adapted)
    {
        _math_scene_note_adaptation(scene);
        log_warn(
            "text.renderer.msdf_adapted_sdf: formula items requested MSDF and realize as STB SDF "
            "(no glyph-id MSDF rasterizer in this build)");
    }
    text->formula_recipe = (uint32_t)recipe;
    text->formula_msdf_adapted = adapted;

    // Pass 1: lay out, reserve atlas slots (whole-item refusal) and count quads.
    uint64_t quad_count64 = 0;
    uint32_t refused = 0;
    uint32_t last_code = DVZ_MATH_OK;
    bool* accepted = (bool*)dvz_calloc(count, sizeof(bool));
    DvzTextGlyphSpan* spans = (DvzTextGlyphSpan*)dvz_calloc(count, sizeof(DvzTextGlyphSpan));
    if (accepted == NULL || spans == NULL)
    {
        dvz_free(accepted);
        dvz_free(spans);
        return false;
    }
    for (uint32_t i = 0; i < count; i++)
    {
        if (!_text_visual_item_is_formula(visual, i))
            continue;
        DvzMathError err = {0};
        DvzMathLayoutStats stats = {0};
        float item_px = (item_sizes != NULL ? item_sizes[i] : 12.0f) * screen_scale;
        const DvzGlyphRun* run =
            _math_scene_run(scene, fonts, text->strings[i], item_px, &err, &stats);
        if (run != NULL && !_math_scene_atlas_reserve(scene, fonts, run, recipe, &err))
            run = NULL;
        if (run == NULL)
        {
            refused++;
            last_code = (uint32_t)err.code;
            log_warn(
                "formula item %u refused: %s (%s at byte %u)", i, _math_code_name(err.code),
                err.construct, err.byte_offset);
            continue;
        }
        accepted[i] = true;
        quad_count64 += (uint64_t)run->glyph_count + run->rule_count;
    }
    text->formula_refused = refused;
    text->formula_last_code = last_code;

    uint64_t vertex_count64 = 0;
    if (_dvz_mul_u64_overflows(quad_count64, 6u, &vertex_count64) || vertex_count64 > UINT32_MAX)
    {
        dvz_free(accepted);
        dvz_free(spans);
        log_error("formula glyph vertex count overflow");
        return false;
    }
    DvzFormulaBuffers buf = {0};
    if (!_buffers_alloc(&buf, (uint32_t)vertex_count64))
    {
        dvz_free(accepted);
        dvz_free(spans);
        log_error("formula glyph allocation failed");
        return false;
    }

    // Pass 2: emit glyph and rule quads. Runs come back from the cache (or are laid out again
    // identically when a long visual evicted them).
    const float(*target)[3] = (const float(*)[3])position_attr->data;
    const float(*offsets)[2] =
        offset_attr != NULL && offset_attr->item_count == count
            ? (const float(*)[2])offset_attr->data
            : NULL;
    const float(*anchors)[2] =
        anchor_attr != NULL && anchor_attr->item_count == count
            ? (const float(*)[2])anchor_attr->data
            : NULL;
    const float* sizes =
        size_attr != NULL && size_attr->item_count == count ? (const float*)size_attr->data : NULL;
    const uint8_t(*item_colors)[4] =
        color_attr != NULL && color_attr->item_count == count
            ? (const uint8_t(*)[4])color_attr->data
            : NULL;
    const float* angles =
        angle_attr != NULL && angle_attr->item_count == count ? (const float*)angle_attr->data
                                                              : NULL;
    uint32_t vertex_count = 0;
    bool ok = true;
    for (uint32_t i = 0; i < count && ok; i++)
    {
        spans[i].first_glyph = vertex_count / 6u;
        spans[i].glyph_count = 0;
        if (!accepted[i])
            continue;
        DvzMathError err = {0};
        float size = (sizes != NULL ? sizes[i] : 12.0f) * screen_scale;
        const DvzGlyphRun* run = _math_scene_run(scene, fonts, text->strings[i], size, &err, NULL);
        if (run == NULL || (uint64_t)vertex_count +
                                   6u * ((uint64_t)run->glyph_count + run->rule_count) >
                               vertex_count64)
        {
            ok = false;
            break;
        }
        // Each item reserves the plain-text line of its own drawn size, as its measurement does.
        float line_ascent = 0.0f;
        float line_descent = 0.0f;
        _text_formula_line_em(
            scene, text->font, text->renderer, size, fonts, &line_ascent, &line_descent);
        float box_ascent = fmaxf(line_ascent, run->ascent_em);
        float box_descent = fmaxf(line_descent, run->descent_em);
        float width = run->width_em * size;
        float height = (box_ascent + box_descent) * size;
        float align_x = anchors != NULL ? -anchors[i][0] * width : 0.0f;
        float align_y = anchors != NULL ? -anchors[i][1] * height : 0.0f;
        if (offsets != NULL)
        {
            align_x += offsets[i][0] * screen_scale;
            align_y += offsets[i][1] * screen_scale;
        }
        float baseline_y = align_y + box_ascent * size;
        float angle = angles != NULL ? angles[i] : 0.0f;
        float anchor_position[3] = {target[i][0], target[i][1], target[i][2]};
        DvzTextStyle style = {
            DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
            .color = {255, 255, 255, 255},
        };
        if (item_colors != NULL)
            memcpy(style.color, item_colors[i], 4);
        uint8_t color[4] = {0};
        _text_style_color(&style, color);

        uint32_t written = _text_formula_emit(
            scene, fonts, run, (uint32_t)recipe, anchor_position, align_x, baseline_y, size, color, angle,
            vertex_count, buf.positions, buf.bounds, buf.texcoords, buf.colors, buf.angles);
        if (written == UINT32_MAX)
        {
            ok = false;
            break;
        }
        vertex_count += written;
        spans[i].glyph_count = vertex_count / 6u - spans[i].first_glyph;
    }
    dvz_free(accepted);
    if (!ok)
    {
        _buffers_free(&buf);
        dvz_free(spans);
        _formula_hide(visual);
        log_error("formula glyph realization failed");
        return false;
    }
    if (vertex_count == 0)
    {
        _buffers_free(&buf);
        dvz_free(spans);
        _formula_hide(visual);
        text->formula_realized = true;
        text->formula_realized_version = version;
        text->formula_atlas_generation = _math_scene_atlas_generation(scene);
        text->formula_controller_mode = attach->controller_mode;
        text->formula_screen_scale = screen_scale;
        return true;
    }

    DvzSampledField* field = _math_scene_atlas_field(scene, recipe);
    if (text->formula_visual == NULL)
        text->formula_visual = dvz_glyph(scene, 0);
    ok = field != NULL && text->formula_visual != NULL &&
         _text_sync_glyph_visual_attach(panel, text->formula_visual, glyph_attach, attach) &&
         dvz_visual_set_alpha_mode(text->formula_visual, DVZ_ALPHA_BLENDED) == 0 &&
         dvz_visual_set_depth_test(text->formula_visual, false) == 0;
    if (ok)
    {
        DvzVisual* fv = text->formula_visual;
        _visual_family_state(fv)->glyph_atlas_encoding =
            (DvzTextAtlasEncoding)_math_scene_atlas_encoding(recipe);
        _visual_family_state(fv)->glyph_distance_range_px = _math_scene_atlas_range_px(recipe);
        DvzVisualDataUpdate updates[5] = {
            {.attr_name = "position", .data = buf.positions, .item_count = vertex_count},
            {.attr_name = "bounds", .data = buf.bounds, .item_count = vertex_count},
            {.attr_name = "texcoords", .data = buf.texcoords, .item_count = vertex_count},
            {.attr_name = "color", .data = buf.colors, .item_count = vertex_count},
            {.attr_name = "angle", .data = buf.angles, .item_count = vertex_count},
        };
        ok = dvz_visual_set_data_many(fv, updates, 5) == 0 &&
             dvz_visual_set_field(fv, "field", field) == DVZ_OK;
    }
    _buffers_free(&buf);
    if (!ok)
    {
        dvz_free(spans);
        _formula_hide(visual);
        return false;
    }
    dvz_visual_set_visible(text->formula_visual, true);
    dvz_free(text->formula_spans);
    text->formula_spans = spans;
    text->formula_span_count = count;
    text->formula_realized = true;
    text->formula_realized_version = version;
    text->formula_atlas_generation = _math_scene_atlas_generation(scene);
    text->formula_controller_mode = attach->controller_mode;
    text->formula_screen_scale = screen_scale;
    return true;
}
