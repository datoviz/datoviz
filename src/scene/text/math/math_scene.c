/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene formula state: role font sets, glyph-id atlas and glyph-run cache                     */
/*************************************************************************************************/

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/text_internal.h"
#include "datoviz/scene.h"
#include "math_scene.h"
#include "text/text_atlas_product_internal.h"
#include "text/text_internal.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

#define DVZ_MATH_SCENE_MAX_SETS 8u

typedef struct DvzMathSceneSet DvzMathSceneSet;
struct DvzMathSceneSet
{
    bool active;
    DvzFont* regular;                      // resolved regular role font (key)
    DvzFont* fonts[DVZ_MATH_FACE_COUNT];   // borrowed scene fonts
    const void* bytes[DVZ_MATH_FACE_COUNT]; // their bytes when the faces were built
    DvzMathFace faces[DVZ_MATH_FACE_COUNT];
    DvzMathFontSet set;
};

typedef struct DvzMathRunEntry DvzMathRunEntry;
struct DvzMathRunEntry
{
    bool active;
    uint64_t key;
    uint64_t set_digest;
    uint64_t last_use;
    char* string;
    bool ok;
    bool px_sensitive; // explicit \genfrac rule: the entry holds the layout at `px_per_em` only
    double px_per_em;
    DvzGlyphRun run;
    DvzMathError err;
    DvzMathLayoutStats stats;
};

/*
 * One glyph-id atlas page per raster recipe. Slots are keyed by (font digest, glyph id) inside the
 * page, so the full key is (font digest, glyph id, recipe). Each page has its own 256-slot limit.
 *   SDF:   RGBA8 with the STB SDF in every channel, like the STB codepoint atlas.
 *   MTSDF: RGBA8 msdfgen MTSDF (RGB multi-channel, A true distance), like the MSDF product atlas.
 */
typedef struct DvzMathAtlasPage DvzMathAtlasPage;
struct DvzMathAtlasPage
{
    DvzSampledField* field;
    uint8_t* rgba;
    uint32_t shelf_x, shelf_y, shelf_h;
    uint32_t slot_count;
    DvzMathAtlasSlot slots[DVZ_MATH_ATLAS_MAX_SLOTS];
};

typedef struct DvzMathScene DvzMathScene;
struct DvzMathScene
{
    DvzMathSceneSet sets[DVZ_MATH_SCENE_MAX_SETS];

    DvzMathAtlasPage pages[DVZ_MATH_ATLAS_RECIPE_COUNT];
    uint64_t generation; // bumped by every upload to any page

    DvzMathRunEntry runs[DVZ_MATH_RUN_CACHE_SIZE];
    uint64_t tick;
    DvzMathSceneStats stats;
};



/*************************************************************************************************/
/*  State                                                                                        */
/*************************************************************************************************/

static DvzMathScene* _state(DvzScene* scene, bool create)
{
    if (scene == NULL)
        return NULL;
    if (scene->math == NULL && create)
        scene->math = (DvzMathScene*)dvz_calloc(1, sizeof(DvzMathScene));
    return scene->math;
}



static void _set_release(DvzMathSceneSet* set)
{
    for (uint32_t i = 0; i < DVZ_MATH_FACE_COUNT; i++)
        _math_face_release(&set->faces[i]);
    memset(set, 0, sizeof(*set));
}



void _math_scene_destroy(DvzScene* scene)
{
    DvzMathScene* ms = _state(scene, false);
    if (ms == NULL)
        return;
    for (uint32_t i = 0; i < DVZ_MATH_SCENE_MAX_SETS; i++)
        _set_release(&ms->sets[i]);
    for (uint32_t i = 0; i < DVZ_MATH_RUN_CACHE_SIZE; i++)
    {
        _glyph_run_release(&ms->runs[i].run);
        dvz_free(ms->runs[i].string);
    }
    for (uint32_t r = 0; r < DVZ_MATH_ATLAS_RECIPE_COUNT; r++)
    {
        if (ms->pages[r].field != NULL)
            dvz_sampled_field_destroy(ms->pages[r].field);
        dvz_free(ms->pages[r].rgba);
    }
    dvz_free(ms);
    scene->math = NULL;
}



