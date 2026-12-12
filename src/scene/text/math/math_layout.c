/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT AND matplotlib-2.0
 */

/*************************************************************************************************/
/*  Formula engine box builder and shipper                                                       */
/*************************************************************************************************/

/*
 * TeX box model ported from Matplotlib 3.11.2 `_mathtext.py` (Node, Box, Char, Accent, Hlist,
 * Vlist, Rule, Glue, Kern, AutoHeightChar, ship, and the Parser actions that build boxes),
 * Copyright (c) 2012- Matplotlib Development Team, distributed under the Matplotlib License
 * (PSF-based, BSD-compatible); see licenses/MATPLOTLIB-LICENSE.txt.
 *
 * Differences from Matplotlib, all deliberate:
 * - Layout runs in em of the run size; glue is not rounded to whole pixels, so a size or DPR
 *   change only rescales the run. The one exception is an explicit \genfrac rule thickness: it
 *   is in output pixels as in Matplotlib, so it becomes value / px_per_em em and such runs are
 *   laid out (and cached) per drawn size.
 * - Fonts are the role faces (letters and digits) and Noto Sans Math (other symbols, accents,
 *   stretchy pieces), with glyph fallback only inside those faces.
 * - Stretchy delimiters and radicals use the MATH-table size variants of Noto Sans Math (scaled
 *   to the requested size like Matplotlib's sized alternatives) and a MATH assembly when the
 *   largest variant is too small.
 *
 * Layout parameters are a hybrid, kept on purpose because it matches the Matplotlib oracle:
 * - Script and fraction placement (sup/sub shifts and drops, num/denom shifts, script spacing,
 *   delta corrections, shrink factor 0.7) uses Matplotlib's DejaVu Sans font constants as ratios
 *   of the x-height, applied to the x-height measured from the role face. The rule thickness is
 *   Matplotlib's 0.75/12 em. With DejaVu Sans as the role face this reproduces Matplotlib's own
 *   placements; with Source Sans 3 every shift scales by the x-height ratio.
 * - The OpenType MATH table of Noto Sans Math drives what depends on the math glyphs: size
 *   variants, glyph assemblies and their minimum connector overlap.
 * - The MATH placement constants (SuperscriptShiftUp, FractionNumeratorShiftUp, AxisHeight, ...)
 *   are not used: they encode Noto's own layout, which differs from Matplotlib's (for example
 *   a 0.39 em superscript shift against 0.367 em here and 0.413 em in Matplotlib/DejaVu).
 * - Kerning applies between adjacent glyphs of the same face, size and font class, from that
 *   face (stb_truetype kern/GPOS pair adjustments).
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "math_internal.h"



/*************************************************************************************************/
/*  Constants (Matplotlib DejaVuSansFontConstants as x-height ratios, FontConstantsBase)          */
/*************************************************************************************************/

#define SHRINK_FACTOR   0.7
#define NUM_SIZE_LEVELS 6

#define C_SCRIPT_SPACE   0.05
#define C_DELTA          0.025
#define C_DELTA_SLANTED  0.2
#define C_DELTA_INTEGRAL 0.1
#define C_X_HEIGHT_DV    1120.0
#define C_SUPDROP        (790.527 / C_X_HEIGHT_DV)
#define C_SUBDROP        (102.4 / C_X_HEIGHT_DV)
#define C_SUP1           (845.824 / C_X_HEIGHT_DV)
#define C_SUB1           (307.199 / C_X_HEIGHT_DV)
#define C_SUB2           (632.832 / C_X_HEIGHT_DV)
#define C_NUM1           (1529.86 / C_X_HEIGHT_DV)
#define C_NUM2           (868.352 / C_X_HEIGHT_DV)
#define C_NUM3           (970.752 / C_X_HEIGHT_DV)
#define C_DENOM1         (1548.29 / C_X_HEIGHT_DV)
#define C_DENOM2         (768.0 / C_X_HEIGHT_DV)

#define NIL (-1)



/*************************************************************************************************/
/*  Boxes                                                                                        */
/*************************************************************************************************/

typedef enum
{
    B_CHAR = 1,
    B_HLIST,
    B_VLIST,
    B_KERN,
    B_GLUE,
    B_RULE,
    B_BOX,
    B_ASSEMBLY,
} BoxKind;

typedef struct
{
    uint8_t kind;
    bool accent;
    bool phantom;
    bool slanted;
    bool function_overunder;
    bool is_function;
    uint16_t size;
    int32_t next, first, last;
    double width, height, depth, shift;
    // list glue
    double glue_set;
    int glue_sign, glue_order;
    // glue spec
    double g_width, g_stretch, g_shrink;
    int g_stretch_order, g_shrink_order;
    // char
    uint32_t cp, cls, face, glyph;
    uint32_t draw_cp; // codepoint actually drawn (after \mathbb/\mathfrak/... mapping)
    int32_t font, font_class;
    double fontsize;
    double m_adv, m_xmin, m_ymin, m_xmax, m_ymax; // metrics at the last update, scaled
    // assembly
    int32_t asm_first, asm_count;
} Box;

typedef struct
{
    uint32_t glyph;
    double y; // pen y (top-down) of the part relative to the assembly box baseline
} AsmPart;

typedef struct
{
    int32_t font;
    int32_t font_class;
    double fontsize;
} State;

typedef struct
{
    const DvzMathList* list;
    const DvzMathFontSet* fonts;
    double px_per_em; // output pixels per em at the drawn size (explicit \genfrac rules)
    DvzMathError* err;
    DvzMathLayoutStats* stats;
    Box* boxes;
    uint32_t box_count, box_cap;
    AsmPart* parts;
    uint32_t part_count, part_cap;
    State stack[96];
    uint32_t sp;
    bool needs_space_after_subsuper;
    // Font-set derived measures (em at fontsize 1).
    double x_height, quad, axis_height;
    // Output.
    DvzGlyphRunGlyph* glyphs;
    uint32_t glyph_count, glyph_cap;
    DvzGlyphRunRule* rules;
    uint32_t rule_count, rule_cap;
    uint32_t phantom_depth;
    // Source span of the token being built, for missing-glyph diagnostics.
    uint32_t src_off, src_len;
    uint32_t resolved_cp; // codepoint drawn by the last _resolve()
} L;

static bool _lfail(L* l) { return l->err->code != DVZ_MATH_OK; }

static int32_t _box(L* l, BoxKind kind)
{
    if (_lfail(l))
        return NIL;
    if (l->box_count >= DVZ_MATH_MAX_BOXES)
    {
        _math_error_set(l->err, DVZ_MATH_LIMIT_NODES, 0, "nodes", "formula needs too many boxes");
        return NIL;
    }
    if (l->box_count >= l->box_cap)
    {
        uint32_t cap = l->box_cap ? l->box_cap * 2u : 256u;
        Box* b = (Box*)realloc(l->boxes, cap * sizeof(Box));
        if (b == NULL)
        {
            _math_error_set(l->err, DVZ_MATH_INTERNAL, 0, "memory", "allocation failed");
            return NIL;
        }
        l->boxes = b;
        l->box_cap = cap;
    }
    int32_t i = (int32_t)l->box_count++;
    Box* b = &l->boxes[i];
    memset(b, 0, sizeof(*b));
    b->kind = (uint8_t)kind;
    b->next = b->first = b->last = NIL;
    b->font = b->font_class = -1;
    b->asm_first = NIL;
    return i;
}

#define BX(i) (&l->boxes[(i)])

static State* _st(L* l) { return &l->stack[l->sp]; }

static void _push(L* l)
{
    if (l->sp + 1u >= sizeof(l->stack) / sizeof(l->stack[0]))
    {
        _math_error_set(l->err, DVZ_MATH_LIMIT_DEPTH, 0, "depth", "formula nests too deeply");
        return;
    }
    l->stack[l->sp + 1u] = l->stack[l->sp];
    l->sp++;
}

static void _pop(L* l)
{
    if (l->sp > 0)
        l->sp--;
}

/* ParserState.font setter. */
static void _set_font(State* s, int32_t font)
{
    if (font == DVZ_MATH_FONT_NORMAL || font == DVZ_MATH_FONT_RM || font == DVZ_MATH_FONT_IT ||
        font == DVZ_MATH_FONT_BF || font == DVZ_MATH_FONT_BFIT)
        s->font_class = font;
    s->font = font;
}

static double _thickness(const State* s) { return (0.75 / 12.0) * s->fontsize; }



/*************************************************************************************************/
/*  Glyph resolution                                                                             */
/*************************************************************************************************/

static bool _is_letter(uint32_t cp)
{
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z'))
        return true;
    if (cp >= 0xC0 && cp <= 0x24F)
        return cp != 0xD7 && cp != 0xF7;
    if (cp >= 0x370 && cp <= 0x3FF)
        return cp != 0x375 && cp != 0x37E && cp != 0x384 && cp != 0x385 && cp != 0x387 &&
               cp != 0x3F6;
    if (cp >= 0x400 && cp <= 0x52F)
        return !(cp >= 0x482 && cp <= 0x489);
    if (cp >= 0x1D400 && cp <= 0x1D7CB)
        return true;
    switch (cp)
    {
    case 0x2102: case 0x2107: case 0x210A: case 0x210B: case 0x210C: case 0x210D: case 0x210E:
    case 0x210F: case 0x2110: case 0x2111: case 0x2112: case 0x2113: case 0x2115: case 0x2119:
    case 0x211A: case 0x211B: case 0x211C: case 0x211D: case 0x2124: case 0x2126: case 0x2128:
    case 0x212C: case 0x212D: case 0x212F: case 0x2130: case 0x2131: case 0x2133: case 0x2134:
    case 0x2135: case 0x2136: case 0x2137: case 0x2138:
        return true;
    default:
        return false;
    }
}

static bool _is_digit(uint32_t cp) { return (cp >= '0' && cp <= '9') || (cp >= 0x1D7CE && cp <= 0x1D7FF); }

static uint32_t _face_for_font(int32_t font)
{
    switch (font)
    {
    case DVZ_MATH_FONT_IT:
        return DVZ_MATH_FACE_ITALIC;
    case DVZ_MATH_FONT_BF:
        return DVZ_MATH_FACE_BOLD;
    case DVZ_MATH_FONT_BFIT:
        return DVZ_MATH_FACE_BOLD_ITALIC;
    case DVZ_MATH_FONT_TT:
        return DVZ_MATH_FACE_MONO;
    default:
        return DVZ_MATH_FACE_REGULAR;
    }
}

static uint32_t _glyph_in(L* l, uint32_t face, uint32_t cp)
{
    const DvzMathFace* f = l->fonts->faces[face];
    return f != NULL ? _math_face_glyph_index(f, cp) : 0;
}

