/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Storage-pulled stroke-quad tests                                                             */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>

#include "_alloc.h"
#include "_storage_window.h"
#include "_visual_pipeline_internal.h"
#include "common.h"
#include "query/internal.h"
#include "stroke_pull_support.h"
#include "visuals/stroke/internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/* Small storage window used to exercise window seams with few items. */
#define TEST_PULL_WINDOW 64u

/* Authored rows of one test segment visual. */
typedef struct
{
    uint64_t count;
    float* start;
    float* end;
    DvzColor* color;
    float* width;
} TestPullRows;



/**
 * Allocate sparse segment rows: every item is an invisible zero-length point except the items
 * listed as visible, which get distinct horizontal strokes and colors.
 *
 * @param rows output rows
 * @param count item count
 * @param visible visible item indices
 * @param visible_count number of visible items
 * @return whether the rows were allocated
 */
static bool _test_pull_rows(
    TestPullRows* rows, uint64_t count, const uint64_t* visible, uint32_t visible_count)
{
    ANN(rows);
    dvz_memset(rows, sizeof(*rows), 0, sizeof(*rows));
    rows->count = count;
    rows->start = (float*)dvz_calloc((size_t)count, 3 * sizeof(float));
    rows->end = (float*)dvz_calloc((size_t)count, 3 * sizeof(float));
    rows->color = (DvzColor*)dvz_calloc((size_t)count, sizeof(DvzColor));
    rows->width = (float*)dvz_calloc((size_t)count, sizeof(float));
    if (rows->start == NULL || rows->end == NULL || rows->color == NULL || rows->width == NULL)
        return false;
    for (uint32_t v = 0; v < visible_count; v++)
    {
        uint64_t i = visible[v];
        if (i >= count)
            continue;
        float y = -0.8f + 0.4f * (float)v;
        rows->start[3 * i + 0] = -0.8f;
        rows->start[3 * i + 1] = y;
        rows->end[3 * i + 0] = 0.8f;
        rows->end[3 * i + 1] = y;
        rows->color[i] = (DvzColor){(uint8_t)(40 * v + 50), 200, (uint8_t)(i & 0xFF), 255};
        rows->width[i] = 4.0f + (float)v;
    }
    return true;
}



/**
 * Free test rows.
 *
 * @param rows the rows
 */
static void _test_pull_rows_destroy(TestPullRows* rows)
{
    ANN(rows);
    dvz_free(rows->start);
    dvz_free(rows->end);
    dvz_free(rows->color);
    dvz_free(rows->width);
    dvz_memset(rows, sizeof(*rows), 0, sizeof(*rows));
}



/**
 * Set every retained attribute of one segment from test rows.
 *
 * @param visual the segment
 * @param rows the rows
 * @return whether the data was set
 */
static bool _test_pull_set_rows(DvzVisual* visual, const TestPullRows* rows)
{
    ANN(visual);
    ANN(rows);
    DvzVisualDataUpdate updates[4] = {
        {.attr_name = "position_start", .data = rows->start, .item_count = (uint32_t)rows->count},
        {.attr_name = "position_end", .data = rows->end, .item_count = (uint32_t)rows->count},
        {.attr_name = "color", .data = rows->color, .item_count = (uint32_t)rows->count},
        {.attr_name = "stroke_width_px", .data = rows->width, .item_count = (uint32_t)rows->count},
    };
    return dvz_visual_set_data_many(visual, updates, 4) == DVZ_OK;
}



/**
 * Create one figure with one panel per requested attachment, all drawing one segment visual.
 *
 * @param scene the scene
 * @param panel_count number of panels holding the segment
 * @param out_visual output segment
 * @return the figure
 */
static DvzFigure* _test_pull_figure(DvzScene* scene, uint32_t panel_count, DvzVisual** out_visual)
{
    ANN(scene);
    ANN(out_visual);
    DvzFigure* figure = dvz_figure(scene, 64u * panel_count, 64, 0);
    DvzVisual* visual = dvz_segment(scene, 0);
    ANN(visual);
    for (uint32_t p = 0; p < panel_count; p++)
    {
        float w = 1.0f / (float)panel_count;
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){w * (float)p, 0.0f, w, 1.0f});
        ANN(panel);
        dvz_panel_add_visual(panel, visual, NULL);
    }
    *out_visual = visual;
    return figure;
}



/**
 * Return the storage binding entry of one bind group.
 *
 * @param bind_group create-bind-group command
 * @param binding binding number
 * @return the entry, or NULL
 */
static const DvzDrp2BindGroupEntry*
_test_pull_entry(const DvzDrp2Command* bind_group, uint32_t binding)
{
    if (bind_group == NULL)
        return NULL;
    for (uint32_t e = 0; e < bind_group->u.create_bind_group.entry_count; e++)
    {
        if (bind_group->u.create_bind_group.entries[e].binding == binding)
            return &bind_group->u.create_bind_group.entries[e];
    }
    return NULL;
}



/**
 * Check that window w of one first-frame stream binds its rows at their aligned offsets.
 *
 * @param stream first-frame stream that created the window bind groups
 * @param facts stream facts
 * @param item_count logical items
 * @param window_items items per window
 * @param capacity_items rows allocated per row buffer
 * @return 0 on success
 */
static int _test_pull_check_window_bindings(
    const DvzDrp2CommandStream* stream, const TestStrokePullStream* facts, uint64_t item_count,
    uint64_t window_items, uint64_t capacity_items)
{
    const uint32_t strides[4] = {12, 12, 4, 4};
    uint32_t window_count = _scene_storage_window_count(item_count, window_items);
    for (uint32_t w = 0; w < window_count; w++)
    {
        uint64_t first = 0;
        uint64_t count = 0;
        AT(_scene_storage_window_range(item_count, window_items, w, &first, &count));
        uint64_t bound = _scene_storage_window_bound_items(capacity_items, first, window_items);
        AT(bound >= count);
        const DvzDrp2Command* bg = _test_stroke_pull_bind_group(stream, facts->draw_set1[w]);
        ANN(bg);
        AT(bg->u.create_bind_group.entry_count == 2 + DVZ_STROKE_PULL_INPUT_COUNT);
        for (uint32_t i = 0; i < DVZ_STROKE_PULL_INPUT_COUNT; i++)
        {
            const DvzDrp2BindGroupEntry* entry =
                _test_pull_entry(bg, DVZ_SCENE_SHADER_BINDING_STORAGE_INPUT_0 + i);
            ANN(entry);
            AT(entry->binding_type == DVZ_DRP2_BINDING_TYPE_STORAGE_BUFFER);
            AT(entry->offset == first * strides[i]);
            AT(entry->offset % DVZ_SCENE_STORAGE_OFFSET_ALIGNMENT == 0);
            AT(entry->size == bound * strides[i]);
            AT(entry->size <= DVZ_SCENE_STORAGE_BINDING_MAX_BYTES);
        }
        AT(_test_pull_entry(bg, DVZ_SCENE_SHADER_BINDING_MATERIAL_PARAMS) != NULL);
        AT(_test_pull_entry(bg, DVZ_SCENE_SHADER_BINDING_PANEL_LIGHTS) != NULL);
    }
    return 0;
}



/**
 * Emit one figure while the append of one derived payload fails once.
 *
 * @param suite the test suite, for the expected error
 * @param figure the figure
 * @param name the payload name
 * @return whether the emission failed on the injected append
 */
static bool _test_pull_emit_fails_on(TstContext* suite, DvzFigure* figure, const char* name)
{
    DvzScene* scene = figure->scene;
    size_t size = sizeof(scene->test.fail_payload_name);
    if (strlen(name) >= size)
        return false;
    dvz_memcpy(scene->test.fail_payload_name, size, name, strlen(name) + 1);
    scene->test.fail_payload_skip = 0;
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    (void)tst_expect_error_end(suite);
    bool fired = scene->test.fail_payload_name[0] == '\0';
    scene->test.fail_payload_name[0] = '\0';
    if (stream != NULL)
    {
        _test_scene_stream_destroy(stream);
        return false;
    }
    return fired;
}



/**
 * Build and emit one standalone WGSL segment query plan.
 *
 * @param figure the figure
 * @param panel the panel
 * @param visual the segment
 * @param plan output query plan, owning its scratch
 * @return the emitted stream, or NULL
 */
static DvzDrp2CommandStream* _test_pull_query_emit(
    DvzFigure* figure, DvzPanel* panel, DvzVisual* visual, DvzSceneQueryPlan* plan)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_readback = true;
    caps.shader_format_wgsl = true;
    caps.shader_format_glsl = false;
    DvzPendingQueryRequest pending = {
        .panel = panel,
        .x = 32.0,
        .y = 32.0,
        .request =
            {DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 1,
             .target = DVZ_SCENE_TARGET_ITEM},
    };
    const DvzSceneQueryFamilyOps* ops =
        _dvz_scene_query_family_ops_for_visual(panel, visual, &pending.request);
    if (ops == NULL || ops->build == NULL)
        return NULL;
    DvzSceneQueryBuildContext ctx = {
        .figure = figure,
        .panel = panel,
        .visual = visual,
        .executor = &figure->scene->query_executor,
        .pending = &pending,
        .caps = &caps,
        .profile = DVZ_QUERY_PROFILE_U32_R32,
    };
    if (!_scene_query_request_ndc(figure, panel, pending.x, pending.y, ctx.request_ndc) ||
        !ops->build(&ctx, plan) || plan->scratch.plan == NULL)
        return NULL;

    DvzFramePlanEmitter* emitter = dvz_frame_plan_emitter();
    if (emitter == NULL)
        return NULL;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    cfg.target_width = plan->target_width;
    cfg.target_height = plan->target_height;
    cfg.color_target_format = DVZ_FORMAT_R32_UINT;
    DvzDrp2CommandStream* stream =
        dvz_frame_plan_emitter_emit_drp2(emitter, plan->scratch.plan, &caps, &report, &cfg);
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
        log_warn("segment pull query diagnostic: %s", dvz_diagnostic_report_get(&report, i));
    uint32_t diagnostics = dvz_diagnostic_report_count(&report);
    dvz_frame_plan_emitter_destroy(emitter);
    if (diagnostics != 0)
    {
        _test_scene_stream_destroy(stream);
        return NULL;
    }
    return stream;
}



/* Allocation-failure injection: the fail_at-th allocation call returns NULL. */
static const DvzAllocator* TEST_PULL_ALLOC_BASE = NULL;
static uint32_t TEST_PULL_ALLOC_CALLS = 0;
static uint32_t TEST_PULL_ALLOC_FAIL_AT = 0;



/**
 * Count one allocation call and return whether it is the one that must fail.
 *
 * @return whether the call fails
 */
static bool _test_pull_alloc_fails(void)
{
    TEST_PULL_ALLOC_CALLS++;
    return TEST_PULL_ALLOC_CALLS == TEST_PULL_ALLOC_FAIL_AT;
}



/**
 * Allocate through the saved allocator unless this call must fail.
 *
 * @param size byte size
 * @return the allocation, or NULL
 */
static void* _test_pull_failing_malloc(DvzSize size)
{
    return _test_pull_alloc_fails() ? NULL : TEST_PULL_ALLOC_BASE->malloc_fn(size);
}



