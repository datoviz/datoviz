/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

/*************************************************************************************************/
/*  Includes                                                                                    */
/*************************************************************************************************/

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_compat.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2.h"
#include "frame_plan/emit.h"
#include "helpers.h"
#include "scientific.h"
#include "visuals/marker/stock_internal.h"


_Static_assert(sizeof(DvzStockMarkerStyleV1) == 40, "stock style ABI");
_Static_assert(sizeof(DvzStockMarkerDescV1) == 168, "stock descriptor ABI");
_Static_assert(offsetof(DvzStockMarkerDescV1, positions) == 88, "stock positions ABI");
_Static_assert(offsetof(DvzStockMarkerDescV1, edge_rgba8) == 152, "stock edge ABI");
_Static_assert(sizeof(DvzMarkerStyle) == 20, "legacy marker ABI");
_Static_assert(sizeof(DvzStockSymbolStyleV1) == 296, "symbol style ABI");
_Static_assert(sizeof(DvzStockSymbolDescV1) == 392, "symbol descriptor ABI");
_Static_assert(offsetof(DvzStockSymbolDescV1, positions) == 312, "symbol positions ABI");


/*************************************************************************************************/
/*  Functions                                                                                   */
/*************************************************************************************************/

/** Make a one-row borrowed descriptor for the caller's arrays.
 * @param positions DATA positions
 * @param indices source ordinals
 * @param sizes nominal diameters
 * @param face nullable paint
 * @param edge nullable paint
 * @return complete descriptor with DISC and one submitted row
 */
static DvzStockMarkerDescV1
_stock_test_desc(double* positions, uint32_t* indices, double* sizes, uint8_t* face, uint8_t* edge)
{
    DvzStockMarkerDescV1 d = dvz_stock_marker_desc_v1();
    d.item_count = 1;
    d.source_count = UINT32_MAX;
    d.positions = (DvzStockMarkerF64SpanV1){positions, 16};
    d.source_indices = (DvzStockMarkerU32SpanV1){indices, 4};
    d.nominal_sizes_px = (DvzStockMarkerF64SpanV1){sizes, 8};
    d.face_rgba8 = (DvzStockMarkerRGBA8SpanV1){face, face ? 4 : 0};
    d.edge_rgba8 = (DvzStockMarkerRGBA8SpanV1){edge, edge ? 4 : 0};
    d.style.stroke_width_px = edge ? 4 : 0;
    return d;
}