/* UnicodeFonts._get_glyph for the Datoviz role-face font set. */
static void _resolve(
    L* l, int32_t font, int32_t font_class, uint32_t cp, uint32_t cls, bool math_mode,
    uint32_t* out_face, uint32_t* out_glyph, bool* out_slanted)
{
    bool prefer_math = math_mode && !_is_letter(cp) && !_is_digit(cp);
    int32_t f = font;
    bool slanted = false;
    if (f == DVZ_MATH_FONT_CAL || f == DVZ_MATH_FONT_BB || f == DVZ_MATH_FONT_FRAK ||
        f == DVZ_MATH_FONT_SCR)
    {
        uint32_t mapped = 0;
        DvzMathFont target = DVZ_MATH_FONT_RM;
        bool ok = false;
        if (f == DVZ_MATH_FONT_CAL)
        {
            // STIX maps \mathcal to private-use glyphs; Noto Sans Math has the chancery forms as
            // variation sequences (U+FE00) on the script capitals.
            ok = cp >= 'A' && cp <= 'Z' &&
                 _math_virtual_map(DVZ_MATH_FONT_SCR, DVZ_MATH_FONT_RM, cp, &mapped, &target);
            if (ok)
            {
                uint32_t g = l->fonts->faces[DVZ_MATH_FACE_MATH] != NULL
                                 ? _math_face_variant_index(
                                       l->fonts->faces[DVZ_MATH_FACE_MATH], mapped, 0xFE00u)
                                 : 0;
                if (g != 0)
                {
                    *out_face = DVZ_MATH_FACE_MATH;
                    *out_glyph = g;
                    *out_slanted = false;
                    l->resolved_cp = mapped;
                    return;
                }
            }
        }
        else
        {
            // STIX has italic and bold double-struck forms in its private-use area; Noto Sans
            // Math only has the upright set (plus five italic letters), so \mathbb always takes
            // the upright mapping rather than mixing italic and upright letters.
            int cls_for_map = font_class >= 0 ? font_class : DVZ_MATH_FONT_RM;
            if (f == DVZ_MATH_FONT_BB)
                cls_for_map = DVZ_MATH_FONT_RM;
            ok = _math_virtual_map(
                (DvzMathFont)f, (DvzMathFont)cls_for_map, cp, &mapped, &target);
        }
        if (ok)
        {
            cp = mapped;
            slanted = target == DVZ_MATH_FONT_IT;
            prefer_math = true;
            f = (int32_t)target;
        }
        else
            f = _is_letter(cp) ? DVZ_MATH_FONT_IT : DVZ_MATH_FONT_RM;
    }
    if (f == DVZ_MATH_FONT_NORMAL)
        f = (_is_letter(cp) && !(cp >= 0x391 && cp <= 0x3A9)) ? DVZ_MATH_FONT_IT
                                                              : DVZ_MATH_FONT_RM;
    slanted = slanted || f == DVZ_MATH_FONT_IT || (cls & DVZ_MATH_CLASS_SLANTED_SYM) != 0;
    l->resolved_cp = cp;
    uint32_t role = _face_for_font(f);
    uint32_t order[2] = {role, DVZ_MATH_FACE_MATH};
    if (prefer_math)
    {
        order[0] = DVZ_MATH_FACE_MATH;
        order[1] = role;
    }
    for (int k = 0; k < 2; k++)
    {
        uint32_t g = _glyph_in(l, order[k], cp);
        if (g != 0)
        {
            *out_face = order[k];
            *out_glyph = g;
            *out_slanted = slanted;
            return;
        }
    }
    // Fall back across the other approved role faces only (bold/italic/mono faces may miss
    // symbols the regular or math face has). No other font is ever consulted.
    static const uint32_t FALLBACK[DVZ_MATH_FACE_COUNT] = {
        DVZ_MATH_FACE_REGULAR, DVZ_MATH_FACE_MATH,        DVZ_MATH_FACE_ITALIC,
        DVZ_MATH_FACE_BOLD,    DVZ_MATH_FACE_BOLD_ITALIC, DVZ_MATH_FACE_MONO,
    };
    for (uint32_t k = 0; k < DVZ_MATH_FACE_COUNT; k++)
    {
        uint32_t face = FALLBACK[k];
        if (face == order[0] || face == order[1])
            continue;
        uint32_t g = _glyph_in(l, face, cp);
        if (g != 0)
        {
            *out_face = face;
            *out_glyph = g;
            *out_slanted = slanted;
            return;
        }
    }
    // Matplotlib draws a dummy symbol (U+00A4) and warns; Datoviz refuses the whole item instead
    // of drawing a glyph that looks supported.
    if (l->stats != NULL)
        l->stats->missing_glyphs++;
    *out_face = DVZ_MATH_FACE_REGULAR;
    *out_glyph = 0;
    *out_slanted = false;
    if (_lfail(l))
        return;
    char construct[32];
    const char* src = l->list != NULL ? l->list->string : NULL;
    if (src != NULL && l->src_len > 1 && src[l->src_off] == '\\')
    {
        uint32_t n = l->src_len - 1u;
        if (n > sizeof(construct) - 1u)
            n = sizeof(construct) - 1u;
        memcpy(construct, src + l->src_off + 1u, n);
        construct[n] = '\0';
    }
    else
        snprintf(construct, sizeof(construct), "U+%04X", (unsigned)cp);
    char message[128];
    snprintf(
        message, sizeof(message), "no approved formula font has a glyph for U+%04X",
        (unsigned)cp);
    _math_error_set(l->err, DVZ_MATH_MISSING_GLYPH, l->src_off, construct, message);
}

static void _glyph_metrics(L* l, uint32_t face, uint32_t glyph, double fontsize, Box* b)
{
    float adv = 0.0f;
    float box[4] = {0};
    const DvzMathFace* f = l->fonts->faces[face];
    if (f != NULL)
        _math_face_glyph_metrics(f, glyph, &adv, box);
    b->m_adv = adv * fontsize;
    b->m_xmin = box[0] * fontsize;
    b->m_ymin = box[1] * fontsize;
    b->m_xmax = box[2] * fontsize;
    b->m_ymax = box[3] * fontsize;
}



/*************************************************************************************************/
/*  Chars                                                                                        */
/*************************************************************************************************/

static void _char_update_metrics(L* l, int32_t i)
{
    Box* b = BX(i);
    _glyph_metrics(l, b->face, b->glyph, b->fontsize, b);
    if (b->accent)
    {
        b->width = b->m_xmax - b->m_xmin;
        b->height = b->m_ymax - b->m_ymin;
        b->depth = 0.0;
        return;
    }
    b->width = b->cp == ' ' ? b->m_adv : b->m_xmax - b->m_xmin;
    b->height = b->m_ymax;
    b->depth = -b->m_ymin;
}

static void _char_refont(L* l, int32_t i, int32_t font, bool math_mode)
{
    Box* b = BX(i);
    b->font = font;
    bool slanted = false;
    _resolve(l, font, b->font_class, b->cp, b->cls, math_mode, &b->face, &b->glyph, &slanted);
    b->draw_cp = l->resolved_cp;
    b->slanted = slanted;
    _char_update_metrics(l, i);
}

static int32_t _char_ex(L* l, uint32_t cp, uint32_t cls, bool math_mode, bool accent)
{
    int32_t i = _box(l, B_CHAR);
    if (i == NIL)
        return NIL;
    Box* b = BX(i);
    State* s = _st(l);
    b->cp = cp;
    b->cls = cls;
    b->accent = accent;
    b->font = s->font;
    b->font_class = s->font_class;
    b->fontsize = s->fontsize;
    bool slanted = false;
    _resolve(l, s->font, s->font_class, cp, cls, math_mode, &b->face, &b->glyph, &slanted);
    b->draw_cp = l->resolved_cp;
    b->slanted = slanted;
    _char_update_metrics(l, i);
    return i;
}

static int32_t _char(L* l, uint32_t cp, uint32_t cls, bool math_mode)
{
    return _char_ex(l, cp, cls, math_mode, false);
}

static int32_t _kern(L* l, double w)
{
    int32_t i = _box(l, B_KERN);
    if (i != NIL)
        BX(i)->width = w;
    return i;
}

static int32_t _hbox(L* l, double w)
{
    int32_t i = _box(l, B_BOX);
    if (i != NIL)
        BX(i)->width = w;
    return i;
}

static int32_t _vbox(L* l, double h, double d)
{
    int32_t i = _box(l, B_BOX);
    if (i != NIL)
    {
        BX(i)->height = h;
        BX(i)->depth = d;
    }
    return i;
}

static int32_t _glue(L* l, const char* type)
{
    int32_t i = _box(l, B_GLUE);
    if (i == NIL)
        return NIL;
    Box* b = BX(i);
    if (strcmp(type, "fill") == 0)
    {
        b->g_stretch = 1.0;
        b->g_stretch_order = 2;
    }
    else if (strcmp(type, "ss") == 0)
    {
        b->g_stretch = 1.0;
        b->g_stretch_order = 1;
        b->g_shrink = -1.0;
        b->g_shrink_order = 1;
    }
    return i;
}

static int32_t _hrule(L* l, double thickness)
{
    int32_t i = _box(l, B_RULE);
    if (i == NIL)
        return NIL;
    BX(i)->width = INFINITY;
    BX(i)->height = thickness * 0.5;
    BX(i)->depth = thickness * 0.5;
    return i;
}



/*************************************************************************************************/
/*  Lists                                                                                        */
/*************************************************************************************************/

static void _append_child(L* l, int32_t list, int32_t child)
{
    if (list == NIL || child == NIL)
        return;
    BX(child)->next = NIL;
    if (BX(list)->first == NIL)
        BX(list)->first = child;
    else
        BX(BX(list)->last)->next = child;
    BX(list)->last = child;
}

static double _get_kerning(L* l, int32_t i, int32_t next)
{
    Box* b = BX(i);
    if (b->kind != B_CHAR)
        return 0.0;
    double advance = b->m_adv - b->width;
    double kern = 0.0;
    if (next != NIL && BX(next)->kind == B_CHAR)
    {
        Box* n = BX(next);
        if (b->font == n->font && b->fontsize == n->fontsize && b->face == n->face)
        {
            const DvzMathFace* f = l->fonts->faces[b->face];
            if (f != NULL)
                kern = _math_face_kern(f, b->glyph, n->glyph) * b->fontsize;
        }
    }
    return advance + kern;
}

/* Hlist.kern(): insert kerns between (and after) Char nodes. */
static void _hlist_kern(L* l, int32_t list)
{
    int32_t c = BX(list)->first;
    while (c != NIL && !_lfail(l))
    {
        int32_t next = BX(c)->next;
        double k = _get_kerning(l, c, next);
        if (k != 0.0)
        {
            int32_t kb = _kern(l, k);
            if (kb == NIL)
                return;
            BX(kb)->next = next;
            BX(c)->next = kb;
            if (next == NIL)
                BX(list)->last = kb;
        }
        c = next;
    }
}

