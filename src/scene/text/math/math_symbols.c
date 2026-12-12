/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT AND matplotlib-2.0
 */

/*************************************************************************************************/
/*  Formula engine symbol tables (generated from Matplotlib 3.11.2 mathtext data)                */
/*************************************************************************************************/

/*
 * The tables in math_symbols_generated.inc are derived from Matplotlib 3.11.2 `_mathtext.py` and
 * `_mathtext_data.py`, Copyright (c) 2012- Matplotlib Development Team, distributed under the
 * Matplotlib License (PSF-based, BSD-compatible); see licenses/MATPLOTLIB-LICENSE.txt.
 */

#include <stdlib.h>
#include <string.h>

#include "math_internal.h"

#include "math_symbols_generated.inc"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static int _cmp_name(const char* name, size_t len, const char* entry)
{
    int c = strncmp(name, entry, len);
    if (c != 0)
        return c;
    return entry[len] == '\0' ? 0 : -1;
}



static bool _bsearch_names(
    const char* const* table, uint32_t count, const char* name, size_t len)
{
    uint32_t lo = 0;
    uint32_t hi = count;
    while (lo < hi)
    {
        uint32_t mid = lo + (hi - lo) / 2u;
        int c = _cmp_name(name, len, table[mid]);
        if (c == 0)
            return true;
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1u;
    }
    return false;
}



static bool _bsearch_symbols(
    const DvzMathSymbolEntry* table, uint32_t count, const char* name, size_t len,
    uint32_t* out_codepoint)
{
    uint32_t lo = 0;
    uint32_t hi = count;
    while (lo < hi)
    {
        uint32_t mid = lo + (hi - lo) / 2u;
        int c = _cmp_name(name, len, table[mid].name);
        if (c == 0)
        {
            if (out_codepoint != NULL)
                *out_codepoint = table[mid].codepoint;
            return true;
        }
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1u;
    }
    return false;
}



/*************************************************************************************************/
/*  Lookups                                                                                      */
/*************************************************************************************************/

bool _math_symbol_lookup(const char* name, size_t len, uint32_t* out_codepoint)
{
    if (name == NULL || len == 0)
        return false;
    return _bsearch_symbols(DVZ_MATH_SYMBOLS, DVZ_MATH_SYMBOL_COUNT, name, len, out_codepoint);
}



uint32_t _math_symbol_count(void) { return DVZ_MATH_SYMBOL_COUNT; }



const char* _math_symbol_name(uint32_t index, uint32_t* out_codepoint)
{
    if (index >= DVZ_MATH_SYMBOL_COUNT)
        return NULL;
    if (out_codepoint != NULL)
        *out_codepoint = DVZ_MATH_SYMBOLS[index].codepoint;
    return DVZ_MATH_SYMBOLS[index].name;
}



