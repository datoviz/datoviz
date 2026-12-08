/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene emission transactions of derived and material uploads                                  */
/*************************************************************************************************/

/*
 * These tests drive the real scene emission. A required upload of a usable source that cannot be
 * built or appended (a real allocation failure, or an injected append failure) must fail the
 * whole attempt: no stream, no successful-emission commit, and every dirty range, staged bundle,
 * resource generation and material flag retained until a retry of the same source succeeds. Only
 * a source that is unusable right now is skipped, and it is not drawn. Draw planning, paint
 * queries and private planning judge usability from the current source, before the next upload
 * decision, without uploading or changing resource ownership.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <string.h>

#include "_alloc.h"
#include "_storage_window.h"
#include "common.h"
#include "domain/field_internal.h"
#include "scene_emit/panel_render_plan.h"
#include "scene_emit/visual_lowering.h"
#include "stroke_pull_support.h"
#include "test_scene.h"
#include "visuals/stroke/internal.h"



/*************************************************************************************************/
/*  Allocation fault                                                                             */
/*************************************************************************************************/

/*
 * One narrow allocation fault through the real allocator: the first malloc or calloc of exactly
 * `size` bytes fails, or the first realloc of `pointer` fails. It fires once, then every call
 * goes to the saved allocator. Each test checks the cache state that proves the intended
 * allocation was the one that failed.
 */
typedef struct
{
    const DvzAllocator* base;
    DvzSize size;
    const void* pointer;
    bool match_realloc;
    bool armed;
    uint32_t fired;
} TestTxnFault;

static TestTxnFault TEST_TXN_FAULT = {0};



/**
 * Allocate unless this call is the armed fault.
 *
 * @param size byte size
 * @return the allocation, or NULL
 */
static void* _test_txn_malloc(DvzSize size)
{
    if (TEST_TXN_FAULT.armed && !TEST_TXN_FAULT.match_realloc && size == TEST_TXN_FAULT.size)
    {
        TEST_TXN_FAULT.armed = false;
        TEST_TXN_FAULT.fired++;
        return NULL;
    }
    return TEST_TXN_FAULT.base->malloc_fn(size);
}



/**
 * Allocate zeroed memory unless this call is the armed fault.
 *
 * @param count item count
 * @param size item byte size
 * @return the allocation, or NULL
 */
static void* _test_txn_calloc(DvzSize count, DvzSize size)
{
    if (TEST_TXN_FAULT.armed && !TEST_TXN_FAULT.match_realloc &&
        count * size == TEST_TXN_FAULT.size)
    {
        TEST_TXN_FAULT.armed = false;
        TEST_TXN_FAULT.fired++;
        return NULL;
    }
    return TEST_TXN_FAULT.base->calloc_fn(count, size);
}



/**
 * Reallocate unless this call is the armed fault.
 *
 * @param pointer the allocation
 * @param size new byte size
 * @return the allocation, or NULL with the input unchanged
 */
static void* _test_txn_realloc(void* pointer, DvzSize size)
{
    if (TEST_TXN_FAULT.armed && TEST_TXN_FAULT.match_realloc && pointer == TEST_TXN_FAULT.pointer)
    {
        TEST_TXN_FAULT.armed = false;
        TEST_TXN_FAULT.fired++;
        return NULL;
    }
    return TEST_TXN_FAULT.base->realloc_fn(pointer, size);
}



/**
 * Emit one figure while one narrow allocation fault is armed.
 *
 * The fault allocator is installed only around the emission and always restored.
 *
 * @param suite the test suite, for the expected errors
 * @param figure the figure
 * @param size malloc/calloc byte size to fail, when `pointer` is NULL
 * @param pointer allocation whose realloc fails, or NULL
 * @param out_fired output number of faults that fired
 * @return the stream, or NULL when the emission failed
 */
static DvzDrp2CommandStream* _test_txn_emit_faulty(
    TstContext* suite, DvzFigure* figure, DvzSize size, const void* pointer, uint32_t* out_fired)
{
    TEST_TXN_FAULT = (TestTxnFault){
        .base = dvz_get_allocator(),
        .size = size,
        .pointer = pointer,
        .match_realloc = pointer != NULL,
        .armed = true,
    };
    DvzAllocator faulty = *TEST_TXN_FAULT.base;
    faulty.malloc_fn = _test_txn_malloc;
    faulty.calloc_fn = _test_txn_calloc;
    faulty.realloc_fn = _test_txn_realloc;
    tst_expect_error_begin(suite);
    dvz_set_allocator(&faulty);
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    dvz_set_allocator(TEST_TXN_FAULT.base);
    (void)tst_expect_error_end(suite);
    *out_fired = TEST_TXN_FAULT.fired;
    TEST_TXN_FAULT = (TestTxnFault){0};
    return stream;
}



/**
 * Emit one figure while the one-shot append fault targets one payload name.
 *
 * @param suite the test suite, for the expected errors
 * @param figure the figure
 * @param name the payload name, such as "material_params"
 * @param out_fired output whether the fault fired
 * @return the stream, or NULL when the emission failed
 */
static DvzDrp2CommandStream*
_test_txn_emit_hooked(TstContext* suite, DvzFigure* figure, const char* name, bool* out_fired)
{
    DvzScene* scene = figure->scene;
    size_t size = sizeof(scene->test.fail_payload_name);
    *out_fired = false;
    if (strlen(name) >= size)
        return NULL;
    dvz_memcpy(scene->test.fail_payload_name, size, name, strlen(name) + 1);
    scene->test.fail_payload_skip = 0;
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    (void)tst_expect_error_end(suite);
    *out_fired = scene->test.fail_payload_name[0] == '\0';
    scene->test.fail_payload_name[0] = '\0';
    return stream;
}



/*************************************************************************************************/
/*  Stream facts                                                                                 */
/*************************************************************************************************/