static void _set_glue(Box* b, double x, int sign, const double totals[4])
{
    int o = 0;
    for (int k = 3; k >= 0; k--)
    {
        if (totals[k] != 0.0)
        {
            o = k;
            break;
        }
    }
    b->glue_order = o;
    b->glue_sign = sign;
    if (totals[o] != 0.0)
        b->glue_set = x / totals[o];
    else
        b->glue_sign = 0;
}

static void _hpack(L* l, int32_t list, double w, bool exactly)
{
    double h = 0.0;
    double d = 0.0;
    double x = 0.0;
    double stretch[4] = {0};
    double shrink[4] = {0};
    for (int32_t c = BX(list)->first; c != NIL; c = BX(c)->next)
    {
        Box* p = BX(c);
        switch (p->kind)
        {
        case B_CHAR:
            x += p->width;
            h = fmax(h, p->height);
            d = fmax(d, p->depth);
            break;
        case B_HLIST:
        case B_VLIST:
        case B_RULE:
        case B_BOX:
        case B_ASSEMBLY:
            x += p->width;
            if (!isinf(p->height) && !isinf(p->depth))
            {
                double s = p->shift;
                h = fmax(h, p->height - s);
                d = fmax(d, p->depth + s);
            }
            break;
        case B_GLUE:
            x += p->g_width;
            stretch[p->g_stretch_order] += p->g_stretch;
            shrink[p->g_shrink_order] += p->g_shrink;
            break;
        case B_KERN:
            x += p->width;
            break;
        default:
            break;
        }
    }
    Box* b = BX(list);
    b->height = h;
    b->depth = d;
    if (!exactly)
        w += x;
    b->width = w;
    x = w - x;
    if (x == 0.0)
    {
        b->glue_sign = 0;
        b->glue_order = 0;
        return;
    }
    if (x > 0.0)
        _set_glue(b, x, 1, stretch);
    else
        _set_glue(b, x, -1, shrink);
}

static void _vpack(L* l, int32_t list, double h, bool exactly, double limit)
{
    double w = 0.0;
    double d = 0.0;
    double x = 0.0;
    double stretch[4] = {0};
    double shrink[4] = {0};
    for (int32_t c = BX(list)->first; c != NIL; c = BX(c)->next)
    {
        Box* p = BX(c);
        switch (p->kind)
        {
        case B_HLIST:
        case B_VLIST:
        case B_RULE:
        case B_BOX:
        case B_ASSEMBLY:
            x += d + p->height;
            d = p->depth;
            if (!isinf(p->width))
                w = fmax(w, p->width + p->shift);
            break;
        case B_GLUE:
            x += d;
            d = 0.0;
            x += p->g_width;
            stretch[p->g_stretch_order] += p->g_stretch;
            shrink[p->g_shrink_order] += p->g_shrink;
            break;
        case B_KERN:
            x += d + p->width;
            d = 0.0;
            break;
        default:
            break;
        }
    }
    Box* b = BX(list);
    b->width = w;
    if (d > limit)
    {
        x += d - limit;
        b->depth = limit;
    }
    else
        b->depth = d;
    if (!exactly)
        h += x;
    b->height = h;
    x = h - x;
    if (x == 0.0)
    {
        b->glue_sign = 0;
        b->glue_order = 0;
        return;
    }
    if (x > 0.0)
        _set_glue(b, x, 1, stretch);
    else
        _set_glue(b, x, -1, shrink);
}

/* Hlist(elements, do_kern) from an array of boxes. */
static int32_t _hlist(L* l, const int32_t* items, uint32_t n, bool do_kern)
{
    int32_t list = _box(l, B_HLIST);
    if (list == NIL)
        return NIL;
    for (uint32_t k = 0; k < n; k++)
        _append_child(l, list, items[k]);
    if (do_kern)
        _hlist_kern(l, list);
    _hpack(l, list, 0.0, false);
    return list;
}

static int32_t _vlist(L* l, const int32_t* items, uint32_t n)
{
    int32_t list = _box(l, B_VLIST);
    if (list == NIL)
        return NIL;
    for (uint32_t k = 0; k < n; k++)
        _append_child(l, list, items[k]);
    _vpack(l, list, 0.0, false, INFINITY);
    return list;
}

static int32_t _hcentered(L* l, int32_t item)
{
    int32_t g1 = _glue(l, "ss");
    int32_t g2 = _glue(l, "ss");
    int32_t items[3] = {g1, item, g2};
    return _hlist(l, items, 3, false);
}

/* Node.shrink() and subclasses. */
static void _shrink(L* l, int32_t i)
{
    if (i == NIL)
        return;
    Box* b = BX(i);
    if (b->kind == B_HLIST || b->kind == B_VLIST)
    {
        for (int32_t c = b->first; c != NIL; c = BX(c)->next)
            _shrink(l, c);
    }
    b = BX(i);
    b->size++;
    if (b->size >= NUM_SIZE_LEVELS)
    {
        if (b->kind == B_CHAR && b->accent)
            _char_update_metrics(l, i);
        return;
    }
    switch (b->kind)
    {
    case B_CHAR:
        b->fontsize *= SHRINK_FACTOR;
        b->width *= SHRINK_FACTOR;
        b->height *= SHRINK_FACTOR;
        b->depth *= SHRINK_FACTOR;
        if (b->accent)
            _char_update_metrics(l, i);
        break;
    case B_HLIST:
    case B_VLIST:
        b->width *= SHRINK_FACTOR;
        b->height *= SHRINK_FACTOR;
        b->depth *= SHRINK_FACTOR;
        b->shift *= SHRINK_FACTOR;
        b->glue_set *= SHRINK_FACTOR;
        break;
    case B_BOX:
    case B_RULE:
        b->width *= SHRINK_FACTOR;
        b->height *= SHRINK_FACTOR;
        b->depth *= SHRINK_FACTOR;
        break;
    case B_ASSEMBLY:
        b->width *= SHRINK_FACTOR;
        b->height *= SHRINK_FACTOR;
        b->depth *= SHRINK_FACTOR;
        b->fontsize *= SHRINK_FACTOR;
        for (int32_t k = 0; k < b->asm_count; k++)
            l->parts[b->asm_first + k].y *= SHRINK_FACTOR;
        break;
    case B_KERN:
        b->width *= SHRINK_FACTOR;
        break;
    case B_GLUE:
        b->g_width *= SHRINK_FACTOR;
        break;
    default:
        break;
    }
}

static bool _is_char_node(L* l, int32_t i)
{
    Box* b = BX(i);
    if (b->kind == B_HLIST)
    {
        for (int32_t c = b->first; c != NIL; c = BX(c)->next)
            if (!_is_char_node(l, c))
                return false;
        return true;
    }
    if (b->kind == B_VLIST)
        return false;
    return true;
}



/*************************************************************************************************/
/*  Font set measures                                                                            */
/*************************************************************************************************/

static double _quad(L* l, double fontsize) { return l->quad * fontsize; }

static int32_t _make_space(L* l, double percentage)
{
    return _kern(l, _quad(l, _st(l)->fontsize) * percentage);
}

static void _measures(L* l)
{
    // x-height: iceberg of 'x' in the default math font ('it'); quad: advance of 'm' in 'it';
    // axis height: centre of the minus sign (FontConstantsBase rules).
    uint32_t face = 0;
    uint32_t glyph = 0;
    bool slanted = false;
    Box tmp = {0};
    _resolve(l, DVZ_MATH_FONT_IT, DVZ_MATH_FONT_IT, 'x', 0, true, &face, &glyph, &slanted);
    _glyph_metrics(l, face, glyph, 1.0, &tmp);
    l->x_height = tmp.m_ymax > 0.0 ? tmp.m_ymax : 0.5;
    _resolve(l, DVZ_MATH_FONT_IT, DVZ_MATH_FONT_IT, 'm', 0, true, &face, &glyph, &slanted);
    _glyph_metrics(l, face, glyph, 1.0, &tmp);
    l->quad = tmp.m_adv > 0.0 ? tmp.m_adv : 1.0;
    _resolve(l, DVZ_MATH_FONT_IT, DVZ_MATH_FONT_IT, 0x2212u, 0, true, &face, &glyph, &slanted);
    _glyph_metrics(l, face, glyph, 1.0, &tmp);
    l->axis_height = (tmp.m_ymax + tmp.m_ymin) / 2.0;
    if (!(l->axis_height > 0.0))
        l->axis_height = 0.25;
}

static double _x_height(L* l, double fontsize) { return l->x_height * fontsize; }



/*************************************************************************************************/
/*  Stretchy delimiters                                                                          */
/*************************************************************************************************/

