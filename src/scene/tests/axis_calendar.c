/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */
#include "_alloc.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "annotation/axis_labels_internal.h"
#include "annotation/prepare_internal.h"
#include "test_scene.h"
#include "datoviz/scene.h"
#include "testing.h"
#include <string.h>

static void* _calendar_reject_calloc(DvzSize count, DvzSize size)
{
    (void)count;
    (void)size;
    return NULL;
}

static DvzCalendarResolverInput _request(void)
{
    return (DvzCalendarResolverInput){
        .data_limits = {19782, 19790},
        .view_limits = {19782, 19790},
        .pixel_extent = 960,
        .dpi = 100,
        .revision = 42,
        .coordinate_origin = 19782};
}
static int test_axis_calendar_retained(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, 8) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    spec.formatter = DVZ_CALENDAR_CONCISE_DATE;
    DvzCalendarResolverInput input = _request();
    DvzResult status = dvz_axis_set_calendar(axis, &spec, &input);
    AT(status == DVZ_OK);
    /* Caller mutations cannot change the retained descriptor or source request. */
    spec.epoch[0] = 'x';
    input.coordinate_origin = 0;
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_valid && axis->tick_count == 9 && axis->minor_tick_count == 0);
    AT(axis->calendar_readings.revision == 42);
    AT(axis->ticks[0] == 0 && axis->ticks[8] == 8);
    AT(strcmp(axis->calendar_readings.labels[0], "29") == 0);
    AT(strcmp(axis->calendar_readings.offset, "2024-Mar") == 0);
    bool offset_found = false;
    for (uint32_t i = 0; i < axis->text_count; i++)
        if (strcmp(axis->text_labels[i], "2024-Mar") == 0)
        {
            offset_found = true;
            AT(!axis->text_tick_valid[i]);
        }
    AT(offset_found && axis->measure_valid && axis->measure_label_px > 0);
    DvzAxisLabelPlan plan = {0};
    AT(_axis_label_plan(axis, axis->ticks, axis->tick_count, 0, 8, &plan));
    AT(plan.has_offset_label && strcmp(plan.offset_label, "2024-Mar") == 0);
    DvzCalendarReadings before = {0}, after = {0};
    status = dvz_axis_calendar_readings(axis, &before);
    AT(status == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, 35) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    status = dvz_axis_calendar_readings(axis, &after);
    AT(status == DVZ_OK && after.selected_interval != before.selected_interval);
    AT(after.positions[after.count - 1] > before.positions[before.count - 1]);
    AT(after.revision == before.revision);
    AT(dvz_figure_resize(figure, 1300, 800) == DVZ_OK);
    figure->user_scale = 2;
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_valid && axis->text_count > 0);
    /* A real controller pan is read from the visible primary range, never initial ticks. */
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    dvz_panzoom_zoom(pz, (vec2){2, 2});
    dvz_panzoom_pan(pz, (vec2){.5f, 0});
    status = dvz_axis_calendar_readings(axis, &before);
    AT(status == DVZ_OK);
    double a = 0, b = 0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &a, &b));
    DvzCalendarResolverInput oracle = axis->calendar_input;
    oracle.view_limits[0] = a + oracle.coordinate_origin;
    oracle.view_limits[1] = b + oracle.coordinate_origin;
    DvzCalendarReadings expected = {0};
    status = dvz_calendar_resolve(&axis->calendar_spec, &oracle, &expected);
    AT(status == DVZ_OK && before.count == expected.count);
    AT(memcmp(before.positions, expected.positions, before.count * sizeof(double)) == 0);
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_readings.count == before.count);
    /* Clearing is idempotent and restores numeric tick authority. */
    AT(dvz_axis_set_calendar(axis, NULL, NULL) == DVZ_OK);
    AT(dvz_axis_set_calendar(axis, NULL, NULL) == DVZ_OK);
    status = dvz_axis_calendar_readings(axis, &after);
    AT(status == DVZ_CALENDAR_UNSUPPORTED);
    _scene_prepare_axis_visuals(figure);
    AT(!axis->calendar_enabled && axis->tick_count > 0);
    dvz_scene_destroy(scene);
    return 0;
}
static int test_axis_calendar_transaction(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, 8) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    spec.formatter = DVZ_CALENDAR_CONCISE_DATE;
    DvzCalendarResolverInput input = _request();
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    /* Whole-axis snapshot proves rejected installs do not mutate layout, labels or revisions. */
    DvzAxis old = *axis;
    input.revision++;
    spec.max_ticks = 2;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_CALENDAR_OVERFLOW);
    AT(memcmp(axis, &old, sizeof(old)) == 0);
    spec = dvz_calendar_tick_spec();
    input.revision = 41;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_CALENDAR_INVALID);
    AT(memcmp(axis, &old, sizeof(old)) == 0);
    input.revision = 42;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_CALENDAR_INVALID);
    AT(memcmp(axis, &old, sizeof(old)) == 0);
    double tick = 1;
    DvzAxisTicks ticks = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks)};
    ticks.count = 1;
    ticks.values = &tick;
    AT(dvz_axis_set_ticks(axis, &ticks) != DVZ_OK);
    AT(dvz_axis_set_minor_ticks(axis, &ticks) == DVZ_CALENDAR_UNSUPPORTED);
    AT(memcmp(axis, &old, sizeof(old)) == 0);
    /* Successful replacement updates both labels and offset atomically. */
    input.revision = 43;
    spec.show_offset = 0;
    spec.formatter = DVZ_CALENDAR_CONCISE_DATE;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_valid && axis->calendar_readings.offset[0] == 0);
    /* Unsupported later view hides all guides/text, and getter never returns stale data. */
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, .1 / 86400) == DVZ_OK);
    DvzCalendarReadings out = {0}, unchanged = out;
    AT(dvz_axis_calendar_readings(axis, &out) == DVZ_CALENDAR_UNSUPPORTED);
    AT(memcmp(&out, &unchanged, sizeof(out)) == 0);
    _scene_prepare_axis_visuals(figure);
    AT(!axis->calendar_valid && axis->tick_count == 0 && axis->text_count == 0);
    /* Recovery uses the same owned authority and source revision. */
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, 8) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_valid && axis->calendar_readings.revision == 43);
    for (int i = 0; i < 8; i++)
    {
        input.revision++;
        AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
        _scene_prepare_axis_visuals(figure);
    }
    /* Retained installs allocate nothing; guide allocation failure hides the old text. */
    const DvzAllocator* saved_allocator = dvz_get_allocator();
    DvzAllocator rejecting = *saved_allocator;
    rejecting.calloc_fn = _calendar_reject_calloc;
    input.revision++;
    dvz_set_allocator(&rejecting);
    DvzResult allocation_free_install = dvz_axis_set_calendar(axis, &spec, &input);
    _axis_update_visual(axis);
    dvz_set_allocator(saved_allocator);
    AT(allocation_free_install == DVZ_OK && axis->text_count == 0);
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_valid && axis->text_count > 0);
    dvz_scene_destroy(scene);
    return 0;
}
static int test_axis_calendar_linked_reversed(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 1000, 800, 0);
    DvzPanel* panels[2] = {
        dvz_panel(figure, &(DvzPanelDesc){0, 0, .5f, 1}),
        dvz_panel(figure, &(DvzPanelDesc){.5f, 0, .5f, 1})};
    DvzController* controllers[2] = {dvz_panzoom(scene, NULL), dvz_panzoom(scene, NULL)};
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    spec.formatter = DVZ_CALENDAR_CONCISE_DATE;
    DvzCalendarResolverInput input = _request();
    for (int i = 0; i < 2; i++)
    {
        AT(dvz_panel_set_domain(panels[i], DVZ_DIM_X, 8, 0) == DVZ_OK);
        AT(dvz_panel_set_domain(panels[i], DVZ_DIM_Y, 8, 0) == DVZ_OK);
        AT(dvz_panel_bind_controller(panels[i], controllers[i], DVZ_DIM_MASK_XY) == DVZ_OK);
        AT(dvz_axis_set_calendar(dvz_panel_axis(panels[i], DVZ_DIM_X), &spec, &input) == DVZ_OK);
        AT(dvz_axis_set_calendar(dvz_panel_axis(panels[i], DVZ_DIM_Y), &spec, &input) == DVZ_OK);
    }
    DvzControllerLink* link = dvz_controller_link(
        scene, controllers[0], controllers[1], DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM,
        DVZ_CONTROLLER_LINK_ONE_WAY);
    AT(link != NULL);
    _scene_prepare_axis_visuals(figure);
    DvzAxis* axis = dvz_panel_axis(panels[0], DVZ_DIM_X);
    AT(axis->calendar_valid && strcmp(axis->calendar_readings.offset, "2024-Feb") == 0);
    AT(axis->ticks[0] < axis->ticks[axis->tick_count - 1]);
    DvzPanzoom* pz = dvz_controller_panzoom(controllers[0]);
    dvz_panzoom_zoom(pz, (vec2){2, 2});
    dvz_panzoom_pan(pz, (vec2){.4f, .3f});
    _dvz_scene_controller_links_propagate(scene);
    _scene_prepare_axis_visuals(figure);
    for (int dim = 0; dim < 2; dim++)
    {
        DvzCalendarReadings a = {0}, b = {0};
        AT(dvz_axis_calendar_readings(dvz_panel_axis(panels[0], (DvzDim)dim), &a) == DVZ_OK);
        AT(dvz_axis_calendar_readings(dvz_panel_axis(panels[1], (DvzDim)dim), &b) == DVZ_OK);
        AT(a.count == b.count && memcmp(a.positions, b.positions, a.count * sizeof(double)) == 0);
        AT(strcmp(a.offset, b.offset) == 0);
    }
    DvzAxisScaleDesc log_scale = dvz_axis_scale_desc();
    log_scale.kind = DVZ_AXIS_SCALE_LOG;
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, 1, 8) == DVZ_OK);
    AT(dvz_panel_set_scale(panels[0], DVZ_DIM_Y, &log_scale) == DVZ_OK);
    DvzAxis* y = dvz_panel_axis(panels[0], DVZ_DIM_Y);
    DvzCalendarReadings out = {0};
    AT(dvz_axis_calendar_readings(y, &out) == DVZ_CALENDAR_UNSUPPORTED);
    _scene_prepare_axis_visuals(figure);
    AT(!y->calendar_valid && y->text_count == 0 && y->tick_count == 0);
    AT(dvz_axis_set_calendar(y, NULL, NULL) == DVZ_OK);
    AT(dvz_axis_set_calendar(y, &spec, &input) == DVZ_CALENDAR_UNSUPPORTED);
    dvz_scene_destroy(scene);
    return 0;
}

