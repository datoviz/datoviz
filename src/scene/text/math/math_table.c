/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Bounds-checked OpenType MATH and cmap format-14 reader                                       */
/*************************************************************************************************/

/*
 * Reads the embedded font bytes directly (no FreeType, also in WebAssembly). Every read is
 * checked against the table bounds; malformed tables read as absent.
 */

#include <string.h>

#include "math_internal.h"



/*************************************************************************************************/
/*  Readers                                                                                      */
/*************************************************************************************************/

typedef struct
{
    const uint8_t* data;
    uint64_t size;
} Span;

static bool _u16(Span s, uint64_t off, uint32_t* out)
{
    if (off + 2u > s.size || off + 2u < off)
        return false;
    *out = ((uint32_t)s.data[off] << 8) | s.data[off + 1];
    return true;
}

static bool _s16(Span s, uint64_t off, int32_t* out)
{
    uint32_t v = 0;
    if (!_u16(s, off, &v))
        return false;
    *out = v >= 0x8000u ? (int32_t)v - 0x10000 : (int32_t)v;
    return true;
}

static bool _u24(Span s, uint64_t off, uint32_t* out)
{
    if (off + 3u > s.size || off + 3u < off)
        return false;
    *out = ((uint32_t)s.data[off] << 16) | ((uint32_t)s.data[off + 1] << 8) | s.data[off + 2];
    return true;
}

static bool _u32(Span s, uint64_t off, uint32_t* out)
{
    if (off + 4u > s.size || off + 4u < off)
        return false;
    *out = ((uint32_t)s.data[off] << 24) | ((uint32_t)s.data[off + 1] << 16) |
           ((uint32_t)s.data[off + 2] << 8) | s.data[off + 3];
    return true;
}

static Span _math_span(const DvzMathFace* face)
{
    Span s = {0};
    if (face == NULL || face->bytes == NULL || face->math_table == 0)
        return s;
    if ((uint64_t)face->math_table + face->math_length > face->size)
        return s;
    s.data = face->bytes + face->math_table;
    s.size = face->math_length;
    return s;
}

static float _em(const DvzMathFace* face, int32_t units)
{
    return face->units_per_em > 0.0f ? (float)units / face->units_per_em : 0.0f;
}



/*************************************************************************************************/
/*  Table directory                                                                              */
/*************************************************************************************************/

void _math_table_locate(DvzMathFace* face)
{
    if (face == NULL || face->bytes == NULL)
        return;
    Span f = {face->bytes, face->size};
    uint32_t num_tables = 0;
    if (!_u16(f, 4, &num_tables))
        return;
    uint32_t cmap_off = 0;
    uint32_t cmap_len = 0;
    for (uint32_t i = 0; i < num_tables; i++)
    {
        uint64_t rec = 12u + 16u * (uint64_t)i;
        uint32_t tag = 0;
        uint32_t off = 0;
        uint32_t len = 0;
        if (!_u32(f, rec, &tag) || !_u32(f, rec + 8, &off) || !_u32(f, rec + 12, &len))
            return;
        if ((uint64_t)off + len > face->size)
            continue;
        if (tag == 0x4D415448u) // 'MATH'
        {
            face->math_table = off;
            face->math_length = len;
        }
        else if (tag == 0x636D6170u) // 'cmap'
        {
            cmap_off = off;
            cmap_len = len;
        }
    }
    if (cmap_off == 0)
        return;
    Span c = {face->bytes + cmap_off, cmap_len};
    uint32_t count = 0;
    if (!_u16(c, 2, &count))
        return;
    for (uint32_t i = 0; i < count; i++)
    {
        uint32_t platform = 0;
        uint32_t encoding = 0;
        uint32_t off = 0;
        uint64_t rec = 4u + 8u * (uint64_t)i;
        if (!_u16(c, rec, &platform) || !_u16(c, rec + 2, &encoding) || !_u32(c, rec + 4, &off))
            return;
        if (platform != 0 || encoding != 5)
            continue;
        uint32_t format = 0;
        uint32_t length = 0;
        if (!_u16(c, off, &format) || format != 14 || !_u32(c, (uint64_t)off + 2u, &length))
            continue;
        if ((uint64_t)off + length > cmap_len)
            continue;
        face->cmap14 = cmap_off + off;
        face->cmap14_length = length;
    }
}



/*************************************************************************************************/
/*  Coverage                                                                                     */
/*************************************************************************************************/