static int32_t _assembly(
    L* l, const DvzMathAssemblyPart* parts, uint32_t count, double target, double fontsize,
    double* out_total)
{
    // Repeat extenders until the natural (minimally overlapped) size reaches the target, then
    // shrink overlaps evenly (never below the minimum connector overlap) to hit it exactly.
    const DvzMathFace* mf = l->fonts->faces[DVZ_MATH_FACE_MATH];
    double min_overlap = mf != NULL ? _math_table_min_connector_overlap(mf) : 0.0;
    uint32_t ext_count = 0;
    for (uint32_t k = 0; k < count; k++)
        ext_count += parts[k].extender ? 1u : 0u;
    uint32_t reps = 0;
    uint32_t total_parts = 0;
    double natural = 0.0;
    for (;;)
    {
        total_parts = 0;
        natural = 0.0;
        double prev_end = 0.0;
        for (uint32_t k = 0; k < count; k++)
        {
            uint32_t times = parts[k].extender ? reps : 1u;
            for (uint32_t t = 0; t < times; t++)
            {
                double adv = parts[k].full_advance;
                if (total_parts > 0)
                {
                    double ov = fmin(prev_end, parts[k].start_connector);
                    ov = fmax(ov, min_overlap);
                    natural -= ov;
                }
                natural += adv;
                prev_end = parts[k].end_connector;
                total_parts++;
            }
        }
        if (natural * fontsize >= target || ext_count == 0)
            break;
        reps++;
        if (total_parts + ext_count > DVZ_MATH_MAX_ASSEMBLY_PARTS)
        {
            _math_error_set(
                l->err, DVZ_MATH_LIMIT_ASSEMBLY, 0, "assembly",
                "stretchy delimiter needs more than 64 assembly parts");
            return NIL;
        }
    }
    if (total_parts > DVZ_MATH_MAX_ASSEMBLY_PARTS)
    {
        _math_error_set(
            l->err, DVZ_MATH_LIMIT_ASSEMBLY, 0, "assembly",
            "stretchy delimiter needs more than 64 assembly parts");
        return NIL;
    }
    // Maximum size with maximal overlap reduction: overlaps can shrink to min_overlap only, so
    // spread the excess over the connections, each limited to (connector - min_overlap).
    double excess = natural * fontsize - target; // >= 0 unless no extender
    uint32_t connections = total_parts > 0 ? total_parts - 1u : 0u;
    (void)excess;
    int32_t b = _box(l, B_ASSEMBLY);
    if (b == NIL)
        return NIL;
    if (l->part_count + total_parts > l->part_cap)
    {
        uint32_t cap = l->part_cap ? l->part_cap : 64u;
        while (cap < l->part_count + total_parts)
            cap *= 2u;
        AsmPart* p = (AsmPart*)realloc(l->parts, cap * sizeof(AsmPart));
        if (p == NULL)
        {
            _math_error_set(l->err, DVZ_MATH_INTERNAL, 0, "memory", "allocation failed");
            return NIL;
        }
        l->parts = p;
        l->part_cap = cap;
    }
    // Overlap per connection: the natural overlap is used (it already meets the minimum);
    // the total becomes `natural`. Extra length from the larger overlap choice is not needed
    // because the box keeps the natural total and is centred on the requested extent.
    BX(b)->asm_first = (int32_t)l->part_count;
    BX(b)->asm_count = (int32_t)total_parts;
    BX(b)->fontsize = fontsize;
    double y = 0.0; // bottom of the current part, measured upward from the assembly bottom
    double width = 0.0;
    double prev_end = 0.0;
    uint32_t written = 0;
    for (uint32_t k = 0; k < count; k++)
    {
        uint32_t times = parts[k].extender ? reps : 1u;
        for (uint32_t t = 0; t < times; t++)
        {
            if (written > 0)
            {
                double ov = fmax(fmin(prev_end, parts[k].start_connector), min_overlap);
                y -= ov;
            }
            // Store the part's glyph origin height above the assembly bottom (em).
            l->parts[l->part_count + written].glyph = parts[k].glyph_id;
            l->parts[l->part_count + written].y = y * fontsize;
            float adv = 0.0f;
            float bx[4] = {0};
            if (mf != NULL)
                _math_face_glyph_metrics(mf, parts[k].glyph_id, &adv, bx);
            width = fmax(width, (double)adv * fontsize);
            y += parts[k].full_advance;
            prev_end = parts[k].end_connector;
            written++;
        }
    }
    (void)connections;
    l->part_count += total_parts;
    BX(b)->width = width;
    *out_total = natural * fontsize;
    if (l->stats != NULL)
        l->stats->assemblies++;
    return b;
}

/* AutoHeightChar(c, height, depth, state, factor). factor < 0 means None. */
static int32_t _auto_height_char(L* l, uint32_t cp, double height, double depth, double factor)
{
    State saved = *_st(l);
    State* s = _st(l);
    double x_height = _x_height(l, s->fontsize);
    double target = height + depth;
    const DvzMathFace* mf = l->fonts->faces[DVZ_MATH_FACE_MATH];
    uint32_t base = mf != NULL ? _math_face_glyph_index(mf, cp) : 0;
    DvzMathVariant variants[32];
    uint32_t nv = 0;
    if (base != 0)
        nv = _math_table_vertical_variants(mf, base, variants, 32);
    if (nv == 0 && base != 0)
    {
        variants[0].glyph_id = base;
        nv = 1;
    }
    int32_t ch = NIL;
    if (nv == 0)
    {
        // Not in the math face: plain Char from the role faces, then scaled (one alternative).
        ch = _char(l, cp, 0, true);
        if (ch == NIL)
            return NIL;
        if (factor < 0.0)
        {
            double t = BX(ch)->height + BX(ch)->depth;
            factor = t > 0.0 ? target / t : 1.0;
        }
        s->fontsize *= factor;
        ch = _char(l, cp, 0, true);
        *_st(l) = saved;
        if (ch == NIL)
            return NIL;
        int32_t items[1] = {ch};
        int32_t h = _hlist(l, items, 1, true);
        if (h != NIL)
            BX(h)->shift = depth - BX(ch)->depth;
        return h;
    }
    uint32_t chosen = nv - 1u;
    bool fits = false;
    for (uint32_t k = 0; k < nv; k++)
    {
        Box tmp = {0};
        _glyph_metrics(l, DVZ_MATH_FACE_MATH, variants[k].glyph_id, s->fontsize, &tmp);
        if (tmp.m_ymax - tmp.m_ymin >= target - 0.2 * x_height)
        {
            chosen = k;
            fits = true;
            break;
        }
    }
    if (!fits && factor < 0.0)
    {
        DvzMathAssemblyPart parts[DVZ_MATH_MAX_ASSEMBLY_PARTS];
        bool truncated = false;
        float italic = 0.0f;
        uint32_t np =
            _math_table_vertical_assembly(mf, base, parts, DVZ_MATH_MAX_ASSEMBLY_PARTS, &italic, &truncated);
        if (truncated)
        {
            _math_error_set(
                l->err, DVZ_MATH_LIMIT_ASSEMBLY, 0, "assembly", "assembly has more than 64 parts");
            return NIL;
        }
        if (np > 0)
        {
            double total = 0.0;
            int32_t a = _assembly(l, parts, np, target, s->fontsize, &total);
            if (a == NIL)
                return NIL;
            BX(a)->cp = cp;
            // Centre the assembly on the requested extent.
            double extra = (total - target) / 2.0;
            BX(a)->depth = depth + extra;
            BX(a)->height = total - BX(a)->depth;
            int32_t items[1] = {a};
            return _hlist(l, items, 1, true);
        }
    }
    // Build a Char on the chosen variant glyph.
    int32_t i = _box(l, B_CHAR);
    if (i == NIL)
        return NIL;
    Box* b = BX(i);
    b->cp = cp;
    b->draw_cp = cp;
    b->font = s->font;
    b->font_class = s->font_class;
    b->fontsize = s->fontsize;
    b->face = DVZ_MATH_FACE_MATH;
    b->glyph = variants[chosen].glyph_id;
    _char_update_metrics(l, i);
    double shift = 0.0;
    // Matplotlib keeps the base glyph ("font 0") unscaled when it fits.
    bool base_unscaled = chosen == 0 && variants[0].glyph_id == base && nv > 1;
    if (!base_unscaled)
    {
        double t = BX(i)->height + BX(i)->depth;
        if (factor < 0.0)
            factor = t > 0.0 ? target / t : 1.0;
        BX(i)->fontsize *= factor;
        _char_update_metrics(l, i);
        shift = depth - BX(i)->depth;
        if (l->stats != NULL)
            l->stats->scaled_variants++;
    }
    *_st(l) = saved;
    int32_t items[1] = {i};
    int32_t h = _hlist(l, items, 1, true);
    if (h != NIL)
        BX(h)->shift = shift;
    return h;
}

/* Parser._auto_sized_delimiter(front, middle, back); middle items may be MIDDLE markers. */
typedef struct
{
    int32_t box;    // NIL for a middle delimiter marker
    uint32_t delim; // delimiter codepoint for markers (0 = '.')
} MidItem;

static int32_t _auto_sized_delimiter(L* l, uint32_t front, MidItem* mid, uint32_t n, uint32_t back)
{
    double height = 0.0;
    double depth = 0.0;
    double factor = -1.0;
    bool any_box = false;
    if (n > 0)
    {
        for (uint32_t k = 0; k < n; k++)
        {
            if (mid[k].box == NIL)
                continue;
            Box* b = BX(mid[k].box);
            double h = b->kind == B_GLUE ? 0.0 : b->height;
            double d = b->kind == B_GLUE ? 0.0 : b->depth;
            height = any_box ? fmax(height, h) : h;
            depth = any_box ? fmax(depth, d) : d;
            any_box = true;
        }
    }
    else
        factor = 1.0;
    int32_t items[DVZ_MATH_MAX_NODES + 2];
    uint32_t count = 0;
    if (front != 0)
        items[count++] = _auto_height_char(l, front, height, depth, factor);
    for (uint32_t k = 0; k < n && count < DVZ_MATH_MAX_NODES; k++)
    {
        if (mid[k].box != NIL)
            items[count++] = mid[k].box;
        else if (mid[k].delim != 0)
            items[count++] = _auto_height_char(l, mid[k].delim, height, depth, -1.0);
    }
    if (back != 0)
        items[count++] = _auto_height_char(l, back, height, depth, factor);
    if (_lfail(l))
        return NIL;
    return _hlist(l, items, count, true);
}



/*************************************************************************************************/
/*  Building from the math list                                                                  */
/*************************************************************************************************/

static int32_t _build(L* l, uint16_t idx);

static const DvzMathNode* _node_at(L* l, uint16_t idx) { return &l->list->nodes[idx]; }

/* Previous non-space character before `loc` inside the math string, or 0. */
static char _prev_char(L* l, const DvzMathNode* n)
{
    const char* s = l->list->string;
    for (uint32_t i = n->src; i > n->math_src; i--)
    {
        char c = s[i - 1];
        if (c != ' ')
            return c;
    }
    return '\0';
}

static bool _only_space_before(L* l, const DvzMathNode* n)
{
    const char* s = l->list->string;
    for (uint32_t i = n->math_src; i < n->src; i++)
        if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r')
            return false;
    return true;
}

/* Next non-space character at or after `loc` inside the current math segment. */
static char _next_char_from(L* l, const DvzMathNode* n, uint32_t loc)
{
    const char* s = l->list->string;
    // The math segment ends at the closing '$'.
    for (uint32_t i = loc; i < l->list->length; i++)
    {
        if (s[i] == '$')
            return '\0';
        if (s[i] != ' ')
            return s[i];
    }
    (void)n;
    return '\0';
}

/* Build the children of a list node into an array. Font switches produce nothing. */
static uint32_t _build_children(L* l, uint16_t first, int32_t* out, uint32_t cap)
{
    uint32_t n = 0;
    for (uint16_t c = first; c != DVZ_MATH_NIL && !_lfail(l); c = _node_at(l, c)->next)
    {
        int32_t b = _build(l, c);
        if (b != NIL && n < cap)
            out[n++] = b;
    }
    return n;
}

static int32_t _build_group_hlist(L* l, uint16_t g)
{
    // start_group pushes and applies the font; group makes Hlist(tokens); end_group pops.
    const DvzMathNode* n = _node_at(l, g);
    _push(l);
    if (n->font >= 0)
        _set_font(_st(l), n->font);
    int32_t items[DVZ_MATH_MAX_NODES];
    uint32_t count = _build_children(l, n->first, items, DVZ_MATH_MAX_NODES);
    int32_t h = _lfail(l) ? NIL : _hlist(l, items, count, true);
    _pop(l);
    return h;
}