/** Check strict headers, channels, copying, mutability and lifetime slots.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_profile(TstContext* suite, const TstCase* item)
{
    (void)item;
    double positions[] = {1e12, -1e12}, sizes[] = {.25};
    uint32_t indices[] = {UINT32_MAX - 1};
    uint8_t face[] = {0, 0, 255, 128}, edge[] = {255, 0, 0, 128};
    DvzStockMarkerDescV1 good = _stock_test_desc(positions, indices, sizes, face, edge);
    AT(dvz_stock_marker_validate_v1(&good) == DVZ_OK);
    for (uint32_t profile = 1; profile <= 4; profile++)
        for (uint32_t turn = 0; turn < 4; turn++)
        {
            DvzStockMarkerDescV1 d = good;
            d.style.profile = profile;
            d.style.quarter_turns = turn;
            if (profile == 2)
                d.face_rgba8 = (DvzStockMarkerRGBA8SpanV1){0};
            AT((dvz_stock_marker_validate_v1(&d) == DVZ_OK) == (profile >= 3 || !turn));
        }
    DvzStockMarkerDescV1 d = good;
#define BAD(field, value)                                                                         \
    do                                                                                            \
    {                                                                                             \
        d = good;                                                                                 \
        d.field = (value);                                                                        \
        AT(dvz_stock_marker_validate_v1(&d) == DVZ_ERROR);                                        \
    } while (0)
    BAD(struct_size, 0);
    BAD(abi_version, 2);
    BAD(flags, 1);
    BAD(reserved[2], 1);
    BAD(style.abi_version, 2);
    BAD(style.reserved[0], 1);
    BAD(style.antialiased, 0);
    BAD(style.profile, 0);
    BAD(style.profile, 5);
    BAD(style.origin, 0);
    BAD(style.stroke_width_px, NAN);
    BAD(style.stroke_width_px, -1);
    BAD(style.stroke_width_px, 0);
    BAD(style.quarter_turns, 1);
    BAD(item_count, 0);
    BAD(item_count, 65537);
    BAD(source_count, 0);
    BAD(revision, UINT64_MAX);
    BAD(canvas_to_logical_scale, INFINITY);
    BAD(positions.byte_size, 15);
    BAD(source_indices.byte_size, UINT64_MAX);
    BAD(face_rgba8.byte_size, 0);
    BAD(edge_rgba8.data, NULL);
#undef BAD
    AT(dvz_stock_marker_validate_v1(NULL) == DVZ_ERROR);
    AT(dvz_stock_marker_validate_v1((const DvzStockMarkerDescV1*)((char*)&good + 1)) == DVZ_ERROR);
    positions[0] = NAN;
    AT(dvz_stock_marker_validate_v1(&good) == DVZ_ERROR);
    positions[0] = 1e12;
    sizes[0] = 0;
    AT(dvz_stock_marker_validate_v1(&good) == DVZ_ERROR);
    // Device-independent preflight refuses values that shader denormal flushing may erase.
    sizes[0] = 1e-40;
    AT(dvz_stock_marker_validate_v1(&good) == DVZ_ERROR);
    sizes[0] = .25;
    indices[0] = UINT32_MAX;
    AT(dvz_stock_marker_validate_v1(&good) == DVZ_ERROR);
    indices[0] = UINT32_MAX - 1;
    DvzScene* scene = dvz_scene();
    DvzVisual* v = NULL;
    AT(dvz_stock_marker_v1(scene, &good, &v) == DVZ_OK && v);
    AT(scene->visual_count == 1 && dvz_visual_family(v) == DVZ_SCENE_VISUAL_FAMILY_STOCK_MARKER);
    const DvzStockMarkerOwned* owned = _visual_family_state(v)->stock_marker;
    positions[0] = 9;
    face[0] = 9;
    sizes[0] = 9;
    AT(owned->desc.positions.data[0] == 1e12 && owned->desc.face_rgba8.data[0] == 0);
    AT(owned->desc.nominal_sizes_px.data[0] == .25);
    AT(dvz_visual_validate(v, NULL));
    DvzVisual before = *v;
    tst_expect_error_begin(suite);
    AT(dvz_visual_set_data(v, "position", positions, 1) == DVZ_ERROR);
    AT(dvz_visual_set_data_range(v, "color", 0, face, 1) == DVZ_ERROR);
    AT(dvz_visual_set_attr_source(v, "size", DVZ_VISUAL_ATTR_SOURCE_CONSTANT) == DVZ_ERROR);
    AT(dvz_visual_set_attr_format(v, "color", DVZ_VISUAL_ATTR_FORMAT_RGBA_U8) == DVZ_ERROR);
    AT(dvz_visual_set_item_range(v, 0, 1) == DVZ_ERROR);
    AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_ERROR);
    AT(dvz_visual_set_target_link_keys(v, DVZ_SCENE_TARGET_ITEM, NULL, NULL, 0) == DVZ_ERROR);
    AT(dvz_visual_set_item_state_buffer(v, NULL, NULL, 0) == DVZ_ERROR);
    AT(dvz_visual_set_depth_test(v, true) == DVZ_ERROR);
    AT(dvz_visual_set_alpha_mode(v, DVZ_ALPHA_OPAQUE) == DVZ_ERROR);
    DvzMarkerStyle legacy = dvz_marker_style();
    AT(dvz_marker_set_style(v, &legacy) == DVZ_ERROR);
    tst_expect_error_end(suite);
    AT(memcmp(&before, v, sizeof(before)) == 0);
    // Lifetime slots are deliberately not reclaimed on destroy.
    dvz_visual_destroy(v);
    AT(scene->visual_count == 1);
    uint32_t original_count = scene->visual_count;
    uint64_t previous_budget = scene->caps.max_buffer_size;
    DvzId previous_id = scene->next_id;
    scene->caps.max_buffer_size = 11;
    v = NULL;
    AT(dvz_stock_marker_v1(scene, &good, &v) == DVZ_ERROR && !v);
    AT(scene->visual_count == original_count && scene->next_id == previous_id);
    scene->caps.max_buffer_size = previous_budget;
    scene->visual_count = DVZ_SCENE_MAX_VISUALS;
    DvzId next = scene->next_id;
    v = NULL;
    AT(dvz_stock_marker_v1(scene, &good, &v) == DVZ_ERROR && !v);
    AT(scene->visual_count == DVZ_SCENE_MAX_VISUALS && scene->next_id == next);
    scene->visual_count = original_count;
    dvz_scene_destroy(scene);
    return 0;
}



/** Check each profile and turn through a real loaded native draw and readback.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_pixels(TstContext* suite, const TstCase* item)
{
    (void)item;
    for (uint32_t profile = 1; profile <= 4; profile++)
        for (uint32_t turn = 0; turn < (profile >= 3 ? 4u : 1u); turn++)
            for (uint32_t saturated = 0; saturated < 3; saturated++)
            {
                double positions[] = {0, 0}, sizes[] = {saturated ? (profile >= 3 ? 6 : 4) : 20};
                uint32_t indices[] = {0};
                uint8_t face[] = {0, 0, 255, 128}, edge[] = {255, 0, 0, 128};
                DvzStockMarkerDescV1 d =
                    _stock_test_desc(positions, indices, sizes, profile == 2 ? NULL : face, edge);
                d.style.profile = profile;
                d.style.quarter_turns = turn;
                d.style.stroke_width_px = saturated == 1 ? 12 : saturated == 2 ? sizes[0] : 4;
                DvzScene* scene = dvz_scene();
                DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
                AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) ==
                   DVZ_OK);
                DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
                dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
                DvzPanelView2DDesc view = dvz_panel_view2d_desc();
                view.has_domain_x = view.has_domain_y = true;
                view.domain_x[0] = view.domain_y[0] = -1;
                view.domain_x[1] = view.domain_y[1] = 1;
                AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
                DvzVisual* v = NULL;
                AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
                DvzVisualAttachDesc attach = dvz_visual_attach_desc();
                attach.clip_rect = DVZ_VISUAL_CLIP_PLOT;
                attach.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
                AT(dvz_panel_add_visual(panel, v, &attach) == DVZ_OK);
                TstScientificCapture capture =
                    _test_scientific_capture(suite, scene, figure, 128, 128, 2);
                dvz_scene_destroy(scene);
                if (capture.skipped)
                    return 0;
                AT(capture.rgba);
                const uint8_t* center = _test_scientific_pixel(&capture, 64, 64);
                bool overlap =
                    profile != 2 && (saturated == 2 || (saturated == 1 && profile >= 3));
                int expected[3] = {
                    profile == 2 ? 255
                    : overlap    ? 191
                                 : 127,
                    overlap ? 63 : 127,
                    profile == 2 ? 127
                    : overlap    ? 127
                                 : 255};
                for (uint32_t c = 0; c < 3; c++)
                {
                    if (abs((int)center[c] - expected[c]) > 2)
                        dvz_fprintf(
                            stderr,
                            "stock profile %u turn %u saturated %u: channel %u got %u expected "
                            "%d\n",
                            profile, turn, saturated, c, center[c], expected[c]);
                    AT(abs((int)center[c] - expected[c]) <= 2);
                }
                // Clear far field also proves the generated quad does not fill its padding.
                const uint8_t* background = _test_scientific_pixel(&capture, 10, 10);
                AT(background[0] == 255 && background[1] == 255 && background[2] == 255);
                _test_scientific_capture_release(&capture);
            }
    return 0;
}



/** Recheck hidden attachments, raw navigation and lifetime resource demand.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_attachments(TstContext* suite, const TstCase* item)
{
    (void)item;
    double positions[] = {0, 0, 1.0 / 3.0, 0}, sizes[] = {4, 4};
    uint32_t indices[] = {0, 2};
    uint8_t face[] = {0, 0, 255, 255, 0, 0, 255, 255};
    DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, NULL);
    d.item_count = 2;
    d.positions.byte_size = 32;
    d.source_indices.byte_size = 8;
    d.nominal_sizes_px.byte_size = 16;
    d.face_rgba8.byte_size = 8;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = view.domain_y[0] = -1;
    view.domain_x[1] = view.domain_y[1] = 1;
    AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
    DvzVisual* v = NULL;
    AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
    DvzVisualAttachDesc a = dvz_visual_attach_desc();
    a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
    a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
    AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
    AT(dvz_visual_set_visible(v, false) == DVZ_OK);
    AT(_stock_marker_attach(panel, &panel->visuals[0]));
    uint32_t count = panel->visual_count;
    uint64_t serial = scene->next_attach_serial;
    a.domain_x = 1;
    tst_expect_error_begin(suite);
    AT(dvz_panel_add_visual(panel, v, &a) == DVZ_ERROR);
    tst_expect_error_end(suite);
    AT(panel->visual_count == count && scene->next_attach_serial == serial);
    a.domain_x = 0;
    // Repeated attachments consume panel slots, never additional scene visual slots.
    for (uint32_t n = 1; n < DVZ_SCENE_MAX_VISUALS; n++)
        AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
    AT(scene->visual_count == 1 && panel->visual_count == DVZ_SCENE_MAX_VISUALS);
    AT(dvz_panel_add_visual(panel, v, &a) == DVZ_ERROR);
    DvzPanzoomDesc pd = dvz_panzoom_desc();
    DvzPanzoom* pz = dvz_panzoom_create(&pd);
    AT(pz);
    panel->panzoom = pz;
    AT(dvz_panzoom_zoom_limits(pz, (vec2){1, 1}, (vec2){1e9f, 1e9f}));
    AT(dvz_panzoom_zoom(pz, (vec2){1e8f, 1e8f}) == DVZ_OK);
    AT(!_stock_marker_attach(panel, &panel->visuals[0]));
    AT(dvz_panzoom_zoom(pz, (vec2){1, 1}) == DVZ_OK);
    AT(_stock_marker_attach(panel, &panel->visuals[0]));
    panel->panzoom = NULL;
    dvz_panzoom_destroy(pz);
    panel->axis_scales[0].kind = DVZ_AXIS_SCALE_LOG;
    AT(!_stock_marker_attach(panel, &panel->visuals[0]));
    panel->axis_scales[0].kind = DVZ_AXIS_SCALE_LINEAR;
    DvzVisualAttachDrawFacts facts = {
        .target_width = 128, .target_height = 128, .max_buffer_size = 23};
    AT(!_stock_marker_stage(figure, panel, &panel->visuals[0], &facts));
    // Large source offsets rebase in binary64 before float32 upload and model composition.
    positions[0] = positions[1] = positions[3] = 1e12;
    positions[2] = 1e12 + 1;
    DvzVisual* shifted = NULL;
    AT(dvz_stock_marker_v1(scene, &d, &shifted) == DVZ_OK);
    DvzPanel* large = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    view.domain_x[0] = view.domain_y[0] = 1e12 - 1;
    view.domain_x[1] = view.domain_y[1] = 1e12 + 2;
    AT(dvz_panel_set_view2d(large, &view) == DVZ_OK);
    AT(dvz_panel_add_visual(large, shifted, &a) == DVZ_OK);
    AT(_stock_marker_attach(large, &large->visuals[0]));
    dvz_scene_destroy(scene);
    return 0;
}



/** Preserve row order, plot shoulders and physical sizing after a live device-scale change.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_order_clip_scale(TstContext* suite, const TstCase* item)
{
    (void)item;
    for (uint32_t reverse = 0; reverse < 2; reverse++)
    {
        double positions[] = {0, 0, 0, 0, -1.05, 0, 1.05, 0, 0, -1.05, 0, 1.05};
        double sizes[] = {20, 20, 20, 20, 20, 20};
        uint32_t indices[] = {0, 2, 4, 6, 8, 10};
        uint8_t face[] = {255, 0,   0, 128, 0, 0,   255, 128, 0, 255, 0, 255,
                          0,   255, 0, 255, 0, 255, 0,   255, 0, 255, 0, 255};
        if (reverse)
        {
            face[0] = 0;
            face[2] = 255;
            face[4] = 255;
            face[6] = 0;
        }
        DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, NULL);
        d.item_count = 6;
        d.source_count = 11;
        d.positions.byte_size = 96;
        d.nominal_sizes_px.byte_size = 48;
        d.source_indices.byte_size = 24;
        d.face_rgba8.byte_size = 24;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 192, 128, 0);
        AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) == DVZ_OK);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
        AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
        dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
        DvzPanelView2DDesc view = dvz_panel_view2d_desc();
        view.aspect = DVZ_PANEL_VIEW2D_ASPECT_FREE;
        view.has_domain_x = view.has_domain_y = true;
        view.domain_x[0] = view.domain_y[0] = reverse ? 1 : -1;
        view.domain_x[1] = view.domain_y[1] = reverse ? -1 : 1;
        AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
        DvzVisual* v = NULL;
        AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
        DvzVisualAttachDesc a = dvz_visual_attach_desc();
        a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
        a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
        AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
        // A whole batch whose only center lies outside still paints its visible shoulder.
        double outside_position[] = {-1.05, -.5}, outside_size[] = {20};
        uint32_t outside_index[] = {0};
        uint8_t outside_face[] = {0, 255, 0, 255};
        DvzStockMarkerDescV1 outside =
            _stock_test_desc(outside_position, outside_index, outside_size, outside_face, NULL);
        DvzVisual* shoulder = NULL;
        AT(dvz_stock_marker_v1(scene, &outside, &shoulder) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, shoulder, &a) == DVZ_OK);
        DvzApp* app = _test_scientific_app(suite, scene);
        if (!app)
        {
            dvz_scene_destroy(scene);
            return 0;
        }
        DvzView* live = dvz_view_offscreen(app, figure, 192, 128);
        AT(live);
        for (uint32_t dpi = 1; dpi <= 2; dpi++)
        {
            if (dpi == 2)
                AT(dvz_view_resize_scaled(live, 192, 128, 2) == DVZ_OK);
            AT(dvz_view_request_frame(live) == DVZ_OK);
            dvz_app_run(app, 2);
            TstScientificCapture capture = {0};
            AT(dvz_canvas_capture_rgba(
                   dvz_view_canvas(live), &capture.width, &capture.height, &capture.rgba) ==
               DVZ_OK);
            AT(capture.width == 192 * dpi && capture.height == 128 * dpi);
            uint32_t center_x = 96 * dpi, center_y = 64 * dpi;
            const uint8_t* p = _test_scientific_pixel(&capture, center_x, center_y);
            int expected[] = {reverse ? 191 : 127, 63, reverse ? 127 : 191};
            for (uint32_t k = 0; k < 3; k++)
                AT(abs((int)p[k] - expected[k]) <= 1);
            uint32_t last_x = 192 * dpi - 1, last_y = 128 * dpi - 1;
            uint32_t samples[][2] = {
                {0, center_y}, {last_x, center_y}, {center_x, 0}, {center_x, last_y}};
            for (uint32_t k = 0; k < 4; k++)
            {
                p = _test_scientific_pixel(&capture, samples[k][0], samples[k][1]);
                AT(p[0] == 0 && p[1] == 255 && p[2] == 0);
            }
            p = _test_scientific_pixel(&capture, reverse ? last_x : 0, (reverse ? 32 : 96) * dpi);
            AT(p[0] == 0 && p[1] == 255 && p[2] == 0);
            p = _test_scientific_pixel(&capture, 10 * dpi, 10 * dpi);
            AT(p[0] == 255 && p[1] == 255 && p[2] == 255);
            _test_scientific_capture_release(&capture);
        }
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/** Exercise the real typed WGSL emitter without claiming browser execution.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_wgsl(TstContext* suite, const TstCase* item)
{
    (void)item;
    for (uint32_t profile = 1; profile <= 4; profile++)
    {
        double positions[] = {0, 0}, sizes[] = {12};
        uint32_t indices[] = {0};
        uint8_t face[] = {0, 0, 255, 128}, edge[] = {255, 0, 0, 128};
        DvzStockMarkerDescV1 d =
            _stock_test_desc(positions, indices, sizes, profile == 2 ? NULL : face, edge);
        d.style.profile = profile;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
        DvzPanelView2DDesc view = dvz_panel_view2d_desc();
        view.has_domain_x = view.has_domain_y = true;
        view.domain_x[0] = view.domain_y[0] = -1;
        view.domain_x[1] = view.domain_y[1] = 1;
        AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
        DvzVisual* v = NULL;
        AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
        DvzVisualAttachDesc a = dvz_visual_attach_desc();
        a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
        a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
        AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_wgsl = true;
        caps.shader_format_glsl = false;
        DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
        cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* denied = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(denied == NULL && dvz_diagnostic_report_count(&report) > 0);
        caps.supports_color_blending = true;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        if (!stream || dvz_diagnostic_report_count(&report))
            for (uint32_t n = 0; n < dvz_diagnostic_report_count(&report); n++)
                dvz_fprintf(stderr, "stock WGSL: %s\n", dvz_diagnostic_report_get(&report, n));
        AT(stream && dvz_diagnostic_report_count(&report) == 0);
        uint32_t stages = 0;
        for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
        {
            const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
            if (cmd->type == DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE &&
                strcmp(cmd->u.create_shader_module.builtin_family, "scene.stock_marker") == 0)
            {
                AT(strcmp(cmd->u.create_shader_module.format, "wgsl") == 0);
                AT(cmd->u.create_shader_module.code != NULL);
                const char* dump = getenv("DVZ_STOCK_MARKER_WGSL_DUMP");
                if (dump)
                {
                    char path[1024];
                    dvz_snprintf(
                        path, sizeof(path), "%s/stock_%u_%s.wgsl", dump, profile,
                        cmd->u.create_shader_module.stage);
                    FILE* file = fopen(path, "wb");
                    AT(file);
                    const char* code = cmd->u.create_shader_module.code;
                    AT(fwrite(code, 1, strlen(code), file) == strlen(code));
                    AT(fclose(file) == 0);
                }
                stages++;
            }
        }
        AT(stages == 2);
        dvz_drp2_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/** Enforce the separate 128-entry render budget without reclaiming scene or attachment slots.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_render_budget(TstContext* suite, const TstCase* item)
{
    (void)item;
    double positions[] = {0, 0}, sizes[] = {12};
    uint32_t indices[] = {0};
    uint8_t face[] = {0, 0, 255, 128};
    DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, NULL);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = view.domain_y[0] = -1;
    view.domain_x[1] = view.domain_y[1] = 1;
    AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
    DvzVisual* v = NULL;
    AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
    DvzVisualAttachDesc a = dvz_visual_attach_desc();
    a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
    a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
    for (uint32_t n = 0; n < DVZ_SCENE_MAX_RENDER_VISUALS; n++)
        AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.supports_color_blending = true;
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream && dvz_diagnostic_report_count(&report) == 0);
    dvz_drp2_stream_destroy(stream);
    AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
    uint64_t version = v->attrs[0].version;
    dvz_diagnostic_report_init(&report);
    tst_expect_error_begin(suite);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    tst_expect_error_end(suite);
    AT(stream == NULL);
    AT(scene->visual_count == 1 && panel->visual_count == DVZ_SCENE_MAX_RENDER_VISUALS + 1);
    AT(v->attrs[0].version == version);
    dvz_scene_destroy(scene);
    return 0;
}



/** Measure isolated edge area across narrow annuli and exact equality on three pixel phases.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_annulus_area(TstContext* suite, const TstCase* item)
{
    (void)item;
    const double diameters[] = {.125, .125, .125, 4, 4, 4};
    const double widths[] = {12, .124, .125, 3.999, 4, 12};
    for (uint32_t control = 0; control < 6; control++)
        for (uint32_t phase = 0; phase < 3; phase++)
        {
            double positions[] = {phase * .25 / 64, -(double)phase * .25 / 64};
            double sizes[] = {diameters[control]};
            uint32_t indices[] = {0};
            uint8_t face[] = {0, 0, 255, 0}, edge[] = {255, 0, 0, 255};
            DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, edge);
            d.style.stroke_width_px = widths[control];
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
            AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) ==
               DVZ_OK);
            DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
            dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
            DvzPanelView2DDesc view = dvz_panel_view2d_desc();
            view.has_domain_x = view.has_domain_y = true;
            view.domain_x[0] = view.domain_y[0] = -1;
            view.domain_x[1] = view.domain_y[1] = 1;
            AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
            DvzVisual* v = NULL;
            AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
            DvzVisualAttachDesc a = dvz_visual_attach_desc();
            a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
            a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
            AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
            TstScientificCapture capture =
                _test_scientific_capture(suite, scene, figure, 128, 128, 2);
            dvz_scene_destroy(scene);
            if (capture.skipped)
                return 0;
            AT(capture.rgba);
            double area = 0;
            for (uint32_t y = 0; y < 128; y++)
                for (uint32_t x = 0; x < 128; x++)
                    area += (255 - _test_scientific_pixel(&capture, x, y)[1]) / 255.0;
            double ideal = 3.14159265358979323846 * diameters[control] * widths[control];
            double tolerance = ideal < .2 ? .006 : .2 + .02 * ideal;
            dvz_fprintf(
                stdout, "stock_annulus d=%g w=%g phase=%u area=%.9g ideal=%.9g\n",
                diameters[control], widths[control], phase, area, ideal);
            if (fabs(area - ideal) > tolerance)
                dvz_fprintf(
                    stderr, "annulus d=%g w=%g phase=%u area=%g ideal=%g tolerance=%g\n",
                    diameters[control], widths[control], phase, area, ideal, tolerance);
            AT(fabs(area - ideal) <= tolerance);
            _test_scientific_capture_release(&capture);
        }
    return 0;
}



/** Integrate both triangle joins without introducing a minimum painted pixel size.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_triangle_area(TstContext* suite, const TstCase* item)
{
    (void)item;
    const double diameters[] = {.125, 6, 20}, widths[] = {.125, 12, 4};
    const double join = (1 + sqrt(5.0)) * .5;
    for (uint32_t profile = 3; profile <= 4; profile++)
        for (uint32_t control = 0; control < 3; control++)
            for (uint32_t phase = 0; phase < 3; phase++)
            {
                double positions[] = {phase * .25 / 64, -(double)phase * .25 / 64};
                double sizes[] = {diameters[control]};
                uint32_t indices[] = {0};
                uint8_t face[] = {0, 0, 255, 0}, edge[] = {255, 0, 0, 255};
                DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, edge);
                d.style.profile = profile;
                d.style.quarter_turns = phase;
                d.style.stroke_width_px = widths[control];
                DvzScene* scene = dvz_scene();
                DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
                AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) ==
                   DVZ_OK);
                DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
                dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
                DvzPanelView2DDesc view = dvz_panel_view2d_desc();
                view.has_domain_x = view.has_domain_y = true;
                view.domain_x[0] = view.domain_y[0] = -1;
                view.domain_x[1] = view.domain_y[1] = 1;
                AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
                DvzVisual* v = NULL;
                AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
                DvzVisualAttachDesc a = dvz_visual_attach_desc();
                a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
                a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
                AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
                TstScientificCapture capture =
                    _test_scientific_capture(suite, scene, figure, 128, 128, 2);
                dvz_scene_destroy(scene);
                if (capture.skipped)
                    return 0;
                AT(capture.rgba);
                double area = 0;
                for (uint32_t y = 0; y < 128; y++)
                    for (uint32_t x = 0; x < 128; x++)
                        area += (255 - _test_scientific_pixel(&capture, x, y)[1]) / 255.0;
                double r = diameters[control] * .5, h = widths[control] * .5;
                double inner = fmax(r - join * h, 0);
                inner = 2 * inner * inner;
                double outer = profile == 4 ? 2 * (r + join * h) * (r + join * h)
                                            : 2 * r * r + 2 * r * (1 + sqrt(5.0)) * h +
                                                  3.14159265358979323846 * h * h;
                double ideal = outer - inner, tolerance = ideal < .2 ? .009 : .3 + .02 * ideal;
                dvz_fprintf(
                    stdout, "stock_triangle profile=%u d=%g w=%g phase=%u area=%.9g ideal=%.9g\n",
                    profile, diameters[control], widths[control], phase, area, ideal);
                AT(fabs(area - ideal) <= tolerance);
                _test_scientific_capture_release(&capture);
            }
    return 0;
}



/** Refuse alpha-cutoff writes without changing any retained state or material fingerprint.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_cutoff_immutable(TstContext* suite, const TstCase* item)
{
    (void)item;
    double positions[] = {0, 0}, sizes[] = {20};
    uint32_t indices[] = {0};
    uint8_t face[] = {0, 0, 255, 128}, edge[] = {255, 0, 0, 128};
    DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, edge);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = view.domain_y[0] = -1;
    view.domain_x[1] = view.domain_y[1] = 1;
    AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
    DvzVisual* v = NULL;
    AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
    DvzVisualAttachDesc a = dvz_visual_attach_desc();
    a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
    a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
    AT(dvz_panel_add_visual(panel, v, &a) == DVZ_OK);
    DvzVisual before = *v;
    DvzVisualFamilyState family = *_visual_family_state(v);
    uint64_t hash = _scene_visual_query_fingerprint(0, v);
    uint64_t frame = figure->frame_revision, query = figure->query_input_revision;
    uint64_t content = scene->query_content_generation,
             identity = scene->query_identity_generation;
    const float cutoffs[] = {.25f, 0, 1, .5f};
    for (uint32_t n = 0; n < 4; n++)
    {
        AT(dvz_visual_set_alpha_cutoff(v, cutoffs[n]) == DVZ_ERROR);
        AT(memcmp(&before, v, sizeof(before)) == 0);
        AT(memcmp(&family, _visual_family_state(v), sizeof(family)) == 0);
        AT(_scene_visual_query_fingerprint(0, v) == hash);
        AT(figure->frame_revision == frame && figure->query_input_revision == query);
        AT(scene->query_content_generation == content &&
           scene->query_identity_generation == identity);
    }
    DvzVisual* legacy = dvz_marker(scene, 0);
    AT(legacy);
    AT(dvz_visual_set_alpha_cutoff(legacy, .25f) == DVZ_OK);
    AT(dvz_visual_alpha_cutoff(legacy) == .25f);
    dvz_scene_destroy(scene);
    return 0;
}



/** Refuse the shader-folding and float screen-lowering counterexamples before publication.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_lowering_precision(TstContext* suite, const TstCase* item)
{
    (void)item;
    double positions[] = {10924, 0, 1.5, 0}, sizes[] = {28, 28};
    uint32_t indices[] = {0, 1};
    uint8_t face[] = {0, 0, 255, 128, 0, 0, 255, 128};
    uint8_t edge[] = {255, 0, 0, 128, 255, 0, 0, 128};
    DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, edge);
    d.item_count = 2;
    d.source_count = 2;
    d.positions.byte_size = 32;
    d.source_indices.byte_size = 8;
    d.nominal_sizes_px.byte_size = 16;
    d.face_rgba8.byte_size = d.edge_rgba8.byte_size = 8;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 256, 256, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_FREE;
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = 0;
    view.domain_x[1] = 8.0 / 3;
    view.domain_y[0] = -1;
    view.domain_y[1] = 1;
    AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
    DvzVisual* v = NULL;
    AT(dvz_stock_marker_v1(scene, &d, &v) == DVZ_OK);
    DvzPanzoomDesc pd = dvz_panzoom_desc();
    DvzPanzoom* pz = dvz_panzoom_create(&pd);
    AT(pz);
    panel->panzoom = pz;
    AT(dvz_panzoom_zoom(pz, (vec2){1.1f, 1}) == DVZ_OK);
    DvzVisualAttachDesc a = dvz_visual_attach_desc();
    a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
    a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
    uint64_t serial = scene->next_attach_serial;
    AT(dvz_panel_add_visual(panel, v, &a) == DVZ_ERROR);
    AT(panel->visual_count == 0 && scene->next_attach_serial == serial);
    panel->panzoom = NULL;
    dvz_panzoom_destroy(pz);
    double single_position[] = {0, 0}, single_size[] = {28};
    uint32_t single_index[] = {0};
    d = _stock_test_desc(single_position, single_index, single_size, face, edge);
    d.style.stroke_width_px = 1.2715658315022787e-6;
    AT(dvz_stock_marker_validate_v1(&d) == DVZ_OK);
    DvzVisual* narrow = NULL;
    AT(dvz_stock_marker_v1(scene, &d, &narrow) == DVZ_OK);
    DvzPanel* lengths = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    view.domain_x[0] = -1;
    view.domain_x[1] = 1;
    AT(dvz_panel_set_view2d(lengths, &view) == DVZ_OK);
    AT(dvz_panel_add_visual(lengths, narrow, &a) == DVZ_OK);
    const float retained = ((float*)narrow->attrs[_attr_index(narrow, "line_width")].data)[0];
    float actual_half = (retained * 1.5f) * .5f;
    AT(21.0f + actual_half == 21.0f && 21.0f - actual_half == 21.0f);
    figure->user_scale = 1.5f;
    AT(!_stock_marker_attach(lengths, &lengths->visuals[0]));
    figure->user_scale = 1;
    AT(_stock_marker_attach(lengths, &lengths->visuals[0]));
    dvz_scene_destroy(scene);
    return 0;
}



/** Check output clearing and rejection without consuming scene identities.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_marker_output_contract(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    double positions[] = {0, 0}, sizes[] = {20};
    uint32_t indices[] = {0};
    uint8_t face[] = {0, 0, 255, 128};
    DvzStockMarkerDescV1 d = _stock_test_desc(positions, indices, sizes, face, NULL);
    DvzScene* scene = dvz_scene();
    DvzVisual* sentinel = (DvzVisual*)(uintptr_t)0x1234;
    DvzVisual* out = sentinel;
    uint32_t count = scene->visual_count;
    DvzId next = scene->next_id;
    AT(dvz_stock_marker_v1(scene, NULL, &out) == DVZ_ERROR && out == NULL);
    out = sentinel;
    AT(dvz_stock_marker_v1(NULL, &d, &out) == DVZ_ERROR && out == NULL);
    d.abi_version = 2;
    out = sentinel;
    AT(dvz_stock_marker_v1(scene, &d, &out) == DVZ_ERROR && out == NULL);
    d.abi_version = 1;
    AT(dvz_stock_marker_v1(scene, &d, NULL) == DVZ_ERROR);
    DvzStockMarkerDescV1 before = d;
    AT(dvz_stock_marker_v1(scene, &d, (DvzVisual**)&d) == DVZ_ERROR);
    AT(memcmp(&before, &d, sizeof(d)) == 0);
    double source_before[2] = {positions[0], positions[1]};
    AT(dvz_stock_marker_v1(scene, &d, (DvzVisual**)positions) == DVZ_ERROR);
    AT(memcmp(source_before, positions, sizeof(positions)) == 0);
    _Alignas(DvzStockMarkerDescV1) uint32_t short_descriptor = sizeof(uint32_t);
    out = sentinel;
    AT(dvz_stock_marker_v1(scene, (const DvzStockMarkerDescV1*)&short_descriptor, &out) ==
       DVZ_ERROR);
    AT(out == sentinel);
    d.positions.byte_size = 0;
    out = sentinel;
    AT(dvz_stock_marker_v1(scene, &d, &out) == DVZ_ERROR && out == NULL);
    d = before;
    d.positions.data = (const double*)(uintptr_t)(UINTPTR_MAX - 7);
    out = sentinel;
    AT(dvz_stock_marker_v1(scene, &d, &out) == DVZ_ERROR && out == sentinel);
    AT(scene->visual_count == count && scene->next_id == next);
    dvz_scene_destroy(scene);
    return 0;
}



/** Make a one-item symbol descriptor at the origin for the caller's arrays.
 * @param zeros two zero coordinates, also read as the angle
 * @param size nominal diameter
 * @param face paint
 * @param edge nullable paint, which enables a stroke of 4 px
 * @return undivided disc descriptor
 */