/* Coverage index of a glyph, or -1. */
static int32_t _coverage(Span s, uint64_t off, uint32_t glyph)
{
    uint32_t format = 0;
    uint32_t count = 0;
    if (!_u16(s, off, &format) || !_u16(s, off + 2, &count))
        return -1;
    if (format == 1)
    {
        uint32_t lo = 0;
        uint32_t hi = count;
        while (lo < hi)
        {
            uint32_t mid = lo + (hi - lo) / 2u;
            uint32_t g = 0;
            if (!_u16(s, off + 4u + 2u * (uint64_t)mid, &g))
                return -1;
            if (g == glyph)
                return (int32_t)mid;
            if (g < glyph)
                lo = mid + 1u;
            else
                hi = mid;
        }
        return -1;
    }
    if (format == 2)
    {
        uint32_t lo = 0;
        uint32_t hi = count;
        while (lo < hi)
        {
            uint32_t mid = lo + (hi - lo) / 2u;
            uint64_t rec = off + 4u + 6u * (uint64_t)mid;
            uint32_t start = 0;
            uint32_t end = 0;
            uint32_t index = 0;
            if (!_u16(s, rec, &start) || !_u16(s, rec + 2, &end) || !_u16(s, rec + 4, &index))
                return -1;
            if (glyph < start)
                hi = mid;
            else if (glyph > end)
                lo = mid + 1u;
            else
                return (int32_t)(index + glyph - start);
        }
    }
    return -1;
}



/*************************************************************************************************/
/*  Constants and glyph info                                                                     */
/*************************************************************************************************/

bool _math_table_constant(const DvzMathFace* face, uint32_t index, float* out_em)
{
    Span m = _math_span(face);
    uint32_t constants = 0;
    if (out_em == NULL || m.size == 0 || index >= DVZ_MATH_CONST_COUNT || !_u16(m, 4, &constants) ||
        constants == 0)
        return false;
    uint64_t off = constants;
    int32_t v = 0;
    if (index < 4)
        off += 2u * index;
    else if (index < 55)
        off += 8u + 4u * (uint64_t)(index - 4u);
    else
        off += 8u + 4u * 51u;
    if (!_s16(m, off, &v))
        return false;
    // Percentages are returned as plain numbers.
    if (index < 2 || index == 55)
        *out_em = (float)v;
    else
        *out_em = _em(face, v);
    return true;
}



bool _math_table_top_accent(const DvzMathFace* face, uint32_t glyph_id, float* out_em)
{
    Span m = _math_span(face);
    uint32_t info = 0;
    uint32_t top = 0;
    uint32_t cov = 0;
    uint32_t count = 0;
    if (out_em == NULL || m.size == 0 || !_u16(m, 6, &info) || info == 0 ||
        !_u16(m, (uint64_t)info + 2u, &top) || top == 0)
        return false;
    uint64_t base = (uint64_t)info + top;
    if (!_u16(m, base, &cov) || !_u16(m, base + 2u, &count))
        return false;
    int32_t idx = _coverage(m, base + cov, glyph_id);
    if (idx < 0 || (uint32_t)idx >= count)
        return false;
    int32_t v = 0;
    if (!_s16(m, base + 4u + 4u * (uint64_t)idx, &v))
        return false;
    *out_em = _em(face, v);
    return true;
}



/*************************************************************************************************/
/*  Variants                                                                                     */
/*************************************************************************************************/

/* Offset of the vertical MathGlyphConstruction of a glyph (relative to MATH), or 0. */
static uint64_t _vertical_construction(const DvzMathFace* face, Span m, uint32_t glyph_id)
{
    uint32_t variants = 0;
    uint32_t vcov = 0;
    uint32_t vcount = 0;
    if (m.size == 0 || !_u16(m, 8, &variants) || variants == 0)
        return 0;
    if (!_u16(m, (uint64_t)variants + 2u, &vcov) || vcov == 0 ||
        !_u16(m, (uint64_t)variants + 6u, &vcount))
        return 0;
    int32_t idx = _coverage(m, (uint64_t)variants + vcov, glyph_id);
    if (idx < 0 || (uint32_t)idx >= vcount)
        return 0;
    uint32_t coff = 0;
    if (!_u16(m, (uint64_t)variants + 10u + 2u * (uint64_t)idx, &coff) || coff == 0)
        return 0;
    (void)face;
    return (uint64_t)variants + coff;
}



float _math_table_min_connector_overlap(const DvzMathFace* face)
{
    Span m = _math_span(face);
    uint32_t variants = 0;
    uint32_t overlap = 0;
    if (m.size == 0 || !_u16(m, 8, &variants) || variants == 0 ||
        !_u16(m, variants, &overlap))
        return 0.0f;
    return _em(face, (int32_t)overlap);
}



