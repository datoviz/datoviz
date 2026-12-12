/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*
 * Formula engine layout probe.
 *
 * Builds from the engine C sources in src/scene/text/math only, natively or with emscripten for
 * Node, and prints one JSON line per formula: refusal code or extent, glyph ids, positions and
 * rules. The native/WASM parity check compares the two outputs byte for byte. It also prints
 * the DvzTextStyle layout so the wasm32 struct size can be checked.
 *
 * Usage: math_layout_probe <fonts_dir> <formulas.txt>   (one formula per line, UTF-8)
 */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/scene/text/math/math_internal.h"
#include "datoviz/scene/types.h"

static const char* FACE_FILES[DVZ_MATH_FACE_COUNT] = {
    "SourceSans3-Regular.ttf", "SourceSans3-It.ttf",        "SourceSans3-Bold.ttf",
    "SourceSans3-BoldIt.ttf",  "SourceCodePro-Regular.ttf", "NotoSansMath-Regular.ttf",
};

static void* _read(const char* path, long* size)
{
    FILE* f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    void* b = malloc((size_t)*size);
    if (b != NULL && fread(b, 1, (size_t)*size, f) != (size_t)*size)
    {
        free(b);
        b = NULL;
    }
    fclose(f);
    return b;
}

static void _json_string(const char* s, size_t n)
{
    putchar('"');
    for (size_t i = 0; i < n; i++)
    {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\')
            printf("\\%c", c);
        else if (c < 0x20)
            printf("\\u%04x", c);
        else
            putchar(c);
    }
    putchar('"');
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: %s fonts_dir formulas.txt [px_per_em]\n", argv[0]);
        return 2;
    }
    // Output pixels per em; only explicit \genfrac rules depend on it (default: the oracle size).
    double px_per_em = argc > 3 ? strtod(argv[3], NULL) : 100.0;
    static DvzMathFace faces[DVZ_MATH_FACE_COUNT];
    void* bytes[DVZ_MATH_FACE_COUNT] = {0};
    DvzMathFontSet set = {0};
    for (int i = 0; i < DVZ_MATH_FACE_COUNT; i++)
    {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", argv[1], FACE_FILES[i]);
        long size = 0;
        bytes[i] = _read(path, &size);
        if (bytes[i] == NULL || !_math_face_init(&faces[i], bytes[i], (uint64_t)size))
        {
            fprintf(stderr, "cannot load %s\n", path);
            return 1;
        }
        set.faces[i] = &faces[i];
        set.digest = _math_fnv1a(&faces[i].digest, sizeof(uint64_t), set.digest);
    }
    long fsize = 0;
    char* text = (char*)_read(argv[2], &fsize);
    if (text == NULL)
        return 1;
    printf("{\"probe\":\"math_layout_probe.v1\",\"font_set_digest\":\"%016llx\"}\n",
           (unsigned long long)set.digest);
    // ABI line on stderr so the stdout layout stream stays byte-comparable across targets.
    fprintf(stderr,
            "{\"abi\":\"DvzTextStyle\",\"sizeof_pointer\":%u,\"sizeof\":%u,\"markup\":%u,"
            "\"reserved0\":%u,\"underline\":%u}\n",
            (unsigned)sizeof(void*), (unsigned)sizeof(DvzTextStyle),
            (unsigned)offsetof(DvzTextStyle, markup), (unsigned)offsetof(DvzTextStyle, reserved0),
            (unsigned)offsetof(DvzTextStyle, underline));
    fprintf(stderr,
            "{\"abi\":\"DvzTextExtent\",\"sizeof\":%u,\"v0\":%u,\"box_ascent_px\":%u,"
            "\"box_descent_px\":%u}\n",
            (unsigned)sizeof(DvzTextExtent), (unsigned)DVZ_TEXT_EXTENT_SIZE_V0,
            (unsigned)offsetof(DvzTextExtent, box_ascent_px),
            (unsigned)offsetof(DvzTextExtent, box_descent_px));
    long start = 0;
    for (long i = 0; i <= fsize; i++)
    {
        if (i < fsize && text[i] != '\n')
            continue;
        long len = i - start;
        if (len > 0 && text[start + len - 1] == '\r')
            len--;
        const char* s = text + start;
        start = i + 1;
        if (len <= 0)
            continue;
        DvzGlyphRun run = {0};
        DvzMathError err = {0};
        DvzMathLayoutStats stats = {0};
        bool ok = _math_layout_string(s, (uint32_t)len, &set, px_per_em, &run, &stats, &err);
        printf("{\"formula\":");
        _json_string(s, (size_t)len);
        if (!ok)
        {
            printf(",\"status\":\"refused\",\"code\":\"%s\",\"construct\":", _math_code_name(err.code));
            _json_string(err.construct, strlen(err.construct));
            printf(",\"offset\":%u}\n", err.byte_offset);
            continue;
        }
        printf(",\"status\":\"ok\",\"width\":%.6f,\"ascent\":%.6f,\"descent\":%.6f",
               (double)run.width_em, (double)run.ascent_em, (double)run.descent_em);
        printf(",\"missing\":%u,\"assemblies\":%u,\"glyphs\":[", stats.missing_glyphs, stats.assemblies);
        for (uint32_t k = 0; k < run.glyph_count; k++)
        {
            const DvzGlyphRunGlyph* g = &run.glyphs[k];
            float adv = 0.0f, box[4] = {0};
            _math_face_glyph_metrics(set.faces[g->face], g->glyph_id, &adv, box);
            printf("%s[%u,%u,%.6f,%.6f,%.6f,%u,%.6f,%.6f,%.6f]", k ? "," : "", g->face, g->glyph_id,
                   (double)g->x_em, (double)g->y_em, (double)g->scale, g->codepoint,
                   (double)(adv * g->scale), (double)(box[1] * g->scale),
                   (double)(box[3] * g->scale));
        }
        printf("],\"rules\":[");
        for (uint32_t k = 0; k < run.rule_count; k++)
        {
            const DvzGlyphRunRule* r = &run.rules[k];
            printf("%s[%.6f,%.6f,%.6f,%.6f]", k ? "," : "", (double)r->x_em, (double)r->y_em,
                   (double)r->w_em, (double)r->h_em);
        }
        // Exact parity: hash the raw float bits, not only the printed decimals.
        uint64_t h = _math_fnv1a(&run.width_em, sizeof(float), 0);
        h = _math_fnv1a(&run.ascent_em, sizeof(float), h);
        h = _math_fnv1a(&run.descent_em, sizeof(float), h);
        for (uint32_t k = 0; k < run.glyph_count; k++)
        {
            const DvzGlyphRunGlyph* g = &run.glyphs[k];
            h = _math_fnv1a(&g->face, sizeof(g->face), h);
            h = _math_fnv1a(&g->glyph_id, sizeof(g->glyph_id), h);
            h = _math_fnv1a(&g->x_em, sizeof(float), h);
            h = _math_fnv1a(&g->y_em, sizeof(float), h);
            h = _math_fnv1a(&g->scale, sizeof(float), h);
        }
        for (uint32_t k = 0; k < run.rule_count; k++)
            h = _math_fnv1a(&run.rules[k], 4 * sizeof(float), h);
        printf("],\"bits\":\"%016llx\"}\n", (unsigned long long)h);
        _glyph_run_release(&run);
    }
    free(text);
    for (int i = 0; i < DVZ_MATH_FACE_COUNT; i++)
    {
        _math_face_release(&faces[i]);
        free(bytes[i]);
    }
    return 0;
}
