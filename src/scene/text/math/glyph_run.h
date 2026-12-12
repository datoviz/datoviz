/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Internal glyph runs                                                                          */
/*************************************************************************************************/

/*
 * A glyph run is a laid-out text item made of glyph ids in role faces and filled rules, in em of
 * the run's size, relative to its baseline origin (x right, y down). It is renderer-internal:
 * GSP ADR-0016 keeps glyph runs, glyph indices and atlas data private, so there is no public
 * glyph-run API and no `text.glyph_run.v1` capability.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DvzGlyphRunGlyph DvzGlyphRunGlyph;
struct DvzGlyphRunGlyph
{
    uint32_t face;     // role slot: 0 regular, 1 italic, 2 bold, 3 bold italic, 4 mono, 5 math
    uint32_t glyph_id; // glyph number in that face
    float x_em, y_em;  // pen position relative to the run origin (baseline), y down
    float scale;       // glyph size relative to the run size (scripts, scaled variants)
    uint32_t codepoint; // source character (assembly parts carry their delimiter's codepoint)
};

typedef struct DvzGlyphRunRule DvzGlyphRunRule;
struct DvzGlyphRunRule
{
    float x_em, y_em, w_em, h_em; // top-left corner (y down) and size
};

typedef struct DvzGlyphRun DvzGlyphRun;
struct DvzGlyphRun
{
    uint32_t glyph_count, rule_count;
    DvzGlyphRunGlyph* glyphs;
    DvzGlyphRunRule* rules;
    float width_em, ascent_em, descent_em;
    uint64_t key; // hash of string, markup and role faces' source digests (and size when below)
    bool px_sensitive; // an explicit \genfrac rule in output pixels: the run depends on the size
};

void _glyph_run_release(DvzGlyphRun* run);

#ifdef __cplusplus
}
#endif