static int test_axis_calendar_source_hit(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, 8. / 86400) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    strcpy(spec.format, "%H:%M:%S");
    DvzCalendarResolverInput input = _request();
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_valid && axis->calendar_readings.count == 9);
    double source = axis->calendar_readings.positions[3];
    AT(source > 19782 && source < 19783);
    DvzPanelFrameSnapshot* frame = dvz_panel_resolve_frame(panel);
    AT(frame != NULL);
    bool found = false;
    for (uint32_t i = 0; i < dvz_panel_frame_guide_count(frame); i++)
    {
        DvzGuideLayout guide = {0};
        AT(dvz_panel_frame_guide_layout(frame, i, &guide));
        if (strcmp(guide.label, "00:00:03") != 0)
            continue;
        AT(guide.has_data_value && guide.data_value == source);
        DvzGuideHit hit = {0};
        AT(dvz_panel_frame_guide_hit(
            frame, guide.box_px.x + .5f * guide.box_px.width,
            guide.box_px.y + .5f * guide.box_px.height, &hit));
        AT(hit.has_data_value && hit.data_value == source);
        AT(hit.data_value != axis->ticks[3]);
        found = true;
    }
    AT(found);
    dvz_panel_frame_unref(frame);
    dvz_scene_destroy(scene);
    return 0;
}