void _math_scene_forget_font(DvzScene* scene, const DvzFont* font)
{
    DvzMathScene* ms = _state(scene, false);
    if (ms == NULL || font == NULL)
        return;
    for (uint32_t i = 0; i < DVZ_MATH_SCENE_MAX_SETS; i++)
    {
        DvzMathSceneSet* set = &ms->sets[i];
        if (!set->active)
            continue;
        bool uses = set->regular == font;
        for (uint32_t f = 0; f < DVZ_MATH_FACE_COUNT; f++)
            uses = uses || set->fonts[f] == font;
        if (uses)
            _set_release(set);
    }
}



/*************************************************************************************************/
/*  Role font sets                                                                               */
/*************************************************************************************************/

static DvzFont* _find_builtin_font(DvzScene* scene, const char* family, const char* style)
{
    for (uint32_t i = 0; i < scene->font_count; i++)
    {
        DvzFont* font = &scene->fonts[i];
        if (font->scene == scene && font->path[0] == '\0' && strcmp(font->family, family) == 0 &&
            strcmp(font->style, style) == 0)
            return font;
    }
    DvzFontDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzFontDesc),
        .family = family,
        .style = style,
    };
    return dvz_font(scene, &desc);
}



/*
 * Role faces: the regular role is the label's resolved font. Italic, bold and bold italic come
 * from the regular font's family when it is a built-in Source Sans 3 face, otherwise from the
 * scene's built-in Source Sans 3 faces, like rich text blocks. Mono is Source Code Pro and every
 * other symbol comes from Noto Sans Math.
 */
static bool _set_build(DvzScene* scene, DvzMathSceneSet* set, DvzFont* regular)
{
    memset(set, 0, sizeof(*set));
    set->regular = regular;
    set->fonts[DVZ_MATH_FACE_REGULAR] = regular;
    set->fonts[DVZ_MATH_FACE_ITALIC] = _find_builtin_font(scene, "Source Sans 3", "Italic");
    set->fonts[DVZ_MATH_FACE_BOLD] = _find_builtin_font(scene, "Source Sans 3", "Bold");
    set->fonts[DVZ_MATH_FACE_BOLD_ITALIC] =
        _find_builtin_font(scene, "Source Sans 3", "Bold Italic");
    set->fonts[DVZ_MATH_FACE_MONO] = _find_builtin_font(scene, "Source Code Pro", "Regular");
    set->fonts[DVZ_MATH_FACE_MATH] = _find_builtin_font(scene, "Noto Sans Math", "Regular");
    uint64_t digest = 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < DVZ_MATH_FACE_COUNT; i++)
    {
        DvzFont* font = set->fonts[i];
        if (font == NULL || !_scene_font_ensure_bytes(font) ||
            !_math_face_init(&set->faces[i], font->ttf_bytes, font->ttf_size))
        {
            log_error("formula role face %u is unavailable", i);
            _set_release(set);
            return false;
        }
        set->bytes[i] = font->ttf_bytes;
        set->set.faces[i] = &set->faces[i];
        digest = _math_fnv1a(&set->faces[i].digest, sizeof(uint64_t), digest);
    }
    set->set.digest = digest;
    set->active = true;
    return true;
}



static bool _set_valid(const DvzMathSceneSet* set)
{
    if (!set->active)
        return false;
    for (uint32_t i = 0; i < DVZ_MATH_FACE_COUNT; i++)
    {
        const DvzFont* font = set->fonts[i];
        if (font == NULL || font->ttf_bytes != set->bytes[i] || font->ttf_bytes == NULL)
            return false;
    }
    return true;
}



bool _math_default_fonts_open(DvzMathDefaultFonts* fonts)
{
    static const uint32_t SOURCES[DVZ_MATH_FACE_COUNT] = {
        DVZ_FONT_SOURCE_SOURCE_SANS_3_REGULAR,     DVZ_FONT_SOURCE_SOURCE_SANS_3_ITALIC,
        DVZ_FONT_SOURCE_SOURCE_SANS_3_BOLD,        DVZ_FONT_SOURCE_SOURCE_SANS_3_BOLD_ITALIC,
        DVZ_FONT_SOURCE_SOURCE_CODE_PRO_REGULAR,   DVZ_FONT_SOURCE_NOTO_SANS_MATH_REGULAR,
    };
    if (fonts == NULL)
        return false;
    memset(fonts, 0, sizeof(*fonts));
    uint64_t digest = 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < DVZ_MATH_FACE_COUNT; i++)
    {
        DvzSize size = 0;
        const void* bytes = _scene_builtin_font_view(SOURCES[i], &size, &fonts->owned[i]);
        if (bytes == NULL || !_math_face_init(&fonts->faces[i], bytes, size))
        {
            _math_default_fonts_close(fonts);
            return false;
        }
        fonts->set.faces[i] = &fonts->faces[i];
        digest = _math_fnv1a(&fonts->faces[i].digest, sizeof(uint64_t), digest);
    }
    fonts->set.digest = digest;
    return true;
}