static int32_t _build_symbol(L* l, const DvzMathNode* n)
{
    int32_t ch = _char(l, n->codepoint, n->cls, true);
    if (ch == NIL)
        return NIL;
    uint32_t cls = n->cls;
    if (cls & (DVZ_MATH_CLASS_BINARY | DVZ_MATH_CLASS_RELATION | DVZ_MATH_CLASS_ARROW))
    {
        char prev = _prev_char(l, n);
        bool prev_open = prev == '{' || prev == '(' || prev == '[' || prev == '<' ||
                         prev == '=' || prev == '>' || prev == ':';
        if (l->needs_space_after_subsuper ||
            ((cls & DVZ_MATH_CLASS_BINARY) && (_only_space_before(l, n) || prev_open)))
            return ch;
        int32_t items[3] = {_make_space(l, 0.2), ch, _make_space(l, 0.2)};
        return _hlist(l, items, 3, true);
    }
    if (cls & DVZ_MATH_CLASS_PUNCT)
    {
        char prev = _prev_char(l, n);
        char next = _next_char_from(l, n, n->src + 1);
        const char* s = l->list->string;
        if (n->len == 1 && s[n->src] == ',' && prev == '{' && next == '}')
            return ch;
        if (n->len == 1 && s[n->src] == '.' && prev >= '0' && prev <= '9' && next >= '0' &&
            next <= '9')
            return ch;
        int32_t items[2] = {ch, _make_space(l, 0.2)};
        return _hlist(l, items, 2, true);
    }
    return ch;
}

static int32_t _build_operatorname(L* l, const DvzMathNode* n, bool function)
{
    _push(l);
    _set_font(_st(l), DVZ_MATH_FONT_RM);
    int32_t items[DVZ_MATH_MAX_NODES + 1];
    uint32_t count = 0;
    const char* s = l->list->string;
    if (function)
    {
        for (uint32_t k = 1; k < n->len && count < DVZ_MATH_MAX_NODES; k++)
        {
            int32_t c = _char(l, (uint32_t)(unsigned char)s[n->src + k], 0, true);
            if (c != NIL)
                items[count++] = c;
        }
    }
    else
    {
        // Children were laid out by Matplotlib before the action, in the enclosing font; Chars
        // are then switched to 'rm'.
        _pop(l);
        count = _build_children(l, n->first, items, DVZ_MATH_MAX_NODES);
        _push(l);
        _set_font(_st(l), DVZ_MATH_FONT_RM);
        for (uint32_t k = 0; k < count; k++)
        {
            if (BX(items[k])->kind == B_CHAR)
            {
                BX(items[k])->font_class = DVZ_MATH_FONT_RM;
                _char_refont(l, items[k], DVZ_MATH_FONT_RM, true);
            }
        }
    }
    uint32_t end = n->src + n->len;
    char next = _next_char_from(l, n, end);
    bool delim_next = next == '(' || next == '[' || next == '<' || next == ')' || next == ']' ||
                      next == '>' || next == '|' || next == '/' || next == '.' || next == '^' ||
                      next == '_';
    if (!delim_next && count < DVZ_MATH_MAX_NODES + 1)
        items[count++] = _make_space(l, 0.16667);
    _pop(l);
    l->needs_space_after_subsuper = next == '^' || next == '_';
    int32_t h = _hlist(l, items, count, true);
    if (h != NIL && function)
    {
        BX(h)->is_function = true;
        BX(h)->function_overunder = n->cls != 0;
    }
    return h;
}

static bool _is_overunder(L* l, int32_t nucleus)
{
    Box* b = BX(nucleus);
    if (b->kind == B_CHAR)
        return (b->cls & DVZ_MATH_CLASS_OVERUNDER) != 0;
    if (b->kind == B_HLIST && b->is_function)
        return b->function_overunder;
    return false;
}

static bool _is_dropsub(L* l, int32_t nucleus)
{
    Box* b = BX(nucleus);
    return b->kind == B_CHAR && (b->cls & DVZ_MATH_CLASS_DROPSUB) != 0;
}

static bool _is_slanted(L* l, int32_t nucleus)
{
    Box* b = BX(nucleus);
    return b->kind == B_CHAR && b->slanted;
}

static int32_t _wrap_hlist(L* l, int32_t box)
{
    if (BX(box)->kind == B_HLIST)
        return box;
    int32_t items[1] = {box};
    return _hlist(l, items, 1, true);
}

static int32_t _build_subsuper(L* l, const DvzMathNode* n)
{
    int32_t nucleus = NIL;
    if (n->a != DVZ_MATH_NIL)
        nucleus = _build(l, n->a);
    else
        nucleus = _hbox(l, 0.0);
    if (_lfail(l) || nucleus == NIL)
        return NIL;
    int32_t sub = n->b != DVZ_MATH_NIL ? _build(l, n->b) : NIL;
    int32_t super = n->c != DVZ_MATH_NIL ? _build(l, n->c) : NIL;
    if (_lfail(l))
        return NIL;
    uint32_t napostrophes = n->count;
    if (sub == NIL && super == NIL && napostrophes == 0)
        return nucleus;
    State* st = _st(l);
    double rule_thickness = _thickness(st);
    double x_height = _x_height(l, st->fontsize);
    if (napostrophes > 0)
    {
        if (super == NIL)
            super = _hlist(l, NULL, 0, false);
        else
            super = _wrap_hlist(l, super);
        for (uint32_t k = 0; k < napostrophes && !_lfail(l); k++)
        {
            int32_t pr = _char(l, 0x2032u, 0, true);
            _append_child(l, super, pr);
        }
        // super.kern(); super.hpack(): kerns are recomputed over the whole list.
        if (_lfail(l))
            return NIL;
        _hlist_kern(l, super);
        _hpack(l, super, 0.0, false);
    }
    if (_is_overunder(l, nucleus))
    {
        int32_t vitems[5];
        uint32_t nv = 0;
        double shift = 0.0;
        double width = BX(nucleus)->width;
        if (super != NIL)
        {
            _shrink(l, super);
            width = fmax(width, BX(super)->width);
        }
        if (sub != NIL)
        {
            _shrink(l, sub);
            width = fmax(width, BX(sub)->width);
        }
        double vgap = rule_thickness * 3.0;
        if (super != NIL)
        {
            int32_t h = _hcentered(l, super);
            _hpack(l, h, width, true);
            vitems[nv++] = h;
            vitems[nv++] = _vbox(l, 0.0, vgap);
        }
        double nucleus_depth = BX(nucleus)->depth;
        int32_t hn = _hcentered(l, nucleus);
        _hpack(l, hn, width, true);
        vitems[nv++] = hn;
        if (sub != NIL)
        {
            int32_t h = _hcentered(l, sub);
            _hpack(l, h, width, true);
            vitems[nv++] = _vbox(l, 0.0, vgap);
            vitems[nv++] = h;
            shift = BX(h)->height + vgap + nucleus_depth;
        }
        if (_lfail(l))
            return NIL;
        int32_t vlt = _vlist(l, vitems, nv);
        if (vlt == NIL)
            return NIL;
        BX(vlt)->shift = shift;
        int32_t items[2] = {vlt, NIL};
        uint32_t count = 1;
        if (l->needs_space_after_subsuper)
            items[count++] = _make_space(l, 0.16667);
        l->needs_space_after_subsuper = false;
        return _hlist(l, items, count, true);
    }

    int32_t last_char = nucleus;
    if (BX(nucleus)->kind == B_HLIST)
    {
        // Drop a trailing kern after a Char, then use the last child's advance as its width.
        int32_t children[DVZ_MATH_MAX_BOXES / 4];
        uint32_t nc = 0;
        for (int32_t c = BX(nucleus)->first; c != NIL && nc < DVZ_MATH_MAX_BOXES / 4;
             c = BX(c)->next)
            children[nc++] = c;
        if (nc >= 2 && BX(children[nc - 1])->kind == B_KERN &&
            BX(children[nc - 2])->kind == B_CHAR)
            nc--;
        if (nc > 0)
        {
            last_char = children[nc - 1];
            if (BX(last_char)->kind == B_CHAR)
                BX(last_char)->width = BX(last_char)->m_adv;
        }
        bool is_function = BX(nucleus)->is_function;
        bool fo = BX(nucleus)->function_overunder;
        nucleus = _hlist(l, children, nc, false);
        if (nucleus == NIL)
            return NIL;
        BX(nucleus)->is_function = is_function;
        BX(nucleus)->function_overunder = fo;
    }
    else
    {
        if (BX(nucleus)->kind == B_CHAR)
            BX(last_char)->width = BX(last_char)->m_adv;
        int32_t items[1] = {nucleus};
        nucleus = _hlist(l, items, 1, true);
        if (nucleus == NIL)
            return NIL;
    }
    double lc_height = BX(last_char)->kind == B_CHAR || BX(last_char)->kind != B_GLUE
                           ? BX(last_char)->height
                           : 0.0;
    double lc_baseline = 0.0;
    bool dropsub = _is_dropsub(l, last_char);
    if (dropsub)
        lc_baseline = BX(last_char)->depth;
    double superkern = C_DELTA * x_height;
    double subkern = C_DELTA * x_height;
    if (_is_slanted(l, last_char))
    {
        superkern += C_DELTA * x_height;
        superkern += C_DELTA_SLANTED * (lc_height - x_height * 2.0 / 3.0);
        if (dropsub)
        {
            subkern = (3.0 * C_DELTA - C_DELTA_INTEGRAL) * lc_height;
            superkern = (3.0 * C_DELTA + C_DELTA_INTEGRAL) * lc_height;
        }
        else
            subkern = 0.0;
    }
    double shift_up = 0.0;
    double shift_down = 0.0;
    if (!_is_char_node(l, nucleus))
    {
        double shrunk_x_height = _x_height(l, st->fontsize * SHRINK_FACTOR);
        shift_up = BX(nucleus)->height - C_SUPDROP * shrunk_x_height;
        shift_down = BX(nucleus)->depth + C_SUBDROP * shrunk_x_height;
    }
    int32_t x = NIL;
    if (super == NIL)
    {
        int32_t items[2] = {_kern(l, subkern), sub};
        x = _hlist(l, items, 2, true);
        if (x == NIL)
            return NIL;
        _shrink(l, x);
        if (dropsub)
            shift_down = lc_baseline + C_SUBDROP * x_height;
        else
            shift_down = fmax(
                fmax(shift_down, C_SUB1 * x_height), BX(x)->height - x_height * 4.0 / 5.0);
        BX(x)->shift = shift_down;
    }
    else
    {
        int32_t items[2] = {_kern(l, superkern), super};
        x = _hlist(l, items, 2, true);
        if (x == NIL)
            return NIL;
        _shrink(l, x);
        if (dropsub)
            shift_up = lc_height - C_SUBDROP * x_height;
        else
            shift_up =
                fmax(fmax(shift_up, C_SUP1 * x_height), BX(x)->depth + x_height / 4.0);
        if (sub == NIL)
            BX(x)->shift = -shift_up;
        else
        {
            int32_t yitems[2] = {_kern(l, subkern), sub};
            int32_t y = _hlist(l, yitems, 2, true);
            if (y == NIL)
                return NIL;
            _shrink(l, y);
            if (dropsub)
                shift_down = lc_baseline + C_SUBDROP * x_height;
            else
                shift_down = fmax(shift_down, C_SUB2 * x_height);
            double clr = 4.0 * rule_thickness -
                         ((shift_up - BX(x)->depth) - (BX(y)->height - shift_down));
            if (clr > 0.0)
            {
                shift_down += clr;
                clr = x_height * 4.0 / 5.0 - shift_up + BX(x)->depth;
                if (clr > 0.0)
                {
                    shift_up += clr;
                    shift_down -= clr;
                }
            }
            int32_t vitems[3] = {
                x, _kern(l, (shift_up - BX(x)->depth) - (BX(y)->height - shift_down)), y};
            x = _vlist(l, vitems, 3);
            if (x == NIL)
                return NIL;
            BX(x)->shift = shift_down;
        }
    }
    if (!dropsub)
        BX(x)->width += C_SCRIPT_SPACE * x_height;
    int32_t items[3] = {nucleus, x, NIL};
    uint32_t count = 2;
    if (l->needs_space_after_subsuper)
        items[count++] = _make_space(l, 0.16667);
    l->needs_space_after_subsuper = false;
    return _hlist(l, items, count, true);
}

