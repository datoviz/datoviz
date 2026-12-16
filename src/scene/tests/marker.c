/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Marker symbol set tests                                                                      */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if OS_LINUX
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "datoviz/drp2.h"
#include "frame_plan/emit.h"
#include "helpers.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

// Atlas holding one 2x2 and one 4x4 RGBA source, each with a one-texel gutter.
#define GROWN_ATLAS_WIDTH  10u
#define GROWN_ATLAS_HEIGHT 6u
#define GROWN_ATLAS_BYTES  (GROWN_ATLAS_WIDTH * GROWN_ATLAS_HEIGHT * 4u)

// The address space limit is incompatible with sanitizer shadow memory.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) ||                        \
    __has_feature(thread_sanitizer)
#define MARKER_TEST_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define MARKER_TEST_SANITIZED 1
#endif
#ifndef MARKER_TEST_SANITIZED
#define MARKER_TEST_SANITIZED 0
#endif



/*************************************************************************************************/
/*  Function prototypes                                                                          */
/*************************************************************************************************/

void _test_marker_symbols_register(TstSuite* suite, const char* tags);



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Reject only the allocation of the grown atlas page.
 *
 * @param count allocation count
 * @param size element size
 * @return allocated memory, or NULL for the grown atlas
 */
static void* _reject_grown_atlas_calloc(DvzSize count, DvzSize size)
{
    if (count == GROWN_ATLAS_BYTES && size == 1)
        return NULL;
    return dvz_system_allocator()->calloc_fn(count, size);
}



/**
 * Create a one-item marker drawing one symbol of a set.
 *
 * @param scene the scene
 * @param symbols the symbol set
 * @param id the symbol id
 * @return the visual, or NULL on error
 */
static DvzVisual* _symbol_marker(DvzScene* scene, DvzSymbolSet* symbols, DvzSymbolId id)
{
    DvzVisual* visual = dvz_marker(scene, 0);
    vec3 position = {0.0f, 0.0f, 0.0f};
    DvzColor color = {255, 255, 255, 255};
    float size = 20.0f;
    float angle = 0.0f;
    if (visual == NULL || dvz_marker_set_symbols(visual, symbols) != 0 ||
        dvz_visual_set_data(visual, "position", position, 1) != 0 ||
        dvz_visual_set_data(visual, "color", &color, 1) != 0 ||
        dvz_visual_set_data(visual, "size", &size, 1) != 0 ||
        dvz_visual_set_data(visual, "angle", &angle, 1) != 0 ||
        dvz_visual_set_data(visual, "symbol", &id, 1) != 0)
        return NULL;
    return visual;
}



/**
 * Return whether a stream creates an RGBA8 texture of one size.
 *
 * @param stream the command stream
 * @param width texture width
 * @param height texture height
 * @return whether the texture is created
 */
static bool
_creates_rgba_texture(const DvzDrp2CommandStream* stream, uint32_t width, uint32_t height)
{
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
        if (command->type == DVZ_DRP2_COMMAND_CREATE_TEXTURE &&
            command->u.create_texture.format == DVZ_FORMAT_R8G8B8A8_UNORM &&
            command->u.create_texture.width == width && command->u.create_texture.height == height)
            return true;
    }
    return false;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Check that atlas growth reaches bound visuals and that a failed growth changes nothing.
 *
 * @param suite the active test context
 * @param item the active test case
 * @return 0 on success
 */