static int test_axis_calendar_minor_state_transition(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -.5, 14.5) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    const double values[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    DvzAxisTicks majors = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 15, .values = values};
    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    policy.minor_locator = DVZ_AXIS_MINOR_LOCATOR_AUTO;
    policy.minor_ndivs = 10;
    AT(dvz_axis_set_ticks(axis, &majors) == DVZ_OK);
    AT(dvz_axis_set_tick_policy(axis, &policy) == DVZ_OK);
    DvzAxisMinorTickState state = {.struct_size = sizeof(state)};
    AT(dvz_axis_minor_tick_state(axis, &state) == DVZ_OK);
    AT(state.status == DVZ_AXIS_MINOR_STATUS_OVERFLOW && state.requested > state.capacity);
    AT(axis->minor_overflow_logged);
    AT(dvz_axis_clear_ticks(axis) == DVZ_OK);
    DvzAxis before = *axis;
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    DvzCalendarResolverInput input = _request();
    spec.max_ticks = 2;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_CALENDAR_OVERFLOW);
    AT(memcmp(axis, &before, sizeof(before)) == 0);
    spec.max_ticks = 64;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    AT(dvz_axis_minor_tick_state(axis, &state) == DVZ_OK);
    AT(state.resolved && state.status == DVZ_AXIS_MINOR_STATUS_OK);
    AT(state.count == 0 && state.requested == 0 && !axis->minor_overflow_logged);
    before = *axis;
    DvzAxisTicks invalid = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 1};
    invalid.struct_size = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_minor_ticks(axis, &invalid) == DVZ_ERROR);
    AT(memcmp(axis, &before, sizeof(before)) == 0);
    invalid.struct_size = sizeof(invalid);
    invalid.flags = UINT32_MAX;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_minor_ticks(axis, &invalid) == DVZ_ERROR);
    AT(memcmp(axis, &before, sizeof(before)) == 0);
    invalid.flags = 0;
    invalid.values = values;
    AT(dvz_axis_set_minor_ticks(axis, &invalid) == DVZ_CALENDAR_UNSUPPORTED);
    AT(memcmp(axis, &before, sizeof(before)) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, .1 / 86400) == DVZ_OK);
    AT(dvz_axis_minor_tick_state(axis, &state) == DVZ_OK);
    AT(!axis->calendar_valid && state.status == DVZ_AXIS_MINOR_STATUS_OK);
    AT(state.count == 0 && state.requested == 0 && !axis->minor_overflow_logged);
    AT(dvz_axis_set_calendar(axis, NULL, NULL) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -.5, 14.5) == DVZ_OK);
    AT(dvz_axis_set_ticks(axis, &majors) == DVZ_OK);
    AT(dvz_axis_minor_tick_state(axis, &state) == DVZ_OK);
    AT(state.status == DVZ_AXIS_MINOR_STATUS_OVERFLOW && state.requested > state.capacity);
    AT(axis->minor_overflow_logged);
    AT(dvz_axis_clear_ticks(axis) == DVZ_OK);
    input.revision = 41;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    AT(dvz_axis_minor_tick_state(axis, &state) == DVZ_OK);
    AT(state.status == DVZ_AXIS_MINOR_STATUS_OK && state.requested == 0 && state.count == 0);
    AT(!axis->minor_overflow_logged && axis->calendar_readings.revision == 41);
    dvz_scene_destroy(scene);
    return 0;
}

