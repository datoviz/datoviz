/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Text markup check and measure                                                                */
/*************************************************************************************************/

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_log.h"
#include "_scene.h"
#include "datoviz/scene.h"
#include "text/math/math_internal.h"
#include "text_internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzResult dvz_text_markup_check(const char* string, DvzTextMarkup markup, DvzTextMarkupCheck* out)
{
    if (out == NULL || !DVZ_STRUCT_VALID(out, DvzTextMarkupCheck, 0u))
    {
        log_error("invalid text markup check ABI");
        return DVZ_ERROR;
    }
    out->status = DVZ_ERROR;
    out->code[0] = '\0';
    out->construct[0] = '\0';
    out->byte_offset = 0;
    out->message[0] = '\0';
    if (string == NULL)
    {
        snprintf(out->code, sizeof(out->code), "%s", "text.markup.invalid_argument");
        snprintf(out->message, sizeof(out->message), "%s", "NULL string");
        return DVZ_ERROR;
    }
    if ((uint32_t)markup > DVZ_TEXT_MARKUP_MATHTEXT)
    {
        snprintf(out->code, sizeof(out->code), "%s", "text.markup.invalid_argument");
        snprintf(out->message, sizeof(out->message), "unknown text markup %u", (uint32_t)markup);
        return DVZ_ERROR;
    }
    size_t length = strnlen(string, (size_t)DVZ_MATH_MAX_INPUT_BYTES + 1u);
    if (markup == DVZ_TEXT_MARKUP_PLAIN || !_math_string_has_math(string, (uint32_t)length))
    {
        out->status = DVZ_OK;
        return DVZ_OK;
    }
    DvzMathError err = {0};
    bool ok = false;
    if (length > DVZ_MATH_MAX_INPUT_BYTES)
    {
        _math_error_set(
            &err, DVZ_MATH_LIMIT_LENGTH, DVZ_MATH_MAX_INPUT_BYTES, "length",
            "formula strings are limited to 1024 bytes");
    }
    else
    {
        // Parse only (FORMULA_ENGINE_SPEC 5.3): no scene, font or file access. Font-dependent
        // refusals (missing glyphs, layout and atlas limits) come from measure and realization.
        DvzMathList* list = (DvzMathList*)dvz_calloc(1, sizeof(DvzMathList));
        if (list == NULL)
            _math_error_set(&err, DVZ_MATH_INTERNAL, 0, "memory", "allocation failed");
        else
            ok = _math_parse(string, (uint32_t)length, list, &err);
        dvz_free(list);
    }
    if (ok)
    {
        out->status = DVZ_OK;
        return DVZ_OK;
    }
    snprintf(out->code, sizeof(out->code), "%s", _math_code_name(err.code));
    snprintf(out->construct, sizeof(out->construct), "%s", err.construct);
    snprintf(out->message, sizeof(out->message), "%s", err.message);
    out->byte_offset = err.byte_offset;
    return DVZ_ERROR;
}



// Fill a measure diagnostic (when given) and return DVZ_ERROR.
static DvzResult _measure_refuse(
    DvzTextMarkupCheck* check, const char* code, const char* construct, uint32_t byte_offset,
    const char* message)
{
    if (check != NULL)
    {
        check->status = DVZ_ERROR;
        snprintf(check->code, sizeof(check->code), "%s", code);
        snprintf(check->construct, sizeof(check->construct), "%s", construct);
        snprintf(check->message, sizeof(check->message), "%s", message);
        check->byte_offset = byte_offset;
    }
    return DVZ_ERROR;
}



DvzResult dvz_text_measure(
    DvzScene* scene, const DvzTextStyle* style, const char* string, DvzTextExtent* out)
{
    return dvz_text_measure_check(scene, style, string, out, NULL);
}