#define TEST_TXN_PATH_PAYLOADS 9u
static const char* const TEST_TXN_PATH_SUFFIXES[TEST_TXN_PATH_PAYLOADS] = {
    "_position_start", "_position",   "_position_end",  "_position_next", "_color",
    "_line_width",     "_path_flags", "_path_distance", "_index"};



/**
 * Count the stroked-path payloads one stream writes.
 *
 * @param stream the stream
 * @return number of path payloads written
 */
static uint32_t _test_txn_path_writes(const DvzDrp2CommandStream* stream)
{
    uint32_t count = 0;
    for (uint32_t k = 0; k < TEST_TXN_PATH_PAYLOADS; k++)
        count += _test_stroke_pull_find_write(stream, TEST_TXN_PATH_SUFFIXES[k]) != NULL;
    return count;
}



/**
 * Count the material params writes of one stream.
 *
 * Only whole DvzSceneMaterialParams writes to a material params buffer count; camera, view,
 * light and other common uniforms are not material geometry and are ignored.
 *
 * @param stream the stream
 * @return number of material params writes
 */
static uint32_t _test_txn_material_writes(const DvzDrp2CommandStream* stream)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER ||
            cmd->u.write_buffer.size != sizeof(DvzSceneMaterialParams))
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (label != NULL && strstr(label, "material_params") != NULL)
            count++;
    }
    return count;
}



/**
 * Count the draws of one stream with one vertex count.
 *
 * @param stream the stream
 * @param vertex_count the vertex count
 * @return number of matching non-indexed draws
 */
static uint32_t _test_txn_draws(const DvzDrp2CommandStream* stream, uint32_t vertex_count)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW && cmd->u.draw.vertex_count == vertex_count)
            count++;
    }
    return count;
}



/**
 * Return the pending dirty item count of one retained attribute.
 *
 * @param visual the visual
 * @param name the storage attribute name
 * @return the dirty item count, or 0 when the attribute is absent
 */
static uint64_t _test_txn_dirty(const DvzVisual* visual, const char* name)
{
    int idx = _attr_index(visual, name);
    return idx >= 0 ? visual->attrs[idx].dirty_item_count : 0;
}



/**
 * Count the drawable visuals of panel 0 by private planning.
 *
 * @param figure the figure
 * @param out_count output drawable count
 * @return whether planning succeeded
 */
static bool _test_txn_planned_drawables(DvzFigure* figure, uint32_t* out_count)
{
    DvzPanelRenderPlan* plan = (DvzPanelRenderPlan*)dvz_calloc(1, sizeof(*plan));
    if (plan == NULL)
        return false;
    bool ok = _scene_panel_render_plan_build(figure, 0, "figure_0", NULL, NULL, plan);
    *out_count = plan->drawable_count;
    dvz_free(plan);
    return ok;
}



/**
 * Fill vector test rows: anchors on a sine, displacements, colors and widths.
 *
 * @param n item count
 * @param positions output anchors
 * @param vectors output displacements
 * @param colors output colors
 * @param widths output widths
 * @param start output straight start endpoints
 * @param end output straight end endpoints
 */
static void _test_txn_vector_rows(
    uint32_t n, float* positions, float* vectors, DvzColor* colors, float* widths, float* start,
    float* end)
{
    for (uint32_t i = 0; i < n; i++)
    {
        float t = n > 1 ? (float)i / (float)(n - 1) : 0.0f;
        positions[3 * i + 0] = -0.9f + 1.8f * t;
        positions[3 * i + 1] = 0.5f * sinf(9.0f * t);
        positions[3 * i + 2] = 0.0f;
        vectors[3 * i + 0] = 0.02f;
        vectors[3 * i + 1] = 0.03f * cosf(5.0f * t);
        vectors[3 * i + 2] = 0.0f;
        for (uint32_t k = 0; k < 3; k++)
        {
            start[3 * i + k] = positions[3 * i + k];
            end[3 * i + k] = positions[3 * i + k] + vectors[3 * i + k];
        }
        colors[i] = (DvzColor){(uint8_t)(i * 7), (uint8_t)(200 - i % 100), (uint8_t)i, 255};
        widths[i] = 2.0f + (float)(i % 4);
    }
}



/**
 * Replace every vector attribute through two public same-count transactions.
 *
 * @param visual vector visual
 * @param positions anchors, or NULL to leave them absent
 * @param vectors displacements, or NULL to leave them absent (curved)
 * @param colors colors, or NULL to leave them absent
 * @param widths widths, or NULL to leave them absent
 * @param count item count of every restored attribute
 * @return whether both transactions succeeded
 */
static bool _test_txn_vector_replace(
    DvzVisual* visual, const float* positions, const float* vectors, const DvzColor* colors,
    const float* widths, uint32_t count)
{
    const DvzVisualDataUpdate clear[] = {
        {"position", NULL, 0}, {"vector", NULL, 0}, {"color", NULL, 0},
        {"stroke_width_px", NULL, 0}};
    if (dvz_visual_set_data_many(visual, clear, DVZ_ARRAY_COUNT(clear)) != DVZ_OK)
        return false;
    DvzVisualDataUpdate restore[4] = {0};
    uint32_t k = 0;
    if (positions != NULL)
        restore[k++] = (DvzVisualDataUpdate){"position", positions, count};
    if (vectors != NULL)
        restore[k++] = (DvzVisualDataUpdate){"vector", vectors, count};
    if (colors != NULL)
        restore[k++] = (DvzVisualDataUpdate){"color", colors, count};
    if (widths != NULL)
        restore[k++] = (DvzVisualDataUpdate){"stroke_width_px", widths, count};
    return k == 0 || dvz_visual_set_data_many(visual, restore, k) == DVZ_OK;
}