/**
 * Allocate zeroed memory through the saved allocator unless this call must fail.
 *
 * @param count item count
 * @param size item byte size
 * @return the allocation, or NULL
 */
static void* _test_pull_failing_calloc(DvzSize count, DvzSize size)
{
    return _test_pull_alloc_fails() ? NULL : TEST_PULL_ALLOC_BASE->calloc_fn(count, size);
}



/**
 * Reallocate through the saved allocator unless this call must fail.
 *
 * @param pointer the allocation
 * @param size new byte size
 * @return the allocation, or NULL with the input unchanged
 */
static void* _test_pull_failing_realloc(void* pointer, DvzSize size)
{
    return _test_pull_alloc_fails() ? NULL : TEST_PULL_ALLOC_BASE->realloc_fn(pointer, size);
}



/**
 * Update one segment CPU cache while one allocation call fails.
 *
 * The failing allocator is installed only around the update and is always restored before
 * returning, so no assertion can leave it active.
 *
 * @param suite the test suite, for the expected error
 * @param visual the segment
 * @param fail_at one-based allocation call that fails
 * @param out_calls output number of allocation calls made by the update
 * @return whether the update succeeded
 */
static bool _test_pull_update_failing(
    TstContext* suite, DvzVisual* visual, uint32_t fail_at, uint32_t* out_calls)
{
    TEST_PULL_ALLOC_BASE = dvz_get_allocator();
    DvzAllocator failing = *TEST_PULL_ALLOC_BASE;
    failing.malloc_fn = _test_pull_failing_malloc;
    failing.calloc_fn = _test_pull_failing_calloc;
    failing.realloc_fn = _test_pull_failing_realloc;
    TEST_PULL_ALLOC_CALLS = 0;
    TEST_PULL_ALLOC_FAIL_AT = fail_at;
    tst_expect_error_begin(suite);
    dvz_set_allocator(&failing);
    bool ok = _stroke_quad_cache_update(visual, false);
    dvz_set_allocator(TEST_PULL_ALLOC_BASE);
    (void)tst_expect_error_end(suite);
    *out_calls = TEST_PULL_ALLOC_CALLS;
    TEST_PULL_ALLOC_BASE = NULL;
    TEST_PULL_ALLOC_FAIL_AT = 0;
    return ok;
}



/**
 * Set n test rows on one segment, emit, and check that the GPU rows match and settle.
 *
 * The emission must upload rows equal to the source, leave no pending work, and the next
 * emission must upload nothing.
 *
 * @param figure the figure
 * @param visual the segment
 * @param rows the test rows, holding at least n items
 * @param n the item count
 * @param shadow the GPU shadow, updated
 * @return 0 on success
 */
static int _test_pull_settle(
    DvzFigure* figure, DvzVisual* visual, TestPullRows* rows, uint64_t n,
    TestStrokePullShadow* shadow)
{
    uint64_t W = _stroke_pull_window_items(visual);
    rows->count = n;
    AT(_test_pull_set_rows(visual, rows));
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    bool applied = _test_stroke_pull_shadow_apply(shadow, &facts);
    _test_scene_stream_destroy(stream);
    AT(applied);
    AT(_test_stroke_pull_check_rows(
           shadow, rows->start, rows->end, rows->color, rows->width, n, W) == 0);
    AT(!_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    _test_scene_stream_destroy(stream);
    AT(facts.write_count == 0);
    return 0;
}



/* Payload label suffixes of the curved-vector (stroked path) bundle. */
#define TEST_PULL_PATH_PAYLOADS 9u
static const char* const TEST_PULL_PATH_SUFFIXES[TEST_PULL_PATH_PAYLOADS] = {
    "_position_start", "_position",   "_position_end",  "_position_next", "_color",
    "_line_width",     "_path_flags", "_path_distance", "_index"};



/**
 * Count the curved-vector payloads one stream writes.
 *
 * @param stream the stream
 * @return number of path payloads written
 */
static uint32_t _test_pull_path_writes(const DvzDrp2CommandStream* stream)
{
    uint32_t count = 0;
    for (uint32_t k = 0; k < TEST_PULL_PATH_PAYLOADS; k++)
        count += _test_stroke_pull_find_write(stream, TEST_PULL_PATH_SUFFIXES[k]) != NULL;
    return count;
}



/**
 * Check that one stream uploads the curved bundle a fresh curved vector would upload.
 *
 * A reference vector with the same positions, colors and widths and no displacement is emitted
 * in its own scene. Every path payload (rows, adjacency, gap flags, distances and indices) must
 * match it byte for byte.
 *
 * @param stream the stream under test
 * @param positions point positions
 * @param colors point colors
 * @param widths point widths
 * @param count point count
 * @return 0 on success
 */
static int _test_pull_check_curved(
    const DvzDrp2CommandStream* stream, const float* positions, const DvzColor* colors,
    const float* widths, uint32_t count)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* reference = dvz_vector(scene, 0);
    ANN(reference);
    AT(dvz_visual_set_data(reference, "position", positions, count) == DVZ_OK);
    AT(dvz_visual_set_data(reference, "color", colors, count) == DVZ_OK);
    AT(dvz_visual_set_data(reference, "stroke_width_px", widths, count) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, reference, NULL) == DVZ_OK);
    DvzDrp2CommandStream* expected = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(expected);
    int rc = 0;
    for (uint32_t k = 0; k < TEST_PULL_PATH_PAYLOADS; k++)
    {
        const DvzDrp2Command* got =
            _test_stroke_pull_find_write(stream, TEST_PULL_PATH_SUFFIXES[k]);
        const DvzDrp2Command* want =
            _test_stroke_pull_find_write(expected, TEST_PULL_PATH_SUFFIXES[k]);
        if (got == NULL || want == NULL || got->u.write_buffer.size == 0 ||
            got->u.write_buffer.offset != want->u.write_buffer.offset ||
            got->u.write_buffer.size != want->u.write_buffer.size ||
            got->u.write_buffer.data_raw == NULL || want->u.write_buffer.data_raw == NULL ||
            memcmp(
                got->u.write_buffer.data_raw, want->u.write_buffer.data_raw,
                (size_t)want->u.write_buffer.size) != 0)
        {
            log_error("curved payload %s differs from the reference", TEST_PULL_PATH_SUFFIXES[k]);
            rc = 1;
        }
    }
    _test_scene_stream_destroy(expected);
    dvz_scene_destroy(scene);
    return rc;
}



/**
 * Return the emitter resource registered under one key.
 *
 * @param emitter the emitter
 * @param key the resource key
 * @return the resource
 */
static ResourceId* _test_pull_resource(DvzFramePlanEmitter* emitter, const char* key)
{
    bool is_new = false;
    return _resource_entry(&emitter->resources, key, &is_new);
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Verify the portable storage-window arithmetic.
 *
 * The production window keeps the largest index at 0xFFFFFF; window offsets stay 256-byte
 * aligned for 12- and 4-byte rows; bindings stay within 2^27 bytes; capacity buckets bound the
 * number of distinct allocations while padding at most a quarter; window bind group keys name
 * the exact row range and refuse truncation.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_window_math(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;

    AT(W == 4194304u);
    AT(4u * W - 1u == DVZ_SCENE_STORAGE_MAX_INDEX_VALUE);
    AT(!_scene_storage_window_items_valid(0));
    AT(!_scene_storage_window_items_valid(TEST_PULL_WINDOW - 1u));
    AT(_scene_storage_window_items_valid(TEST_PULL_WINDOW));
    AT(_scene_storage_window_items_valid(W));
    AT(!_scene_storage_window_items_valid(W + DVZ_SCENE_STORAGE_ITEM_GRANULE));

    // Window counts and ranges around the seams.
    AT(_scene_storage_window_count(0, W) == 0);
    AT(_scene_storage_window_count(1, W) == 1);
    AT(_scene_storage_window_count(W - 1, W) == 1);
    AT(_scene_storage_window_count(W, W) == 1);
    AT(_scene_storage_window_count(W + 1, W) == 2);
    AT(_scene_storage_window_count((uint64_t)DVZ_SCENE_STORAGE_ITEM_MAX + 1u, W) == 0);
    AT(_scene_storage_window_count(65, 63) == 0);
    uint64_t first = 0;
    uint64_t count = 0;
    AT(_scene_storage_window_range(W + 1, W, 0, &first, &count) && first == 0 && count == W);
    AT(_scene_storage_window_range(W + 1, W, 1, &first, &count) && first == W && count == 1);
    AT(!_scene_storage_window_range(W + 1, W, 2, &first, &count));
    AT(_scene_storage_index_count(W - 1, W) == (W - 1) * 6u);
    AT(_scene_storage_index_count(W + 1, W) == W * 6u);

    // Window-local indices: item j uses corners 4j..4j+3; the last of a full window is 4W - 1.
    uint32_t indices[TEST_PULL_WINDOW * DVZ_SCENE_STORAGE_QUAD_INDICES] = {0};
    _scene_storage_fill_window_indices(indices, TEST_PULL_WINDOW);
    AT(indices[0] == 0 && indices[1] == 1 && indices[2] == 2);
    AT(indices[3] == 0 && indices[4] == 2 && indices[5] == 3);
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(indices); i++)
        max_index = indices[i] > max_index ? indices[i] : max_index;
    AT(max_index == 4u * TEST_PULL_WINDOW - 1u);

    // Aligned bindings, refused misalignment, overrun and oversize.
    uint64_t offset = 0;
    uint64_t size = 0;
    AT(_scene_storage_window_binding(W, 1, 12, (W + 64) * 12, &offset, &size));
    AT(offset == W * 12 && offset % 256 == 0 && size == 12);
    AT(_scene_storage_window_binding(64, 64, 4, 128 * 4, &offset, &size));
    AT(offset == 256 && size == 256);
    AT(!_scene_storage_window_binding(1, 64, 12, 128 * 12, &offset, &size));
    AT(!_scene_storage_window_binding(64, 65, 12, 128 * 12, &offset, &size));
    AT(!_scene_storage_window_binding(0, W, 36, W * 36, &offset, &size));
    AT(!_scene_storage_window_binding(0, 64, 6, 64 * 6, &offset, &size));
    AT(_scene_storage_window_binding(0, W, 12, W * 12, &offset, &size));
    AT(size <= DVZ_SCENE_STORAGE_BINDING_MAX_BYTES);

    // Tail windows bind up to the capacity, full windows exactly one window.
    AT(_scene_storage_window_bound_items(320, 256, TEST_PULL_WINDOW) == 64);
    AT(_scene_storage_window_bound_items(320, 0, W) == 320);
    AT(_scene_storage_window_bound_items(5u * W / 4u, W, W) == W / 4u);

    // Capacity buckets: granule multiples, at most 25% padding, few distinct sizes.
    AT(_scene_storage_capacity_items(1) == 256);
    AT(_scene_storage_capacity_items(256) == 256);
    AT(_scene_storage_capacity_items(257) == 320);
    AT(_scene_storage_capacity_items(W) == W);
    AT(_scene_storage_capacity_items(W + 1) == W + W / 4u);
    uint64_t previous = 0;
    uint32_t distinct = 0;
    for (uint64_t n = 1; n <= 1000000u; n += 1 + n / 997u)
    {
        uint64_t cap = _scene_storage_capacity_items(n);
        AT(cap >= n && cap % DVZ_SCENE_STORAGE_ITEM_GRANULE == 0);
        AT(n < 256 || 4u * cap <= 5u * n + 4u * DVZ_SCENE_STORAGE_ITEM_GRANULE);
        AT(cap >= previous);
        distinct += cap != previous;
        previous = cap;
    }
    AT(distinct <= 4u * 13u);

    // Keys name the layout, resources and exact row range; truncation is refused.
    uint64_t ids[4] = {11, 12, 13, 14};
    char key_a[DVZ_SCENE_LABEL_SIZE];
    char key_b[DVZ_SCENE_LABEL_SIZE];
    char tiny[16];
    AT(_scene_storage_bind_group_key(key_a, sizeof(key_a), 1, 2, 3, ids, 4, 0, 64));
    AT(_scene_storage_bind_group_key(key_b, sizeof(key_b), 1, 2, 3, ids, 4, 0, 128));
    AT(strcmp(key_a, key_b) != 0);
    AT(_scene_storage_bind_group_key(key_b, sizeof(key_b), 1, 2, 3, ids, 4, 64, 64));
    AT(strcmp(key_a, key_b) != 0);
    AT(!_scene_storage_bind_group_key(tiny, sizeof(tiny), 1, 2, 3, ids, 4, 0, 64));
    uint64_t big[4] = {UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX};
    AT(!_scene_storage_bind_group_key(
        key_a, sizeof(key_a), UINT64_MAX, UINT64_MAX, UINT64_MAX, big, 4, UINT64_MAX, UINT64_MAX));
    return 0;
}