static int test_marker_symbol_atlas_replacement(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    uint8_t first_rgba[2 * 2 * 4];
    uint8_t second_rgba[4 * 4 * 4];
    uint8_t sdf[2 * 2] = {0, 96, 160, 255};
    memset(first_rgba, 100, sizeof(first_rgba));
    memset(second_rgba, 200, sizeof(second_rgba));

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzSymbolSet* symbols = dvz_symbol_set(scene, 0);
    AT(symbols != NULL);
    const DvzSymbolId first = dvz_symbol_bitmap(symbols, "first", first_rgba, 2, 2, NULL);
    const DvzSymbolId distance = dvz_symbol_sdf(symbols, "sdf", sdf, 2, 2, NULL);
    AT(first != DVZ_SYMBOL_ID_INVALID && distance != DVZ_SYMBOL_ID_INVALID);

    DvzVisual* bitmap_visual = _symbol_marker(scene, symbols, first);
    DvzVisual* sdf_visual = _symbol_marker(scene, symbols, distance);
    AT(bitmap_visual != NULL && sdf_visual != NULL);
    AT(dvz_panel_add_visual(panel, bitmap_visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream != NULL && dvz_diagnostic_report_count(&report) == 0);
    AT(_creates_rgba_texture(stream, 4, 4));
    _test_scene_stream_destroy(stream);

    const int rect_idx = _attr_index(bitmap_visual, "tex_rect");
    const int sdf_rect_idx = _attr_index(sdf_visual, "tex_rect");
    AT(rect_idx >= 0 && sdf_rect_idx >= 0);
    const DvzVisualAttr* rect = &bitmap_visual->attrs[rect_idx];
    const DvzVisualAttr* sdf_rect = &sdf_visual->attrs[sdf_rect_idx];
    const DvzSymbolAtlasPage page = symbols->atlas_pages[DVZ_SYMBOL_SOURCE_BITMAP];
    const DvzSymbolSource source = symbols->sources[0];
    float uv[4];
    memcpy(uv, rect->data, sizeof(uv));
    const uint64_t version = rect->version;
    const uint64_t sdf_version = sdf_rect->version;

    // A rejected atlas keeps the live page, the source rectangles and the visual payload.
    const DvzAllocator* previous = dvz_get_allocator();
    DvzAllocator rejecting = *dvz_system_allocator();
    rejecting.calloc_fn = _reject_grown_atlas_calloc;
    dvz_set_allocator(&rejecting);
    const DvzSymbolId rejected = dvz_symbol_bitmap(symbols, "second", second_rgba, 4, 4, NULL);
    dvz_set_allocator(previous);
    AT(rejected == DVZ_SYMBOL_ID_INVALID);
    AT(symbols->source_count == 2);
    const DvzSymbolAtlasPage* live = &symbols->atlas_pages[DVZ_SYMBOL_SOURCE_BITMAP];
    AT(live->active && live->data == page.data);
    AT(live->width == page.width && live->height == page.height);
    AT(live->byte_size == page.byte_size);
    AT(live->data[(1 * 4 + 1) * 4] == 100);
    AT(memcmp(symbols->sources[0].atlas_uv, source.atlas_uv, sizeof(uv)) == 0);
    AT(memcmp(rect->data, uv, sizeof(uv)) == 0);
    AT(rect->version == version);

    // A successful growth rewrites the rectangles of the visuals sampling that page only.
    const uint64_t revision = figure->frame_revision;
    const DvzSymbolId second = dvz_symbol_bitmap(symbols, "second", second_rgba, 4, 4, NULL);
    AT(second == distance + 1);
    AT(live->width == GROWN_ATLAS_WIDTH && live->height == GROWN_ATLAS_HEIGHT);
    AT(live->byte_size == GROWN_ATLAS_BYTES);
    const float* refreshed = (const float*)rect->data;
    AC(refreshed[0], 1.5 / GROWN_ATLAS_WIDTH, 1e-6);
    AC(refreshed[1], 1.5 / GROWN_ATLAS_HEIGHT, 1e-6);
    AC(refreshed[2], 2.5 / GROWN_ATLAS_WIDTH, 1e-6);
    AC(refreshed[3], 2.5 / GROWN_ATLAS_HEIGHT, 1e-6);
    AT(rect->version != version);
    AT(rect->dirty_first_item == 0 && rect->dirty_item_count == 1);
    AT(figure->frame_revision != revision);
    AT(sdf_rect->version == sdf_version);

    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream != NULL && dvz_diagnostic_report_count(&report) == 0);
    AT(_creates_rgba_texture(stream, GROWN_ATLAS_WIDTH, GROWN_ATLAS_HEIGHT));
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that SVG symbol import validates its options and derived quantities before generation.
 *
 * @param suite the active test context
 * @param item the active test case
 * @return 0 on success
 */
static int test_marker_symbol_svg_validation(TstContext* suite, const TstCase* item)
{
    (void)item;
    const char* path = "M1,1 L9,1 L5,9 Z";
    const double frame[4] = {0, 0, 10, 10};
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzSymbolSet* symbols = dvz_symbol_set(scene, 0);
    AT(symbols != NULL);

    // Only the prologue is readable here, as for a client built with a shorter descriptor.
    const uint32_t prologue[2] = {sizeof(prologue), 0};
    DvzSymbolImageDesc flags = dvz_symbol_image_desc();
    flags.flags = 1;
    DvzSymbolImageDesc infinite = dvz_symbol_image_desc();
    infinite.distance_range_px = INFINITY;
    DvzSymbolImageDesc nan_range = dvz_symbol_image_desc();
    nan_range.distance_range_px = NAN;
    const DvzSymbolImageDesc* invalid[] = {
        (const DvzSymbolImageDesc*)(const void*)prologue, &flags, &infinite, &nan_range};
    for (uint32_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
    {
        AT_EXPECTED_ERROR_STRICT(
            suite, dvz_symbol_svg_path(symbols, NULL, path, 16, 16, invalid[i]) ==
                       DVZ_SYMBOL_ID_INVALID);
        AT_EXPECTED_ERROR_STRICT(
            suite, dvz_symbol_svg_path_frame(symbols, NULL, path, frame, 16, 16, invalid[i]) ==
                       DVZ_SYMBOL_ID_INVALID);
    }

    // The projection scale overflows.
    const double tiny_frame[4] = {0, 0, 1e-310, 1e-310};
    const char* tiny_path = "M0,0 L1e-310,0 L0,1e-310 Z";
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_symbol_svg_path_frame(symbols, NULL, path, tiny_frame, 16, 16, NULL) ==
                   DVZ_SYMBOL_ID_INVALID);
    AT_EXPECTED_ERROR_STRICT(
        suite,
        dvz_symbol_svg_path(symbols, NULL, tiny_path, 16, 16, NULL) == DVZ_SYMBOL_ID_INVALID);

    // The range is finite in texels but not in shape units.
    const double huge_frame[4] = {0, 0, 1e300, 1e300};
    DvzSymbolImageDesc large = dvz_symbol_image_desc();
    large.distance_range_px = FLT_MAX;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_symbol_svg_path_frame(symbols, NULL, path, huge_frame, 16, 16, &large) ==
                   DVZ_SYMBOL_ID_INVALID);

    // The parser accepts coordinates that overflow to infinity.
    const char* infinite_path = "M0,0 L1e999,0 L0,1 Z";
    AT_EXPECTED_ERROR_STRICT(
        suite,
        dvz_symbol_svg_path(symbols, NULL, infinite_path, 16, 16, NULL) == DVZ_SYMBOL_ID_INVALID);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_symbol_svg_path_frame(symbols, NULL, infinite_path, frame, 16, 16, NULL) ==
                   DVZ_SYMBOL_ID_INVALID);

    // The bitmap float count overflows an int.
    AT_EXPECTED_ERROR_STRICT(
        suite,
        dvz_symbol_svg_path(symbols, NULL, path, 65536, 65536, NULL) == DVZ_SYMBOL_ID_INVALID);
    AT(symbols->source_count == 0);