/**
 * Replace every path attribute through two public same-count transactions.
 *
 * @param path the path
 * @param positions positions, or NULL to leave them absent
 * @param colors colors, or NULL to leave them absent
 * @param widths widths, or NULL to leave them absent
 * @param count item count of every restored attribute
 * @return whether both transactions succeeded
 */
static bool _test_txn_path_replace(
    DvzVisual* path, const float* positions, const DvzColor* colors, const float* widths,
    uint32_t count)
{
    const DvzVisualDataUpdate clear[] = {
        {"position", NULL, 0}, {"color", NULL, 0}, {"stroke_width_px", NULL, 0}};
    if (dvz_visual_set_data_many(path, clear, DVZ_ARRAY_COUNT(clear)) != DVZ_OK)
        return false;
    DvzVisualDataUpdate restore[3] = {0};
    uint32_t k = 0;
    if (positions != NULL)
        restore[k++] = (DvzVisualDataUpdate){"position", positions, count};
    if (colors != NULL)
        restore[k++] = (DvzVisualDataUpdate){"color", colors, count};
    if (widths != NULL)
        restore[k++] = (DvzVisualDataUpdate){"stroke_width_px", widths, count};
    return k == 0 || dvz_visual_set_data_many(path, restore, k) == DVZ_OK;
}



/*************************************************************************************************/
/*  Geometry allocation failures                                                                 */
/*************************************************************************************************/