/**
 * Verify segments split into storage windows at W - 1, W and W + 1 items with a small window.
 *
 * Geometry is sparse: only the items around the seam are visible. Each window draws its own
 * items from index zero with a bind group whose storage offsets start at its first global row,
 * so global rows and one-based query IDs survive the seam. Both shader formats share the draws,
 * and the first-frame stream passes DRP2 validation.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_window_seams(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = TEST_PULL_WINDOW;
    const uint64_t counts[4] = {W - 1, W, W + 1, 2 * W + 1};
    const DvzSceneShaderFormat formats[2] = {
        DVZ_SCENE_SHADER_FORMAT_GLSL, DVZ_SCENE_SHADER_FORMAT_WGSL};
    const char* prefixes[2] = {"_pipe_segmentg", "_pipe_segmentw"};

    for (uint32_t f = 0; f < 2; f++)
    {
        for (uint32_t c = 0; c < 4; c++)
        {
            uint64_t n = counts[c];
            DvzScene* scene = dvz_scene();
            scene->test.storage_window_items = (uint32_t)W;
            DvzVisual* visual = NULL;
            DvzFigure* figure = _test_pull_figure(scene, 1, &visual);
            uint64_t visible[4] = {0, W - 1, W, n - 1};
            TestPullRows rows = {0};
            AT(_test_pull_rows(&rows, n, visible, 4));
            AT(_test_pull_set_rows(visual, &rows));

            DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, formats[f]);
            ANN(stream);
            AT(dvz_drp2_validate_stream(stream).ok);
            TestStrokePullStream facts = {0};
            TestStrokePullShadow shadow = {0};
            _test_stroke_pull_scan(stream, prefixes[f], &facts);
            AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
            AT(_test_stroke_pull_check_draws(&facts, n, W, true) == 0);
            AT(_test_stroke_pull_check_rows(
                   &shadow, rows.start, rows.end, rows.color, rows.width, n, W) == 0);
            const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->segment.gpu;
            AT(cache->window_items == W);
            AT(_test_pull_check_window_bindings(stream, &facts, n, W, cache->item_capacity) == 0);
            // The rows buffer is allocated at the bucketed capacity, not the logical count.
            ANN(facts.creates[TEST_STROKE_PULL_START]);
            AT(facts.creates[TEST_STROKE_PULL_START]->u.create_buffer.size ==
               cache->item_capacity * 12u);
            AT((facts.creates[TEST_STROKE_PULL_START]->u.create_buffer.usage &
                DVZ_DRP2_BUFFER_USAGE_STORAGE) != 0);
            _test_stroke_pull_shadow_destroy(&shadow);
            _test_scene_stream_destroy(stream);

            if (f == 1 && n == W + 1)
            {
                // Queries pull the same windows and keep global one-based IDs across the seam.
                DvzPanel* panel = &figure->panels[0];
                dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
                DvzSceneQueryPlan plan = {0};
                stream = _test_pull_query_emit(figure, panel, visual, &plan);
                ANN(stream);
                AT(dvz_drp2_validate_stream(stream).ok);
                uint32_t draws = 0;
                for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
                {
                    const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
                    if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
                    {
                        AT(cmd->u.draw_indexed.index_count ==
                           (draws == 0 ? W : 1u) * DVZ_SCENE_STORAGE_QUAD_INDICES);
                        draws++;
                    }
                }
                AT(draws == 2);
                ANN(plan.scratch.query_ids);
                // Invisible (zero-alpha) items hold no identity; visible seam items keep theirs.
                AT(plan.scratch.query_ids[W - 1] == (uint32_t)W);
                AT(plan.scratch.query_ids[W] == (uint32_t)W + 1u);
                AT(plan.scratch.query_ids[1] == 0u);
                _test_scene_stream_destroy(stream);
                _scene_query_scratch_destroy(&plan.scratch);
            }
            _test_pull_rows_destroy(&rows);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}



/**
 * Verify the production window seam at 2^22 items.
 *
 * Geometry is sparse: only the last item of the first window and the first item of the second
 * one are visible. W + 1 items draw one full window, whose largest index is 0xFFFFFF, then one
 * item from the second window, whose bindings start at row W. W and W - 1 items draw one window.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_full_window_seam(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    DvzScene* scene = dvz_scene();
    DvzVisual* visual = NULL;
    DvzFigure* figure = _test_pull_figure(scene, 1, &visual);
    uint64_t visible[2] = {W - 1, W};
    TestPullRows rows = {0};
    AT(_test_pull_rows(&rows, W + 1, visible, 2));

    const uint64_t counts[3] = {W + 1, W, W - 1};
    for (uint32_t c = 0; c < 3; c++)
    {
        uint64_t n = counts[c];
        rows.count = n;
        AT(_test_pull_set_rows(visual, &rows));
        DvzDrp2CommandStream* stream =
            _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        TestStrokePullStream facts = {0};
        _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
        AT(_test_stroke_pull_check_draws(&facts, n, W, c == 0) == 0);
        const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->segment.gpu;
        if (c == 0)
        {
            AT(dvz_drp2_validate_stream(stream).ok);
            AT(_test_pull_check_window_bindings(stream, &facts, n, W, cache->item_capacity) == 0);
            // The window-local index payload spans one full window, up to 0xFFFFFF.
            const DvzDrp2Command* index = facts.writes[TEST_STROKE_PULL_INDEX];
            ANN(index);
            AT(index->u.write_buffer.size == W * DVZ_SCENE_STORAGE_QUAD_INDICES * 4u);
            const uint32_t* values = (const uint32_t*)index->u.write_buffer.data_raw;
            AT(values[W * DVZ_SCENE_STORAGE_QUAD_INDICES - 1] ==
               DVZ_SCENE_STORAGE_MAX_INDEX_VALUE);
            // The seam rows land at their global positions.
            const DvzDrp2Command* start = facts.writes[TEST_STROKE_PULL_START];
            ANN(start);
            const float* up = (const float*)start->u.write_buffer.data_raw;
            AC(up[3 * (W - 1)], rows.start[3 * (W - 1)], 1e-6f);
            AC(up[3 * W + 1], rows.start[3 * W + 1], 1e-6f);
        }
        // Rows follow the logical count; the window-local index payload is unchanged while
        // min(n, W) is, so W + 1 -> W writes rows only.
        ANN(facts.writes[TEST_STROKE_PULL_START]);
        AT(facts.writes[TEST_STROKE_PULL_START]->u.write_buffer.size == n * 12u);
        AT((facts.writes[TEST_STROKE_PULL_INDEX] != NULL) == (c != 1));
        AT(cache->index_count == (n < W ? n : W) * DVZ_SCENE_STORAGE_QUAD_INDICES);
        _test_scene_stream_destroy(stream);
    }
    _test_pull_rows_destroy(&rows);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify that growing a segment one row per frame reuses buffers and window bind groups.
 *
 * Capacity grows by buckets, so 600 appends recreate the row buffers a handful of times and each
 * window's bind group is created once per bucket at most. Buffers are allocated at the bucketed
 * capacity and the CPU cache reports its allocated bytes. Shrinking keeps the allocation, and
 * regrowing within it creates nothing.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_growth_buckets(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = TEST_PULL_WINDOW;
    const uint64_t max_items = 600;
    DvzScene* scene = dvz_scene();
    scene->test.storage_window_items = (uint32_t)W;
    DvzVisual* visual = NULL;
    DvzFigure* figure = _test_pull_figure(scene, 1, &visual);
    uint64_t visible[2] = {0, max_items - 1};
    TestPullRows rows = {0};
    AT(_test_pull_rows(&rows, max_items, visible, 2));
    const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->segment.gpu;

    uint32_t buffer_creates = 0;
    uint32_t bind_group_creates = 0;
    for (uint64_t n = 1; n <= max_items; n++)
    {
        rows.count = n;
        AT(_test_pull_set_rows(visual, &rows));
        DvzDrp2CommandStream* stream =
            _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
        ANN(stream);
        TestStrokePullStream facts = {0};
        _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
        AT(_test_stroke_pull_check_draws(&facts, n, W, n == 1) == 0);
        AT(cache->item_capacity == _scene_storage_capacity_items(n));
        AT(_stroke_quad_cache_bytes(cache) ==
           cache->item_capacity * 32u + cache->index_capacity * sizeof(uint32_t));
        if (facts.creates[TEST_STROKE_PULL_START] != NULL)
        {
            buffer_creates++;
            AT(facts.creates[TEST_STROKE_PULL_START]->u.create_buffer.size ==
               cache->item_capacity * 12u);
        }
        for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
        {
            const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
            if (cmd->type != DVZ_DRP2_COMMAND_CREATE_BIND_GROUP)
                continue;
            const char* label =
                dvz_drp2_stream_label(stream, cmd->u.create_bind_group.bind_group_layout_id);
            if (label != NULL && strstr(label, "_bgl_material_params_lights_vstorage4") != NULL)
                bind_group_creates++;
        }
        _test_scene_stream_destroy(stream);
    }
    // 256, 320, 384, 448, 512, 640 rows: six allocations for 600 appends.
    AT(buffer_creates <= 6);
    // Ten windows of 64 rows, a handful of tail variants per bucket.
    AT(bind_group_creates <= 10 + 2 * 6);

    // Shrink, then regrow within the allocation: no buffer is created again.
    rows.count = 10;
    AT(_test_pull_set_rows(visual, &rows));
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_check_draws(&facts, 10, W, false) == 0);
    for (uint32_t k = 0; k < TEST_STROKE_PULL_PAYLOADS; k++)
        AT(facts.creates[k] == NULL);
    _test_scene_stream_destroy(stream);
    rows.count = max_items;
    AT(_test_pull_set_rows(visual, &rows));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_check_draws(&facts, max_items, W, false) == 0);
    for (uint32_t k = 0; k < TEST_STROKE_PULL_PAYLOADS; k++)
        AT(facts.creates[k] == NULL);
    _test_scene_stream_destroy(stream);

    _test_pull_rows_destroy(&rows);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify that pulled stroke payloads upload transactionally.
 *
 * The segment is drawn by two panels. A failed append commits nothing and keeps the visual
 * pending; a successful retry uploads only the uncommitted payloads, once for both attachments.
 * A failure on the first frame keeps every payload pending, and an emitter reset uploads every
 * payload again, even after a failed attempt with the new emitter.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_failed_emit_retry(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    DvzScene* scene = dvz_scene();
    DvzVisual* visual = NULL;
    DvzFigure* figure = _test_pull_figure(scene, 2, &visual);
    uint64_t visible[3] = {0, 1, 2};
    TestPullRows rows = {0};
    AT(_test_pull_rows(&rows, 3, visible, 3));
    AT(_test_pull_set_rows(visual, &rows));
    const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->segment.gpu;

    // A failure on the first frame commits nothing.
    AT(_test_pull_emit_fails_on(suite, figure, "index"));
    for (uint32_t k = 0; k < DVZ_STROKE_PULL_PAYLOAD_COUNT; k++)
        AT(cache->committed_serial[k] == 0 && cache->content_serial[k] != 0);
    AT(_scene_figure_has_pending_render_work(figure));

    // The retry uploads every payload once, for both attachments.
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    // Two panels, two draws of one window each.
    AT(facts.draw_count == 2);
    AT(_test_stroke_pull_check_rows(&shadow, rows.start, rows.end, rows.color, rows.width, 3, W) ==
       0);
    _test_scene_stream_destroy(stream);
    for (uint32_t k = 0; k < DVZ_STROKE_PULL_PAYLOAD_COUNT; k++)
        AT(cache->committed_serial[k] == cache->content_serial[k]);
    AT(!_scene_figure_has_pending_render_work(figure));

    // A color update whose append fails stays pending; the other payloads stay committed.
    DvzColor color = {9, 8, 7, 255};
    AT(dvz_visual_set_data_range(visual, "color", 2, &color, 1) == DVZ_OK);
    rows.color[2] = color;
    uint64_t committed_width = cache->committed_serial[DVZ_STROKE_PULL_PAYLOAD_LINE_WIDTH];
    uint64_t committed_color = cache->committed_serial[DVZ_STROKE_PULL_PAYLOAD_COLOR];
    AT(_test_pull_emit_fails_on(suite, figure, "color"));
    AT(cache->committed_serial[DVZ_STROKE_PULL_PAYLOAD_COLOR] == committed_color);
    AT(cache->content_serial[DVZ_STROKE_PULL_PAYLOAD_COLOR] != committed_color);
    AT(cache->staged_attempt != scene->emit_attempt_serial || cache->staged_attempt == 0);
    AT(cache->committed_serial[DVZ_STROKE_PULL_PAYLOAD_LINE_WIDTH] == committed_width);
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_test_pull_emit_fails_on(suite, figure, "color"));
    AT(cache->committed_serial[DVZ_STROKE_PULL_PAYLOAD_COLOR] == committed_color);

    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == 1 && facts.writes[TEST_STROKE_PULL_COLOR] != NULL);
    AT(_test_stroke_pull_check_rows(&shadow, rows.start, rows.end, rows.color, rows.width, 3, W) ==
       0);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    // A new emitter holds no buffer: every payload uploads again, even after a failed attempt.
    AT(_scene_runtime_emitter_reset(scene));
    for (uint32_t k = 0; k < DVZ_STROKE_PULL_PAYLOAD_COUNT; k++)
        AT(cache->committed_serial[k] == 0);
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_test_pull_emit_fails_on(suite, figure, "line_width"));
    for (uint32_t k = 0; k < DVZ_STROKE_PULL_PAYLOAD_COUNT; k++)
        AT(cache->committed_serial[k] == 0);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    AT(dvz_drp2_validate_stream(stream).ok);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    _test_stroke_pull_shadow_destroy(&shadow);
    _test_pull_rows_destroy(&rows);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify that a parameter-only vector update stays pending until its upload commits.
 *
 * A scale or anchor change rebuilds both endpoint rows on the CPU. When the upload fails, the
 * CPU cache is clean but the visual stays pending, and the retry uploads the new endpoints. A
 * newer vector resource generation, as left by a curved-vector commit to the shared resources,
 * makes every straight payload upload again, once.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_vector_param_retry(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    float positions[6] = {-0.5f, 0.0f, 0.0f, 0.2f, 0.3f, 0.0f};
    float vectors[6] = {0.2f, 0.1f, 0.0f, -0.1f, 0.2f, 0.0f};
    DvzColor colors[2] = {{255, 0, 0, 255}, {0, 0, 255, 255}};
    float widths[2] = {3.0f, 5.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 2) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "vector", vectors, 2) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, 2) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, 2) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->vector.stroke_gpu;

    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Scale 3 with the tail anchor; the endpoint upload fails.
    DvzVectorStyle style = dvz_vector_style();
    style.scale = 3.0f;
    AT(dvz_vector_set_style(visual, &style) == DVZ_OK);
    AT(_test_pull_emit_fails_on(suite, figure, "position_end"));
    AT(!cache->dirty);
    AT(_stroke_quad_upload_uncommitted(visual));
    AT(_scene_figure_has_pending_render_work(figure));

    float start[6] = {0};
    float end[6] = {0};
    for (uint32_t k = 0; k < 6; k++)
    {
        start[k] = positions[k];
        end[k] = positions[k] + 3.0f * vectors[k];
    }
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.writes[TEST_STROKE_PULL_START] != NULL && facts.writes[TEST_STROKE_PULL_END] != NULL);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, 2, W) == 0);
    _test_scene_stream_destroy(stream);
    AT(!_stroke_quad_upload_uncommitted(visual));
    AT(!_scene_figure_has_pending_render_work(figure));

    // The curved bundle committed to the shared resources since: everything uploads again. The
    // public curved/straight round trip is covered by the representation-switch test.
    _visual_family_state(visual)->vector.resource_generation += 1;
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));
    // And only once.
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(facts.write_count == 0);
    _test_scene_stream_destroy(stream);

    _test_stroke_pull_shadow_destroy(&shadow);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify that pulled draw packets carry no vertex buffer and one bind group per window.
 *
 * A pipeline without vertex input never receives vertex buffer bindings: a descriptor that still
 * carries vertex buffers, a storage-count mismatch, stale draw counts or missing window bind
 * groups are refused. A valid packet lowers to one indexed draw per window, each after its own
 * set-1 bind group.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_packet_validation(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = TEST_PULL_WINDOW;
    const uint64_t n = 2 * W + 1;

    ConverterState state = {0};
    _state_init(&state);
    DvzSceneVisualDesc visual = {0};
    visual.kind = DVZ_SCENE_VISUAL_DESC_SEGMENT;
    visual.visual_type = DVZ_VISUAL_TYPE_SEGMENT;
    visual.topology = DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    visual.instance_count = 1;
    visual.vertex_count = (uint32_t)n;
    visual.index_format = "uint32";
    visual.storage_input_count = DVZ_STROKE_PULL_INPUT_COUNT;
    const uint32_t strides[4] = {12, 12, 4, 4};
    const char* keys[5] = {"t_start", "t_end", "t_color", "t_width", "t_index"};
    uint64_t ids[5] = {0};
    for (uint32_t i = 0; i < 5; i++)
    {
        bool is_new = false;
        ResourceId* resource = _resource_entry(&state, keys[i], &is_new);
        ANN(resource);
        ids[i] = resource->id;
        AT(ids[i] != 0);
        uint64_t rows = i < 4 ? 256 : W * DVZ_SCENE_STORAGE_QUAD_INDICES;
        uint32_t stride = i < 4 ? strides[i] : sizeof(uint32_t);
        resource->byte_size = rows * stride;
        resource->logical_byte_size = (i < 4 ? n : rows) * stride;
        resource->logical_item_count = i < 4 ? n : rows;
        resource->has_logical_extent = true;
        resource->item_stride = stride;
        resource->usage = i < 4 ? DVZ_DRP2_BUFFER_USAGE_STORAGE : DVZ_DRP2_BUFFER_USAGE_INDEX;
        if (i < 4)
        {
            visual.storage_buffer_ids[i] = ids[i];
            visual.storage_strides[i] = strides[i];
        }
    }
    visual.index_buffer_id = ids[4];
    visual.index_count = (uint32_t)(W * DVZ_SCENE_STORAGE_QUAD_INDICES);
    visual.storage_item_count = (uint32_t)n;
    visual.storage_window_items = (uint32_t)W;

    DvzSceneVisualPipelineDesc pipeline = {0};
    _stroke_pull_pipeline_layout(&pipeline);
    AT(pipeline.vertex_buffer_count == 0 && pipeline.binding_count == 0);
    AT(pipeline.attr_count == 0 && pipeline.storage_input_count == DVZ_STROKE_PULL_INPUT_COUNT);

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    SceneDrawPacket packet = {0};
    AT(_scene_draw_packet_init(
        &state, &visual, &pipeline, 1, 2, 3, 0, 0, DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
        DVZ_FRAME_PLAN_VIEWPORT_PANEL, DVZ_SCENE_SHADER_FORMAT_GLSL, &report, &packet));
    AT(packet.vertex_buffer_count == 0);
    AT(packet.storage_window_count == 3);
    AT(packet.index_count == W * DVZ_SCENE_STORAGE_QUAD_INDICES);

    // Missing or partial window bind groups are refused.
    uint64_t window_bgs[3] = {30, 31, 32};
    tst_expect_error_begin(suite);
    AT(!_scene_draw_packet_set_storage_windows(&packet, window_bgs, 2, &report));
    (void)tst_expect_error_end(suite);
    dvz_diagnostic_report_init(&report);
    AT(_scene_draw_packet_set_storage_windows(&packet, window_bgs, 3, &report));
    AT(packet.bg_set1 == 30);

    // One draw per window, from index zero, after the window's bind group; no vertex buffer.
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    uint64_t last_set1 = 30;
    AT(_scene_draw_packet_emit_windows(stream, 9, &packet, &last_set1));
    AT(!_scene_draw_packet_emit(stream, 9, &packet));
    uint32_t draws = 0;
    uint32_t binds = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        AT(cmd->type != DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER);
        if (cmd->type == DVZ_DRP2_COMMAND_SET_BIND_GROUP)
        {
            AT(cmd->u.set_bind_group.slot == 1);
            AT(cmd->u.set_bind_group.bind_group_id == window_bgs[binds + 1]);
            binds++;
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
        {
            AT(cmd->u.draw_indexed.index_count ==
               (draws < 2 ? W : 1u) * DVZ_SCENE_STORAGE_QUAD_INDICES);
            AT(cmd->u.draw_indexed.first_index == 0 && cmd->u.draw_indexed.base_vertex == 0);
            AT(cmd->u.draw_indexed.instance_count == 1 && cmd->u.draw_indexed.first_instance == 0);
            draws++;
        }
    }
    AT(draws == 3 && binds == 2 && last_set1 == 32);
    dvz_drp2_stream_destroy(stream);

    // Refusals.
    DvzSceneVisualDesc bad = visual;
    bad.vbuf_count = 1;
    bad.vbuf_ids[0] = ids[0];
    tst_expect_error_begin(suite);
    AT(!_scene_draw_packet_init(
        &state, &bad, &pipeline, 1, 2, 3, 0, 0, DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
        DVZ_FRAME_PLAN_VIEWPORT_PANEL, DVZ_SCENE_SHADER_FORMAT_GLSL, &report, &packet));
    DvzSceneVisualPipelineDesc bad_pipeline = pipeline;
    bad_pipeline.storage_input_count = 3;
    AT(!_scene_draw_packet_init(
        &state, &visual, &bad_pipeline, 1, 2, 3, 0, 0, DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
        DVZ_FRAME_PLAN_VIEWPORT_PANEL, DVZ_SCENE_SHADER_FORMAT_GLSL, &report, &packet));
    bad = visual;
    bad.index_count = (uint32_t)(n * DVZ_SCENE_STORAGE_QUAD_INDICES);
    AT(!_scene_draw_packet_init(
        &state, &bad, &pipeline, 1, 2, 3, 0, 0, DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
        DVZ_FRAME_PLAN_VIEWPORT_PANEL, DVZ_SCENE_SHADER_FORMAT_GLSL, &report, &packet));
    // Logical N and W are pinned separately from the index count and must be valid.
    bad = visual;
    bad.storage_item_count = 0;
    AT(!_scene_draw_packet_init(
        &state, &bad, &pipeline, 1, 2, 3, 0, 0, DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
        DVZ_FRAME_PLAN_VIEWPORT_PANEL, DVZ_SCENE_SHADER_FORMAT_GLSL, &report, &packet));
    bad = visual;
    bad.storage_window_items = (uint32_t)W + 1u;
    AT(!_scene_draw_packet_init(
        &state, &bad, &pipeline, 1, 2, 3, 0, 0, DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
        DVZ_FRAME_PLAN_VIEWPORT_PANEL, DVZ_SCENE_SHADER_FORMAT_GLSL, &report, &packet));
    // A non-storage pipeline without vertex input refuses vertex buffers too.
    DvzSceneVisualDesc plain = {0};
    plain.kind = DVZ_SCENE_VISUAL_DESC_PRIMITIVE;
    plain.visual_type = DVZ_VISUAL_TYPE_PRIMITIVE;
    plain.topology = DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    plain.instance_count = 1;
    plain.vertex_count = 3;
    plain.vbuf_count = 1;
    plain.vbuf_ids[0] = ids[0];
    DvzSceneVisualPipelineDesc empty = {0};
    AT(!_scene_draw_packet_init(
        &state, &plain, &empty, 1, 2, 3, 0, 0, DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
        DVZ_FRAME_PLAN_VIEWPORT_PANEL, DVZ_SCENE_SHADER_FORMAT_GLSL, &report, &packet));
    (void)tst_expect_error_end(suite);
    AT(dvz_diagnostic_report_count(&report) >= 6);

    _state_destroy(&state);
    return 0;
}



/**
 * Verify that a failed CPU cache allocation leaves the previous cache intact and retries.
 *
 * A segment settles at 4096 rows, then shrinks to 256. The shrink allocates four row arrays and
 * the index array; each allocation is made to fail in turn, including those after earlier ones
 * succeeded. Every failure must keep the old arrays, capacities and contents, keep the visual
 * pending, and log an error. The count then grows to 2048 before the retry, which fits the
 * intact 4096-row capacity: the rows must upload correctly and the cache must report its real
 * allocated bytes. A successful shrink still reclaims memory, and a failed growth keeps the small
 * arrays until a retry grows them.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_alloc_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzVisual* visual = NULL;
    DvzFigure* figure = _test_pull_figure(scene, 1, &visual);
    uint64_t visible[4] = {0, 255, 2047, 4095};
    TestPullRows rows = {0};
    AT(_test_pull_rows(&rows, 4096, visible, 4));
    const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->segment.gpu;
    TestStrokePullShadow shadow = {0};

    AT(_test_pull_settle(figure, visual, &rows, 4096, &shadow) == 0);
    AT(cache->item_capacity == 4096);
    const uint64_t index_capacity = cache->index_capacity;
    AT(index_capacity == 4096u * DVZ_SCENE_STORAGE_QUAD_INDICES);
    const void* arrays[5] = {
        cache->position_start, cache->position_end, cache->color, cache->line_width,
        cache->indices};

    // Shrink to 256 rows: four row arrays and the index array, each failing in turn.
    rows.count = 256;
    AT(_test_pull_set_rows(visual, &rows));
    for (uint32_t fail_at = 1; fail_at <= 5; fail_at++)
    {
        uint32_t calls = 0;
        AT(!_test_pull_update_failing(suite, visual, fail_at, &calls));
        AT(calls >= fail_at);
        AT(cache->position_start == arrays[0] && cache->position_end == arrays[1]);
        AT(cache->color == arrays[2] && cache->line_width == arrays[3]);
        AT(cache->indices == arrays[4]);
        AT(cache->item_capacity == 4096 && cache->index_capacity == index_capacity);
        AT(cache->item_count == 4096 && cache->dirty);
        AT(_scene_figure_has_pending_render_work(figure));
    }
    // The old rows are still there, untouched.
    AT(memcmp(cache->position_start, rows.start, 4096u * 12u) == 0);
    AT(memcmp(cache->color, rows.color, 4096u * 4u) == 0);

    // More rows than the failed shrink target, written into the intact capacity.
    AT(_test_pull_settle(figure, visual, &rows, 2048, &shadow) == 0);
    AT(cache->item_capacity == 4096 && cache->index_capacity == index_capacity);
    AT(_stroke_quad_cache_bytes(cache) == 4096u * 32u + index_capacity * sizeof(uint32_t));

    // A successful shrink reclaims memory.
    AT(_test_pull_settle(figure, visual, &rows, 256, &shadow) == 0);
    AT(cache->item_capacity == 256);
    AT(_stroke_quad_cache_bytes(cache) ==
       256u * 32u + 256u * DVZ_SCENE_STORAGE_QUAD_INDICES * sizeof(uint32_t));

    // A failed growth keeps the small arrays; the retry grows them.
    const void* compact_positions = cache->position_start;
    rows.count = 4096;
    AT(_test_pull_set_rows(visual, &rows));
    uint32_t growth_fails[2] = {3, 5};
    for (uint32_t f = 0; f < 2; f++)
    {
        uint32_t calls = 0;
        AT(!_test_pull_update_failing(suite, visual, growth_fails[f], &calls));
        AT(cache->position_start == compact_positions && cache->item_capacity == 256);
        AT(_scene_figure_has_pending_render_work(figure));
    }
    AT(_test_pull_settle(figure, visual, &rows, 4096, &shadow) == 0);
    AT(cache->item_capacity == 4096);
    AT(_stroke_quad_cache_bytes(cache) == 4096u * 32u + index_capacity * sizeof(uint32_t));
    AT(dvz_get_allocator() != NULL && dvz_get_allocator()->malloc_fn != _test_pull_failing_malloc);

    _test_stroke_pull_shadow_destroy(&shadow);
    _test_pull_rows_destroy(&rows);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Restore curved vectors through the public equal-count attribute update contract.
 *
 * Clearing only the displacement while other rows remain is invalid. Clear the complete
 * payload, then restore the point attributes without displacement; no intermediate frame emits.
 *
 * @param visual vector visual
 * @param positions retained point positions
 * @param colors retained point colors
 * @param widths retained point widths
 * @param count point count
 * @return whether both public transactions succeeded
 */