void _math_default_fonts_close(DvzMathDefaultFonts* fonts)
{
    if (fonts == NULL)
        return;
    for (uint32_t i = 0; i < DVZ_MATH_FACE_COUNT; i++)
    {
        _math_face_release(&fonts->faces[i]);
        dvz_free(fonts->owned[i]);
    }
    memset(fonts, 0, sizeof(*fonts));
}



const DvzMathFontSet* _math_scene_fontset(DvzScene* scene, DvzFont* regular)
{
    DvzMathScene* ms = _state(scene, true);
    if (ms == NULL)
        return NULL;
    if (regular == NULL)
    {
        DvzTextStyle style = {DVZ_STRUCT_INIT_FIELDS(DvzTextStyle)};
        regular = _text_sdf_font(scene, &style);
    }
    if (regular == NULL)
        return NULL;
    DvzMathSceneSet* free_slot = NULL;
    for (uint32_t i = 0; i < DVZ_MATH_SCENE_MAX_SETS; i++)
    {
        DvzMathSceneSet* set = &ms->sets[i];
        if (set->active && set->regular == regular)
        {
            if (_set_valid(set))
                return &set->set;
            _set_release(set);
        }
        if (!set->active && free_slot == NULL)
            free_slot = set;
    }
    if (free_slot == NULL)
    {
        // Every slot is in use by another regular font: recycle the first one.
        free_slot = &ms->sets[0];
        _set_release(free_slot);
    }
    return _set_build(scene, free_slot, regular) ? &free_slot->set : NULL;
}



void _math_scene_fontset_line(const DvzMathFontSet* fonts, float* out_ascent, float* out_descent)
{
    float ascent = 0.8f;
    float descent = 0.2f;
    if (fonts != NULL && fonts->faces[DVZ_MATH_FACE_REGULAR] != NULL)
    {
        ascent = fonts->faces[DVZ_MATH_FACE_REGULAR]->ascent;
        descent = fonts->faces[DVZ_MATH_FACE_REGULAR]->descent;
    }
    if (out_ascent != NULL)
        *out_ascent = ascent;
    if (out_descent != NULL)
        *out_descent = descent;
}



/*************************************************************************************************/
/*  Glyph-run cache                                                                              */
/*************************************************************************************************/

static void _entry_release(DvzMathRunEntry* entry)
{
    _glyph_run_release(&entry->run);
    dvz_free(entry->string);
    memset(entry, 0, sizeof(*entry));
}