static DvzStockSymbolDescV1
_stock_symbol_test_desc(double* zeros, double* size, uint8_t* face, uint8_t* edge)
{
    DvzStockSymbolDescV1 d = dvz_stock_symbol_desc_v1();
    d.item_count = 1;
    d.positions = (DvzStockMarkerF64SpanV1){zeros, 16};
    d.nominal_sizes_px = (DvzStockMarkerF64SpanV1){size, 8};
    d.angles_rad = (DvzStockMarkerF64SpanV1){zeros, 8};
    d.face_rgba8 = (DvzStockMarkerRGBA8SpanV1){face, 4};
    d.edge_rgba8 = (DvzStockMarkerRGBA8SpanV1){edge, edge ? 4 : 0};
    d.style.stroke_width_px = edge ? 4 : 0;
    return d;
}



/** Give a descriptor the outline of an axis-aligned square of unit side.
 * @param d descriptor to modify
 * @param topology CLOSED, OPEN or SEGMENTS
 * @param count number of square corners to keep
 */
static void _stock_symbol_test_square(DvzStockSymbolDescV1* d, uint32_t topology, uint32_t count)
{
    const double square[8] = {-.5, -.5, .5, -.5, .5, .5, -.5, .5};
    d->style.topology = topology;
    d->style.vertex_count = count;
    for (uint32_t k = 0; k < 2 * count; k++)
        d->style.vertices[k] = square[k];
}



