/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*
 * libFuzzer target for the formula engine (src/scene/text/math, without the scene glue).
 *
 * The low two bits of the first byte select the mode.
 *
 * Mode A (0 or 2): the rest of the input is a mathtext string. Every input must either lay out
 * with finite extents, glyph ids inside their face and bounded counts, or be refused with a known
 * machine code and an offset inside the input. The parser output is checked on its own: inputs
 * over 1024 bytes are refused with limit.length and shorter ones never are; an accepted AST has
 * at most 512 nodes, in-range links, no cycles, nesting within the depth limit and token spans
 * inside the input; a parser refusal is the layout refusal (same code and offset).
 *
 * Mode B (1): the input overwrites a window of the Noto Sans Math MATH table, then stretchy and
 * radical formulas are laid out with that face, exercising the bounds-checked MATH table reader
 * against corrupt data.
 *
 * Mode C (3): the input overwrites a window of the Noto Sans Math format-14 cmap subtable (the
 * variation sequences behind \mathcal), then calligraphic formulas are laid out with that face.
 *
 * Build (ASan + UBSan):
 *   clang -g -O1 -fsanitize=fuzzer,address,undefined -Iinclude -Iexternal/cimgui \
 *     src/scene/text/math/math_{symbols,parse,table,face,layout}.c tools/math/math_fuzz.c
 * Run: DVZ_MATH_FUZZ_FONTS=assets/runtime/fonts ./a.out -max_len=1100 -runs=1000000 corpus/
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/scene/text/math/math_internal.h"

static const char* FACE_FILES[DVZ_MATH_FACE_COUNT] = {
    "SourceSans3-Regular.ttf", "SourceSans3-It.ttf",        "SourceSans3-Bold.ttf",
    "SourceSans3-BoldIt.ttf",  "SourceCodePro-Regular.ttf", "NotoSansMath-Regular.ttf",
};

static DvzMathFace FACES[DVZ_MATH_FACE_COUNT];
static uint8_t* BYTES[DVZ_MATH_FACE_COUNT];
static long SIZES[DVZ_MATH_FACE_COUNT];
static uint32_t NUM_GLYPHS[DVZ_MATH_FACE_COUNT];
static DvzMathFontSet SET;
static uint8_t* MUTANT;

static const char* STRETCHY[] = {
    "$\\left(\\frac{a}{b}\\right)$",
    "$\\left\\{\\frac{\\frac{a}{b}}{\\frac{c}{d}}\\right\\}$",
    "$\\sqrt{\\frac{\\frac{a}{b}}{c}}$",
    "$\\sqrt[3]{x}$",
    "$\\left[\\int_0^1 f\\right]$",
    "$\\widehat{xyz}\\ \\overline{ab}$",
    "$\\sum_{i=0}^n \\prod_k x$",
};

static uint8_t* _read(const char* path, long* size)
{
    FILE* f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = (uint8_t*)malloc((size_t)*size);
    if (b != NULL && fread(b, 1, (size_t)*size, f) != (size_t)*size)
    {
        free(b);
        b = NULL;
    }
    fclose(f);
    return b;
}

static uint32_t _be16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t _be32(const uint8_t* p) { return (_be16(p) << 16) | _be16(p + 2); }

/* maxp.numGlyphs, read directly so the harness does not trust the engine for its oracle. */
static uint32_t _num_glyphs(const uint8_t* font, long size)
{
    uint32_t n = _be16(font + 4);
    for (uint32_t i = 0; i < n && 12 + 16 * (i + 1) <= (uint32_t)size; i++)
    {
        const uint8_t* rec = font + 12 + 16 * i;
        if (memcmp(rec, "maxp", 4) == 0)
            return _be16(font + _be32(rec + 8) + 4);
    }
    abort();
}

int LLVMFuzzerInitialize(int* argc, char*** argv)
{
    (void)argc;
    (void)argv;
    const char* dir = getenv("DVZ_MATH_FUZZ_FONTS");
    if (dir == NULL)
        dir = "assets/runtime/fonts";
    for (int i = 0; i < DVZ_MATH_FACE_COUNT; i++)
    {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir, FACE_FILES[i]);
        BYTES[i] = _read(path, &SIZES[i]);
        if (BYTES[i] == NULL || !_math_face_init(&FACES[i], BYTES[i], (uint64_t)SIZES[i]))
        {
            fprintf(stderr, "cannot load %s\n", path);
            abort();
        }
        NUM_GLYPHS[i] = _num_glyphs(BYTES[i], SIZES[i]);
        SET.faces[i] = &FACES[i];
        SET.digest = _math_fnv1a(&FACES[i].digest, sizeof(uint64_t), SET.digest);
    }
    MUTANT = (uint8_t*)malloc((size_t)SIZES[DVZ_MATH_FACE_MATH]);
    return 0;
}