uint32_t _math_symbol_class(const char* token, size_t len)
{
    uint32_t cls = 0;
    if (token == NULL || len == 0)
        return 0;
    if (_bsearch_names(DVZ_MATH_BINARY, DVZ_MATH_BINARY_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_BINARY;
    if (_bsearch_names(DVZ_MATH_RELATION, DVZ_MATH_RELATION_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_RELATION;
    if (_bsearch_names(DVZ_MATH_ARROW, DVZ_MATH_ARROW_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_ARROW;
    if (_bsearch_names(DVZ_MATH_PUNCTUATION, DVZ_MATH_PUNCTUATION_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_PUNCT;
    if (_bsearch_names(DVZ_MATH_OVERUNDER, DVZ_MATH_OVERUNDER_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_OVERUNDER;
    if (_bsearch_names(DVZ_MATH_DROPSUB, DVZ_MATH_DROPSUB_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_DROPSUB;
    if (_bsearch_names(DVZ_MATH_LEFT_DELIMS, DVZ_MATH_LEFT_DELIMS_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_LEFT_DELIM;
    if (_bsearch_names(DVZ_MATH_RIGHT_DELIMS, DVZ_MATH_RIGHT_DELIMS_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_RIGHT_DELIM;
    if (_bsearch_names(DVZ_MATH_AMBI_DELIMS, DVZ_MATH_AMBI_DELIMS_COUNT, token, len))
        cls |= DVZ_MATH_CLASS_AMBI_DELIM;
    // UnicodeFonts._slanted_symbols.
    if ((len == 4 && memcmp(token, "\\int", 4) == 0) ||
        (len == 5 && memcmp(token, "\\oint", 5) == 0))
        cls |= DVZ_MATH_CLASS_SLANTED_SYM;
    return cls;
}



bool _math_is_function_name(const char* name, size_t len)
{
    return _bsearch_names(DVZ_MATH_FUNCTIONS, DVZ_MATH_FUNCTIONS_COUNT, name, len);
}



bool _math_is_overunder_function(const char* name, size_t len)
{
    return _bsearch_names(
        DVZ_MATH_OVERUNDER_FUNCTIONS, DVZ_MATH_OVERUNDER_FUNCTIONS_COUNT, name, len);
}



bool _math_accent_lookup(const char* name, size_t len, uint32_t* out_codepoint)
{
    return _bsearch_symbols(DVZ_MATH_ACCENTS, DVZ_MATH_ACCENT_COUNT, name, len, out_codepoint);
}



bool _math_is_wide_accent(const char* name, size_t len)
{
    return _bsearch_names(DVZ_MATH_WIDE_ACCENTS, DVZ_MATH_WIDE_ACCENTS_COUNT, name, len);
}



bool _math_space_lookup(const char* token, size_t len, float* out_quads)
{
    for (uint32_t i = 0; i < DVZ_MATH_SPACE_COUNT; i++)
    {
        if (_cmp_name(token, len, DVZ_MATH_SPACES[i].name) == 0)
        {
            if (out_quads != NULL)
                *out_quads = DVZ_MATH_SPACES[i].width;
            return true;
        }
    }
    return false;
}



bool _math_is_delimiter(const char* token, size_t len)
{
    return _bsearch_names(DVZ_MATH_LEFT_DELIMS, DVZ_MATH_LEFT_DELIMS_COUNT, token, len) ||
           _bsearch_names(DVZ_MATH_RIGHT_DELIMS, DVZ_MATH_RIGHT_DELIMS_COUNT, token, len) ||
           _bsearch_names(DVZ_MATH_AMBI_DELIMS, DVZ_MATH_AMBI_DELIMS_COUNT, token, len);
}



bool _math_is_small_greek(const char* name, size_t len)
{
    return _bsearch_names(DVZ_MATH_SMALL_GREEK, DVZ_MATH_SMALL_GREEK_COUNT, name, len);
}



static const char* const DVZ_MATH_FONT_NAMES[DVZ_MATH_FONT_COUNT] = {
    "rm",      "it",     "bf",     "bfit", "tt",   "sf",  "cal",
    "default", "regular", "normal", "bb",   "frak", "scr",
};



bool _math_font_from_name(const char* name, size_t len, DvzMathFont* out)
{
    for (uint32_t i = 0; i < DVZ_MATH_FONT_COUNT; i++)
    {
        if (_cmp_name(name, len, DVZ_MATH_FONT_NAMES[i]) == 0)
        {
            if (out != NULL)
                *out = (DvzMathFont)i;
            return true;
        }
    }
    return false;
}



bool _math_virtual_map(
    DvzMathFont font, DvzMathFont font_class, uint32_t codepoint, uint32_t* out_codepoint,
    DvzMathFont* out_font)
{
    const char* fname = DVZ_MATH_FONT_NAMES[font];
    const char* cname = DVZ_MATH_FONT_NAMES[font_class];
    bool font_known = false;
    bool class_known = false;
    for (uint32_t i = 0; i < DVZ_MATH_VIRTUAL_COUNT; i++)
    {
        const DvzMathVirtualRange* r = &DVZ_MATH_VIRTUAL[i];
        if (strcmp(r->font, fname) != 0)
            continue;
        font_known = true;
        if (strcmp(r->font_class, "*") == 0 || strcmp(r->font_class, cname) == 0)
            class_known = true;
    }
    if (!font_known)
        return false;
    // Matplotlib: mapping = font_mapping[font_class], else font_mapping['rm'].
    const char* use_class = class_known ? cname : "rm";
    for (uint32_t i = 0; i < DVZ_MATH_VIRTUAL_COUNT; i++)
    {
        const DvzMathVirtualRange* r = &DVZ_MATH_VIRTUAL[i];
        if (strcmp(r->font, fname) != 0)
            continue;
        if (strcmp(r->font_class, "*") != 0 && strcmp(r->font_class, use_class) != 0)
            continue;
        if (codepoint < r->lo || codepoint > r->hi)
            continue;
        if (out_codepoint != NULL)
            *out_codepoint = codepoint - r->lo + r->target_start;
        if (out_font != NULL)
        {
            DvzMathFont target = DVZ_MATH_FONT_RM;
            _math_font_from_name(r->target_font, strlen(r->target_font), &target);
            *out_font = target;
        }
        return true;
    }
    return false;
}



bool _math_delimiter_codepoint(const char* token, size_t len, uint32_t* out_codepoint)
{
    if (token == NULL || len == 0 || out_codepoint == NULL)
        return false;
    if (len == 1)
    {
        // StixFonts.get_sized_alternatives_for_symbol fixes.
        if (token[0] == '<')
            *out_codepoint = 0x27E8u;
        else if (token[0] == '>')
            *out_codepoint = 0x27E9u;
        else
            *out_codepoint = (uint32_t)(unsigned char)token[0];
        return true;
    }
    if (token[0] != '\\')
        return false;
    if (len == 2)
    {
        switch (token[1])
        {
        case '{':
            *out_codepoint = '{';
            return true;
        case '}':
            *out_codepoint = '}';
            return true;
        case '[':
            *out_codepoint = '[';
            return true;
        case ']':
            *out_codepoint = ']';
            return true;
        case '|':
            *out_codepoint = 0x2016u;
            return true;
        default:
            return false;
        }
    }
    return _math_symbol_lookup(token + 1, len - 1, out_codepoint);
}