/** Attach one symbol batch to a new 128x128 figure with a [-1, 1] data view.
 * @param d valid descriptor
 * @param[out] out_figure borrowed figure
 * @return new scene, or NULL when construction or attachment fails
 */
static DvzScene* _stock_symbol_test_scene(const DvzStockSymbolDescV1* d, DvzFigure** out_figure)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = view.domain_y[0] = -1;
    view.domain_x[1] = view.domain_y[1] = 1;
    DvzVisualAttachDesc a = dvz_visual_attach_desc();
    a.clip_rect = DVZ_VISUAL_CLIP_PLOT;
    a.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
    DvzVisual* v = NULL;
    *out_figure = figure;
    if (dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) == DVZ_OK &&
        dvz_panel_set_view2d(panel, &view) == DVZ_OK &&
        dvz_stock_symbol_v1(scene, d, &v) == DVZ_OK &&
        dvz_panel_add_visual(panel, v, &a) == DVZ_OK)
        return scene;
    dvz_scene_destroy(scene);
    return NULL;
}



/** Same-count updates retain storage and publish only complete validated inputs.
 * @param suite test suite
 * @param item test case
 * @return test status
 */
static int test_stock_symbol_update(TstContext* suite, const TstCase* item)
{
    (void)item;
    double xy[] = {1, 2}, size[] = {20};
    uint8_t face[] = {1, 2, 3, 255};
    DvzStockSymbolDescV1 d = _stock_symbol_test_desc(xy, size, face, NULL);
    DvzScene* scene = dvz_scene();
    DvzVisual* v = NULL;
    AT(dvz_stock_symbol_v1(scene, &d, &v) == DVZ_OK);
    void* positions = v->attrs[0].data;
    const uint64_t version = v->attrs[0].version;
    xy[0] = 3;
    face[0] = 40;
    size[0] = -1;
    AT(dvz_stock_symbol_update_v1(v, &d) == DVZ_ERROR);
    AT(v->attrs[0].version == version && _stock_marker_origin(v)[0] == 1);
    AT(((uint8_t*)v->attrs[1].data)[0] == 1);
    size[0] = 5;
    AT(dvz_stock_symbol_update_v1(v, &d) == DVZ_OK);
    AT(v->attrs[0].version == version + 1 && v->attrs[0].data == positions);
    d.item_count = 2;
    AT(dvz_stock_symbol_update_v1(v, &d) == DVZ_ERROR);
    AT(v->attrs[0].version == version + 1);
    d.item_count = 1;
    AT(_stock_marker_origin(v)[0] == 3 && ((uint8_t*)v->attrs[1].data)[0] == 40);
    AT(((float*)v->attrs[2].data)[0] == 5 && ((float*)v->attrs[6].data)[0] == 3);
    AT(dvz_stock_symbol_update_v1(dvz_marker(scene, 0), &d) == DVZ_ERROR);
    dvz_scene_destroy(scene);
    return 0;
}