static int32_t _build_genfrac(L* l, const DvzMathNode* n)
{
    int32_t num = _build_group_hlist(l, n->a);
    int32_t den = _lfail(l) ? NIL : _build_group_hlist(l, n->b);
    if (_lfail(l) || num == NIL || den == NIL)
        return NIL;
    State* st = _st(l);
    double thickness = _thickness(st);
    double rule = n->value < 0.0 ? thickness : n->value; // \frac family: default thickness
    if (n->count != 0)
    {
        // Explicit \genfrac rule: Matplotlib output pixels, independent of the current style.
        rule = n->value / l->px_per_em;
        if (!(fabs(rule) <= DVZ_MATH_MAX_RULE_EM))
        {
            _math_error_set(
                l->err, DVZ_MATH_LIMIT_SPACE, n->src, "genfrac",
                "\\genfrac rule thickness is limited to 64 em at the drawn size");
            return NIL;
        }
    }
    double axis_height = l->axis_height * st->fontsize;
    double x_height = _x_height(l, st->fontsize);
    for (int k = 0; k < n->style; k++)
    {
        x_height *= SHRINK_FACTOR;
        _shrink(l, num);
        _shrink(l, den);
    }
    int32_t cnum = _hcentered(l, num);
    int32_t cden = _hcentered(l, den);
    if (_lfail(l))
        return NIL;
    double width = fmax(BX(num)->width, BX(den)->width);
    _hpack(l, cnum, width, true);
    _hpack(l, cden, width, true);
    int32_t vlist = NIL;
    if (rule != 0.0)
    {
        double num_shift_up, den_shift_down, clr;
        if (n->style == 0)
        {
            num_shift_up = C_NUM1 * x_height;
            den_shift_down = C_DENOM1 * x_height;
            clr = 3.0 * rule;
        }
        else
        {
            num_shift_up = C_NUM2 * x_height;
            den_shift_down = C_DENOM2 * x_height;
            clr = rule;
        }
        double delta = rule / 2.0;
        double num_clr = fmax((num_shift_up - BX(cnum)->depth) - (axis_height + delta), clr);
        double den_clr = fmax((axis_height - delta) - (BX(cden)->height - den_shift_down), clr);
        int32_t items[5] = {
            cnum, _vbox(l, 0.0, num_clr), _hrule(l, rule), _vbox(l, 0.0, den_clr), cden};
        vlist = _vlist(l, items, 5);
        if (vlist == NIL)
            return NIL;
        BX(vlist)->shift = BX(cden)->height + den_clr + delta - axis_height;
    }
    else
    {
        double num_shift_up, den_shift_down, min_clr;
        if (n->style == 0)
        {
            num_shift_up = C_NUM1 * x_height;
            den_shift_down = C_DENOM1 * x_height;
            min_clr = 7.0 * thickness;
        }
        else
        {
            num_shift_up = C_NUM3 * x_height;
            den_shift_down = C_DENOM2 * x_height;
            min_clr = 3.0 * thickness;
        }
        double def_clr = (num_shift_up - BX(cnum)->depth) - (BX(cden)->height - den_shift_down);
        double clr = fmax(def_clr, min_clr);
        int32_t items[3] = {cnum, _vbox(l, 0.0, clr), cden};
        vlist = _vlist(l, items, 3);
        if (vlist == NIL)
            return NIL;
        BX(vlist)->shift = den_shift_down;
        if (def_clr < min_clr)
            BX(vlist)->shift += (min_clr - def_clr) / 2.0;
    }
    int32_t items[3] = {_hbox(l, thickness), vlist, _hbox(l, thickness)};
    int32_t result = _hlist(l, items, 3, true);
    if (result == NIL)
        return NIL;
    if (n->ldelim != 0 || n->rdelim != 0)
    {
        MidItem mid[1] = {{result, 0}};
        return _auto_sized_delimiter(l, n->ldelim, mid, 1, n->rdelim);
    }
    return result;
}

static int32_t _build_genset(L* l, const DvzMathNode* n, bool under)
{
    int32_t annotation = _build_group_hlist(l, n->a);
    int32_t body = _lfail(l) ? NIL : _build_group_hlist(l, n->b);
    if (_lfail(l) || annotation == NIL || body == NIL)
        return NIL;
    double thickness = _thickness(_st(l));
    _shrink(l, annotation);
    int32_t ca = _hcentered(l, annotation);
    int32_t cb = _hcentered(l, body);
    if (_lfail(l))
        return NIL;
    double width = fmax(BX(ca)->width, BX(cb)->width);
    _hpack(l, ca, width, true);
    _hpack(l, cb, width, true);
    double vgap = thickness * 3.0;
    if (under)
    {
        int32_t items[3] = {cb, _vbox(l, 0.0, vgap), ca};
        int32_t v = _vlist(l, items, 3);
        if (v != NIL)
            BX(v)->shift = BX(cb)->depth + BX(ca)->height + vgap;
        return v;
    }
    int32_t items[3] = {ca, _vbox(l, 0.0, vgap), cb};
    return _vlist(l, items, 3);
}

static int32_t _build_sqrt(L* l, const DvzMathNode* n)
{
    int32_t root = NIL;
    if (n->a != DVZ_MATH_NIL)
    {
        // Root tokens (no group push in Matplotlib: they are bare tokens).
        int32_t items[DVZ_MATH_MAX_NODES];
        uint32_t count = _build_children(l, _node_at(l, n->a)->first, items, DVZ_MATH_MAX_NODES);
        if (_lfail(l))
            return NIL;
        root = _hlist(l, items, count, true);
    }
    int32_t body = _build_group_hlist(l, n->b);
    if (_lfail(l) || body == NIL)
        return NIL;
    State* st = _st(l);
    double thickness = _thickness(st);
    double height = BX(body)->height - BX(body)->shift + 5.0 * thickness;
    double depth = BX(body)->depth + BX(body)->shift;
    int32_t check = _auto_height_char(l, 0x221Au, height, depth, -1.0);
    if (check == NIL)
        return NIL;
    height = BX(check)->height - BX(check)->shift;
    depth = BX(check)->depth + BX(check)->shift;
    int32_t pitems[3] = {_hbox(l, 2.0 * thickness), body, _hbox(l, 2.0 * thickness)};
    int32_t padded = _hlist(l, pitems, 3, true);
    int32_t ritems[3] = {_hrule(l, thickness), _glue(l, "fill"), padded};
    int32_t rightside = _vlist(l, ritems, 3);
    if (_lfail(l) || rightside == NIL)
        return NIL;
    _vpack(l, rightside, height + 0.06 * st->fontsize, true, depth);
    double check_width = BX(check)->width;
    if (root == NIL)
    {
        root = _box(l, B_BOX);
        if (root == NIL)
            return NIL;
        BX(root)->width = 0.5 * check_width;
    }
    else
    {
        _shrink(l, root);
        _shrink(l, root);
    }
    int32_t ri[1] = {root};
    int32_t rh = _hlist(l, ri, 1, true);
    int32_t rv[1] = {rh};
    int32_t root_vlist = _vlist(l, rv, 1);
    if (root_vlist == NIL)
        return NIL;
    BX(root_vlist)->shift = -height * 0.6;
    int32_t items[4] = {root_vlist, _kern(l, -0.5 * check_width), check, rightside};
    return _hlist(l, items, 4, true);
}

static int32_t _build_overline(L* l, const DvzMathNode* n)
{
    int32_t body = _build_group_hlist(l, n->a);
    if (_lfail(l) || body == NIL)
        return NIL;
    State* st = _st(l);
    double thickness = _thickness(st);
    double height = BX(body)->height - BX(body)->shift + 3.0 * thickness;
    double depth = BX(body)->depth + BX(body)->shift;
    int32_t bi[1] = {body};
    int32_t ritems[3] = {_hrule(l, thickness), _glue(l, "fill"), _hlist(l, bi, 1, true)};
    int32_t rightside = _vlist(l, ritems, 3);
    if (_lfail(l) || rightside == NIL)
        return NIL;
    _vpack(l, rightside, height + 0.06 * st->fontsize, true, depth);
    int32_t items[1] = {rightside};
    return _hlist(l, items, 1, true);
}

static int32_t _build_underline(L* l, const DvzMathNode* n)
{
    int32_t body = _build_group_hlist(l, n->a);
    if (_lfail(l) || body == NIL)
        return NIL;
    double thickness = _thickness(_st(l));
    double body_height = BX(body)->height;
    int32_t bi[1] = {body};
    int32_t items[3] = {_hlist(l, bi, 1, true), _kern(l, 3.0 * thickness), _hrule(l, thickness)};
    int32_t v = _vlist(l, items, 3);
    if (v == NIL)
        return NIL;
    double delta = BX(v)->height + BX(v)->depth + thickness;
    BX(v)->height = body_height;
    BX(v)->depth = delta - BX(v)->height;
    int32_t out[1] = {v};
    return _hlist(l, out, 1, true);
}