static bool _test_pull_restore_curved(
    DvzVisual* visual, const float* positions, const DvzColor* colors, const float* widths,
    uint32_t count)
{
    const DvzVisualDataUpdate clear[] = {
        {"position", NULL, 0}, {"vector", NULL, 0}, {"color", NULL, 0},
        {"stroke_width_px", NULL, 0}};
    if (dvz_visual_set_data_many(visual, clear, DVZ_ARRAY_COUNT(clear)) != DVZ_OK)
        return false;
    const DvzVisualDataUpdate restore[] = {
        {"position", positions, count}, {"color", colors, count},
        {"stroke_width_px", widths, count}};
    return dvz_visual_set_data_many(visual, restore, DVZ_ARRAY_COUNT(restore)) == DVZ_OK;
}



/**
 * Verify curved -> straight -> curved -> straight vector transitions through the public API.
 *
 * Both representations upload under the same resource labels. Each switch must upload the
 * newly drawn bundle whole, rebuilt from the current source (including source changes the other
 * representation consumed), and only after a successful emission may it take over the shared
 * resources: a failed first attempt in either direction keeps the other bundle as the owner and
 * the visual pending. After each switch settles, the next frame uploads nothing and nothing is
 * pending. Curved uploads match a fresh curved vector byte for byte (rows, adjacency, gap flags,
 * distances, indices); straight uploads hold the derived endpoints and the source colors and
 * widths, and queries keep global one-based IDs.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_vector_representation_switch(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    const uint32_t n = 4;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    float positions[12] = {-0.6f, -0.4f, 0.0f, -0.2f, 0.3f, 0.0f,
                           0.1f,  -0.1f, 0.0f, 0.5f,  0.4f, 0.0f};
    float vectors[12] = {0.1f,  0.2f, 0.0f, 0.2f,  -0.1f, 0.0f,
                         -0.1f, 0.1f, 0.0f, 0.05f, -0.2f, 0.0f};
    DvzColor colors[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {9, 9, 9, 255}};
    float widths[4] = {2.0f, 3.0f, 4.0f, 5.0f};
    float start[12] = {0};
    float end[12] = {0};
    for (uint32_t k = 0; k < 12; k++)
    {
        start[k] = positions[k];
        end[k] = positions[k] + vectors[k];
    }
    AT(dvz_visual_set_data(visual, "position", positions, n) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, n) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, n) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    const DvzVectorState* vs = &_visual_family_state(visual)->vector;

    // Curved first.
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_pull_path_writes(stream) == TEST_PULL_PATH_PAYLOADS);
    AT(_test_pull_check_curved(stream, positions, colors, widths, n) == 0);
    _test_scene_stream_destroy(stream);
    AT(vs->resource_generation != 0);
    AT(vs->path_gpu.resident_generation == vs->resource_generation);
    AT(!_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_pull_path_writes(stream) == 0);
    _test_scene_stream_destroy(stream);

    // Curved -> straight. The first attempt fails: the curved bundle keeps the resources.
    AT(dvz_visual_set_data(visual, "vector", vectors, n) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));
    uint64_t generation = vs->resource_generation;
    AT(_test_pull_emit_fails_on(suite, figure, "position_end"));
    AT(vs->resource_generation == generation);
    AT(vs->path_gpu.resident_generation == generation);
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    AT(_test_stroke_pull_check_draws(&facts, n, W, false) == 0);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, n, W) == 0);
    _test_scene_stream_destroy(stream);
    AT(vs->resource_generation != generation);
    AT(vs->stroke_gpu.resident_generation == vs->resource_generation);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Queries read the straight rows with global one-based IDs.
    dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
    DvzSceneQueryPlan plan = {0};
    stream = _test_pull_query_emit(figure, panel, visual, &plan);
    ANN(stream);
    ANN(plan.scratch.query_ids);
    for (uint32_t i = 0; i < n; i++)
        AT(plan.scratch.query_ids[i] == i + 1u);
    _test_scene_stream_destroy(stream);
    _scene_query_scratch_destroy(&plan.scratch);

    // Quiet frame.
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    _test_scene_stream_destroy(stream);
    AT(facts.write_count == 0);
    AT(!_scene_figure_has_pending_render_work(figure));

    // A source change while straight, consumed by the straight bundle only.
    colors[1] = (DvzColor){200, 100, 50, 255};
    AT(dvz_visual_set_data_range(visual, "color", 1, &colors[1], 1) == DVZ_OK);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == 1 && facts.writes[TEST_STROKE_PULL_COLOR] != NULL);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, n, W) == 0);
    _test_scene_stream_destroy(stream);

    // Straight -> curved by clearing the displacement. The first attempt fails: the straight
    // bundle keeps the resources.
    AT(_test_pull_restore_curved(visual, positions, colors, widths, n));
    AT(_scene_figure_has_pending_render_work(figure));
    generation = vs->resource_generation;
    AT(_test_pull_emit_fails_on(suite, figure, "path_flags"));
    AT(vs->resource_generation == generation);
    AT(vs->stroke_gpu.resident_generation == generation);
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_pull_path_writes(stream) == TEST_PULL_PATH_PAYLOADS);
    // The curved bundle carries the color change made while straight.
    AT(_test_pull_check_curved(stream, positions, colors, widths, n) == 0);
    _test_scene_stream_destroy(stream);
    AT(vs->path_gpu.resident_generation == vs->resource_generation);
    AT(vs->resource_generation != generation);
    AT(!_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_pull_path_writes(stream) == 0);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    // A source change while curved, then back to straight: every straight payload uploads.
    widths[2] = 7.0f;
    AT(dvz_visual_set_data_range(visual, "stroke_width_px", 2, &widths[2], 1) == DVZ_OK);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    AT(_test_pull_check_curved(stream, positions, colors, widths, n) == 0);
    _test_scene_stream_destroy(stream);
    AT(dvz_visual_set_data(visual, "vector", vectors, n) == DVZ_OK);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_shadow_destroy(&shadow);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    _test_scene_stream_destroy(stream);
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, n, W) == 0);
    AT(!_scene_figure_has_pending_render_work(figure));
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    _test_scene_stream_destroy(stream);
    AT(facts.write_count == 0);

    _test_stroke_pull_shadow_destroy(&shadow);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify bounded buffer and bind-group growth when the device limit cuts a capacity bucket.
 *
 * With a 10,000-byte buffer limit and 64-item windows, 769 endpoint rows request the 896-row
 * bucket (10,752 bytes), which does not fit. The endpoint buffers must take the terminal
 * capacity of 833 rows (9,996 bytes) once, instead of growing to each new exact size: appends up
 * to 833 rows then create no buffer, and only the two new tail windows get a bind group. 834
 * rows do not fit and are refused. Shrinking and regrowing within the terminal capacity creates
 * nothing and keeps the uploaded rows exact.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_device_limit_growth(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = TEST_PULL_WINDOW;
    const uint64_t terminal_rows = 833;
    DvzScene* scene = dvz_scene();
    scene->test.storage_window_items = (uint32_t)W;
    DvzVisual* visual = NULL;
    DvzFigure* figure = _test_pull_figure(scene, 1, &visual);
    uint64_t visible[4] = {0, 767, 768, 832};
    TestPullRows rows = {0};
    AT(_test_pull_rows(&rows, terminal_rows + 1, visible, 4));
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.max_buffer_size = 10000;
    TestStrokePullShadow shadow = {0};

    uint32_t buffer_creates = 0;
    uint32_t bind_group_creates = 0;
    for (uint64_t n = 700; n <= terminal_rows; n++)
    {
        rows.count = n;
        AT(_test_pull_set_rows(visual, &rows));
        DvzDrp2CommandStream* stream =
            _test_stroke_pull_emit_caps(figure, DVZ_SCENE_SHADER_FORMAT_GLSL, &caps);
        ANN(stream);
        TestStrokePullStream facts = {0};
        _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
        AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
        AT(_test_stroke_pull_check_draws(&facts, n, W, n == 700) == 0);
        if (n > 768)
        {
            for (uint32_t k = 0; k < TEST_STROKE_PULL_PAYLOADS; k++)
            {
                if (facts.creates[k] != NULL)
                    AT(facts.creates[k]->u.create_buffer.size <= caps.max_buffer_size);
            }
            if (facts.creates[TEST_STROKE_PULL_START] != NULL)
            {
                buffer_creates++;
                AT(facts.creates[TEST_STROKE_PULL_START]->u.create_buffer.size ==
                   terminal_rows * 12u);
            }
            for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
            {
                const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
                if (cmd->type != DVZ_DRP2_COMMAND_CREATE_BIND_GROUP)
                    continue;
                const char* label =
                    dvz_drp2_stream_label(stream, cmd->u.create_bind_group.bind_group_layout_id);
                if (label != NULL &&
                    strstr(label, "_bgl_material_params_lights_vstorage4") != NULL)
                    bind_group_creates++;
            }
        }
        _test_scene_stream_destroy(stream);
    }
    // One terminal endpoint allocation instead of one per append.
    AT(buffer_creates == 1);
    // Window 12 (rows 768..831) and window 13 (row 832), once each.
    AT(bind_group_creates <= 2);
    AT(_test_stroke_pull_check_rows(
           &shadow, rows.start, rows.end, rows.color, rows.width, terminal_rows, W) == 0);

    // 834 endpoint rows (10,008 bytes) do not fit: the emission is refused, nothing truncated.
    rows.count = terminal_rows + 1;
    AT(_test_pull_set_rows(visual, &rows));
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream =
        _test_stroke_pull_emit_caps(figure, DVZ_SCENE_SHADER_FORMAT_GLSL, &caps);
    (void)tst_expect_error_end(suite);
    AT(stream == NULL);

    // Shrink, then regrow to the terminal capacity: no buffer is created, rows stay exact.
    const uint64_t counts[2] = {500, terminal_rows};
    for (uint32_t c = 0; c < 2; c++)
    {
        rows.count = counts[c];
        AT(_test_pull_set_rows(visual, &rows));
        stream = _test_stroke_pull_emit_caps(figure, DVZ_SCENE_SHADER_FORMAT_GLSL, &caps);
        ANN(stream);
        TestStrokePullStream facts = {0};
        _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
        AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
        for (uint32_t k = 0; k < TEST_STROKE_PULL_PAYLOADS; k++)
            AT(facts.creates[k] == NULL);
        AT(_test_stroke_pull_check_draws(&facts, counts[c], W, false) == 0);
        AT(_test_stroke_pull_check_rows(
               &shadow, rows.start, rows.end, rows.color, rows.width, counts[c], W) == 0);
        _test_scene_stream_destroy(stream);
    }

    _test_stroke_pull_shadow_destroy(&shadow);
    _test_pull_rows_destroy(&rows);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify that window bind groups refuse storage inputs that do not cover the logical items.
 *
 * Each input must have storage usage, the descriptor's row stride, and both logical (uploaded)
 * and allocated rows for every logical item. A buffer one row short in either sense, a buffer
 * without storage usage, or a stride mismatch is refused with a diagnostic; the valid inputs
 * resolve one bind group per window.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_storage_rows_refused(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = TEST_PULL_WINDOW;
    const uint64_t n = 100;
    const uint64_t capacity = 128;
    const uint32_t strides[4] = {12, 12, 4, 4};
    const char* keys[4] = {"t_rows_start", "t_rows_end", "t_rows_color", "t_rows_width"};
    DvzFramePlanEmitter* emitter = dvz_frame_plan_emitter();
    ANN(emitter);
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    DvzSceneVisualDesc desc = {0};
    desc.storage_input_count = DVZ_STROKE_PULL_INPUT_COUNT;
    desc.storage_item_count = (uint32_t)n;
    desc.storage_window_items = (uint32_t)W;
    for (uint32_t i = 0; i < 4; i++)
        ANN(_test_pull_resource(emitter, keys[i]));
    for (uint32_t i = 0; i < 4; i++)
    {
        ResourceId* resource = _test_pull_resource(emitter, keys[i]);
        resource->byte_size = capacity * strides[i];
        resource->logical_byte_size = n * strides[i];
        resource->usage = DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST;
        resource->item_stride = strides[i];
        desc.storage_buffer_ids[i] = resource->id;
        desc.storage_strides[i] = strides[i];
    }

    const uint64_t* bgs = NULL;
    uint32_t count = 0;
    const char* error = NULL;
    AT(_resolve_material_storage_bind_groups(
        emitter, stream, 11, 12, 13, &desc, &bgs, &count, &error));
    AT(count == 2 && bgs != NULL && bgs[0] != 0 && bgs[1] != 0 && error == NULL);

    // The width input holds one logical row too few.
    _test_pull_resource(emitter, keys[3])->logical_byte_size = (n - 1) * 4u;
    AT(!_resolve_material_storage_bind_groups(
        emitter, stream, 11, 12, 13, &desc, &bgs, &count, &error));
    AT(error != NULL && strstr(error, "does not cover") != NULL);
    _test_pull_resource(emitter, keys[3])->logical_byte_size = n * 4u;

    // The end input claims every logical row but allocates one row too few.
    _test_pull_resource(emitter, keys[1])->byte_size = (n - 1) * 12u;
    AT(!_resolve_material_storage_bind_groups(
        emitter, stream, 11, 12, 13, &desc, &bgs, &count, &error));
    AT(error != NULL && strstr(error, "does not cover") != NULL);
    _test_pull_resource(emitter, keys[1])->byte_size = capacity * 12u;

    // The color input lacks storage usage.
    _test_pull_resource(emitter, keys[2])->usage = DVZ_DRP2_BUFFER_USAGE_VERTEX;
    AT(!_resolve_material_storage_bind_groups(
        emitter, stream, 11, 12, 13, &desc, &bgs, &count, &error));
    AT(error != NULL && strstr(error, "storage usage") != NULL);
    _test_pull_resource(emitter, keys[2])->usage = DVZ_DRP2_BUFFER_USAGE_STORAGE;

    // The start input was uploaded with another row stride.
    _test_pull_resource(emitter, keys[0])->item_stride = 16;
    AT(!_resolve_material_storage_bind_groups(
        emitter, stream, 11, 12, 13, &desc, &bgs, &count, &error));
    AT(error != NULL && strstr(error, "row stride") != NULL);
    _test_pull_resource(emitter, keys[0])->item_stride = 12;

    // Restored inputs resolve the window bind groups again.
    AT(_resolve_material_storage_bind_groups(
        emitter, stream, 11, 12, 13, &desc, &bgs, &count, &error));
    AT(count == 2 && error == NULL);

    dvz_drp2_stream_destroy(stream);
    dvz_frame_plan_emitter_destroy(emitter);
    return 0;
}



/**
 * Verify that a vector bundle staged by a failed emission never takes over the shared resources.
 *
 * A straight vector is drawn before a segment. Clearing the displacement stages the whole curved
 * bundle, but a later payload of the segment fails, so the emission fails. The straight bundle
 * still owns the GPU resources: returning to straight before any curved commit uploads only the
 * two endpoint rows rebuilt by the displacement change, not the color, width or index payloads.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_vector_switch_late_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint32_t n = 4;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    float positions[12] = {-0.6f, -0.4f, 0.0f, -0.2f, 0.3f, 0.0f,
                           0.1f,  -0.1f, 0.0f, 0.5f,  0.4f, 0.0f};
    float vectors[12] = {0.1f,  0.2f, 0.0f, 0.2f,  -0.1f, 0.0f,
                         -0.1f, 0.1f, 0.0f, 0.05f, -0.2f, 0.0f};
    DvzColor colors[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {9, 9, 9, 255}};
    float widths[4] = {2.0f, 3.0f, 4.0f, 5.0f};
    AT(dvz_visual_set_data(visual, "position", positions, n) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "vector", vectors, n) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, n) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, n) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    DvzVisual* segment = dvz_segment(scene, 0);
    ANN(segment);
    uint64_t visible[3] = {0, 1, 2};
    TestPullRows rows = {0};
    AT(_test_pull_rows(&rows, 3, visible, 3));
    AT(_test_pull_set_rows(segment, &rows));
    AT(dvz_panel_add_visual(panel, segment, NULL) == DVZ_OK);
    const DvzVectorState* vs = &_visual_family_state(visual)->vector;

    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));
    uint64_t generation = vs->resource_generation;
    AT(generation != 0 && vs->stroke_gpu.resident_generation == generation);

    // Straight -> curved; the vector stages its curved bundle, then the segment's width fails.
    AT(_test_pull_restore_curved(visual, positions, colors, widths, n));
    rows.width[0] = 9.0f;
    AT(dvz_visual_set_data_range(segment, "stroke_width_px", 0, &rows.width[0], 1) == DVZ_OK);
    const char* name = "line_width";
    dvz_memcpy(
        scene->test.fail_payload_name, sizeof(scene->test.fail_payload_name), name,
        strlen(name) + 1);
    // Skip the vector's own curved width payload.
    scene->test.fail_payload_skip = 1;
    tst_expect_error_begin(suite);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    (void)tst_expect_error_end(suite);
    bool fired = scene->test.fail_payload_name[0] == '\0';
    scene->test.fail_payload_name[0] = '\0';
    scene->test.fail_payload_skip = 0;
    AT(stream == NULL && fired);
    AT(vs->path_gpu.staged_attempt == scene->emit_attempt_serial);
    AT(vs->resource_generation == generation);
    AT(vs->stroke_gpu.resident_generation == generation);
    AT(_scene_figure_has_pending_render_work(figure));

    // Back to straight before any curved commit. The public restore replaced all source rows,
    // so those rows upload again; the unchanged resident index still needs no upload.
    AT(dvz_visual_set_data(visual, "vector", vectors, n) == DVZ_OK);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(facts.writes[TEST_STROKE_PULL_START] != NULL && facts.writes[TEST_STROKE_PULL_END] != NULL);
    AT(facts.writes[TEST_STROKE_PULL_COLOR] != NULL &&
       facts.writes[TEST_STROKE_PULL_INDEX] == NULL);
    // Four replaced vector columns and the segment's pending width are written.
    AT(facts.writes[TEST_STROKE_PULL_WIDTH] != NULL && facts.write_count == 5);
    _test_scene_stream_destroy(stream);
    AT(vs->stroke_gpu.resident_generation == vs->resource_generation);
    AT(!_scene_figure_has_pending_render_work(figure));

    _test_pull_rows_destroy(&rows);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Vector invalid skips, material uploads and multi-window switches                            */