/**
 * Verify that real allocation failures after vector representation switches fail the attempt.
 *
 * Both representations write the same resource labels. A straight vector of 4 items commits,
 * then a curved vector of 300 points takes the resources over. Switching back to straight needs
 * larger row arrays; the real malloc of the first new row array fails. Then, from straight, the
 * switch to curved fails on the real realloc of its first path array. Each failed attempt must
 * return no stream, commit nothing (figure emission serial, resource generation, the owner's
 * resident generation, attribute dirty ranges, material params) and keep the drawn
 * representation drawable, since its source is usable: skipping it would draw the other
 * representation's rows. A retry with the same source uploads the whole bundle and the new
 * material params, takes the resources over and settles.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_txn_vector_alloc_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    const uint32_t small_count = 4;
    const uint32_t large = 300;
    AT(_scene_storage_capacity_items(large) > _scene_storage_capacity_items(small_count));
    float* positions = (float*)dvz_calloc(3 * large, sizeof(float));
    float* vectors = (float*)dvz_calloc(3 * large, sizeof(float));
    float* start = (float*)dvz_calloc(3 * large, sizeof(float));
    float* end = (float*)dvz_calloc(3 * large, sizeof(float));
    DvzColor* colors = (DvzColor*)dvz_calloc(large, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(large, sizeof(float));
    ANN(positions);
    ANN(vectors);
    ANN(start);
    ANN(end);
    ANN(colors);
    ANN(widths);
    _test_txn_vector_rows(large, positions, vectors, colors, widths, start, end);

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    DvzVectorState* vs = &_visual_family_state(visual)->vector;
    DvzVisualFamilyState* state = _visual_family_state(visual);

    // Straight, 4 items: the straight rows hold the small capacity.
    AT(_test_txn_vector_replace(visual, positions, vectors, colors, widths, small_count));
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));
    uint64_t capacity = vs->stroke_gpu.item_capacity;
    AT(capacity == _scene_storage_capacity_items(small_count));

    // Curved, 300 points: the curved bundle owns the shared resources.
    AT(_test_txn_vector_replace(visual, positions, NULL, colors, widths, large));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_txn_path_writes(stream) == TEST_TXN_PATH_PAYLOADS);
    _test_scene_stream_destroy(stream);
    uint64_t generation = vs->resource_generation;
    AT(vs->path_gpu.resident_generation == generation);
    AT(vs->stroke_gpu.resident_generation != generation);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Back to straight at 300 items, with a style edit. The first new row array fails.
    DvzVectorStyle style = dvz_vector_style();
    style.start_cap = DVZ_SEGMENT_CAP_ROUND;
    AT(dvz_vector_set_style(visual, &style) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "vector", vectors, large) == DVZ_OK);
    AT(_scene_visual_source_usable(visual));
    uint64_t emit_serial = figure->emit_serial;
    uint64_t dirty_vector = _test_txn_dirty(visual, "vector");
    AT(dirty_vector == large);
    const float* old_rows = vs->stroke_gpu.position_start;
    uint32_t fired = 0;
    stream = _test_txn_emit_faulty(
        suite, figure, (DvzSize)(_scene_storage_capacity_items(large) * 3 * sizeof(float)), NULL,
        &fired);
    AT(stream == NULL && fired == 1);
    // The intended allocation failed: the straight cache kept its arrays and capacity, and the
    // failure was not recorded as an unusable source.
    AT(vs->stroke_gpu.position_start == old_rows && vs->stroke_gpu.item_capacity == capacity);
    AT(vs->stroke_gpu.dirty && !vs->stroke_gpu.invalid_skip);
    // Nothing was committed.
    AT(figure->emit_serial == emit_serial);
    AT(vs->resource_generation == generation && vs->path_gpu.resident_generation == generation);
    AT(vs->stroke_gpu.resident_generation != generation);
    AT(_test_txn_dirty(visual, "vector") == dirty_vector);
    AT(state->material_params_dirty);
    // The source is usable: the visual stays drawable and pending.
    AT(_scene_panel_render_visual_is_visible_drawable(visual));
    AT(_scene_figure_has_pending_render_work(figure));

    // Same-source retry: the whole straight bundle and the new params upload.
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    AT(_test_txn_material_writes(stream) == 1);
    AT(_test_stroke_pull_check_draws(&facts, large, W, false) == 0);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, large, W) == 0);
    _test_scene_stream_destroy(stream);
    AT(figure->emit_serial == emit_serial + 1);
    AT(vs->resource_generation != generation);
    AT(vs->stroke_gpu.resident_generation == vs->resource_generation);
    AT(!state->material_params_dirty);
    AT(!_scene_figure_has_pending_render_work(figure));
    generation = vs->resource_generation;

    // Straight -> curved at 4 points: the realloc of the first path array fails.
    AT(_test_txn_vector_replace(visual, positions, NULL, colors, widths, small_count));
    AT(_scene_visual_source_usable(visual));
    emit_serial = figure->emit_serial;
    const float* old_prev = vs->path_gpu.position_prev;
    ANN(old_prev);
    stream = _test_txn_emit_faulty(suite, figure, 0, old_prev, &fired);
    AT(stream == NULL && fired == 1);
    AT(vs->path_gpu.position_prev == old_prev);
    AT(vs->path_gpu.dirty && !vs->path_gpu.invalid_skip);
    AT(figure->emit_serial == emit_serial);
    AT(vs->resource_generation == generation && vs->stroke_gpu.resident_generation == generation);
    AT(vs->path_gpu.resident_generation != generation);
    AT(_test_txn_dirty(visual, "position") == small_count);
    AT(_scene_panel_render_visual_is_visible_drawable(visual));
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_txn_path_writes(stream) == TEST_TXN_PATH_PAYLOADS);
    _test_scene_stream_destroy(stream);
    AT(vs->path_gpu.resident_generation == vs->resource_generation);
    AT(!_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_txn_path_writes(stream) == 0 && _test_txn_material_writes(stream) == 0);
    _test_scene_stream_destroy(stream);

    _test_stroke_pull_shadow_destroy(&shadow);
    dvz_scene_destroy(scene);
    dvz_free(positions);
    dvz_free(vectors);
    dvz_free(start);
    dvz_free(end);
    dvz_free(colors);
    dvz_free(widths);
    return 0;
}



/**
 * Verify that a cold segment whose first row array cannot be allocated fails the attempt.
 *
 * The segment never uploaded: no stream, no figure emission, no material commit, and every
 * attribute dirty range retained. The retry uploads every payload and the material params.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_txn_segment_cold_alloc_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    const uint32_t n = 300;
    float* start = (float*)dvz_calloc(3 * n, sizeof(float));
    float* end = (float*)dvz_calloc(3 * n, sizeof(float));
    float* vectors = (float*)dvz_calloc(3 * n, sizeof(float));
    DvzColor* colors = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(n, sizeof(float));
    float* tmp = (float*)dvz_calloc(3 * n, sizeof(float));
    ANN(start);
    ANN(end);
    ANN(vectors);
    ANN(colors);
    ANN(widths);
    ANN(tmp);
    _test_txn_vector_rows(n, tmp, vectors, colors, widths, start, end);

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* segment = dvz_segment(scene, 0);
    ANN(segment);
    const DvzVisualDataUpdate rows[] = {
        {"position_start", start, n},
        {"position_end", end, n},
        {"color", colors, n},
        {"stroke_width_px", widths, n}};
    AT(dvz_visual_set_data_many(segment, rows, DVZ_ARRAY_COUNT(rows)) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, segment, NULL) == DVZ_OK);
    DvzStrokeQuadGpuCache* cache = &_visual_family_state(segment)->segment.gpu;
    AT(cache->position_start == NULL);
    AT(_visual_family_state(segment)->material_params_dirty);

    uint32_t fired = 0;
    DvzDrp2CommandStream* stream = _test_txn_emit_faulty(
        suite, figure, (DvzSize)(_scene_storage_capacity_items(n) * 3 * sizeof(float)), NULL,
        &fired);
    AT(stream == NULL && fired == 1);
    AT(cache->position_start == NULL && cache->item_capacity == 0);
    AT(cache->dirty && !cache->invalid_skip);
    AT(figure->emit_serial == 0);
    AT(_visual_family_state(segment)->material_params_dirty);
    AT(_test_txn_dirty(segment, "position_start") == n);
    AT(_test_txn_dirty(segment, "line_width") == n);
    AT(_scene_panel_render_visual_is_visible_drawable(segment));
    AT(_scene_figure_has_pending_render_work(figure));

    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    AT(_test_txn_material_writes(stream) == 1);
    AT(_test_stroke_pull_check_draws(&facts, n, W, true) == 0);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, n, W) == 0);
    _test_scene_stream_destroy(stream);
    AT(figure->emit_serial == 1);
    AT(!_scene_figure_has_pending_render_work(figure));

    _test_stroke_pull_shadow_destroy(&shadow);
    dvz_scene_destroy(scene);
    dvz_free(start);
    dvz_free(end);
    dvz_free(vectors);
    dvz_free(colors);
    dvz_free(widths);
    dvz_free(tmp);
    return 0;
}



/*************************************************************************************************/
/*  Material failures                                                                            */
/*************************************************************************************************/