static int32_t _build_accent(L* l, const DvzMathNode* n)
{
    int32_t sym = _build(l, n->a);
    if (_lfail(l) || sym == NIL)
        return NIL;
    double thickness = _thickness(_st(l));
    int32_t accent = _char_ex(l, n->codepoint, 0, true, true);
    if (accent == NIL)
        return NIL;
    if (n->cls != 0)
    {
        _shrink(l, accent);
        _shrink(l, accent);
    }
    double sym_width = BX(sym)->width;
    int32_t citems[2] = {_hbox(l, sym_width / 4.0), accent};
    int32_t g1 = _glue(l, "ss");
    int32_t g2 = _glue(l, "ss");
    int32_t hc[4] = {g1, citems[0], citems[1], g2};
    int32_t centered = _hlist(l, hc, 4, false);
    if (_lfail(l) || centered == NIL)
        return NIL;
    _hpack(l, centered, sym_width, true);
    int32_t si[1] = {sym};
    int32_t vitems[3] = {centered, _vbox(l, 0.0, thickness * 2.0), _hlist(l, si, 1, true)};
    return _vlist(l, vitems, 3);
}

static int32_t _build_autodelim(L* l, const DvzMathNode* n)
{
    MidItem mid[DVZ_MATH_MAX_NODES];
    uint32_t count = 0;
    for (uint16_t c = n->first; c != DVZ_MATH_NIL && !_lfail(l); c = _node_at(l, c)->next)
    {
        const DvzMathNode* cn = _node_at(l, c);
        if (cn->kind == DVZ_MATH_NODE_MIDDLE)
        {
            mid[count].box = NIL;
            mid[count].delim = cn->ldelim;
            count++;
            continue;
        }
        int32_t b = _build(l, c);
        if (b != NIL && count < DVZ_MATH_MAX_NODES)
        {
            mid[count].box = b;
            mid[count].delim = 0;
            count++;
        }
    }
    if (_lfail(l))
        return NIL;
    return _auto_sized_delimiter(l, n->ldelim, mid, count, n->rdelim);
}

static int32_t _build_boldsymbol(L* l, const DvzMathNode* n)
{
    int32_t items[DVZ_MATH_MAX_NODES];
    uint32_t count = _build_children(l, n->first, items, DVZ_MATH_MAX_NODES);
    if (_lfail(l))
        return NIL;
    const char* s = l->list->string;
    for (uint32_t k = 0; k < count; k++)
    {
        Box* b = BX(items[k]);
        if (b->kind == B_HLIST)
        {
            // k = c.children[1] (the symbol inside a spaced-symbol Hlist).
            int32_t c0 = b->first;
            int32_t c1 = c0 != NIL ? BX(c0)->next : NIL;
            if (c1 != NIL && BX(c1)->kind == B_CHAR)
                _char_refont(l, c1, DVZ_MATH_FONT_BF, true);
        }
        else if (b->kind == B_CHAR)
        {
            // Latin letters and small Greek letters go bold italic.
            bool latin = b->cp < 128 && _is_letter(b->cp);
            bool greek = false;
            // Find the source token for small Greek names.
            for (uint16_t c = n->first; c != DVZ_MATH_NIL; c = _node_at(l, c)->next)
            {
                const DvzMathNode* cn = _node_at(l, c);
                if (cn->kind == DVZ_MATH_NODE_SYMBOL && cn->codepoint == b->cp && cn->len > 1 &&
                    _math_is_small_greek(s + cn->src + 1, cn->len - 1))
                    greek = true;
            }
            _char_refont(l, items[k], latin || greek ? DVZ_MATH_FONT_BFIT : DVZ_MATH_FONT_BF, true);
        }
    }
    return _hlist(l, items, count, true);
}

static int32_t _build_text_chars(L* l, uint32_t src, uint32_t len, bool unescape_dollar)
{
    int32_t items[DVZ_MATH_MAX_INPUT_BYTES + 1];
    uint32_t count = 0;
    const char* s = l->list->string;
    uint32_t i = src;
    uint32_t end = src + len;
    while (i < end && !_lfail(l))
    {
        if (unescape_dollar && s[i] == '\\' && i + 1 < end && s[i + 1] == '$')
        {
            items[count++] = _char(l, '$', 0, false);
            i += 2;
            continue;
        }
        // UTF-8 decode (validated by the parser).
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        uint32_t nb = 1;
        if (c >= 0xF0)
        {
            cp = c & 0x07u;
            nb = 4;
        }
        else if (c >= 0xE0)
        {
            cp = c & 0x0Fu;
            nb = 3;
        }
        else if (c >= 0xC0)
        {
            cp = c & 0x1Fu;
            nb = 2;
        }
        for (uint32_t k = 1; k < nb && i + k < end; k++)
            cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3Fu);
        l->src_off = i;
        l->src_len = nb;
        i += nb;
        if (count >= DVZ_MATH_MAX_INPUT_BYTES)
            break;
        items[count++] = _char(l, cp, 0, false);
    }
    if (_lfail(l))
        return NIL;
    return _hlist(l, items, count, true);
}

static int32_t _build(L* l, uint16_t idx)
{
    if (_lfail(l) || idx == DVZ_MATH_NIL)
        return NIL;
    const DvzMathNode* n = _node_at(l, idx);
    l->src_off = n->src;
    l->src_len = n->len;
    switch ((DvzMathNodeKind)n->kind)
    {
    case DVZ_MATH_NODE_SYMBOL:
        return _build_symbol(l, n);
    case DVZ_MATH_NODE_SPACE:
        return _make_space(l, n->value);
    case DVZ_MATH_NODE_FONT:
        _set_font(_st(l), n->font);
        return NIL;
    case DVZ_MATH_NODE_GROUP:
        return _build_group_hlist(l, idx);
    case DVZ_MATH_NODE_FUNCTION:
        return _build_operatorname(l, n, true);
    case DVZ_MATH_NODE_OPERATORNAME:
        return _build_operatorname(l, n, false);
    case DVZ_MATH_NODE_SUBSUPER:
        return _build_subsuper(l, n);
    case DVZ_MATH_NODE_GENFRAC:
        return _build_genfrac(l, n);
    case DVZ_MATH_NODE_SQRT:
        return _build_sqrt(l, n);
    case DVZ_MATH_NODE_OVERLINE:
        return _build_overline(l, n);
    case DVZ_MATH_NODE_UNDERLINE:
        return _build_underline(l, n);
    case DVZ_MATH_NODE_ACCENT:
        return _build_accent(l, n);
    case DVZ_MATH_NODE_TEXTCMD:
    {
        _push(l);
        _set_font(_st(l), DVZ_MATH_FONT_RM);
        int32_t h = _build_text_chars(l, n->src, n->len, false);
        _pop(l);
        return h;
    }
    case DVZ_MATH_NODE_AUTODELIM:
        return _build_autodelim(l, n);
    case DVZ_MATH_NODE_PHANTOM:
    {
        int32_t g = _build_group_hlist(l, n->a);
        if (g != NIL)
            BX(g)->phantom = true;
        return g;
    }
    case DVZ_MATH_NODE_LLAP:
    case DVZ_MATH_NODE_RLAP:
    {
        int32_t g = _build_group_hlist(l, n->a);
        if (g == NIL)
            return NIL;
        double w = BX(g)->width;
        int32_t items[2];
        if (n->kind == DVZ_MATH_NODE_LLAP)
        {
            items[0] = _kern(l, -w);
            items[1] = g;
        }
        else
        {
            items[0] = g;
            items[1] = _kern(l, -w);
        }
        return _hlist(l, items, 2, true);
    }
    case DVZ_MATH_NODE_OVERSET:
        return _build_genset(l, n, false);
    case DVZ_MATH_NODE_UNDERSET:
        return _build_genset(l, n, true);
    case DVZ_MATH_NODE_BOLDSYMBOL:
        return _build_boldsymbol(l, n);
    default:
        _math_error_set(l->err, DVZ_MATH_INTERNAL, n->src, "node", "unexpected math list node");
        return NIL;
    }
}

static int32_t _build_root(L* l)
{
    const DvzMathNode* root = _node_at(l, l->list->root);
    int32_t items[DVZ_MATH_MAX_NODES];
    uint32_t count = 0;
    bool last_was_text = false;
    for (uint16_t c = root->first; c != DVZ_MATH_NIL && !_lfail(l); c = _node_at(l, c)->next)
    {
        const DvzMathNode* n = _node_at(l, c);
        if (n->kind == DVZ_MATH_NODE_TEXT)
        {
            items[count++] = _build_text_chars(l, n->src, n->len, true);
            last_was_text = true;
            continue;
        }
        // non_math pushes a state with rcParams['mathtext.default'] before each math segment.
        // Matplotlib 3.11.2 defaults to 'normal': letters italic; digits, Greek capitals and
        // other symbols upright.
        _push(l);
        _set_font(_st(l), DVZ_MATH_FONT_NORMAL);
        l->needs_space_after_subsuper = false;
        int32_t children[DVZ_MATH_MAX_NODES];
        uint32_t nc = _build_children(l, n->first, children, DVZ_MATH_MAX_NODES);
        if (!_lfail(l))
            items[count++] = _hlist(l, children, nc, true);
        _pop(l);
        last_was_text = false;
    }
    (void)last_was_text;
    if (_lfail(l))
        return NIL;
    return _hlist(l, items, count, true);
}



/*************************************************************************************************/
/*  Ship                                                                                         */
/*************************************************************************************************/

typedef struct
{
    double cur_h, cur_v, off_h, off_v;
} ShipState;

static void _emit_glyph(
    L* l, uint32_t face, uint32_t glyph, uint32_t cp, double x, double y, double fontsize)
{
    if (_lfail(l) || l->phantom_depth > 0)
        return;
    if (l->glyph_count >= DVZ_MATH_MAX_GLYPHS)
    {
        _math_error_set(
            l->err, DVZ_MATH_LIMIT_GLYPHS, 0, "glyphs", "formula has more than 1024 glyphs");
        return;
    }
    if (l->glyph_count >= l->glyph_cap)
    {
        uint32_t cap = l->glyph_cap ? l->glyph_cap * 2u : 64u;
        DvzGlyphRunGlyph* g = (DvzGlyphRunGlyph*)realloc(l->glyphs, cap * sizeof(*g));
        if (g == NULL)
        {
            _math_error_set(l->err, DVZ_MATH_INTERNAL, 0, "memory", "allocation failed");
            return;
        }
        l->glyphs = g;
        l->glyph_cap = cap;
    }
    DvzGlyphRunGlyph* g = &l->glyphs[l->glyph_count++];
    g->face = face;
    g->glyph_id = glyph;
    g->codepoint = cp;
    g->x_em = (float)x;
    g->y_em = (float)y;
    g->scale = (float)fontsize;
}