/*************************************************************************************************/

/* Vector writes found in one emitted stream. */
typedef struct
{
    /* Payloads written under any vector geometry label, straight or curved (at most 9). */
    uint32_t geometry;
    /* Material params writes, with the params of the last one. */
    uint32_t material;
    DvzSceneMaterialParams material_params;
} TestPullVectorWrites;



/**
 * Count the material params writes of one stream.
 *
 * Only writes of whole DvzSceneMaterialParams blocks to a material params buffer are counted;
 * camera, view, light and other uniform writes are not.
 *
 * @param stream the stream
 * @param out_params output params of the last write, or NULL
 * @return number of material params writes
 */
static uint32_t
_test_pull_material_writes(const DvzDrp2CommandStream* stream, DvzSceneMaterialParams* out_params)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER ||
            cmd->u.write_buffer.size != sizeof(DvzSceneMaterialParams) ||
            cmd->u.write_buffer.data_raw == NULL)
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (label == NULL || strstr(label, "material_params") == NULL)
            continue;
        if (out_params != NULL)
            dvz_memcpy(
                out_params, sizeof(DvzSceneMaterialParams), cmd->u.write_buffer.data_raw,
                sizeof(DvzSceneMaterialParams));
        count++;
    }
    return count;
}



/**
 * Emit one figure and collect its straight stroke facts and vector writes.
 *
 * @param figure the figure
 * @param facts output straight stroke-quad facts
 * @param out output vector writes
 * @return the stream, owned by the caller, or NULL when the emission failed
 */