DvzResult dvz_text_measure_check(
    DvzScene* scene, const DvzTextStyle* style, const char* string, DvzTextExtent* out,
    DvzTextMarkupCheck* check)
{
    if (check != NULL && !DVZ_STRUCT_VALID(check, DvzTextMarkupCheck, 0u))
    {
        log_error("invalid text markup check ABI");
        return DVZ_ERROR;
    }
    if (check != NULL)
    {
        check->status = DVZ_ERROR;
        check->code[0] = '\0';
        check->construct[0] = '\0';
        check->byte_offset = 0;
        check->message[0] = '\0';
    }
    // Accept the current layout and the 20-byte layout before the box fields were appended; an
    // old caller's struct is never written past its first three fields.
    if (out == NULL || (out->struct_size != sizeof(DvzTextExtent) &&
                        out->struct_size != DVZ_TEXT_EXTENT_SIZE_V0) ||
        DVZ_STRUCT_UNKNOWN_FLAGS(out, 0u))
    {
        log_error("invalid text extent ABI");
        return _measure_refuse(
            check, "text.markup.invalid_argument", "extent", 0, "invalid text extent ABI");
    }
    bool has_box = out->struct_size == sizeof(DvzTextExtent);
    out->width_px = 0.0f;
    out->ascent_px = 0.0f;
    out->descent_px = 0.0f;
    if (has_box)
    {
        out->box_ascent_px = 0.0f;
        out->box_descent_px = 0.0f;
    }
    if (scene == NULL || string == NULL)
        return _measure_refuse(
            check, "text.markup.invalid_argument", scene == NULL ? "scene" : "string", 0,
            scene == NULL ? "NULL scene" : "NULL string");
    DvzTextStyle resolved = dvz_text_style();
    if (style != NULL && !_text_style_read(style, &resolved))
        return _measure_refuse(
            check, "text.markup.invalid_argument", "style", 0, "invalid text style");
    float size_px = _text_style_size_px(&resolved, scene->font_defaults.text_size_px);
    if (!(size_px > 0.0f))
        return _measure_refuse(
            check, "text.markup.invalid_argument", "size_px", 0, "invalid text size");
    if (resolved.font != NULL && resolved.font->scene != scene)
    {
        log_error("cannot measure with a font from a different scene");
        return _measure_refuse(
            check, "text.markup.invalid_argument", "font", 0, "font from a different scene");
    }

    if (_text_markup_is_formula(string, resolved.markup))
    {
        DvzTextFormulaExtent extent = {0};
        DvzMathError err = {0};
        // One output pixel per logical pixel: the scene has no device scale of its own.
        if (!_text_formula_extent(
                scene, resolved.font, resolved.renderer, string, size_px, &extent, &err))
        {
            // Checked measurements return the refusal details directly to the caller.
            if (check == NULL)
                log_warn("formula measure refused: %s", _math_code_name(err.code));
            return _measure_refuse(
                check, _math_code_name(err.code), err.construct, err.byte_offset, err.message);
        }
        out->width_px = extent.width * size_px;
        out->ascent_px = extent.ascent * size_px;
        out->descent_px = extent.descent * size_px;
        if (has_box)
        {
            out->box_ascent_px = extent.box_ascent * size_px;
            out->box_descent_px = extent.box_descent * size_px;
        }
        if (check != NULL)
            check->status = DVZ_OK;
        return DVZ_OK;
    }

    // Plain text: advance width from the SDF codepoint atlas, ink extent from the font outlines.
    DvzFont* font = _text_sdf_font(scene, &resolved);
    if (font == NULL)
        return _measure_refuse(
            check, "text.measure.unavailable", "font", 0, "text font unavailable");
    resolved.size_px = size_px;
    DvzTextAtlasBackend backend =
        _text_renderer_backend(resolved.renderer, &resolved, scene->font_defaults.text_size_px);
    if (backend == DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP)
        backend = DVZ_TEXT_ATLAS_BACKEND_STB_SDF;
    DvzTextAtlasSpec spec = _scene_text_atlas_spec(backend, size_px);
    DvzTextAtlas* atlas = _scene_text_atlas_ensure_string(font, &spec, string)
                              ? _text_font_atlas(font, &spec)
                              : NULL;
    if (atlas == NULL)
        return _measure_refuse(
            check, "text.measure.unavailable", "atlas", 0, "text atlas unavailable");
    float width = 0.0f;
    float height = 0.0f;
    uint32_t visible = 0;
    _text_sdf_measure(string, atlas, _text_sdf_layout_scale(&resolved, atlas), &width, &height,
                      &visible);
    float extent[2] = {0};
    if (!_scene_font_line_extent_em(font, string, extent))
    {
        extent[0] = atlas->em_px > 0.0f ? atlas->ascent / atlas->em_px : 0.0f;
        extent[1] = atlas->em_px > 0.0f ? -atlas->descent / atlas->em_px : 0.0f;
    }
    out->width_px = width;
    out->ascent_px = extent[0] * size_px;
    out->descent_px = extent[1] * size_px;
    if (has_box && atlas->em_px > 0.0f)
    {
        // Line box: the font's line ascent and descent, independent of the string's ink.
        out->box_ascent_px = atlas->ascent / atlas->em_px * size_px;
        out->box_descent_px = -atlas->descent / atlas->em_px * size_px;
    }
    if (check != NULL)
        check->status = DVZ_OK;
    return DVZ_OK;
}
