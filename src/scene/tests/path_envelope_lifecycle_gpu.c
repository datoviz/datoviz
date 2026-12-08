/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "../../drp2/_runtime.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/scene.h"
#include "datoviz/vk/gpu_ctx.h"
#include "scientific.h"
#include "test_scene.h"
#include "testing.h"



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE

/*************************************************************************************************/
/*  Constants and types                                                                          */
/*************************************************************************************************/

#define ELG_SIZE 128u
#define ELG_ROWS 33u
#define ELG_CYCLES 6u

typedef struct
{
    uint32_t live_objects;
    uint32_t owned_buffers;
    uint32_t descriptor_sets;
    uint32_t gpu_wrappers;
} ElgOwnership;



typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzApp* app;
    DvzView* view;
    DvzAppResources resources;
    uint64_t runtime_id;
    uint32_t validation_errors;
} ElgFixture;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Count real backend owners, including any heavyweight fields left in destroyed slots.
 *
 * @param runtime persistent native runtime
 * @return the current ownership counts
 */
static ElgOwnership _elg_ownership(const DvzDrp2Runtime* runtime)
{
    ElgOwnership out = {0};
    const Drp2VkliteState* state = runtime->vklite_state;
    for (uint32_t i = 0; i < state->count; i++)
    {
        const Drp2VkliteObject* object = &state->objects[i];
        out.live_objects += !object->destroyed;
        out.owned_buffers += object->buffer != NULL && !object->borrowed_buffer;
        if (object->descriptors != NULL)
            out.descriptor_sets += dvz_descriptors_set_count(object->descriptors);
        out.gpu_wrappers += (uint32_t)((object->buffer != NULL && !object->borrowed_buffer) +
                            (object->images != NULL) + (object->views != NULL) +
                            (object->shader != NULL) + (object->graphics != NULL) +
                            (object->compute != NULL) +
                            (object->slots != NULL && !object->borrowed_slots) +
                            (object->descriptors != NULL) + (object->sampler != NULL) +
                            (object->commands != NULL && !object->borrowed_commands) +
                            (object->rendering != NULL) + (object->depth_images != NULL) +
                            (object->depth_views != NULL));
    }
    return out;
}



/**
 * Extend an observed high-water mark without assuming exact implementation counts.
 *
 * @param peak high-water mark
 * @param sample current ownership
 */
static void _elg_peak(ElgOwnership* peak, ElgOwnership sample)
{
    if (sample.live_objects > peak->live_objects)
        peak->live_objects = sample.live_objects;
    if (sample.owned_buffers > peak->owned_buffers)
        peak->owned_buffers = sample.owned_buffers;
    if (sample.descriptor_sets > peak->descriptor_sets)
        peak->descriptor_sets = sample.descriptor_sets;
    if (sample.gpu_wrappers > peak->gpu_wrappers)
        peak->gpu_wrappers = sample.gpu_wrappers;
}



/**
 * Check that a later equivalent lifecycle has not accumulated backend owners.
 *
 * @param sample later ownership
 * @param bound warmed ownership bound
 * @return zero on success
 */
static int _elg_bounded(ElgOwnership sample, ElgOwnership bound)
{
    if (sample.live_objects > bound.live_objects || sample.owned_buffers > bound.owned_buffers ||
        sample.descriptor_sets > bound.descriptor_sets || sample.gpu_wrappers > bound.gpu_wrappers)
        log_warn(
            "lifecycle ownership live/buffers/sets/wrappers: sample=%u/%u/%u/%u bound=%u/%u/%u/%u",
            sample.live_objects, sample.owned_buffers, sample.descriptor_sets, sample.gpu_wrappers,
            bound.live_objects, bound.owned_buffers, bound.descriptor_sets, bound.gpu_wrappers);
    AT(sample.live_objects <= bound.live_objects);
    AT(sample.owned_buffers <= bound.owned_buffers);
    AT(sample.descriptor_sets <= bound.descriptor_sets);
    AT(sample.gpu_wrappers <= bound.gpu_wrappers);
    return 0;
}