static DvzDrp2CommandStream*
_test_pull_vector_emit(DvzFigure* figure, TestStrokePullStream* facts, TestPullVectorWrites* out)
{
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    if (stream == NULL)
        return NULL;
    _test_stroke_pull_scan(stream, "_pipe_segmentg", facts);
    *out = (TestPullVectorWrites){0};
    out->geometry = _test_pull_path_writes(stream);
    out->material = _test_pull_material_writes(stream, &out->material_params);
    return stream;
}



/**
 * Replace every vector attribute through two public transactions.
 *
 * All four attributes are cleared together, then the non-NULL arrays are set together with one
 * shared count, so each transaction keeps the equal-count contract.
 *
 * @param visual vector visual
 * @param positions positions, or NULL to leave them absent
 * @param vectors displacements, or NULL to leave them absent
 * @param colors colors, or NULL to leave them absent
 * @param widths widths, or NULL to leave them absent
 * @param count item count of every restored attribute
 * @return whether both transactions succeeded
 */
static bool _test_pull_vector_replace(
    DvzVisual* visual, const float* positions, const float* vectors, const DvzColor* colors,
    const float* widths, uint32_t count)
{
    const DvzVisualDataUpdate clear[] = {
        {"position", NULL, 0}, {"vector", NULL, 0}, {"color", NULL, 0},
        {"stroke_width_px", NULL, 0}};
    if (dvz_visual_set_data_many(visual, clear, DVZ_ARRAY_COUNT(clear)) != DVZ_OK)
        return false;
    DvzVisualDataUpdate restore[4] = {0};
    uint32_t n = 0;
    if (positions != NULL)
        restore[n++] = (DvzVisualDataUpdate){"position", positions, count};
    if (vectors != NULL)
        restore[n++] = (DvzVisualDataUpdate){"vector", vectors, count};
    if (colors != NULL)
        restore[n++] = (DvzVisualDataUpdate){"color", colors, count};
    if (widths != NULL)
        restore[n++] = (DvzVisualDataUpdate){"stroke_width_px", widths, count};
    return n == 0 || dvz_visual_set_data_many(visual, restore, n) == DVZ_OK;
}