const DvzGlyphRun* _math_scene_run(
    DvzScene* scene, const DvzMathFontSet* fonts, const char* string, float px_per_em,
    DvzMathError* err, DvzMathLayoutStats* stats)
{
    DvzMathError local = {0};
    if (err == NULL)
        err = &local;
    memset(err, 0, sizeof(*err));
    DvzMathScene* ms = _state(scene, true);
    if (ms == NULL || fonts == NULL || string == NULL)
    {
        _math_error_set(err, DVZ_MATH_INTERNAL, 0, "state", "formula state unavailable");
        return NULL;
    }
    if (!isfinite(px_per_em) || !(px_per_em > 0.0f))
    {
        _math_error_set(err, DVZ_MATH_INTERNAL, 0, "size", "invalid formula size");
        return NULL;
    }
    size_t length = strlen(string);
    if (length > DVZ_MATH_MAX_INPUT_BYTES)
    {
        _math_error_set(
            err, DVZ_MATH_LIMIT_LENGTH, DVZ_MATH_MAX_INPUT_BYTES, "length",
            "formula strings are limited to 1024 bytes");
        return NULL;
    }
    uint64_t key = _math_fnv1a(string, length, fonts->digest);
    ms->tick++;
    DvzMathRunEntry* victim = NULL;
    for (uint32_t i = 0; i < DVZ_MATH_RUN_CACHE_SIZE; i++)
    {
        DvzMathRunEntry* entry = &ms->runs[i];
        // Runs without an explicit \genfrac rule are size independent and shared by every size.
        if (entry->active && entry->key == key && entry->set_digest == fonts->digest &&
            (!entry->px_sensitive || entry->px_per_em == (double)px_per_em) &&
            strcmp(entry->string, string) == 0)
        {
            entry->last_use = ms->tick;
            ms->stats.run_hits++;
            if (stats != NULL)
                *stats = entry->stats;
            if (!entry->ok)
            {
                *err = entry->err;
                return NULL;
            }
            return &entry->run;
        }
        // Reuse a free entry first, then the least recently used one.
        if (!entry->active)
        {
            if (victim == NULL || victim->active)
                victim = entry;
        }
        else if (victim == NULL || (victim->active && entry->last_use < victim->last_use))
        {
            victim = entry;
        }
    }

    ms->stats.run_misses++;
    ms->stats.layouts++;
    _entry_release(victim);
    victim->string = (char*)dvz_malloc(length + 1);
    if (victim->string == NULL)
    {
        _math_error_set(err, DVZ_MATH_INTERNAL, 0, "memory", "formula cache allocation failed");
        return NULL;
    }
    memcpy(victim->string, string, length + 1);
    victim->active = true;
    victim->key = key;
    victim->set_digest = fonts->digest;
    victim->last_use = ms->tick;
    victim->px_per_em = (double)px_per_em;
    victim->ok = _math_layout_string(
        string, (uint32_t)length, fonts, victim->px_per_em, &victim->run, &victim->stats,
        &victim->err);
    victim->px_sensitive = victim->run.px_sensitive;
    // Size-dependent runs get a size-qualified run key, so two sizes never share a run identity.
    uint64_t px_bits = 0;
    memcpy(&px_bits, &victim->px_per_em, sizeof(px_bits));
    victim->run.key = victim->px_sensitive ? _math_fnv1a((const char*)&px_bits, sizeof(px_bits), key)
                                           : key;
    if (stats != NULL)
        *stats = victim->stats;
    if (!victim->ok)
    {
        _glyph_run_release(&victim->run);
        *err = victim->err;
        return NULL;
    }
    return &victim->run;
}



/*************************************************************************************************/
/*  Glyph-id atlas                                                                               */
/*************************************************************************************************/

static const DvzMathAtlasSlot* _slot_find(
    const DvzMathAtlasPage* page, uint64_t digest, uint32_t gid)
{
    for (uint32_t i = 0; i < page->slot_count; i++)
    {
        if (page->slots[i].face_digest == digest && page->slots[i].glyph_id == gid)
            return &page->slots[i];
    }
    return NULL;
}



static DvzMathAtlasPage* _page(DvzMathScene* ms, DvzMathAtlasRecipe recipe)
{
    if (ms == NULL || (uint32_t)recipe >= DVZ_MATH_ATLAS_RECIPE_COUNT)
        return NULL;
    return &ms->pages[recipe];
}



DvzMathAtlasRecipe _math_scene_atlas_recipe(bool want_msdf, bool* out_adapted)
{
    bool msdf = want_msdf && _text_glyph_mtsdf_available();
    if (out_adapted != NULL)
        *out_adapted = want_msdf && !msdf;
    return msdf ? DVZ_MATH_ATLAS_MTSDF : DVZ_MATH_ATLAS_SDF;
}



static bool _atlas_ensure(DvzScene* scene, DvzMathAtlasPage* ms)
{
    if (ms->rgba != NULL && ms->field != NULL)
        return true;
    uint64_t bytes = (uint64_t)DVZ_MATH_ATLAS_WIDTH * DVZ_MATH_ATLAS_HEIGHT * 4u;
    ms->rgba = (uint8_t*)dvz_calloc((DvzSize)bytes, 1);
    if (ms->rgba == NULL)
        return false;
    DvzSampledFieldDesc desc = dvz_sampled_field_desc();
    desc.width = DVZ_MATH_ATLAS_WIDTH;
    desc.height = DVZ_MATH_ATLAS_HEIGHT;
    ms->field = dvz_sampled_field(scene, &desc);
    DvzFieldDataView view = dvz_field_data_view();
    view.data = ms->rgba;
    view.bytes_per_row = (uint64_t)DVZ_MATH_ATLAS_WIDTH * 4u;
    view.rows_per_image = DVZ_MATH_ATLAS_HEIGHT;
    if (ms->field == NULL || dvz_sampled_field_set_data(ms->field, &view) != DVZ_OK)
    {
        if (ms->field != NULL)
            dvz_sampled_field_destroy(ms->field);
        ms->field = NULL;
        dvz_free(ms->rgba);
        ms->rgba = NULL;
        return false;
    }
    ms->shelf_x = 0;
    ms->shelf_y = 0;
    ms->shelf_h = 0;
    return true;
}