static void _emit_rect(L* l, double x, double y, double w, double h)
{
    if (_lfail(l) || l->phantom_depth > 0)
        return;
    if (l->rule_count >= DVZ_MATH_MAX_RULES)
    {
        _math_error_set(l->err, DVZ_MATH_LIMIT_GLYPHS, 0, "rules", "formula has too many rules");
        return;
    }
    if (l->rule_count >= l->rule_cap)
    {
        uint32_t cap = l->rule_cap ? l->rule_cap * 2u : 16u;
        DvzGlyphRunRule* r = (DvzGlyphRunRule*)realloc(l->rules, cap * sizeof(*r));
        if (r == NULL)
        {
            _math_error_set(l->err, DVZ_MATH_INTERNAL, 0, "memory", "allocation failed");
            return;
        }
        l->rules = r;
        l->rule_cap = cap;
    }
    DvzGlyphRunRule* r = &l->rules[l->rule_count++];
    r->x_em = (float)x;
    r->y_em = (float)y;
    r->w_em = (float)w;
    r->h_em = (float)h;
}

static void _render_char(L* l, int32_t i, double x, double y)
{
    Box* b = BX(i);
    if (b->accent)
        _emit_glyph(l, b->face, b->glyph, b->draw_cp, x - b->m_xmin, y + b->m_ymin, b->fontsize);
    else
        _emit_glyph(l, b->face, b->glyph, b->draw_cp, x, y, b->fontsize);
}

static void _render_assembly(L* l, int32_t i, double x, double y)
{
    // y is the box baseline; the assembly bottom is depth below it (top-down coordinates).
    Box* b = BX(i);
    double bottom = y + b->depth;
    for (int32_t k = 0; k < b->asm_count; k++)
    {
        const AsmPart* p = &l->parts[b->asm_first + k];
        // Part glyphs have their outline bottom at their origin (MATH assembly convention), so
        // the origin sits p->y above the assembly bottom.
        _emit_glyph(l, DVZ_MATH_FACE_MATH, p->glyph, b->cp, x, bottom - p->y, b->fontsize);
    }
}

static void _vlist_out(L* l, ShipState* s, int32_t box);

static void _hlist_out(L* l, ShipState* s, int32_t box)
{
    Box* bx = BX(box);
    double cur_g = 0.0;
    double cur_glue = 0.0;
    int glue_order = bx->glue_order;
    int glue_sign = bx->glue_sign;
    double base_line = s->cur_v;
    bool phantom = bx->phantom;
    if (phantom)
        l->phantom_depth++;
    for (int32_t c = bx->first; c != NIL && !_lfail(l); c = BX(c)->next)
    {
        Box* p = BX(c);
        switch (p->kind)
        {
        case B_CHAR:
            _render_char(l, c, s->cur_h + s->off_h, s->cur_v + s->off_v);
            s->cur_h += p->width;
            break;
        case B_KERN:
            s->cur_h += p->width;
            break;
        case B_HLIST:
        case B_VLIST:
            if (p->first == NIL)
                s->cur_h += p->width;
            else
            {
                double edge = s->cur_h;
                s->cur_v = base_line + p->shift;
                if (p->kind == B_HLIST)
                    _hlist_out(l, s, c);
                else
                    _vlist_out(l, s, c);
                s->cur_h = edge + BX(c)->width;
                s->cur_v = base_line;
            }
            break;
        case B_ASSEMBLY:
            _render_assembly(l, c, s->cur_h + s->off_h, s->cur_v + s->off_v);
            s->cur_h += p->width;
            break;
        case B_BOX:
        case B_RULE:
        {
            double rule_height = p->height;
            double rule_depth = p->depth;
            double rule_width = p->width;
            if (isinf(rule_height))
                rule_height = bx->height;
            if (isinf(rule_depth))
                rule_depth = bx->depth;
            if (rule_height > 0.0 && rule_width > 0.0 && p->kind == B_RULE)
            {
                s->cur_v = base_line + rule_depth;
                double y = s->cur_v + s->off_v;
                _emit_rect(l, s->cur_h + s->off_h, y - rule_height, rule_width, rule_height);
                s->cur_v = base_line;
            }
            s->cur_h += rule_width;
            break;
        }
        case B_GLUE:
        {
            double rule_width = p->g_width - cur_g;
            if (glue_sign != 0)
            {
                if (glue_sign == 1)
                {
                    if (p->g_stretch_order == glue_order)
                    {
                        cur_glue += p->g_stretch;
                        cur_g = bx->glue_set * cur_glue;
                    }
                }
                else if (p->g_shrink_order == glue_order)
                {
                    cur_glue += p->g_shrink;
                    cur_g = bx->glue_set * cur_glue;
                }
            }
            rule_width += cur_g;
            s->cur_h += rule_width;
            break;
        }
        default:
            break;
        }
    }
    if (phantom)
        l->phantom_depth--;
}

static void _vlist_out(L* l, ShipState* s, int32_t box)
{
    Box* bx = BX(box);
    double cur_g = 0.0;
    double cur_glue = 0.0;
    int glue_order = bx->glue_order;
    int glue_sign = bx->glue_sign;
    double left_edge = s->cur_h;
    s->cur_v -= bx->height;
    for (int32_t c = bx->first; c != NIL && !_lfail(l); c = BX(c)->next)
    {
        Box* p = BX(c);
        switch (p->kind)
        {
        case B_KERN:
            s->cur_v += p->width;
            break;
        case B_HLIST:
        case B_VLIST:
            if (p->first == NIL)
                s->cur_v += p->height + p->depth;
            else
            {
                s->cur_v += p->height;
                s->cur_h = left_edge + p->shift;
                double save_v = s->cur_v;
                p->width = bx->width;
                if (p->kind == B_HLIST)
                    _hlist_out(l, s, c);
                else
                    _vlist_out(l, s, c);
                s->cur_v = save_v + BX(c)->depth;
                s->cur_h = left_edge;
            }
            break;
        case B_ASSEMBLY:
            s->cur_v += p->height;
            _render_assembly(l, c, s->cur_h + s->off_h, s->cur_v + s->off_v);
            s->cur_v += p->depth;
            break;
        case B_BOX:
        case B_RULE:
        {
            double rule_height = p->height;
            double rule_depth = p->depth;
            double rule_width = p->width;
            if (isinf(rule_width))
                rule_width = bx->width;
            rule_height += rule_depth;
            if (rule_height > 0.0 && rule_depth > 0.0)
            {
                s->cur_v += rule_height;
                if (p->kind == B_RULE)
                {
                    double y = s->cur_v + s->off_v;
                    _emit_rect(l, s->cur_h + s->off_h, y - rule_height, rule_width, rule_height);
                }
            }
            break;
        }
        case B_GLUE:
        {
            double rule_height = p->g_width - cur_g;
            if (glue_sign != 0)
            {
                if (glue_sign == 1)
                {
                    if (p->g_stretch_order == glue_order)
                    {
                        cur_glue += p->g_stretch;
                        cur_g = bx->glue_set * cur_glue;
                    }
                }
                else if (p->g_shrink_order == glue_order)
                {
                    cur_glue += p->g_shrink;
                    cur_g = bx->glue_set * cur_glue;
                }
            }
            rule_height += cur_g;
            s->cur_v += rule_height;
            break;
        }
        default:
            break;
        }
    }
}



/*************************************************************************************************/
/*  Entry points                                                                                 */
/*************************************************************************************************/

void _glyph_run_release(DvzGlyphRun* run)
{
    if (run == NULL)
        return;
    free(run->glyphs);
    free(run->rules);
    run->glyphs = NULL;
    run->rules = NULL;
    run->glyph_count = 0;
    run->rule_count = 0;
}

bool _math_layout(
    const DvzMathList* list, const DvzMathFontSet* fonts, double px_per_em, DvzGlyphRun* out,
    DvzMathLayoutStats* stats, DvzMathError* err)
{
    DvzMathError local = {0};
    if (err == NULL)
        err = &local;
    if (out != NULL)
        memset(out, 0, sizeof(*out));
    if (out != NULL && list != NULL)
        out->px_sensitive = list->px_rule;
    if (list == NULL || fonts == NULL || out == NULL || list->root == DVZ_MATH_NIL ||
        fonts->faces[DVZ_MATH_FACE_REGULAR] == NULL || !isfinite(px_per_em) || !(px_per_em > 0.0))
    {
        _math_error_set(err, DVZ_MATH_INTERNAL, 0, "layout", "invalid layout input");
        return false;
    }
    L l = {0};
    l.list = list;
    l.fonts = fonts;
    l.px_per_em = px_per_em;
    l.err = err;
    l.stats = stats;
    l.stack[0].font = DVZ_MATH_FONT_DEFAULT;
    l.stack[0].font_class = DVZ_MATH_FONT_RM;
    l.stack[0].fontsize = 1.0;
    _measures(&l);
    int32_t root = _build_root(&l);
    bool ok = root != NIL && !_lfail(&l);
    if (ok)
    {
        // ship(): the top-level Hlist baseline sits `height` below the top edge.
        double height = l.boxes[root].height;
        ShipState s = {0};
        s.off_h = 0.0;
        s.off_v = height;
        _hlist_out(&l, &s, root);
        ok = !_lfail(&l);
        if (ok)
        {
            // Convert top-down positions to baseline-relative ones (y down).
            for (uint32_t k = 0; k < l.glyph_count; k++)
                l.glyphs[k].y_em = (float)((double)l.glyphs[k].y_em - height);
            for (uint32_t k = 0; k < l.rule_count; k++)
                l.rules[k].y_em = (float)((double)l.rules[k].y_em - height);
            out->glyphs = l.glyphs;
            out->glyph_count = l.glyph_count;
            out->rules = l.rules;
            out->rule_count = l.rule_count;
            out->width_em = (float)l.boxes[root].width;
            out->ascent_em = (float)height;
            out->descent_em = (float)l.boxes[root].depth;
            l.glyphs = NULL;
            l.rules = NULL;
        }
    }
    if (stats != NULL)
        stats->box_count = l.box_count;
    free(l.glyphs);
    free(l.rules);
    free(l.boxes);
    free(l.parts);
    return ok;
}



bool _math_layout_string(
    const char* string, uint32_t length, const DvzMathFontSet* fonts, double px_per_em,
    DvzGlyphRun* out, DvzMathLayoutStats* stats, DvzMathError* err)
{
    DvzMathList* list = (DvzMathList*)calloc(1, sizeof(DvzMathList));
    if (list == NULL)
        return false;
    bool ok = _math_parse(string, length, list, err) &&
              _math_layout(list, fonts, px_per_em, out, stats, err);
    free(list);
    return ok;
}