static void _check_run(const DvzGlyphRun* run, const uint32_t* num_glyphs)
{
    if (run->glyph_count > DVZ_MATH_MAX_GLYPHS || run->rule_count > DVZ_MATH_MAX_RULES)
        abort();
    if (!isfinite(run->width_em) || !isfinite(run->ascent_em) || !isfinite(run->descent_em))
        abort();
    for (uint32_t k = 0; k < run->glyph_count; k++)
    {
        const DvzGlyphRunGlyph* g = &run->glyphs[k];
        if (g->face >= DVZ_MATH_FACE_COUNT || g->glyph_id >= num_glyphs[g->face] ||
            !isfinite(g->x_em) || !isfinite(g->y_em) || !(g->scale > 0.0f) || !isfinite(g->scale))
        {
            fprintf(stderr, "bad glyph %u: face %u id %u pos %g %g scale %g\n", k, g->face,
                    g->glyph_id, (double)g->x_em, (double)g->y_em, (double)g->scale);
            abort();
        }
    }
    for (uint32_t k = 0; k < run->rule_count; k++)
    {
        const DvzGlyphRunRule* r = &run->rules[k];
        if (!isfinite(r->x_em) || !isfinite(r->y_em) || !isfinite(r->w_em) || !isfinite(r->h_em))
            abort();
    }
}

static void _check_refusal(const DvzMathError* err, uint32_t length)
{
    if ((uint32_t)err->code >= DVZ_MATH_CODE_COUNT || err->code == DVZ_MATH_OK)
        abort();
    const char* name = _math_code_name(err->code);
    if (name == NULL || strncmp(name, "text.", 5) != 0)
        abort();
    if (err->byte_offset > length)
        abort();
    if (memchr(err->construct, 0, sizeof(err->construct)) == NULL ||
        memchr(err->message, 0, sizeof(err->message)) == NULL)
        abort();
}

static const char* CALLIGRAPHIC[] = {
    "$\\mathcal{ABCDEFGHIJKLM}$",
    "$\\mathcal{NOPQRSTUVWXYZ}$",
    "$\\mathcal{L}(\\mathcal{H})$",
};

static bool _layout(const char* s, uint32_t n, const DvzMathFontSet* set, const uint32_t* ng,
                    DvzMathError* out_err)
{
    DvzGlyphRun run = {0};
    DvzMathError err = {0};
    DvzMathLayoutStats stats = {0};
    bool ok = _math_layout_string(s, n, set, 12.0, &run, &stats, &err);
    if (ok)
        _check_run(&run, ng);
    else
        _check_refusal(&err, n);
    _glyph_run_release(&run);
    if (out_err != NULL)
        *out_err = err;
    return ok;
}



/* AST invariants -------------------------------------------------------------------------- */

static DvzMathList AST;
static uint8_t SEEN[DVZ_MATH_MAX_NODES];

static bool _is_list(uint32_t kind)
{
    return kind == DVZ_MATH_NODE_ROOT || kind == DVZ_MATH_NODE_MATH ||
           kind == DVZ_MATH_NODE_GROUP || kind == DVZ_MATH_NODE_OPERATORNAME ||
           kind == DVZ_MATH_NODE_AUTODELIM || kind == DVZ_MATH_NODE_BOLDSYMBOL;
}

/* Number of a/b/c node links a kind uses. */
static uint32_t _child_links(uint32_t kind)
{
    switch (kind)
    {
    case DVZ_MATH_NODE_SUBSUPER:
        return 3;
    case DVZ_MATH_NODE_GENFRAC:
    case DVZ_MATH_NODE_SQRT:
    case DVZ_MATH_NODE_OVERSET:
    case DVZ_MATH_NODE_UNDERSET:
        return 2;
    case DVZ_MATH_NODE_OVERLINE:
    case DVZ_MATH_NODE_UNDERLINE:
    case DVZ_MATH_NODE_ACCENT:
    case DVZ_MATH_NODE_PHANTOM:
    case DVZ_MATH_NODE_LLAP:
    case DVZ_MATH_NODE_RLAP:
        return 1;
    default:
        return 0;
    }
}

static void _check_link(uint32_t index, uint32_t count)
{
    if (index != DVZ_MATH_NIL && index >= count)
    {
        fprintf(stderr, "AST link %u outside %u nodes\n", index, count);
        abort();
    }
}

/* Walk from `index`; every reachable node is visited once (a tree), within the depth bound. */
static void _walk(const DvzMathList* ast, uint32_t index, uint32_t depth, uint32_t length)
{
    if (index == DVZ_MATH_NIL)
        return;
    _check_link(index, ast->node_count);
    // Each group, script or fraction opens at most one parser level; allow the node levels in
    // between (a list holds its children one level down).
    if (depth > 4u * DVZ_MATH_MAX_DEPTH + 8u)
    {
        fprintf(stderr, "AST deeper than the parser depth limit allows\n");
        abort();
    }
    if (SEEN[index]++)
    {
        fprintf(stderr, "AST node %u reached twice\n", index);
        abort();
    }
    const DvzMathNode* node = &ast->nodes[index];
    if (node->kind == DVZ_MATH_NODE_NONE || node->kind >= DVZ_MATH_NODE_KIND_COUNT)
        abort();
    if ((uint64_t)node->src + node->len > length)
    {
        fprintf(stderr, "AST node %u span %u+%u outside %u bytes\n", index, node->src, node->len,
                length);
        abort();
    }
    if (_is_list(node->kind))
    {
        uint32_t guard = 0;
        for (uint32_t c = node->first; c != DVZ_MATH_NIL; c = ast->nodes[c].next)
        {
            _check_link(c, ast->node_count);
            if (++guard > ast->node_count)
                abort();
            _walk(ast, c, depth + 1, length);
        }
    }
    uint32_t links = _child_links(node->kind);
    const uint16_t child[3] = {node->a, node->b, node->c};
    for (uint32_t k = 0; k < links; k++)
        _walk(ast, child[k], depth + 1, length);
}

