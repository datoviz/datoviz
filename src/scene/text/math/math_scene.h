/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene formula state: role font sets, glyph-id atlas and glyph-run cache                     */
/*************************************************************************************************/

/*
 * One lazily created state per scene. It owns:
 *   - role font sets resolved from scene fonts (borrowed bytes, rebuilt when a font is released),
 *   - one glyph-id SDF atlas with at most DVZ_MATH_ATLAS_MAX_SLOTS slots, separate from the
 *     codepoint atlases; a formula whose glyphs do not all fit is refused as a whole
 *     (text.atlas.glyph_slot_full) and the slots already used never move,
 *   - a cache of laid-out glyph runs keyed by string and font-set digest. Runs are in em units,
 *     so text size, DPI and device scale never invalidate them.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "glyph_run.h"
#include "math_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DvzScene DvzScene;
typedef struct DvzFont DvzFont;
typedef struct DvzSampledField DvzSampledField;

#define DVZ_MATH_ATLAS_MAX_SLOTS 256u
#define DVZ_MATH_ATLAS_WIDTH     1024u
#define DVZ_MATH_ATLAS_HEIGHT    1024u
#define DVZ_MATH_ATLAS_EM_PX     40.0f
#define DVZ_MATH_ATLAS_PADDING   5
#define DVZ_MATH_ATLAS_ONEDGE    128u
#define DVZ_MATH_ATLAS_MSDF_RANGE_PX 5.0f
#define DVZ_MATH_RUN_CACHE_SIZE  128u

/*
 * Raster recipe of the formula glyph-id atlas. MTSDF is used when the requested text renderer
 * resolves to MSDF and the build has msdfgen (DVZ_HAS_MSDF_ATLAS). Otherwise formulas realize as
 * STB SDF; an MSDF request that realizes as SDF is a declared adaptation (warning
 * "text.renderer.msdf_adapted_sdf", stats.msdf_adaptations, SDF_ALPHA encoding on the visual).
 */
typedef enum
{
    DVZ_MATH_ATLAS_SDF = 0,
    DVZ_MATH_ATLAS_MTSDF = 1,
    DVZ_MATH_ATLAS_RECIPE_COUNT = 2,
} DvzMathAtlasRecipe;

typedef struct DvzMathAtlasSlot DvzMathAtlasSlot;
struct DvzMathAtlasSlot
{
    uint64_t face_digest;
    uint32_t glyph_id;
    bool empty;      // no ink (spaces): nothing to draw
    float uv[4];     // normalized atlas UV (u0, v0, u1, v1)
    float plane[4];  // quad relative to the pen position, in em, y down (x0, y0, x1, y1)
};

typedef struct DvzMathSceneStats DvzMathSceneStats;
struct DvzMathSceneStats
{
    uint64_t run_hits;
    uint64_t run_misses;
    uint64_t layouts;
    uint32_t slot_count;      // over every recipe page
    uint32_t mtsdf_slot_count; // MTSDF page only
    uint64_t slot_refusals;
    uint64_t atlas_uploads;
    uint64_t msdf_adaptations; // MSDF requests realized as SDF
};

/* _math_scene_destroy() and _math_scene_forget_font() are declared in text/text_internal.h. */

/*
 * Scene-free role font set made of the built-in faces (Source Sans 3 regular, italic, bold and
 * bold italic, Source Code Pro, Noto Sans Math). It lets the markup check lay out a formula with
 * the default fonts, so missing glyphs and layout limits are reported before any scene exists.
 */
typedef struct DvzMathDefaultFonts DvzMathDefaultFonts;
struct DvzMathDefaultFonts
{
    DvzMathFontSet set;
    DvzMathFace faces[DVZ_MATH_FACE_COUNT];
    void* owned[DVZ_MATH_FACE_COUNT];
};

bool _math_default_fonts_open(DvzMathDefaultFonts* fonts);
void _math_default_fonts_close(DvzMathDefaultFonts* fonts);

/* Resolve the role font set whose regular face is `regular` (NULL: the scene default sans). */
const DvzMathFontSet* _math_scene_fontset(DvzScene* scene, DvzFont* regular);

/* Ascent and descent (positive) of the font set's regular face, in em. */
void _math_scene_fontset_line(const DvzMathFontSet* fonts, float* out_ascent, float* out_descent);

/*
 * Lay out one formula string, from the cache when possible. `px_per_em` is the drawn size in
 * output (physical) pixels: the size times the screen scale when drawing, the size when measuring
 * without a device. Only strings with an explicit \genfrac rule depend on it; their runs are
 * cached per size. The returned run stays valid until the next call that lays out another string.
 * Returns NULL and fills `err` on refusal.
 */
const DvzGlyphRun* _math_scene_run(
    DvzScene* scene, const DvzMathFontSet* fonts, const char* string, float px_per_em,
    DvzMathError* err, DvzMathLayoutStats* stats);

/* Recipe for a renderer request; *out_adapted is set when MSDF was asked but SDF is realized. */
DvzMathAtlasRecipe _math_scene_atlas_recipe(bool want_msdf, bool* out_adapted);

/* Count one MSDF request realized as SDF (see DvzMathAtlasRecipe). */
void _math_scene_note_adaptation(DvzScene* scene);

/* Make sure every glyph of the run has a slot in the recipe page; refuse the whole run when they
 * do not fit. */
bool _math_scene_atlas_reserve(
    DvzScene* scene, const DvzMathFontSet* fonts, const DvzGlyphRun* run,
    DvzMathAtlasRecipe recipe, DvzMathError* err);

/* Atlas slot of one run glyph in the recipe page (NULL when it has none). */
const DvzMathAtlasSlot* _math_scene_atlas_slot(
    DvzScene* scene, const DvzMathFontSet* fonts, const DvzGlyphRunGlyph* glyph,
    DvzMathAtlasRecipe recipe);

/* The recipe page field, its distance range in atlas pixels, its glyph shader encoding, and the
 * content generation shared by every page. */
DvzSampledField* _math_scene_atlas_field(DvzScene* scene, DvzMathAtlasRecipe recipe);
float _math_scene_atlas_range_px(DvzMathAtlasRecipe recipe);
uint32_t _math_scene_atlas_encoding(DvzMathAtlasRecipe recipe); // DvzTextAtlasEncoding
uint64_t _math_scene_atlas_generation(DvzScene* scene);

/* Counters for tests and diagnostics. */
DvzMathSceneStats _math_scene_stats(DvzScene* scene);

#ifdef __cplusplus
}
#endif