typedef struct
{
    uint32_t face;
    uint32_t glyph_id;
    uint64_t digest;
    uint8_t* sdf; // STB SDF (one channel) or MTSDF (RGBA) bitmap, by recipe
    int w, h, xoff, yoff;
    uint32_t x, y;
} DvzMathPending;



/* Shelf placement of one w x h cell; returns false when the atlas page is full. */
static bool _shelf_place(
    uint32_t* sx, uint32_t* sy, uint32_t* sh, uint32_t w, uint32_t h, uint32_t* out_x,
    uint32_t* out_y)
{
    const uint32_t gap = 1u;
    if (w + gap > DVZ_MATH_ATLAS_WIDTH || h + gap > DVZ_MATH_ATLAS_HEIGHT)
        return false;
    if (*sx + w + gap > DVZ_MATH_ATLAS_WIDTH)
    {
        *sy += *sh;
        *sx = 0;
        *sh = 0;
    }
    if (*sy + h + gap > DVZ_MATH_ATLAS_HEIGHT)
        return false;
    *out_x = *sx;
    *out_y = *sy;
    *sx += w + gap;
    if (h + gap > *sh)
        *sh = h + gap;
    return true;
}



static void _pending_free(DvzMathAtlasRecipe recipe, uint8_t* bitmap)
{
    if (recipe == DVZ_MATH_ATLAS_MTSDF)
        dvz_free(bitmap);
    else
        _math_face_free_bitmap(bitmap);
}