/**
 * Upload a horizontal path at an authored panel-pixel row with uniform opacity.
 *
 * @param path path visual
 * @param row authored y coordinate
 * @param alpha opacity
 * @return zero on success
 */
static int _elg_data(DvzVisual* path, uint32_t row, uint8_t alpha)
{
    vec3 position[ELG_ROWS] = {0};
    DvzColor color[ELG_ROWS] = {0};
    float width[ELG_ROWS] = {0};
    for (uint32_t i = 0; i < ELG_ROWS; i++)
    {
        position[i][0] = 16.0f + 3.0f * i;
        position[i][1] = (float)row;
        color[i] = dvz_color_rgba(255, 255, 255, alpha);
        width[i] = 6.0f;
    }
    AT(dvz_visual_set_data(path, "position", position, ELG_ROWS) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", color, ELG_ROWS) == DVZ_OK);
    AT(dvz_visual_set_data(path, "line_width", width, ELG_ROWS) == DVZ_OK);
    return 0;
}



/**
 * Attach a path using public panel-pixel coordinates, independent of its GPU projection.
 *
 * @param panel destination panel
 * @param path path visual
 * @return zero on success
 */
static int _elg_attach(DvzPanel* panel, DvzVisual* path)
{
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    desc.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    AT(dvz_panel_add_visual(panel, path, &desc) == DVZ_OK);
    return 0;
}



/**
 * Exercise the existing private detach splice; there is no public detach API.
 *
 * @param panel panel containing the path
 * @param path path to detach
 * @return zero on success
 */
static int _elg_detach(DvzPanel* panel, const DvzVisual* path)
{
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].visual != path)
            continue;
        for (uint32_t j = i + 1; j < panel->visual_count; j++)
            panel->visuals[j - 1] = panel->visuals[j];
        panel->visual_count--;
        dvz_memset(
            &panel->visuals[panel->visual_count], sizeof(DvzPanelAttach), 0,
            sizeof(DvzPanelAttach));
        for (uint32_t j = 0; j < panel->visual_count; j++)
            panel->visuals[j].insertion_index = j;
        return 0;
    }
    AT(false);
    return 1;
}



/**
 * Execute and capture twice so the canvas owner collects the preceding completed generation.
 *
 * @param fx persistent app fixture
 * @param row expected bright row; the opposite row must remain clear
 * @param min_light minimum white-channel value, or zero for an entirely clear frame
 * @param peak cycle ownership high-water mark
 * @return zero on success
 */
static int _elg_frame(
    ElgFixture* fx, uint32_t row, uint8_t min_light, ElgOwnership* peak)
{
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        uint64_t serial = dvz_view_render_serial(fx->view);
        AT(dvz_view_request_frame(fx->view) == DVZ_OK);
        AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
        AT(dvz_view_render_serial(fx->view) == serial + 1);
        uint8_t* rgba = NULL;
        uint32_t width = 0, height = 0;
        int capture_result =
            dvz_canvas_capture_rgba(dvz_view_canvas(fx->view), &width, &height, &rgba);
        bool capture_shape = rgba != NULL && width == ELG_SIZE && height == ELG_SIZE;
        if (capture_result != DVZ_OK || !capture_shape)
        {
            dvz_free(rgba);
            AT(capture_result == DVZ_OK);
            AT(capture_shape);
        }
        const uint8_t* on = &rgba[4 * (row * width + 64)];
        const uint8_t* off = &rgba[4 * ((ELG_SIZE - row) * width + 64)];
        const uint8_t* margin = &rgba[4 * (row * width + 8)];
        bool pixels_ok = true;
        for (uint32_t c = 0; c < 3; c++)
            pixels_ok = pixels_ok && (min_light > 0 ? on[c] >= min_light : on[c] < 10) &&
                        off[c] < 10 && margin[c] < 10;
        if (!pixels_ok)
            log_warn(
                "lifecycle pixels row=%u min=%u on=(%u,%u,%u) off=(%u,%u,%u) "
                "margin=(%u,%u,%u)", row, min_light, on[0], on[1], on[2], off[0], off[1],
                off[2], margin[0], margin[1], margin[2]);
        dvz_free(rgba);
        AT(pixels_ok);
        DvzDrp2Runtime* runtime = fx->resources.runtime;
        AT(runtime->vklite_state != NULL);
        AT(runtime->frame_runtime_id == fx->runtime_id);
        AT(!runtime->backend_failed);
        AT(runtime->semantic_state != NULL && !runtime->semantic_state->failed);
        AT(runtime->semantic_state->count > 0);
        AT(dvz_gpu_ctx_error_count(fx->resources.gpu_ctx) == fx->validation_errors);
    }
    // Both captures proved completion; the second frame collected the first frame's retirements.
    AT(fx->resources.runtime->vklite_state->deferred_count == 0);
    _elg_peak(peak, _elg_ownership(fx->resources.runtime));
    return 0;
}