/**
 * Verify that a material params failure fails the attempt, for segments and generic families.
 *
 * A warm segment gets a width edit and a cap change. Its geometry bundle is staged in the
 * attempt, then the material params append fails (injected), and in a second attempt the real
 * malloc of the params block fails: the attempt returns no stream and commits nothing, the
 * staged bundle stays uncommitted and the params stay dirty. The retry uploads the width and the
 * params once. A sphere, whose material params go through the generic upload path, fails the
 * same way after a Phong material edit and recovers on retry.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_txn_material_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* segment = dvz_segment(scene, 0);
    ANN(segment);
    float start[12] = {-0.8f, -0.6f, 0.0f, -0.8f, -0.2f, 0.0f, -0.8f, 0.2f, 0.0f,
                       -0.8f, 0.6f,  0.0f};
    float end[12] = {0.8f, -0.6f, 0.0f, 0.8f, -0.2f, 0.0f, 0.8f, 0.2f, 0.0f, 0.8f, 0.6f, 0.0f};
    DvzColor colors[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {9, 9, 9, 255}};
    float widths[4] = {2.0f, 3.0f, 4.0f, 5.0f};
    const DvzVisualDataUpdate rows[] = {
        {"position_start", start, 4},
        {"position_end", end, 4},
        {"color", colors, 4},
        {"stroke_width_px", widths, 4}};
    AT(dvz_visual_set_data_many(segment, rows, DVZ_ARRAY_COUNT(rows)) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, segment, NULL) == DVZ_OK);
    DvzVisualFamilyState* state = _visual_family_state(segment);
    DvzStrokeQuadGpuCache* cache = &state->segment.gpu;
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    widths[1] = 7.0f;
    AT(dvz_visual_set_data_range(segment, "stroke_width_px", 1, &widths[1], 1) == DVZ_OK);
    AT(dvz_segment_set_caps(segment, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_ROUND) == DVZ_OK);
    AT(state->material_params_dirty);
    for (uint32_t real = 0; real < 2; real++)
    {
        uint64_t emit_serial = figure->emit_serial;
        uint64_t committed = cache->committed_serial[TEST_STROKE_PULL_WIDTH];
        bool hooked = false;
        uint32_t fired = 0;
        stream = real ? _test_txn_emit_faulty(
                            suite, figure, (DvzSize)sizeof(DvzSceneMaterialParams), NULL, &fired)
                      : _test_txn_emit_hooked(suite, figure, "material_params", &hooked);
        AT(stream == NULL);
        AT(real ? fired == 1 : hooked);
        // The geometry bundle was staged by this attempt, before the material failure.
        AT(cache->staged_attempt == scene->emit_attempt_serial);
        AT(cache->committed_serial[TEST_STROKE_PULL_WIDTH] == committed);
        AT(cache->content_serial[TEST_STROKE_PULL_WIDTH] != committed);
        AT(figure->emit_serial == emit_serial);
        AT(state->material_params_dirty);
        AT(_test_txn_dirty(segment, "line_width") == 1);
        AT(_scene_figure_has_pending_render_work(figure));
    }
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(facts.writes[TEST_STROKE_PULL_WIDTH] != NULL && facts.write_count == 1);
    AT(_test_txn_material_writes(stream) == 1);
    _test_scene_stream_destroy(stream);
    AT(!state->material_params_dirty);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Generic material path: a sphere.
    DvzVisual* sphere = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    ANN(sphere);
    vec3 centers[2] = {{-0.4f, 0.0f, 0.0f}, {0.4f, 0.0f, 0.0f}};
    DvzColor sphere_colors[2] = {{200, 80, 80, 255}, {80, 80, 200, 255}};
    float radii[2] = {0.2f, 0.25f};
    AT(dvz_visual_set_data(sphere, "position", centers, 2) == 0);
    AT(dvz_visual_set_data(sphere, "color", sphere_colors, 2) == 0);
    AT(dvz_visual_set_data(sphere, "radius", radii, 2) == 0);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == DVZ_OK);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(!_visual_family_state(sphere)->material_params_dirty);
    AT(!_scene_figure_has_pending_render_work(figure));
    AT(_scene_visuals_set_phong_material(sphere, 0.2f, 0.6f, 0.4f, 24.0f) == 0);
    AT(_visual_family_state(sphere)->material_params_dirty);
    for (uint32_t real = 0; real < 2; real++)
    {
        uint64_t emit_serial = figure->emit_serial;
        bool hooked = false;
        uint32_t fired = 0;
        stream = real ? _test_txn_emit_faulty(
                            suite, figure, (DvzSize)sizeof(DvzSceneMaterialParams), NULL, &fired)
                      : _test_txn_emit_hooked(suite, figure, "material_params", &hooked);
        AT(stream == NULL);
        AT(real ? fired == 1 : hooked);
        AT(figure->emit_serial == emit_serial);
        AT(_visual_family_state(sphere)->material_params_dirty);
        AT(_scene_figure_has_pending_render_work(figure));
    }
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_txn_material_writes(stream) == 1);
    _test_scene_stream_destroy(stream);
    AT(!_visual_family_state(sphere)->material_params_dirty);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Cold material recovery                                                                       */
/*************************************************************************************************/