/**
 * Check that a vector whose drawn representation is unusable settles after one emission.
 *
 * The first emission succeeds without drawing or uploading the vector, and nothing is pending
 * afterwards. The second emission is quiet too. Only vector geometry and material writes are
 * checked; common uniforms such as the camera may upload at every emission.
 *
 * @param figure the figure, holding only the vector
 * @return 0 on success
 */
static int _test_pull_skip_settles(DvzFigure* figure)
{
    for (uint32_t frame = 0; frame < 2; frame++)
    {
        TestStrokePullStream facts = {0};
        TestPullVectorWrites writes = {0};
        DvzDrp2CommandStream* stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        AT(writes.geometry == 0 && writes.material == 0);
        AT(facts.draw_count == 0);
        AT(!_scene_figure_has_pending_render_work(figure));
    }
    return 0;
}



/**
 * Rebuild one curved-vector CPU cache while one real allocation call fails.
 *
 * The failing allocator is installed only around the rebuild and is always restored. The
 * straight cache's allocation failure is covered by the segment allocation-failure test, which
 * uses the same update function.
 *
 * @param suite the test suite, for the expected error
 * @param visual the vector
 * @param fail_at one-based allocation call that fails
 * @param out_calls output number of allocation calls made by the rebuild
 * @return whether the rebuild succeeded
 */
static bool _test_pull_curved_rebuild_failing(
    TstContext* suite, DvzVisual* visual, uint32_t fail_at, uint32_t* out_calls)
{
    TEST_PULL_ALLOC_BASE = dvz_get_allocator();
    DvzAllocator failing = *TEST_PULL_ALLOC_BASE;
    failing.malloc_fn = _test_pull_failing_malloc;
    failing.calloc_fn = _test_pull_failing_calloc;
    failing.realloc_fn = _test_pull_failing_realloc;
    TEST_PULL_ALLOC_CALLS = 0;
    TEST_PULL_ALLOC_FAIL_AT = fail_at;
    tst_expect_error_begin(suite);
    dvz_set_allocator(&failing);
    bool ok = _path_stroke_cache_rebuild(visual);
    dvz_set_allocator(TEST_PULL_ALLOC_BASE);
    (void)tst_expect_error_end(suite);
    *out_calls = TEST_PULL_ALLOC_CALLS;
    TEST_PULL_ALLOC_BASE = NULL;
    TEST_PULL_ALLOC_FAIL_AT = 0;
    return ok;
}