bool _math_scene_atlas_reserve(
    DvzScene* scene, const DvzMathFontSet* fonts, const DvzGlyphRun* run,
    DvzMathAtlasRecipe recipe, DvzMathError* err)
{
    DvzMathError local = {0};
    if (err == NULL)
        err = &local;
    DvzMathScene* scene_state = _state(scene, true);
    DvzMathAtlasPage* ms = _page(scene_state, recipe);
    if (ms == NULL || fonts == NULL || run == NULL || !_atlas_ensure(scene, ms))
    {
        _math_error_set(err, DVZ_MATH_INTERNAL, 0, "atlas", "formula atlas unavailable");
        return false;
    }

    // Collect the distinct glyphs that have no slot yet.
    DvzMathPending pending[DVZ_MATH_ATLAS_MAX_SLOTS];
    uint32_t pending_count = 0;
    bool full = false;
    for (uint32_t i = 0; i < run->glyph_count && !full; i++)
    {
        const DvzGlyphRunGlyph* g = &run->glyphs[i];
        if (g->face >= DVZ_MATH_FACE_COUNT || fonts->faces[g->face] == NULL)
        {
            _math_error_set(err, DVZ_MATH_INTERNAL, 0, "face", "glyph run face out of range");
            return false;
        }
        uint64_t digest = fonts->faces[g->face]->digest;
        if (_slot_find(ms, digest, g->glyph_id) != NULL)
            continue;
        bool seen = false;
        for (uint32_t k = 0; k < pending_count && !seen; k++)
            seen = pending[k].digest == digest && pending[k].glyph_id == g->glyph_id;
        if (seen)
            continue;
        if (ms->slot_count + pending_count >= DVZ_MATH_ATLAS_MAX_SLOTS)
        {
            full = true;
            break;
        }
        pending[pending_count] = (DvzMathPending){
            .face = g->face, .glyph_id = g->glyph_id, .digest = digest};
        pending_count++;
    }
    if (full)
    {
        scene_state->stats.slot_refusals++;
        _math_error_set(
            err, DVZ_MATH_ATLAS_SLOT_FULL, 0, "glyph_slot_full",
            "the formula glyph atlas has no free slot for this item");
        return false;
    }
    if (pending_count == 0)
        return true;

    // Raster and place every pending glyph before touching the atlas, so a refusal leaves it
    // unchanged.
    const float dist_scale = (float)DVZ_MATH_ATLAS_ONEDGE / (float)DVZ_MATH_ATLAS_PADDING;
    uint32_t sx = ms->shelf_x, sy = ms->shelf_y, sh = ms->shelf_h;
    bool ok = true;
    bool raster_failed = false;
    DvzGlyphMtsdfFont* mtsdf[DVZ_MATH_FACE_COUNT] = {0};
    for (uint32_t k = 0; k < pending_count && ok; k++)
    {
        DvzMathPending* p = &pending[k];
        const DvzMathFace* face = fonts->faces[p->face];
        if (recipe == DVZ_MATH_ATLAS_MTSDF)
        {
            if (mtsdf[p->face] == NULL)
                mtsdf[p->face] = _text_glyph_mtsdf_open(face->bytes, face->size);
            if (mtsdf[p->face] == NULL ||
                !_text_glyph_mtsdf(
                    mtsdf[p->face], p->glyph_id, DVZ_MATH_ATLAS_EM_PX,
                    DVZ_MATH_ATLAS_MSDF_RANGE_PX, &p->sdf, &p->w, &p->h, &p->xoff, &p->yoff))
            {
                raster_failed = true;
                ok = false;
                break;
            }
        }
        else
        {
            p->sdf = _math_face_glyph_sdf(
                face, p->glyph_id, DVZ_MATH_ATLAS_EM_PX, DVZ_MATH_ATLAS_PADDING,
                (uint8_t)DVZ_MATH_ATLAS_ONEDGE, dist_scale, &p->w, &p->h, &p->xoff, &p->yoff);
        }
        if (p->sdf == NULL || p->w <= 0 || p->h <= 0)
            continue;
        ok = _shelf_place(&sx, &sy, &sh, (uint32_t)p->w, (uint32_t)p->h, &p->x, &p->y);
    }
    for (uint32_t f = 0; f < DVZ_MATH_FACE_COUNT; f++)
        _text_glyph_mtsdf_close(mtsdf[f]);
    if (raster_failed)
    {
        for (uint32_t k = 0; k < pending_count; k++)
            _pending_free(recipe, pending[k].sdf);
        _math_error_set(
            err, DVZ_MATH_INTERNAL, 0, "atlas", "formula glyph MTSDF rasterization failed");
        return false;
    }
    if (!ok)
    {
        for (uint32_t k = 0; k < pending_count; k++)
            _pending_free(recipe, pending[k].sdf);
        scene_state->stats.slot_refusals++;
        _math_error_set(
            err, DVZ_MATH_ATLAS_SLOT_FULL, 0, "glyph_slot_full",
            "the formula glyph atlas has no room left for this item");
        return false;
    }

    uint32_t y_min = DVZ_MATH_ATLAS_HEIGHT, y_max = 0;
    for (uint32_t k = 0; k < pending_count; k++)
    {
        DvzMathPending* p = &pending[k];
        DvzMathAtlasSlot* slot = &ms->slots[ms->slot_count++];
        memset(slot, 0, sizeof(*slot));
        slot->face_digest = p->digest;
        slot->glyph_id = p->glyph_id;
        if (p->sdf == NULL || p->w <= 0 || p->h <= 0)
        {
            slot->empty = true;
            _pending_free(recipe, p->sdf);
            continue;
        }
        for (int gy = 0; gy < p->h; gy++)
        {
            uint8_t* row = ms->rgba + ((uint64_t)(p->y + (uint32_t)gy) * DVZ_MATH_ATLAS_WIDTH +
                                       p->x) * 4u;
            if (recipe == DVZ_MATH_ATLAS_MTSDF)
            {
                memcpy(row, p->sdf + (uint64_t)gy * (uint64_t)p->w * 4u, (size_t)p->w * 4u);
                continue;
            }
            for (int gx = 0; gx < p->w; gx++)
            {
                uint8_t v = p->sdf[gy * p->w + gx];
                row[4 * gx + 0] = v;
                row[4 * gx + 1] = v;
                row[4 * gx + 2] = v;
                row[4 * gx + 3] = v;
            }
        }
        _pending_free(recipe, p->sdf);
        slot->uv[0] = (float)p->x / (float)DVZ_MATH_ATLAS_WIDTH;
        slot->uv[1] = (float)p->y / (float)DVZ_MATH_ATLAS_HEIGHT;
        slot->uv[2] = (float)(p->x + (uint32_t)p->w) / (float)DVZ_MATH_ATLAS_WIDTH;
        slot->uv[3] = (float)(p->y + (uint32_t)p->h) / (float)DVZ_MATH_ATLAS_HEIGHT;
        slot->plane[0] = (float)p->xoff / DVZ_MATH_ATLAS_EM_PX;
        slot->plane[1] = (float)p->yoff / DVZ_MATH_ATLAS_EM_PX;
        slot->plane[2] = (float)(p->xoff + p->w) / DVZ_MATH_ATLAS_EM_PX;
        slot->plane[3] = (float)(p->yoff + p->h) / DVZ_MATH_ATLAS_EM_PX;
        if (p->y < y_min)
            y_min = p->y;
        if (p->y + (uint32_t)p->h > y_max)
            y_max = p->y + (uint32_t)p->h;
    }
    ms->shelf_x = sx;
    ms->shelf_y = sy;
    ms->shelf_h = sh;
    scene_state->stats.slot_count = 0;
    for (uint32_t r = 0; r < DVZ_MATH_ATLAS_RECIPE_COUNT; r++)
        scene_state->stats.slot_count += scene_state->pages[r].slot_count;
    if (recipe == DVZ_MATH_ATLAS_MTSDF)
        scene_state->stats.mtsdf_slot_count = ms->slot_count;

    if (y_max > y_min)
    {
        DvzFieldRegion region = {
            .x = 0, .y = y_min, .z = 0,
            .width = DVZ_MATH_ATLAS_WIDTH, .height = y_max - y_min, .depth = 1};
        DvzFieldDataView view = dvz_field_data_view();
        view.data = ms->rgba + (uint64_t)y_min * DVZ_MATH_ATLAS_WIDTH * 4u;
        view.bytes_per_row = (uint64_t)DVZ_MATH_ATLAS_WIDTH * 4u;
        view.rows_per_image = y_max - y_min;
        if (dvz_sampled_field_update_region(ms->field, region, &view) != DVZ_OK)
        {
            _math_error_set(err, DVZ_MATH_INTERNAL, 0, "atlas", "formula atlas upload failed");
            return false;
        }
        scene_state->stats.atlas_uploads++;
        scene_state->generation++;
    }
    return true;
}