/**
 * Verify that material params a skipped emission did not upload are uploaded later.
 *
 * A cold segment gets its colors and widths before its endpoints, and a cold stroked path gets
 * its colors and widths before its positions: the emission is a legal empty frame that skips
 * the visual, nothing is pending afterwards, and the params stay dirty. Restoring the endpoints
 * or positions at the same count, without touching the widths, uploads the whole bundle and the
 * params, which were never uploaded. A thin path switched to stroked while it holds one point is
 * skipped the same way, and restoring four points uploads the stroked bundle and its params.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_txn_cold_material(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    float start[12] = {-0.8f, -0.6f, 0.0f, -0.8f, -0.2f, 0.0f, -0.8f, 0.2f, 0.0f,
                       -0.8f, 0.6f,  0.0f};
    float end[12] = {0.8f, -0.6f, 0.0f, 0.8f, -0.2f, 0.0f, 0.8f, 0.2f, 0.0f, 0.8f, 0.6f, 0.0f};
    float points[12] = {-0.8f, -0.5f, 0.0f, -0.3f, 0.4f, 0.0f, 0.2f, -0.3f, 0.0f,
                        0.7f,  0.5f,  0.0f};
    DvzColor colors[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {9, 9, 9, 255}};
    float widths[4] = {2.0f, 3.0f, 4.0f, 5.0f};

    // Segment.
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        DvzVisual* segment = dvz_segment(scene, 0);
        ANN(segment);
        AT(dvz_panel_add_visual(panel, segment, NULL) == DVZ_OK);
        const DvzVisualDataUpdate style[] = {{"color", colors, 4}, {"stroke_width_px", widths, 4}};
        AT(dvz_visual_set_data_many(segment, style, DVZ_ARRAY_COUNT(style)) == DVZ_OK);
        AT(!_scene_visual_source_usable(segment));
        AT(_scene_figure_has_pending_render_work(figure));
        DvzDrp2CommandStream* stream =
            _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        TestStrokePullStream facts = {0};
        _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
        AT(facts.write_count == 0 && facts.draw_count == 0);
        AT(_test_txn_material_writes(stream) == 0);
        _test_scene_stream_destroy(stream);
        AT(_visual_family_state(segment)->material_params_dirty);
        AT(!_scene_figure_has_pending_render_work(figure));

        const DvzVisualDataUpdate ends[] = {{"position_start", start, 4}, {"position_end", end, 4}};
        AT(dvz_visual_set_data_many(segment, ends, DVZ_ARRAY_COUNT(ends)) == DVZ_OK);
        AT(_scene_figure_has_pending_render_work(figure));
        stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
        AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS && facts.draw_count > 0);
        AT(_test_txn_material_writes(stream) == 1);
        _test_scene_stream_destroy(stream);
        AT(!_visual_family_state(segment)->material_params_dirty);
        AT(!_scene_figure_has_pending_render_work(figure));
        dvz_scene_destroy(scene);
    }

    // Stroked path.
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
        AT(_test_txn_path_replace(path, NULL, colors, widths, 4));
        AT(!_scene_visual_source_usable(path));
        DvzDrp2CommandStream* stream =
            _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        AT(_test_txn_path_writes(stream) == 0 && _test_txn_material_writes(stream) == 0);
        _test_scene_stream_destroy(stream);
        AT(_visual_family_state(path)->material_params_dirty);
        AT(!_scene_figure_has_pending_render_work(figure));

        AT(dvz_visual_set_data(path, "position", points, 4) == DVZ_OK);
        AT(_scene_figure_has_pending_render_work(figure));
        stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        AT(_test_txn_path_writes(stream) == TEST_TXN_PATH_PAYLOADS);
        AT(_test_txn_material_writes(stream) == 1);
        _test_scene_stream_destroy(stream);
        AT(!_visual_family_state(path)->material_params_dirty);
        AT(!_scene_figure_has_pending_render_work(figure));
        dvz_scene_destroy(scene);
    }

    // Thin -> stroked while the source holds one point.
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
        AT(_test_txn_path_replace(path, points, colors, widths, 4));
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
        DvzDrp2CommandStream* stream =
            _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        AT(_test_txn_path_writes(stream) < TEST_TXN_PATH_PAYLOADS);
        AT(_test_txn_material_writes(stream) == 0);
        _test_scene_stream_destroy(stream);
        // A thin path uploads no material params: the emission settles the flag.
        AT(!_visual_family_state(path)->material_params_dirty);
        AT(!_scene_figure_has_pending_render_work(figure));

        AT(_test_txn_path_replace(path, points, colors, widths, 1));
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
        AT(_visual_family_state(path)->material_params_dirty);
        AT(!_scene_visual_source_usable(path));
        AT(!_scene_panel_render_visual_is_visible_drawable(path));
        stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        AT(_test_txn_path_writes(stream) == 0 && _test_txn_material_writes(stream) == 0);
        _test_scene_stream_destroy(stream);
        AT(_visual_family_state(path)->material_params_dirty);
        AT(!_scene_figure_has_pending_render_work(figure));

        AT(_test_txn_path_replace(path, points, colors, widths, 4));
        AT(_scene_visual_source_usable(path));
        AT(_scene_figure_has_pending_render_work(figure));
        stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        AT(_test_txn_path_writes(stream) == TEST_TXN_PATH_PAYLOADS);
        AT(_test_txn_material_writes(stream) == 1);
        _test_scene_stream_destroy(stream);
        AT(!_visual_family_state(path)->material_params_dirty);
        AT(!_scene_figure_has_pending_render_work(figure));
        dvz_scene_destroy(scene);
    }
    return 0;
}



/*************************************************************************************************/
/*  Fresh source usability                                                                       */
/*************************************************************************************************/

/* Cache and ownership state that queries and planning must leave untouched. */
typedef struct
{
    uint64_t generation;
    uint64_t stroke_resident;
    uint64_t path_resident;
    uint64_t stroke_serial[DVZ_STROKE_PULL_PAYLOAD_COUNT];
    uint64_t path_serial;
    bool stroke_dirty;
    bool stroke_invalid;
    bool material_dirty;
    uint64_t dirty_width;
    uint64_t emit_serial;
    uint64_t attempt;
} TestTxnSnapshot;



/**
 * Snapshot the state of one vector that read-only paths must not change.
 *
 * @param figure the figure
 * @param visual the vector
 * @return the snapshot
 */
static TestTxnSnapshot _test_txn_snapshot(const DvzFigure* figure, const DvzVisual* visual)
{
    const DvzVisualFamilyState* state = _visual_family_state(visual);
    TestTxnSnapshot s = {
        .generation = state->vector.resource_generation,
        .stroke_resident = state->vector.stroke_gpu.resident_generation,
        .path_resident = state->vector.path_gpu.resident_generation,
        .path_serial = state->vector.path_gpu.content_serial,
        .stroke_dirty = state->vector.stroke_gpu.dirty,
        .stroke_invalid = state->vector.stroke_gpu.invalid_skip,
        .material_dirty = state->material_params_dirty,
        .dirty_width = _test_txn_dirty(visual, "line_width"),
        .emit_serial = figure->emit_serial,
        .attempt = figure->scene->emit_attempt_serial,
    };
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
        s.stroke_serial[i] = state->vector.stroke_gpu.content_serial[i];
    return s;
}