uint32_t _math_table_vertical_variants(
    const DvzMathFace* face, uint32_t glyph_id, DvzMathVariant* out, uint32_t capacity)
{
    Span m = _math_span(face);
    uint64_t c = _vertical_construction(face, m, glyph_id);
    uint32_t count = 0;
    if (c == 0 || !_u16(m, c + 2u, &count))
        return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < count && n < capacity; i++)
    {
        uint32_t g = 0;
        uint32_t adv = 0;
        if (!_u16(m, c + 4u + 4u * (uint64_t)i, &g) ||
            !_u16(m, c + 6u + 4u * (uint64_t)i, &adv))
            break;
        // A variant outside the font is corrupt data: skip it rather than render a bad id.
        if (g >= face->num_glyphs)
            continue;
        out[n].glyph_id = g;
        out[n].advance = _em(face, (int32_t)adv);
        n++;
    }
    return n;
}



uint32_t _math_table_vertical_assembly(
    const DvzMathFace* face, uint32_t glyph_id, DvzMathAssemblyPart* out, uint32_t capacity,
    float* out_italic, bool* out_truncated)
{
    Span m = _math_span(face);
    uint64_t c = _vertical_construction(face, m, glyph_id);
    uint32_t aoff = 0;
    if (out_truncated != NULL)
        *out_truncated = false;
    if (c == 0 || !_u16(m, c, &aoff) || aoff == 0)
        return 0;
    uint64_t a = c + aoff;
    int32_t italic = 0;
    uint32_t count = 0;
    if (!_s16(m, a, &italic) || !_u16(m, a + 4u, &count))
        return 0;
    if (out_italic != NULL)
        *out_italic = _em(face, italic);
    if (count > capacity)
    {
        if (out_truncated != NULL)
            *out_truncated = true;
        return 0;
    }
    for (uint32_t i = 0; i < count; i++)
    {
        uint64_t r = a + 6u + 10u * (uint64_t)i;
        uint32_t g = 0;
        uint32_t s = 0;
        uint32_t e = 0;
        uint32_t full = 0;
        uint32_t flags = 0;
        if (!_u16(m, r, &g) || !_u16(m, r + 2u, &s) || !_u16(m, r + 4u, &e) ||
            !_u16(m, r + 6u, &full) || !_u16(m, r + 8u, &flags))
            return 0;
        // One part outside the font invalidates the whole assembly.
        if (g >= face->num_glyphs)
            return 0;
        out[i].glyph_id = g;
        out[i].start_connector = _em(face, (int32_t)s);
        out[i].end_connector = _em(face, (int32_t)e);
        out[i].full_advance = _em(face, (int32_t)full);
        out[i].extender = (flags & 1u) != 0;
    }
    return count;
}



/*************************************************************************************************/
/*  Variation sequences                                                                          */
/*************************************************************************************************/

uint32_t _math_face_variant_index(const DvzMathFace* face, uint32_t codepoint, uint32_t selector)
{
    if (face == NULL || face->cmap14 == 0 || face->bytes == NULL ||
        (uint64_t)face->cmap14 + face->cmap14_length > face->size)
        return 0;
    Span s = {face->bytes + face->cmap14, face->cmap14_length};
    uint32_t count = 0;
    if (!_u32(s, 6, &count))
        return 0;
    for (uint32_t i = 0; i < count; i++)
    {
        uint64_t rec = 10u + 11u * (uint64_t)i;
        uint32_t vs = 0;
        uint32_t non_default = 0;
        if (!_u24(s, rec, &vs) || !_u32(s, rec + 7u, &non_default))
            return 0;
        if (vs != selector || non_default == 0)
            continue;
        uint32_t n = 0;
        if (!_u32(s, non_default, &n))
            return 0;
        uint32_t lo = 0;
        uint32_t hi = n;
        while (lo < hi)
        {
            uint32_t mid = lo + (hi - lo) / 2u;
            uint64_t r = (uint64_t)non_default + 4u + 5u * (uint64_t)mid;
            uint32_t u = 0;
            uint32_t g = 0;
            if (!_u24(s, r, &u) || !_u16(s, r + 3u, &g))
                return 0;
            if (u == codepoint)
                return g < face->num_glyphs ? g : 0u;
            if (u < codepoint)
                lo = mid + 1u;
            else
                hi = mid;
        }
        return 0;
    }
    return 0;
}



uint64_t _math_fnv1a(const void* bytes, uint64_t size, uint64_t seed)
{
    uint64_t h = seed != 0 ? seed : 0xcbf29ce484222325ull;
    const uint8_t* b = (const uint8_t*)bytes;
    for (uint64_t i = 0; i < size; i++)
    {
        h ^= b[i];
        h *= 0x100000001b3ull;
    }
    return h;
}
