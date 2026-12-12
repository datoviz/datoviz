/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM scene bridge text markup wrappers                                                       */
/*************************************************************************************************/

/*
 * Generic wrappers over the public text markup API (`dvz_text_markup_check`, `dvz_text_measure`)
 * and the text visual markup and renderer setters, so a browser caller can check, measure and
 * draw mathtext labels. They add no scene-call vocabulary. In this module formulas realize as STB
 * SDF: an MSDF renderer request is the declared adaptation `text.renderer.msdf_adapted_sdf`.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stddef.h>

#include "annotation/text_visual_bridge.h"
#include "scene_api_internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/*
 * Check one string. `out` is a caller-allocated DvzTextMarkupCheck whose struct_size the caller
 * sets (sizeof is reported by dvz_wasm_api_text_style_layout). Returns 0 when the string is
 * supported, 1 when it is refused (out->code, construct, byte_offset and message say why), and
 * -1 on invalid arguments.
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_text_markup_check(const char* string, uint32_t markup, DvzTextMarkupCheck* out)
{
    if (string == NULL || out == NULL || out->struct_size != sizeof(DvzTextMarkupCheck))
        return -1;
    DvzResult res = dvz_text_markup_check(string, (DvzTextMarkup)markup, out);
    return res == DVZ_OK ? 0 : 1;
}



/*
 * Measure one string as a text visual of the scene would draw it at `size_px` with `markup`.
 * Writes width, ascent and descent (logical pixels) to out[0..2]. Returns 0 on success, 1 when
 * the string is refused or cannot be measured, -1 on invalid arguments.
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_text_measure(
    uint32_t scene_handle, const char* string, uint32_t markup, float size_px, float* out)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL || string == NULL || out == NULL)
        return -1;
    DvzTextStyle style = dvz_text_style();
    style.markup = (DvzTextMarkup)markup;
    style.size_px = size_px;
    DvzTextExtent extent = {.struct_size = sizeof(DvzTextExtent)};
    if (dvz_text_measure(scene->scene, &style, string, &extent) != DVZ_OK)
        return 1;
    out[0] = extent.width_px;
    out[1] = extent.ascent_px;
    out[2] = extent.descent_px;
    return 0;
}



/*
 * Same as dvz_wasm_api_text_measure(), plus the line box the string reserves when drawn: writes
 * width, ascent, descent, box ascent and box descent (logical pixels) to out[0..4]. `check`, when
 * not NULL, is a DvzTextMarkupCheck filled as dvz_text_measure_check() fills it: the code,
 * construct and byte offset of a refusal with the actual fonts.
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_text_measure_box(
    uint32_t scene_handle, const char* string, uint32_t markup, float size_px, float* out,
    DvzTextMarkupCheck* check)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL || string == NULL || out == NULL ||
        (check != NULL && check->struct_size != sizeof(DvzTextMarkupCheck)))
        return -1;
    DvzTextStyle style = dvz_text_style();
    style.markup = (DvzTextMarkup)markup;
    style.size_px = size_px;
    DvzTextExtent extent = {.struct_size = sizeof(DvzTextExtent)};
    if (dvz_text_measure_check(scene->scene, &style, string, &extent, check) != DVZ_OK)
        return 1;
    out[0] = extent.width_px;
    out[1] = extent.ascent_px;
    out[2] = extent.descent_px;
    out[3] = extent.box_ascent_px;
    out[4] = extent.box_descent_px;
    return 0;
}



/* Set the markup (DvzTextMarkup) of every string of a text visual. */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_markup(uint32_t visual_handle, uint32_t markup)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL ||
        visual->visual->type != DVZ_VISUAL_TYPE_TEXT)
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM text markup visual");
    _clear_payload(visual->owner);
    if (_scene_text_visual_set_markup(visual->visual, markup, NULL, 0) != 0)
        return _fail(visual->owner, "WASM text markup update failed");
    return 0;
}



/* Set the requested renderer (DvzTextRenderer) of a text visual. */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_text_renderer(uint32_t visual_handle, uint32_t renderer)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL ||
        visual->visual->type != DVZ_VISUAL_TYPE_TEXT)
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM text renderer visual");
    _clear_payload(visual->owner);
    if (_scene_text_visual_set_renderer(visual->visual, (DvzTextRenderer)renderer) != 0)
        return _fail(visual->owner, "WASM text renderer update failed");
    return 0;
}



/*
 * wasm32 layout probe for the text markup structs. out[0..9]: sizeof(DvzTextStyle),
 * offsetof(markup), offsetof(reserved0), DVZ_TEXT_STYLE_SIZE_V0, sizeof(DvzTextMarkupCheck),
 * offsetof(DvzTextMarkupCheck, code), offsetof(DvzTextMarkupCheck, byte_offset),
 * sizeof(DvzTextExtent), DVZ_TEXT_EXTENT_SIZE_V0, offsetof(DvzTextExtent, box_ascent_px). Writes
 * at most `capacity` words and returns the number written.
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_text_style_layout(uint32_t* out, uint32_t capacity)
{
    const uint32_t words[10] = {
        (uint32_t)sizeof(DvzTextStyle),
        (uint32_t)offsetof(DvzTextStyle, markup),
        (uint32_t)offsetof(DvzTextStyle, reserved0),
        (uint32_t)DVZ_TEXT_STYLE_SIZE_V0,
        (uint32_t)sizeof(DvzTextMarkupCheck),
        (uint32_t)offsetof(DvzTextMarkupCheck, code),
        (uint32_t)offsetof(DvzTextMarkupCheck, byte_offset),
        (uint32_t)sizeof(DvzTextExtent),
        (uint32_t)DVZ_TEXT_EXTENT_SIZE_V0,
        (uint32_t)offsetof(DvzTextExtent, box_ascent_px),
    };
    if (out == NULL)
        return 0;
    uint32_t n = capacity < 10u ? capacity : 10u;
    memcpy(out, words, n * sizeof(uint32_t));
    return n;
}