#if defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
    // Generated payloads are tightly packed whatever the caller stride is.
    DvzSymbolImageDesc stride = dvz_symbol_image_desc();
    stride.row_stride = 4096;
    AT(dvz_symbol_svg_path(symbols, NULL, path, 16, 16, &stride) != DVZ_SYMBOL_ID_INVALID);
    AT(dvz_symbol_svg_path_frame(symbols, NULL, path, frame, 16, 16, &stride) !=
       DVZ_SYMBOL_ID_INVALID);
    AT(symbols->source_count == 2);
    AT(symbols->sources[0].row_stride == 16 * 3);
    AT(symbols->sources[1].row_stride == 16 * 4);
    AC(symbols->sources[0].distance_range_px, 4.0, 1e-6);
#endif
    dvz_scene_destroy(scene);
    return 0;
}



#if OS_LINUX && !MARKER_TEST_SANITIZED && defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
/**
 * Check that an allocation exception in msdfgen becomes an invalid symbol id.
 *
 * @param suite the active test context
 * @param item the active test case
 * @return 0 on success
 */
static int test_marker_symbol_svg_out_of_memory(TstContext* suite, const TstCase* item)
{
    (void)item;
    const double frame[4] = {0, 0, 10, 10};
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzSymbolSet* symbols = dvz_symbol_set(scene, 0);
    AT(symbols != NULL);

    unsigned long pages = 0;
    FILE* statm = fopen("/proc/self/statm", "r");
    AT(statm != NULL);
    const int parsed = fscanf(statm, "%lu", &pages);
    fclose(statm);
    AT(parsed == 1);

    // Leave 64 MiB of address space: the 4096 x 4096 float bitmap needs 256 MiB.
    struct rlimit previous;
    AT(getrlimit(RLIMIT_AS, &previous) == 0);
    struct rlimit limited = previous;
    limited.rlim_cur = (rlim_t)pages * (rlim_t)sysconf(_SC_PAGESIZE) + ((rlim_t)64 << 20);
    AT(limited.rlim_cur <= previous.rlim_max);
    tst_expect_error_begin(suite);
    const int limit_status = setrlimit(RLIMIT_AS, &limited);
    DvzSymbolId id = 0;
    if (limit_status == 0)
        id = dvz_symbol_svg_path_frame(
            symbols, NULL, "M1,1 L9,1 L5,9 Z", frame, 4096, 4096, NULL);
    const int restore_status = setrlimit(RLIMIT_AS, &previous);
    const int log_status = tst_expect_error_end(suite);
    AT(limit_status == 0 && restore_status == 0);
    AT(id == DVZ_SYMBOL_ID_INVALID);
    AT(log_status == 0);
    AT(symbols->source_count == 0);
    dvz_scene_destroy(scene);
    return 0;
}
#endif