static int test_axis_calendar_auto_date(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 1000, 800, 0);
    DvzPanel* panels[] = {
        dvz_panel(figure, &(DvzPanelDesc){0, 0, .5f, 1}),
        dvz_panel(figure, &(DvzPanelDesc){.5f, 0, .5f, 1})};
    DvzController* controllers[] = {dvz_panzoom(scene, NULL), dvz_panzoom(scene, NULL)};
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    spec.formatter = DVZ_CALENDAR_AUTO_DATE;
    strcpy(spec.epoch, "2024-01-01T00:00:00");
    spec.format[0] = 0;
    spec.show_offset = 0;
    const char* names[] = {"YEAR", "MONTH", "DAY", "HOUR", "MINUTE", "SECOND"};
    for (int i = 0; i < 6; i++)
        strcpy(spec.formats[i], names[i]);
    DvzCalendarResolverInput input = {
        .data_limits = {59, 69},
        .view_limits = {59, 69},
        .pixel_extent = 800,
        .dpi = 100,
        .revision = 42,
        .coordinate_origin = 59};
    for (int p = 0; p < 2; p++)
    {
        AT(dvz_panel_bind_controller(panels[p], controllers[p], DVZ_DIM_MASK_XY) == DVZ_OK);
        for (int dim = 0; dim < 2; dim++)
        {
            AT(dvz_panel_set_domain(panels[p], (DvzDim)dim, 0, 10) == DVZ_OK);
            AT(dvz_axis_set_calendar(dvz_panel_axis(panels[p], (DvzDim)dim), &spec, &input) ==
               DVZ_OK);
        }
    }
    DvzControllerLink* link = dvz_controller_link(
        scene, controllers[0], controllers[1], DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM,
        DVZ_CONTROLLER_LINK_ONE_WAY);
    AT(link != NULL);
    _scene_prepare_axis_visuals(figure);
    DvzAxis* axis = dvz_panel_axis(panels[0], DVZ_DIM_X);
    AT(axis->calendar_readings.selected_frequency == 3 &&
       strcmp(axis->calendar_readings.labels[0], "DAY") == 0);
    DvzPanzoom* pz = dvz_controller_panzoom(controllers[0]);
    dvz_panzoom_zoom(pz, (vec2){20, 20});
    dvz_panzoom_pan(pz, (vec2){.2f, .3f});
    _dvz_scene_controller_links_propagate(scene);
    AT(dvz_figure_resize(figure, 1200, 900) == DVZ_OK);
    figure->user_scale = 2;
    _scene_prepare_axis_visuals(figure);
    for (int p = 0; p < 2; p++)
        for (int dim = 0; dim < 2; dim++)
        {
            DvzCalendarReadings readings = {0};
            AT(dvz_axis_calendar_readings(dvz_panel_axis(panels[p], (DvzDim)dim), &readings) ==
               DVZ_OK);
            AT(readings.selected_frequency == 4 && readings.revision == 42 &&
               readings.coordinate_origin == 59);
            AT(strcmp(readings.epoch, "2024-01-01T00:00:00") == 0 && readings.offset[0] == 0);
            for (uint32_t i = 0; i < readings.count; i++)
                AT(strcmp(readings.labels[i], "HOUR") == 0);
        }
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, 10, 0) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->calendar_valid && axis->calendar_readings.selected_frequency == 4);
    DvzAxis previous = *axis;
    input.revision = 43;
    strcpy(spec.formats[0], "%Q");
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_CALENDAR_UNSUPPORTED);
    AT(memcmp(axis, &previous, sizeof(previous)) == 0);
    strcpy(spec.formats[0], "YEAR");
    spec.max_ticks = 2;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_CALENDAR_OVERFLOW);
    AT(memcmp(axis, &previous, sizeof(previous)) == 0);
    spec.max_ticks = 64;
    spec.formatter = (DvzCalendarFormatter)3;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_CALENDAR_INVALID);
    AT(memcmp(axis, &previous, sizeof(previous)) == 0);
    dvz_scene_destroy(scene);
    return 0;
}

int test_scene_axis_calendar(TstSuite* suite)
{
    const char* tags = "scene";
    TST_MODULE(suite, "scene");
    TST_GROUP("calendar-guide");
    TST_CASE(test_axis_calendar_retained);
    TST_CASE(test_axis_calendar_transaction);
    TST_CASE(test_axis_calendar_linked_reversed);
    TST_CASE(test_axis_calendar_source_hit);
    TST_CASE(test_axis_calendar_minor_state_transition);
    TST_CASE(test_axis_calendar_auto_date);
    return 0;
}