/**
 * Run one paint query on panel 0 and check its status and that it changed no vector state.
 *
 * @param figure the figure
 * @param panel the panel
 * @param visual the paint vector
 * @param expect_drawable whether the vector must be judged drawable
 * @return 0 on success
 */
static int _test_txn_query_paint(
    DvzFigure* figure, DvzPanel* panel, DvzVisual* visual, bool expect_drawable)
{
    DvzScene* scene = figure->scene;
    TestTxnSnapshot before = _test_txn_snapshot(figure, visual);
    DvzQueryRequest request = dvz_query_request();
    request.request_id = 900;
    request.target = DVZ_SCENE_TARGET_ITEM;
    AT(dvz_panel_query_px(panel, 32, 32, &request) == 0);
    AT(dvz_figure_process_queries(figure, NULL, NULL) == 1);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(scene, &result));
    AT(!result.hit);
    if (expect_drawable)
    {
        AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
        AT(result.visual_id == _scene_visual_public_id(scene, visual));
    }
    else
    {
        AT(result.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
    }
    uint32_t drawables = 0;
    AT(_test_txn_planned_drawables(figure, &drawables));
    AT(drawables == (expect_drawable ? 1u : 0u));
    AT(_scene_panel_render_visual_is_visible_drawable(visual) == expect_drawable);
    TestTxnSnapshot after = _test_txn_snapshot(figure, visual);
    AT(after.generation == before.generation);
    AT(after.stroke_resident == before.stroke_resident);
    AT(after.path_resident == before.path_resident);
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
        AT(after.stroke_serial[i] == before.stroke_serial[i]);
    AT(after.path_serial == before.path_serial);
    AT(after.stroke_dirty == before.stroke_dirty);
    AT(after.stroke_invalid == before.stroke_invalid);
    AT(after.material_dirty == before.material_dirty);
    AT(after.dirty_width == before.dirty_width);
    AT(after.emit_serial == before.emit_serial);
    AT(after.attempt == before.attempt);
    return 0;
}



/**
 * Verify that drawability follows the current source before the next upload decision.
 *
 * A straight paint vector is queried without an emission after each retained edit. The paint
 * guard rejects the panel query only when the vector is drawable, and private planning counts
 * it only then. A usable vector made unusable, an unusable vector made usable, and an unusable
 * vector edited into a different unusable source are each judged from the current source: the
 * last upload decision's cached flag is stale in the first two cases, and in the third a dirty
 * range must not make the vector drawable. The query and planning change no cache serial, dirty
 * state, resource generation, attribute dirty range or emission serial. The pure predicate also
 * distinguishes an unusable source from a usable source whose last update failed to allocate.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_txn_fresh_predicate(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint32_t n = 4;
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    float positions[12] = {-0.6f, -0.4f, 0.0f, -0.2f, 0.3f, 0.0f,
                           0.1f,  -0.1f, 0.0f, 0.5f,  0.4f, 0.0f};
    float vectors[12] = {0.1f,  0.2f, 0.0f, 0.2f,  -0.1f, 0.0f,
                         -0.1f, 0.1f, 0.0f, 0.05f, -0.2f, 0.0f};
    DvzColor colors[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {9, 9, 9, 255}};
    float widths[4] = {2.0f, 3.0f, 4.0f, 5.0f};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    visual->paint = true;
    dvz_visual_set_query_capabilities(visual, 0);
    AT(_test_txn_vector_replace(visual, positions, vectors, colors, widths, n));
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->vector.stroke_gpu;
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit_caps(figure, DVZ_SCENE_SHADER_FORMAT_GLSL, &caps);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(!cache->invalid_skip);
    AT(_test_txn_query_paint(figure, panel, visual, true) == 0);

    // Usable -> unusable (no width), before any emission: the cached flag still says usable.
    AT(_test_txn_vector_replace(visual, positions, vectors, colors, NULL, n));
    AT(!cache->invalid_skip);
    AT(_test_txn_query_paint(figure, panel, visual, false) == 0);

    // The emission skips it and records the unusable source.
    stream = _test_stroke_pull_emit_caps(figure, DVZ_SCENE_SHADER_FORMAT_GLSL, &caps);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(cache->invalid_skip);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Unusable -> different unusable (no color): a pending dirty range does not make it drawable.
    AT(_test_txn_vector_replace(visual, positions, vectors, NULL, widths, n));
    AT(_test_txn_dirty(visual, "line_width") == n);
    AT(_test_txn_query_paint(figure, panel, visual, false) == 0);

    // Unusable -> usable, before any emission: the cached flag still says unusable.
    AT(dvz_visual_set_data(visual, "color", colors, n) == DVZ_OK);
    AT(cache->invalid_skip);
    AT(_test_txn_query_paint(figure, panel, visual, true) == 0);
    stream = _test_stroke_pull_emit_caps(figure, DVZ_SCENE_SHADER_FORMAT_GLSL, &caps);
    ANN(stream);
    TestStrokePullStream facts = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(facts.draw_count == 1);
    AT(facts.draws[0]->u.draw_indexed.index_count == 6 * n);
    // The unchanged index list may be reused; the restored source rows must be uploaded.
    for (uint32_t slot = 0; slot < TEST_STROKE_PULL_INDEX; slot++)
        AT(facts.writes[slot] != NULL);
    const DvzDrp2Command* color_write = facts.writes[TEST_STROKE_PULL_COLOR];
    const DvzDrp2Command* width_write = facts.writes[TEST_STROKE_PULL_WIDTH];
    AT(color_write->u.write_buffer.size == sizeof(colors));
    AT(width_write->u.write_buffer.size == sizeof(widths));
    AT(memcmp(color_write->u.write_buffer.data_raw, colors, sizeof(colors)) == 0);
    AT(memcmp(width_write->u.write_buffer.data_raw, widths, sizeof(widths)) == 0);
    _test_scene_stream_destroy(stream);
    AT(!cache->invalid_skip);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Pure predicate: an unusable source versus a usable source whose update cannot allocate.
    DvzVisual* segment = dvz_segment(scene, 0);
    ANN(segment);
    AT(!_scene_visual_source_usable(segment));
    const DvzVisualDataUpdate rows[] = {
        {"position_start", positions, n},
        {"position_end", positions, n},
        {"color", colors, n},
        {"stroke_width_px", widths, n}};
    AT(dvz_visual_set_data_many(segment, rows, DVZ_ARRAY_COUNT(rows)) == DVZ_OK);
    AT(_scene_visual_source_usable(segment));
    DvzStrokeQuadGpuCache* seg_cache = &_visual_family_state(segment)->segment.gpu;
    TEST_TXN_FAULT = (TestTxnFault){
        .base = dvz_get_allocator(),
        .size = (DvzSize)(_scene_storage_capacity_items(n) * 3 * sizeof(float)),
        .armed = true,
    };
    DvzAllocator faulty = *TEST_TXN_FAULT.base;
    faulty.malloc_fn = _test_txn_malloc;
    faulty.calloc_fn = _test_txn_calloc;
    faulty.realloc_fn = _test_txn_realloc;
    tst_expect_error_begin(suite);
    dvz_set_allocator(&faulty);
    bool updated = _stroke_quad_cache_update(segment, false);
    dvz_set_allocator(TEST_TXN_FAULT.base);
    (void)tst_expect_error_end(suite);
    uint32_t fired = TEST_TXN_FAULT.fired;
    TEST_TXN_FAULT = (TestTxnFault){0};
    AT(!updated && fired == 1);
    AT(seg_cache->dirty && !seg_cache->invalid_skip);
    AT(_scene_visual_source_usable(segment));
    const DvzVisualDataUpdate clear[] = {
        {"position_start", NULL, 0},
        {"position_end", NULL, 0},
        {"color", NULL, 0},
        {"stroke_width_px", NULL, 0}};
    AT(dvz_visual_set_data_many(segment, clear, DVZ_ARRAY_COUNT(clear)) == DVZ_OK);
    const DvzVisualDataUpdate partial[] = {
        {"position_start", positions, n}, {"stroke_width_px", widths, n}};
    AT(dvz_visual_set_data_many(segment, partial, DVZ_ARRAY_COUNT(partial)) == DVZ_OK);
    AT(!_scene_visual_source_usable(segment));
    AT(!_stroke_quad_cache_update(segment, false));
    AT(seg_cache->invalid_skip && !seg_cache->dirty);

    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Generated image quads                                                                        */