const DvzMathAtlasSlot* _math_scene_atlas_slot(
    DvzScene* scene, const DvzMathFontSet* fonts, const DvzGlyphRunGlyph* glyph,
    DvzMathAtlasRecipe recipe)
{
    DvzMathAtlasPage* page = _page(_state(scene, false), recipe);
    if (page == NULL || fonts == NULL || glyph == NULL || glyph->face >= DVZ_MATH_FACE_COUNT ||
        fonts->faces[glyph->face] == NULL)
        return NULL;
    return _slot_find(page, fonts->faces[glyph->face]->digest, glyph->glyph_id);
}



DvzSampledField* _math_scene_atlas_field(DvzScene* scene, DvzMathAtlasRecipe recipe)
{
    DvzMathAtlasPage* page = _page(_state(scene, false), recipe);
    return page != NULL ? page->field : NULL;
}



float _math_scene_atlas_range_px(DvzMathAtlasRecipe recipe)
{
    // The shader maps one distance unit to this many atlas pixels. The STB SDF keeps the codepoint
    // SDF atlas convention (padding); the MTSDF range follows the MSDF product scaling (4 px at
    // em 32).
    return recipe == DVZ_MATH_ATLAS_MTSDF ? DVZ_MATH_ATLAS_MSDF_RANGE_PX
                                          : (float)DVZ_MATH_ATLAS_PADDING;
}



uint32_t _math_scene_atlas_encoding(DvzMathAtlasRecipe recipe)
{
    return recipe == DVZ_MATH_ATLAS_MTSDF ? (uint32_t)DVZ_TEXT_ATLAS_ENCODING_MSDF_RGB
                                          : (uint32_t)DVZ_TEXT_ATLAS_ENCODING_SDF_ALPHA;
}



void _math_scene_note_adaptation(DvzScene* scene)
{
    DvzMathScene* ms = _state(scene, true);
    if (ms != NULL)
        ms->stats.msdf_adaptations++;
}



uint64_t _math_scene_atlas_generation(DvzScene* scene)
{
    DvzMathScene* ms = _state(scene, false);
    return ms != NULL ? ms->generation : 0;
}



DvzMathSceneStats _math_scene_stats(DvzScene* scene)
{
    DvzMathScene* ms = _state(scene, false);
    DvzMathSceneStats stats = {0};
    if (ms != NULL)
        stats = ms->stats;
    return stats;
}
