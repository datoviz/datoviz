/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*  Formula engine face access (glyph ids, metrics, SDF raster)                                  */


/*
 * The engine reads the embedded font bytes through its own static stb_truetype instance, so the
 * engine sources compile on their own (native, WebAssembly, fuzz and parity probes) and never
 * need FreeType.
 */

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "math_internal.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-align"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wmissing-declarations"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wswitch-default"
#pragma GCC diagnostic ignored "-Wundef"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imgui/imstb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif




/**
 * Initialize a formula-engine face over borrowed TrueType bytes.
 *
 * @param face output face
 * @param bytes borrowed font bytes (must outlive the face)
 * @param size byte size
 * @return whether the face is usable
 */
// Faces opened since start-up, so tests can prove a code path reads no font (relaxed counter).
static atomic_uint_fast64_t _face_inits;

uint64_t _math_face_init_count(void)
{
    return (uint64_t)atomic_load_explicit(&_face_inits, memory_order_relaxed);
}

bool _math_face_init(DvzMathFace* face, const void* bytes, uint64_t size)
{
    atomic_fetch_add_explicit(&_face_inits, 1, memory_order_relaxed);
    if (face == NULL)
        return false;
    memset(face, 0, sizeof(DvzMathFace));
    if (bytes == NULL || size == 0 || size > INT32_MAX)
        return false;
    stbtt_fontinfo* info = (stbtt_fontinfo*)calloc(1, sizeof(stbtt_fontinfo));
    if (info == NULL)
        return false;
    const unsigned char* b = (const unsigned char*)bytes;
    int offset = stbtt_GetFontOffsetForIndex(b, 0);
    if (offset < 0 || stbtt_InitFont(info, b, offset) == 0)
    {
        free(info);
        return false;
    }
    face->bytes = (const uint8_t*)bytes;
    face->size = size;
    face->impl = info;
    int upem = ttUSHORT(info->data + info->head + 18);
    face->units_per_em = upem > 0 ? (float)upem : 1000.0f;
    int ascent = 0;
    int descent = 0;
    int gap = 0;
    stbtt_GetFontVMetrics(info, &ascent, &descent, &gap);
    face->ascent = (float)ascent / face->units_per_em;
    face->descent = (float)-descent / face->units_per_em;
    face->num_glyphs = info->numGlyphs > 0 ? (uint32_t)info->numGlyphs : 0u;
    face->digest = _math_fnv1a(bytes, size, 0);
    _math_table_locate(face);
    return true;
}



void _math_face_release(DvzMathFace* face)
{
    if (face == NULL)
        return;
    free(face->impl);
    memset(face, 0, sizeof(DvzMathFace));
}



uint32_t _math_face_glyph_index(const DvzMathFace* face, uint32_t codepoint)
{
    if (face == NULL || face->impl == NULL)
        return 0;
    int g = stbtt_FindGlyphIndex((const stbtt_fontinfo*)face->impl, (int)codepoint);
    return g > 0 && (uint32_t)g < face->num_glyphs ? (uint32_t)g : 0u;
}



bool _math_face_glyph_metrics(
    const DvzMathFace* face, uint32_t glyph_id, float* out_advance, float out_box[4])
{
    if (out_advance == NULL || out_box == NULL)
        return false;
    *out_advance = 0.0f;
    out_box[0] = out_box[1] = out_box[2] = out_box[3] = 0.0f;
    if (face == NULL || face->impl == NULL)
        return false;
    const stbtt_fontinfo* info = (const stbtt_fontinfo*)face->impl;
    if ((int)glyph_id >= info->numGlyphs)
        return false;
    int advance = 0;
    int lsb = 0;
    stbtt_GetGlyphHMetrics(info, (int)glyph_id, &advance, &lsb);
    *out_advance = (float)advance / face->units_per_em;
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    if (stbtt_GetGlyphBox(info, (int)glyph_id, &x0, &y0, &x1, &y1) != 0 && x1 > x0 && y1 > y0)
    {
        out_box[0] = (float)x0 / face->units_per_em;
        out_box[1] = (float)y0 / face->units_per_em;
        out_box[2] = (float)x1 / face->units_per_em;
        out_box[3] = (float)y1 / face->units_per_em;
    }
    return true;
}



float _math_face_kern(const DvzMathFace* face, uint32_t glyph1, uint32_t glyph2)
{
    if (face == NULL || face->impl == NULL)
        return 0.0f;
    int k = stbtt_GetGlyphKernAdvance((const stbtt_fontinfo*)face->impl, (int)glyph1, (int)glyph2);
    return (float)k / face->units_per_em;
}



uint8_t* _math_face_glyph_sdf(
    const DvzMathFace* face, uint32_t glyph_id, float em_px, int padding, uint8_t onedge,
    float dist_scale, int* out_w, int* out_h, int* out_xoff, int* out_yoff)
{
    if (face == NULL || face->impl == NULL)
        return NULL;
    const stbtt_fontinfo* info = (const stbtt_fontinfo*)face->impl;
    float scale = stbtt_ScaleForMappingEmToPixels(info, em_px);
    return stbtt_GetGlyphSDF(
        info, scale, (int)glyph_id, padding, onedge, dist_scale, out_w, out_h, out_xoff, out_yoff);
}



void _math_face_free_bitmap(uint8_t* bitmap)
{
    if (bitmap != NULL)
        stbtt_FreeSDF(bitmap, NULL);
}