/*************************************************************************************************/
/*  Entry-point                                                                                  */
/*************************************************************************************************/

/**
 * Register the marker symbol set tests.
 *
 * @param suite test suite
 * @param tags inherited tags
 */
void _test_marker_symbols_register(TstSuite* suite, const char* tags)
{
    TstCaseDesc desc = tst_case_desc(
        "marker_symbol_atlas_replacement", "test_marker_symbol_atlas_replacement",
        test_marker_symbol_atlas_replacement);
    desc.tags = tags;
    desc.resources = TST_RES_CPU | TST_RES_GLOBAL_STATE;
    desc.isolation = TST_ISOLATION_EXCLUSIVE;
    tst_suite_add_case(suite, desc);

    desc = tst_case_desc(
        "marker_symbol_svg_validation", "test_marker_symbol_svg_validation",
        test_marker_symbol_svg_validation);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);

#if OS_LINUX && !MARKER_TEST_SANITIZED && defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
    desc = tst_case_desc(
        "marker_symbol_svg_out_of_memory", "test_marker_symbol_svg_out_of_memory",
        test_marker_symbol_svg_out_of_memory);
    desc.tags = tags;
    desc.resources = TST_RES_CPU | TST_RES_GLOBAL_STATE | TST_RES_LOG_CAPTURE;
    desc.isolation = TST_ISOLATION_EXCLUSIVE;
    tst_suite_add_case(suite, desc);
#endif
}