/** Check symbol headers, outline rules, copying, shared geometry and sealing.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_symbol_profile(TstContext* suite, const TstCase* item)
{
    (void)item;
    double zeros[] = {0, 0}, size[] = {20};
    uint8_t face[] = {1, 2, 3, 4}, edge[] = {5, 6, 7, 8};
    DvzStockSymbolDescV1 good = _stock_symbol_test_desc(zeros, size, face, edge);
    AT(dvz_stock_symbol_validate_v1(&good) == DVZ_OK);
    _stock_symbol_test_square(&good, DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED, 4);
    AT(dvz_stock_symbol_validate_v1(&good) == DVZ_OK);
    AT(dvz_stock_symbol_validate_v1(NULL) == DVZ_ERROR);
    DvzStockSymbolDescV1 d = good;
#define BAD(field, value)                                                                         \
    do                                                                                            \
    {                                                                                             \
        d = good;                                                                                 \
        d.field = (value);                                                                        \
        AT(dvz_stock_symbol_validate_v1(&d) == DVZ_ERROR);                                        \
    } while (0)
    BAD(struct_size, 0);
    BAD(abi_version, 2);
    BAD(flags, 1);
    BAD(item_count, 0);
    BAD(style.struct_size, 0);
    BAD(style.topology, 5);
    BAD(style.topology, DVZ_STOCK_SYMBOL_TOPOLOGY_V1_DISC);
    BAD(style.join, 3);
    BAD(style.cap, 3);
    BAD(style.split, DVZ_STOCK_SYMBOL_SPLIT_V1_LEFT);
    BAD(style.vertex_count, 2);
    BAD(style.vertex_count, 17);
    BAD(style.vertices[0], 1.5);
    BAD(style.vertices[0], NAN);
    BAD(style.vertices[0], .5);
    BAD(style.stroke_width_px, 0);
    BAD(style.stroke_width_px, -1);
    BAD(positions.byte_size, 8);
    BAD(angles_rad.data, NULL);
    BAD(face_rgba8.byte_size, 0);
    BAD(edge_rgba8.byte_size, 3);
#undef BAD
    d = good;
    _stock_symbol_test_square(&d, DVZ_STOCK_SYMBOL_TOPOLOGY_V1_SEGMENTS, 3);
    AT(dvz_stock_symbol_validate_v1(&d) == DVZ_ERROR);

    DvzScene* scene = dvz_scene();
    DvzVisual* v = NULL;
    AT(dvz_stock_symbol_v1(scene, &good, &v) == DVZ_OK && v);
    size[0] = 9;
    face[0] = 9;
    int shape = _attr_index(v, "shape"), color = _attr_index(v, "color");
    AT(shape >= 0 && color >= 0);
    AT(((const uint8_t*)v->attrs[color].data)[0] == 1);
    // One outline serves every item: six identical quad corners.
    AT(v->attrs[shape].item_count == 6 * DVZ_STOCK_SYMBOL_ROW_WORDS);
    const uint32_t* words = v->attrs[shape].data;
    AT(words[0] == (1u | 4u << 16));
    for (uint32_t k = 1; k < 6; k++)
        AT(memcmp(words, words + k * DVZ_STOCK_SYMBOL_ROW_WORDS, DVZ_STOCK_SYMBOL_STRIDE) == 0);
    AT(dvz_visual_validate(v, NULL));
    tst_expect_error_begin(suite);
    AT(dvz_visual_set_data(v, "position", zeros, 1) == DVZ_ERROR);
    tst_expect_error_end(suite);
    dvz_scene_destroy(scene);
    return 0;
}



/** Emit the symbol pipeline and its own shaders for both source formats.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_symbol_emit(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t wgsl = 0; wgsl < 2; wgsl++)
    {
        double zeros[] = {0, 0}, size[] = {20};
        uint8_t face[] = {0, 0, 255, 255}, edge[] = {255, 0, 0, 255};
        DvzStockSymbolDescV1 d = _stock_symbol_test_desc(zeros, size, face, edge);
        _stock_symbol_test_square(&d, DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED, 4);
        DvzFigure* figure = NULL;
        DvzScene* scene = _stock_symbol_test_scene(&d, &figure);
        AT(scene);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_wgsl = wgsl != 0;
        caps.shader_format_glsl = wgsl == 0;
        caps.supports_color_blending = true;
        DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
        cfg.shader_format = wgsl ? DVZ_SCENE_SHADER_FORMAT_WGSL : DVZ_SCENE_SHADER_FORMAT_GLSL;
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        for (uint32_t n = 0; n < dvz_diagnostic_report_count(&report); n++)
            dvz_fprintf(stderr, "stock symbol: %s\n", dvz_diagnostic_report_get(&report, n));
        AT(stream && dvz_diagnostic_report_count(&report) == 0);
        uint32_t stages = 0;
        for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
        {
            const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
            if (cmd->type != DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE ||
                strcmp(cmd->u.create_shader_module.builtin_family, "scene.stock_marker") != 0)
                continue;
            const char* code = cmd->u.create_shader_module.code;
            // The GLSL route may carry precompiled SPIR-V instead of text.
            AT(!wgsl || (code && strstr(code, "outline")));
            stages++;
        }
        AT(stages == 2);
        dvz_drp2_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/** Compare painted stroke areas with closed forms for every join and cap.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_symbol_stroke_area(TstContext* suite, const TstCase* item)
{
    (void)item;
    const double pi = 3.14159265358979323846, side = 30, w = 6;
    // A square loses four corner pieces of the mitered outline; a segment gains two caps.
    const double square = 4 * side * w, line = side * w;
    const double ideals[2][3] = {
        {square - w * w + pi * w * w / 4, square, square - w * w / 2},
        {line, line + w * w, line + pi * w * w / 4}};
    for (uint32_t open = 0; open < 2; open++)
        for (uint32_t style = 0; style < 3; style++)
            for (uint32_t turn = 0; turn < 3; turn++)
            {
                double zeros[] = {0, 0}, size[] = {side}, angle[] = {.4 * turn};
                uint8_t face[] = {0, 0, 0, 0}, edge[] = {255, 0, 0, 255};
                DvzStockSymbolDescV1 d = _stock_symbol_test_desc(zeros, size, face, edge);
                d.angles_rad.data = angle;
                d.style.stroke_width_px = w;
                _stock_symbol_test_square(
                    &d,
                    open ? DVZ_STOCK_SYMBOL_TOPOLOGY_V1_OPEN : DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED,
                    open ? 2 : 4);
                if (open)
                    d.style.cap = style;
                else
                    d.style.join = style;
                DvzFigure* figure = NULL;
                DvzScene* scene = _stock_symbol_test_scene(&d, &figure);
                AT(scene);
                TstScientificCapture capture =
                    _test_scientific_capture(suite, scene, figure, 128, 128, 2);
                dvz_scene_destroy(scene);
                if (capture.skipped)
                    return 0;
                AT(capture.rgba);
                double area = 0;
                for (uint32_t y = 0; y < 128; y++)
                    for (uint32_t x = 0; x < 128; x++)
                        area += (255 - _test_scientific_pixel(&capture, x, y)[1]) / 255.0;
                dvz_fprintf(
                    stdout, "stock_symbol open=%u style=%u turn=%u area=%.9g ideal=%.9g\n", open,
                    style, turn, area, ideals[open][style]);
                AT(fabs(area - ideals[open][style]) <= .01 * ideals[open][style]);
                _test_scientific_capture_release(&capture);
            }
    return 0;
}



/** Check that a split disc turns counterclockwise with its named half.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_symbol_split(TstContext* suite, const TstCase* item)
{
    (void)item;
    // Face colored side for each split: left, right, top, bottom.
    const int sides[4][2] = {{-1, 0}, {1, 0}, {0, 1}, {0, -1}};
    for (uint32_t split = 0; split < 4; split++)
        for (uint32_t turned = 0; turned < 2; turned++)
        {
            double zeros[] = {0, 0}, size[] = {40};
            double angle[] = {turned ? 1.57079632679489661923 : 0};
            uint8_t face[] = {255, 0, 0, 255};
            DvzStockSymbolDescV1 d = _stock_symbol_test_desc(zeros, size, face, NULL);
            d.angles_rad.data = angle;
            d.style.split = split + 1;
            d.style.alternate_rgba8[2] = d.style.alternate_rgba8[3] = 255;
            DvzFigure* figure = NULL;
            DvzScene* scene = _stock_symbol_test_scene(&d, &figure);
            AT(scene);
            TstScientificCapture capture =
                _test_scientific_capture(suite, scene, figure, 128, 128, 2);
            dvz_scene_destroy(scene);
            if (capture.skipped)
                return 0;
            AT(capture.rgba);
            const int dx = 10 * (turned ? -sides[split][1] : sides[split][0]);
            const int dy = 10 * (turned ? sides[split][0] : sides[split][1]);
            // Image rows go down.
            const uint8_t* p =
                _test_scientific_pixel(&capture, (uint32_t)(64 + dx), (uint32_t)(64 - dy));
            AT(p[0] == 255 && p[1] == 0 && p[2] == 0);
            p = _test_scientific_pixel(&capture, (uint32_t)(64 - dx), (uint32_t)(64 + dy));
            AT(p[0] == 0 && p[1] == 0 && p[2] == 255);
            _test_scientific_capture_release(&capture);
        }
    return 0;
}



/** Allocate a batch of hidden discs at the origin whose last item is a visible blue disc.
 * @param count item count
 * @param[out] out_block storage of every span, freed by the caller
 * @return descriptor borrowing the block, or an empty descriptor when allocation fails
 */