/**
 * Verify that an unusable vector representation settles after one skipped emission.
 *
 * Every attribute is cleared in one public transaction, then a partial same-count set is
 * restored, while the other representation owns the shared resources. Straight: position,
 * displacement and color without the width. Curved: one point. One emission skips the vector
 * without drawing it, and the next frame is quiet with nothing pending. Restoring a usable set
 * then rebuilds and uploads the whole bundle from the current source. A failed append, or a real
 * allocation failure in the curved rebuild, keeps the vector pending until a retry succeeds,
 * after which a frame is quiet again.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_vector_invalid_settles(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    const uint32_t n = 4;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    float positions[12] = {-0.6f, -0.4f, 0.0f, -0.2f, 0.3f, 0.0f,
                           0.1f,  -0.1f, 0.0f, 0.5f,  0.4f, 0.0f};
    float vectors[12] = {0.1f,  0.2f, 0.0f, 0.2f,  -0.1f, 0.0f,
                         -0.1f, 0.1f, 0.0f, 0.05f, -0.2f, 0.0f};
    DvzColor colors[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {9, 9, 9, 255}};
    float widths[4] = {2.0f, 3.0f, 4.0f, 5.0f};
    float start[12] = {0};
    float end[12] = {0};
    for (uint32_t k = 0; k < 12; k++)
    {
        start[k] = positions[k];
        end[k] = positions[k] + vectors[k];
    }
    AT(_test_pull_vector_replace(visual, positions, NULL, colors, widths, n));
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    const DvzVectorState* vs = &_visual_family_state(visual)->vector;
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    TestPullVectorWrites writes = {0};

    // Curved first: the curved bundle owns the shared resources.
    DvzDrp2CommandStream* stream = _test_pull_vector_emit(figure, &facts, &writes);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(writes.geometry == TEST_PULL_PATH_PAYLOADS && writes.material == 1);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Straight without its width.
    AT(_test_pull_vector_replace(visual, positions, vectors, colors, NULL, n));
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_test_pull_skip_settles(figure) == 0);

    // Restoring the width rebuilds the straight bundle; its first attempt fails on an append.
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, n) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_test_pull_emit_fails_on(suite, figure, "position_end"));
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _test_pull_vector_emit(figure, &facts, &writes);
    ANN(stream);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    // Every straight payload, and no curved-only payload.
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS && writes.geometry == facts.write_count);
    AT(_test_stroke_pull_check_draws(&facts, n, W, true) == 0);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, n, W) == 0);
    _test_scene_stream_destroy(stream);
    AT(vs->stroke_gpu.resident_generation == vs->resource_generation);
    AT(!_scene_figure_has_pending_render_work(figure));
    stream = _test_pull_vector_emit(figure, &facts, &writes);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(writes.geometry == 0 && writes.material == 0);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Curved with one point, while the straight bundle owns the resources.
    AT(_test_pull_vector_replace(visual, positions, NULL, colors, widths, 1));
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_test_pull_skip_settles(figure) == 0);

    // A usable curved set. A real allocation failure in its rebuild is not an invalid skip: the
    // cache stays dirty, so the vector stays pending.
    AT(_test_pull_vector_replace(visual, positions, NULL, colors, widths, n));
    uint32_t calls = 0;
    AT(!_test_pull_curved_rebuild_failing(suite, visual, 1, &calls));
    AT(calls >= 1);
    AT(vs->path_gpu.dirty && !vs->path_gpu.invalid_skip);
    AT(_scene_figure_has_pending_render_work(figure));
    // A failed append keeps it pending too.
    AT(_test_pull_emit_fails_on(suite, figure, "path_flags"));
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _test_pull_vector_emit(figure, &facts, &writes);
    ANN(stream);
    AT(writes.geometry == TEST_PULL_PATH_PAYLOADS);
    AT(_test_pull_check_curved(stream, positions, colors, widths, n) == 0);
    _test_scene_stream_destroy(stream);
    AT(vs->path_gpu.resident_generation == vs->resource_generation);
    AT(!_scene_figure_has_pending_render_work(figure));
    stream = _test_pull_vector_emit(figure, &facts, &writes);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    AT(writes.geometry == 0 && writes.material == 0);

    AT(!_scene_figure_has_pending_render_work(figure));

    _test_stroke_pull_shadow_destroy(&shadow);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that one material params write holds a vector style's caps, join and miter limit.
 *
 * @param params the written params
 * @param style the style
 * @return 0 on success
 */
static int _test_pull_check_vector_params(
    const DvzSceneMaterialParams* params, const DvzVectorStyle* style)
{
    AT(params->params[0] == (float)style->start_cap);
    AT(params->params[1] == (float)style->end_cap);
    AT(params->params[2] == (float)style->join);
    AT(params->params[3] == style->miter_limit);
    return 0;
}



/**
 * Verify vector material params uploads, for curved and straight vectors.
 *
 * A vector added before its data uploads nothing and settles; its params upload with the first
 * drawable emission. They upload once: the next frame writes no material params and no vector
 * geometry. A style edit requests a frame on its own and uploads the new params once, and when
 * that first emission fails on a geometry append, the params stay pending and upload on the
 * retry. Only material params and vector geometry writes are counted; common uniforms such as
 * the camera may upload at every emission.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_vector_material_uploads(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint32_t n = 4;
    float positions[12] = {-0.6f, -0.4f, 0.0f, -0.2f, 0.3f, 0.0f,
                           0.1f,  -0.1f, 0.0f, 0.5f,  0.4f, 0.0f};
    float vectors[12] = {0.1f,  0.2f, 0.0f, 0.2f,  -0.1f, 0.0f,
                         -0.1f, 0.1f, 0.0f, 0.05f, -0.2f, 0.0f};
    DvzColor colors[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {9, 9, 9, 255}};
    float widths[4] = {2.0f, 3.0f, 4.0f, 5.0f};
    for (uint32_t curved = 0; curved < 2; curved++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        DvzVisual* visual = dvz_vector(scene, 0);
        ANN(visual);
        AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
        const uint32_t geometry = curved ? TEST_PULL_PATH_PAYLOADS : TEST_STROKE_PULL_PAYLOADS;
        TestStrokePullStream facts = {0};
        TestPullVectorWrites writes = {0};

        // No data yet: nothing is drawn or uploaded, and nothing stays pending.
        DvzDrp2CommandStream* stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        AT(writes.geometry == 0 && writes.material == 0);
        AT(!_scene_figure_has_pending_render_work(figure));

        // The first drawable emission uploads the default params once.
        AT(_test_pull_vector_replace(
            visual, positions, curved ? NULL : vectors, colors, widths, n));
        AT(_scene_figure_has_pending_render_work(figure));
        stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        DvzVectorStyle style = dvz_vector_style();
        AT(writes.geometry == geometry && writes.material == 1);
        AT(_test_pull_check_vector_params(&writes.material_params, &style) == 0);
        AT(!_scene_figure_has_pending_render_work(figure));

        // Quiet frame: no material params and no vector geometry.
        stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        AT(writes.geometry == 0 && writes.material == 0);
        AT(!_scene_figure_has_pending_render_work(figure));

        // A style edit; its first emission fails on a geometry append.
        style.start_cap = DVZ_SEGMENT_CAP_ROUND;
        style.join = DVZ_PATH_JOIN_MITER;
        style.miter_limit = 6.0f;
        AT(dvz_vector_set_style(visual, &style) == DVZ_OK);
        AT(_scene_figure_has_pending_render_work(figure));
        AT(_test_pull_emit_fails_on(suite, figure, curved ? "path_flags" : "position_end"));
        AT(_visual_family_state(visual)->material_params_dirty);
        AT(_scene_figure_has_pending_render_work(figure));
        stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        AT(writes.material == 1);
        AT(_test_pull_check_vector_params(&writes.material_params, &style) == 0);
        AT(!_scene_figure_has_pending_render_work(figure));
        stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        AT(writes.geometry == 0 && writes.material == 0);
        AT(!_scene_figure_has_pending_render_work(figure));

        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Check that one straight-vector query plan carries global one-based item IDs.
 *
 * @param figure the figure
 * @param panel the panel
 * @param visual the straight vector
 * @param n the item count
 * @return 0 on success
 */
static int
_test_pull_check_query_ids(DvzFigure* figure, DvzPanel* panel, DvzVisual* visual, uint32_t n)
{
    DvzSceneQueryPlan plan = {0};
    DvzDrp2CommandStream* stream = _test_pull_query_emit(figure, panel, visual, &plan);
    ANN(stream);
    ANN(plan.scratch.query_ids);
    int rc = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        if (plan.scratch.query_ids[i] != i + 1u)
            rc = 1;
    }
    _test_scene_stream_destroy(stream);
    _scene_query_scratch_destroy(&plan.scratch);
    return rc;
}



/**
 * Verify vector representation switches across several storage windows and capacity buckets.
 *
 * With 64-item windows, a curved vector of 70 points switches to straight (two windows), then to
 * a curved vector of 300 points, whose path buffers outgrow the straight row buffers under the
 * same labels, then to straight again (five windows, a larger capacity bucket). Each curved
 * upload matches a fresh curved vector; each straight upload holds the authored rows in every
 * window, draws one window per draw, and queries return global one-based IDs. Every switch
 * settles, and the next frame writes no vector geometry or material params.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_vector_switch_windows(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t W = TEST_PULL_WINDOW;
    const uint32_t counts[2] = {70, 300};
    const uint32_t max_n = 300;
    DvzScene* scene = dvz_scene();
    scene->test.storage_window_items = (uint32_t)W;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM);
    float* positions = (float*)dvz_calloc(3 * max_n, sizeof(float));
    float* vectors = (float*)dvz_calloc(3 * max_n, sizeof(float));
    float* start = (float*)dvz_calloc(3 * max_n, sizeof(float));
    float* end = (float*)dvz_calloc(3 * max_n, sizeof(float));
    DvzColor* colors = (DvzColor*)dvz_calloc(max_n, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(max_n, sizeof(float));
    ANN(positions);
    ANN(vectors);
    ANN(start);
    ANN(end);
    ANN(colors);
    ANN(widths);
    for (uint32_t i = 0; i < max_n; i++)
    {
        float t = (float)i / (float)(max_n - 1);
        positions[3 * i + 0] = -0.9f + 1.8f * t;
        positions[3 * i + 1] = 0.5f * sinf(12.0f * t);
        vectors[3 * i + 0] = 0.01f;
        vectors[3 * i + 1] = 0.02f * cosf(7.0f * t);
        for (uint32_t k = 0; k < 3; k++)
        {
            start[3 * i + k] = positions[3 * i + k];
            end[3 * i + k] = positions[3 * i + k] + vectors[3 * i + k];
        }
        colors[i] = (DvzColor){(uint8_t)i, (uint8_t)(255 - i % 256), (uint8_t)(7 * i), 255};
        widths[i] = 1.0f + (float)(i % 5);
    }
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    TestPullVectorWrites writes = {0};

    for (uint32_t step = 0; step < 2; step++)
    {
        uint32_t n = counts[step];

        // Curved.
        AT(_test_pull_vector_replace(visual, positions, NULL, colors, widths, n));
        DvzDrp2CommandStream* stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        AT(writes.geometry == TEST_PULL_PATH_PAYLOADS);
        AT(_test_pull_check_curved(stream, positions, colors, widths, n) == 0);
        _test_scene_stream_destroy(stream);
        AT(!_scene_figure_has_pending_render_work(figure));
        stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        AT(writes.geometry == 0 && writes.material == 0);

        // Straight: every payload uploads, in every window.
        AT(dvz_visual_set_data(visual, "vector", vectors, n) == DVZ_OK);
        stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_stroke_pull_shadow_destroy(&shadow);
        AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
        AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS && writes.geometry == facts.write_count);
        AT(_test_stroke_pull_check_draws(&facts, n, W, step == 0) == 0);
        AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, n, W) == 0);
        _test_scene_stream_destroy(stream);
        AT(_test_pull_check_query_ids(figure, panel, visual, n) == 0);
        AT(!_scene_figure_has_pending_render_work(figure));
        stream = _test_pull_vector_emit(figure, &facts, &writes);
        ANN(stream);
        _test_scene_stream_destroy(stream);
        AT(writes.geometry == 0 && writes.material == 0);
        AT(!_scene_figure_has_pending_render_work(figure));
    }

    _test_stroke_pull_shadow_destroy(&shadow);
    dvz_free(positions);
    dvz_free(vectors);
    dvz_free(start);
    dvz_free(end);
    dvz_free(colors);
    dvz_free(widths);
    dvz_scene_destroy(scene);
    return 0;
}