/*************************************************************************************************/

/**
 * Verify generated image quads: a failed allocation fails the attempt, an unusable source is
 * neither uploaded nor drawn.
 *
 * Two rectangles commit. Growing to three rectangles fails on the real realloc of the generated
 * position array: no stream, no emission commit, the quad cache stays dirty, and the retry draws
 * 18 vertices. Adding a second, pixel-space rectangle set makes the source unusable: private
 * planning stops counting the image before any emission, and the emission draws no stale quads
 * and settles.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_txn_image_quads(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    vec3 positions[3] = {{-0.5f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f}};
    vec2 extents[3] = {{0.3f, 0.4f}, {0.2f, 0.5f}, {0.25f, 0.3f}};
    uint8_t pixels[4 * 4 * 4];
    dvz_memset(pixels, sizeof(pixels), 128, sizeof(pixels));
    const DvzVisualDataUpdate two[] = {{"position", positions, 2}, {"extent", extents, 2}};
    AT(dvz_visual_set_data_many(image, two, DVZ_ARRAY_COUNT(two)) == DVZ_OK);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == DVZ_OK);
    DvzImageGpuCache* cache = &_visual_family_state(image)->image_gpu;
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_txn_draws(stream, 12) == 1);
    _test_scene_stream_destroy(stream);
    AT(!cache->dirty);
    AT(!_scene_figure_has_pending_render_work(figure));

    const DvzVisualDataUpdate three[] = {{"position", positions, 3}, {"extent", extents, 3}};
    AT(dvz_visual_set_data_many(image, three, DVZ_ARRAY_COUNT(three)) == DVZ_OK);
    uint64_t emit_serial = figure->emit_serial;
    const float* old_position = cache->position;
    ANN(old_position);
    uint32_t fired = 0;
    stream = _test_txn_emit_faulty(suite, figure, 0, old_position, &fired);
    AT(stream == NULL && fired == 1);
    AT(cache->position == old_position && cache->vertex_count == 12);
    AT(cache->dirty);
    AT(figure->emit_serial == emit_serial);
    AT(_test_txn_dirty(image, "position") == 3);
    AT(_scene_panel_render_visual_is_visible_drawable(image));
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_txn_draws(stream, 18) == 1);
    _test_scene_stream_destroy(stream);
    AT(!cache->dirty && cache->vertex_count == 18);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Both rectangle kinds: unusable, judged before the emission.
    const DvzVisualDataUpdate pixel_rects[] = {
        {"position_px", positions, 3}, {"extent_px", extents, 3}};
    AT(dvz_visual_set_data_many(image, pixel_rects, DVZ_ARRAY_COUNT(pixel_rects)) == DVZ_OK);
    AT(!_scene_visual_source_usable(image));
    uint32_t drawables = 1;
    AT(_test_txn_planned_drawables(figure, &drawables));
    AT(drawables == 0);
    AT(cache->vertex_count == 18);
    tst_expect_error_begin(suite);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    (void)tst_expect_error_end(suite);
    ANN(stream);
    AT(_test_txn_draws(stream, 18) == 0 && _test_txn_draws(stream, 12) == 0);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}