static DvzStockSymbolDescV1 _stock_symbol_test_batch(uint32_t count, double** out_block)
{
    const uint64_t n = count;
    DvzStockSymbolDescV1 d = dvz_stock_symbol_desc_v1();
    // Two coordinates, a diameter and an angle per item, then the packed colors.
    double* block = dvz_calloc(n, 4 * sizeof(double) + 4);
    *out_block = block;
    if (!block)
        return d;
    double* sizes = block + 2 * n;
    uint8_t* face = (uint8_t*)(block + 4 * n);
    sizes[n - 1] = 20;
    face[4 * n - 2] = face[4 * n - 1] = 255;
    d.item_count = count;
    d.positions = (DvzStockMarkerF64SpanV1){block, 16 * n};
    d.nominal_sizes_px = (DvzStockMarkerF64SpanV1){sizes, 8 * n};
    d.angles_rad = (DvzStockMarkerF64SpanV1){block + 3 * n, 8 * n};
    d.face_rgba8 = (DvzStockMarkerRGBA8SpanV1){face, 4 * n};
    return d;
}



/** Emit one complete instanced draw above the V1 profile limit and refuse an oversized batch.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_symbol_large_emit(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const uint32_t counts[] = {65537, DVZ_STOCK_SYMBOL_MAX_ITEMS};
    for (uint32_t k = 0; k < 2; k++)
    {
        double* block = NULL;
        DvzStockSymbolDescV1 d = _stock_symbol_test_batch(counts[k], &block);
        AT(block);
        AT(dvz_stock_symbol_validate_v1(&d) == DVZ_OK);
        DvzFigure* figure = NULL;
        DvzScene* scene = _stock_symbol_test_scene(&d, &figure);
        dvz_free(block);
        AT(scene);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_glsl = true;
        caps.supports_color_blending = true;
        DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
        cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        for (uint32_t n = 0; n < dvz_diagnostic_report_count(&report); n++)
            dvz_fprintf(stderr, "large symbol: %s\n", dvz_diagnostic_report_get(&report, n));
        AT(stream && dvz_diagnostic_report_count(&report) == 0);
        uint32_t draws = 0;
        for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
        {
            const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
            if (cmd->type == DVZ_DRP2_COMMAND_DRAW && cmd->u.draw.vertex_count == 6 &&
                cmd->u.draw.instance_count == counts[k])
                draws++;
        }
        AT(draws == 1);
        dvz_drp2_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }
    double* block = NULL;
    DvzStockSymbolDescV1 d = _stock_symbol_test_batch(DVZ_STOCK_SYMBOL_MAX_ITEMS + 1, &block);
    AT(block);
    AT(dvz_stock_symbol_validate_v1(&d) == DVZ_ERROR);
    dvz_free(block);
    return 0;
}



/** Paint item 65537 of a batch whose other items are hidden.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_symbol_large_pixels(TstContext* suite, const TstCase* item)
{
    (void)item;
    double* block = NULL;
    DvzStockSymbolDescV1 d = _stock_symbol_test_batch(65537, &block);
    AT(block);
    DvzFigure* figure = NULL;
    DvzScene* scene = _stock_symbol_test_scene(&d, &figure);
    dvz_free(block);
    AT(scene);
    TstScientificCapture capture = _test_scientific_capture(suite, scene, figure, 128, 128, 2);
    dvz_scene_destroy(scene);
    if (capture.skipped)
        return 0;
    AT(capture.rgba);
    const uint8_t* p = _test_scientific_pixel(&capture, 64, 64);
    AT(p[0] == 0 && p[1] == 0 && p[2] == 255);
    p = _test_scientific_pixel(&capture, 10, 10);
    AT(p[0] == 255 && p[1] == 255 && p[2] == 255);
    _test_scientific_capture_release(&capture);
    return 0;
}



/** Check that a rejected symbol output never overwrites the scene, descriptor or payloads.
 * @param suite test context
 * @param item test descriptor
 * @return status
 */