/**
 * Require the producer's committed representation, not merely a plausible rendered line.
 *
 * @param panel current attachment
 * @param path path visual
 * @param effective expected effective mode
 * @return zero on success
 */
static int _elg_mode(DvzPanel* panel, DvzVisual* path, DvzPathLineMode effective)
{
    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.effective == effective);
    if (effective == DVZ_PATH_LINE_STROKED)
        AT(status.reason == DVZ_PATH_LINE_REASON_NOT_OPAQUE);
    return 0;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Replay producer lifecycle transitions through one semantic/native runtime with pixel intent.
 *
 * @param suite test context
 * @param fx fixture owned by the outer cleanup wrapper
 * @return zero on success
 */
static int _elg_run(TstContext* suite, ElgFixture* fx)
{
    ANN(suite);
    ANN(fx);
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->figure = dvz_figure(fx->scene, ELG_SIZE, ELG_SIZE, 0);
    AT(fx->figure != NULL);
    // Keep an authored black background even while the transient path panel is absent.
    DvzPanel* background = dvz_panel_full(fx->figure);
    AT(background != NULL);
    AT(dvz_panel_set_background_color(background, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    DvzVisual* path = dvz_path(fx->scene, 0);
    AT(path != NULL);
    AT(_elg_data(path, 32, 255) == 0);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    // An available native fixture establishes setup support. Construction failure is an
    // assertion failure, rather than a skip through the general scientific app helper.
    dvz_drp2_runtime_reset(fx->resources.runtime);
    DvzAppConfig config = dvz_app_config();
    config.instance_extension_count = 0;
    config.instance_extensions = NULL;
    config.enable_canvas_extensions = false;
    config.enable_glfw_extensions = false;
    fx->app = dvz_app_with_resources(fx->scene, &config, &fx->resources);
    AT(fx->app != NULL);
    fx->runtime_id = fx->resources.runtime->frame_runtime_id;
    fx->validation_errors = dvz_gpu_ctx_error_count(fx->resources.gpu_ctx);
    fx->view = dvz_view_offscreen(fx->app, fx->figure, ELG_SIZE, ELG_SIZE);
    AT(fx->view != NULL);
    ElgOwnership warm_peak = {0}, warm_empty = {0};

    for (uint32_t cycle = 0; cycle < ELG_CYCLES; cycle++)
    {
        uint32_t row = cycle % 2 == 0 ? 32 : 96;
        ElgOwnership peak = {0};
        DvzPanel* panel = dvz_panel_full(fx->figure);
        AT(panel != NULL);
        AT(_elg_data(path, row, 255) == 0);
        AT(_elg_attach(panel, path) == 0);
        AT(_elg_frame(fx, row, 200, &peak) == 0);
        AT(_elg_mode(panel, path, DVZ_PATH_LINE_ENVELOPE) == 0);
        ElgOwnership drawn = _elg_ownership(fx->resources.runtime);
        AT(drawn.descriptor_sets > 0 && drawn.owned_buffers > 0);

        AT(dvz_visual_set_visible(path, false) == DVZ_OK);
        AT(_elg_frame(fx, row, 0, &peak) == 0);
        ElgOwnership hidden = _elg_ownership(fx->resources.runtime);
        AT(hidden.descriptor_sets < drawn.descriptor_sets);
        AT(hidden.owned_buffers < drawn.owned_buffers);
        AT(dvz_visual_set_visible(path, true) == DVZ_OK);
        AT(_elg_frame(fx, row, 200, &peak) == 0);
        AT(_elg_mode(panel, path, DVZ_PATH_LINE_ENVELOPE) == 0);

        // Nonopaque data forces the requested ENVELOPE representation to fall back to STROKED.
        AT(_elg_data(path, row, 100) == 0);
        tst_expect_error_begin(suite);
        int frame_result = _elg_frame(fx, row, 40, &peak);
        int log_result = tst_expect_error_end(suite);
        AT(frame_result == 0);
        AT(log_result == 0);
        AT(_elg_mode(panel, path, DVZ_PATH_LINE_STROKED) == 0);
        AT(_elg_data(path, row, 255) == 0);
        AT(_elg_frame(fx, row, 200, &peak) == 0);
        AT(_elg_mode(panel, path, DVZ_PATH_LINE_ENVELOPE) == 0);

        AT(_elg_detach(panel, path) == 0);
        AT(_elg_frame(fx, row, 0, &peak) == 0);
        AT(_elg_attach(panel, path) == 0);
        AT(_elg_frame(fx, row, 200, &peak) == 0);
        AT(_elg_mode(panel, path, DVZ_PATH_LINE_ENVELOPE) == 0);
        dvz_panel_destroy(panel);
        panel = NULL;
        AT(_elg_frame(fx, row, 0, &peak) == 0);
        ElgOwnership empty = _elg_ownership(fx->resources.runtime);

        // Warm both row values and shader variants, then require a flat ownership trend.
        if (cycle < 2)
        {
            _elg_peak(&warm_peak, peak);
            _elg_peak(&warm_empty, empty);
        }
        else
        {
            log_debug(
                "envelope lifecycle cycle %u: sets=%u buffers=%u owners=%u", cycle,
                empty.descriptor_sets, empty.owned_buffers, empty.gpu_wrappers);
            AT(_elg_bounded(peak, warm_peak) == 0);
            AT(_elg_bounded(empty, warm_empty) == 0);
        }
    }
    return 0;
}



/**
 * Run the persistent lifecycle test and release all test ownership on every assertion return.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_scene_path_envelope_lifecycle_gpu(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    ElgFixture fx = {0};
    fx.resources = _test_scientific_resources(suite);
    if (fx.resources.runtime == NULL && fx.resources.gpu_ctx == NULL &&
        fx.resources.window_host == NULL)
    {
        tst_skip(suite, "shared native GPU fixture unavailable");
        return 0;
    }
    AT(fx.resources.runtime != NULL && fx.resources.gpu_ctx != NULL &&
       fx.resources.window_host != NULL);
    int result = _elg_run(suite, &fx);
    if (fx.app != NULL)
        dvz_app_destroy(fx.app);
    bool retired = result != 0 ||
                   (fx.resources.runtime->vklite_state != NULL &&
                    fx.resources.runtime->vklite_state->deferred_count == 0);
    bool validation_clean = result != 0 ||
                            dvz_gpu_ctx_error_count(fx.resources.gpu_ctx) == fx.validation_errors;
    if (fx.scene != NULL)
        dvz_scene_destroy(fx.scene);
    if (result != 0)
        return result;
    AT(retired);
    AT(validation_clean);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Register the persistent native ENVELOPE lifecycle case on the shared validated GPU fixture.
 *
 * @param suite test suite
 * @param tags case tags
 */
void _test_path_envelope_lifecycle_gpu_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE
    _test_scientific_add_gpu_case(
        suite, "path_envelope_lifecycle_gpu", test_scene_path_envelope_lifecycle_gpu, tags);
#else
    (void)tags;
#endif
}