static void _check_ast(const char* s, uint32_t n)
{
    DvzMathError err = {0};
    memset(&AST, 0, sizeof(AST));
    bool ok = _math_parse(s, n, &AST, &err);
    if (n > DVZ_MATH_MAX_INPUT_BYTES)
    {
        if (ok || err.code != DVZ_MATH_LIMIT_LENGTH)
        {
            fprintf(stderr, "%u-byte input not refused with limit.length\n", n);
            abort();
        }
    }
    else if (!ok && err.code == DVZ_MATH_LIMIT_LENGTH)
    {
        fprintf(stderr, "%u-byte input refused with limit.length\n", n);
        abort();
    }
    DvzMathError lerr = {0};
    bool laid = _layout(s, n, &SET, NUM_GLYPHS, &lerr);
    if (!ok)
    {
        _check_refusal(&err, n);
        // The parser runs first in layout: its refusal is the layout refusal.
        if (laid || lerr.code != err.code || lerr.byte_offset != err.byte_offset)
        {
            fprintf(stderr, "parse refusal %u@%u but layout %s %u@%u\n", err.code,
                    err.byte_offset, laid ? "accepted" : "refused", lerr.code, lerr.byte_offset);
            abort();
        }
        return;
    }
    if (AST.node_count == 0 || AST.node_count > DVZ_MATH_MAX_NODES || AST.root >= AST.node_count)
        abort();
    memset(SEEN, 0, sizeof(SEEN));
    _walk(&AST, AST.root, 0, n);
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1)
        return 0;
    if ((data[0] & 1u) == 0)
    {
        // Mode A: copy so ASan catches any read past the given length.
        size_t n = size - 1;
        char* s = (char*)malloc(n > 0 ? n : 1);
        memcpy(s, data + 1, n);
        _check_ast(s, (uint32_t)n);
        free(s);
        return 0;
    }
    if ((data[0] & 3u) == 3u)
    {
        // Mode C: corrupt a window of the format-14 cmap subtable.
        const DvzMathFace* mf = &FACES[DVZ_MATH_FACE_MATH];
        if (size < 3 || mf->cmap14 == 0 || mf->cmap14_length == 0)
            return 0;
        long msize = SIZES[DVZ_MATH_FACE_MATH];
        memcpy(MUTANT, BYTES[DVZ_MATH_FACE_MATH], (size_t)msize);
        uint32_t o = mf->cmap14 + (_be16(data + 1) % mf->cmap14_length);
        for (size_t i = 3; i < size && o < mf->cmap14 + mf->cmap14_length; i++, o++)
            MUTANT[o] = data[i];
        DvzMathFace cface = {0};
        if (!_math_face_init(&cface, MUTANT, (uint64_t)msize))
            return 0;
        DvzMathFontSet cset = SET;
        cset.faces[DVZ_MATH_FACE_MATH] = &cface;
        cset.digest ^= 0x7f4a7c159e3779b9ull;
        for (size_t i = 0; i < sizeof(CALLIGRAPHIC) / sizeof(CALLIGRAPHIC[0]); i++)
            _layout(CALLIGRAPHIC[i], (uint32_t)strlen(CALLIGRAPHIC[i]), &cset, NUM_GLYPHS, NULL);
        _math_face_release(&cface);
        return 0;
    }
    // Mode B: corrupt a window of the MATH table (offset from two bytes, payload after them).
    const DvzMathFace* math = &FACES[DVZ_MATH_FACE_MATH];
    if (size < 3 || math->math_table == 0 || math->math_length == 0)
        return 0;
    long fsize = SIZES[DVZ_MATH_FACE_MATH];
    memcpy(MUTANT, BYTES[DVZ_MATH_FACE_MATH], (size_t)fsize);
    uint32_t off = math->math_table + (_be16(data + 1) % math->math_length);
    for (size_t i = 3; i < size && off < math->math_table + math->math_length; i++, off++)
        MUTANT[off] = data[i];
    DvzMathFace face = {0};
    if (!_math_face_init(&face, MUTANT, (uint64_t)fsize))
        return 0;
    DvzMathFontSet set = SET;
    set.faces[DVZ_MATH_FACE_MATH] = &face;
    set.digest ^= 0x9e3779b97f4a7c15ull;
    for (size_t i = 0; i < sizeof(STRETCHY) / sizeof(STRETCHY[0]); i++)
        _layout(STRETCHY[i], (uint32_t)strlen(STRETCHY[i]), &set, NUM_GLYPHS, NULL);
    _math_face_release(&face);
    return 0;
}