static int test_stock_symbol_output_contract(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    double positions[] = {1, 2}, size[] = {20}, angle[] = {3};
    _Alignas(DvzVisual*) uint8_t face[sizeof(DvzVisual*)] = {1, 2, 3, 4};
    _Alignas(DvzVisual*) uint8_t edge[sizeof(DvzVisual*)] = {5, 6, 7, 8};
    DvzStockSymbolDescV1 d = _stock_symbol_test_desc(positions, size, face, edge);
    d.angles_rad.data = angle;
    const DvzStockSymbolDescV1 good = d;
    DvzScene* scene = dvz_scene();
    DvzVisual* sentinel = (DvzVisual*)(uintptr_t)0x1234;
    DvzVisual* out = sentinel;
    const uint32_t count = scene->visual_count;
    const DvzId next = scene->next_id;
    void* aliases[] = {scene, &d, &d.style.vertices[4], positions, size, angle, face, edge};
    for (uint32_t k = 0; k < sizeof(aliases) / sizeof(aliases[0]); k++)
    {
        uint8_t before[sizeof(DvzVisual*)] = {0};
        dvz_memcpy(before, sizeof(before), aliases[k], sizeof(before));
        AT(dvz_stock_symbol_v1(scene, &d, (DvzVisual**)aliases[k]) == DVZ_ERROR);
        AT(memcmp(before, aliases[k], sizeof(before)) == 0);
    }
    AT(dvz_stock_symbol_v1(scene, &d, NULL) == DVZ_ERROR);
    AT(dvz_stock_symbol_v1(scene, NULL, &out) == DVZ_ERROR && out == NULL);
    out = sentinel;
    AT(dvz_stock_symbol_v1(NULL, &d, &out) == DVZ_ERROR && out == NULL);
    d.abi_version = 2;
    out = sentinel;
    AT(dvz_stock_symbol_v1(scene, &d, &out) == DVZ_ERROR && out == NULL);
    // Disjointness cannot be established for an incomplete descriptor or a wrapped span.
    d = good;
    d.struct_size = sizeof(uint32_t);
    out = sentinel;
    AT(dvz_stock_symbol_v1(scene, &d, &out) == DVZ_ERROR && out == sentinel);
    d = good;
    d.positions.data = (const double*)(uintptr_t)(UINTPTR_MAX - 7);
    AT(dvz_stock_symbol_v1(scene, &d, &out) == DVZ_ERROR && out == sentinel);
    AT(scene->visual_count == count && scene->next_id == next);
    AT(dvz_stock_symbol_v1(scene, &good, &out) == DVZ_OK && out && out != sentinel);
    dvz_scene_destroy(scene);
    return 0;
}



/** Register focused stock-marker validation and native pixel controls.
 * @param suite test suite
 * @param tags inherited tags
 */
void _test_stock_marker_register(TstSuite* suite, const char* tags)
{
    TstCaseDesc d = tst_case_desc(
        "stock_marker_profile", "test_stock_marker_profile", test_stock_marker_profile);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_marker_attachments", "test_stock_marker_attachments",
        test_stock_marker_attachments);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc("stock_marker_wgsl", "test_stock_marker_wgsl", test_stock_marker_wgsl);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_marker_render_budget", "test_stock_marker_render_budget",
        test_stock_marker_render_budget);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_marker_cutoff_immutable", "test_stock_marker_cutoff_immutable",
        test_stock_marker_cutoff_immutable);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_marker_lowering_precision", "test_stock_marker_lowering_precision",
        test_stock_marker_lowering_precision);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_marker_output_contract", "test_stock_marker_output_contract",
        test_stock_marker_output_contract);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_symbol_profile", "test_stock_symbol_profile", test_stock_symbol_profile);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc("stock_symbol_update", "test_stock_symbol_update", test_stock_symbol_update);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc("stock_symbol_emit", "test_stock_symbol_emit", test_stock_symbol_emit);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_symbol_large_emit", "test_stock_symbol_large_emit", test_stock_symbol_large_emit);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    d = tst_case_desc(
        "stock_symbol_output_contract", "test_stock_symbol_output_contract",
        test_stock_symbol_output_contract);
    d.tags = tags;
    tst_suite_add_case(suite, d);
    _test_scientific_add_gpu_case(
        suite, "stock_symbol_large_pixels", test_stock_symbol_large_pixels, tags);
    _test_scientific_add_gpu_case(
        suite, "stock_symbol_stroke_area", test_stock_symbol_stroke_area, tags);
    _test_scientific_add_gpu_case(suite, "stock_symbol_split", test_stock_symbol_split, tags);
    _test_scientific_add_gpu_case(suite, "stock_marker_pixels", test_stock_marker_pixels, tags);
    _test_scientific_add_gpu_case(
        suite, "stock_marker_triangle_area", test_stock_marker_triangle_area, tags);
    _test_scientific_add_gpu_case(
        suite, "stock_marker_annulus_area", test_stock_marker_annulus_area, tags);
    _test_scientific_add_gpu_case(
        suite, "stock_marker_order_clip_scale", test_stock_marker_order_clip_scale, tags);
}
