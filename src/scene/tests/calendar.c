/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */
#include "datoviz/scene/calendar.h"
#include <string.h>
#ifdef DVZ_CALENDAR_STANDALONE_TEST
#include <assert.h>
#define CHECK(x) assert(x)
#else
#include "testing.h"
#define CHECK(x) AT(x)
#endif

/* This CPU-only test is also compiled unchanged as a standalone WASM program. */
static int _calendar_checks(void)
{
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    DvzCalendarResolverInput input = {
        .data_limits = {19782, 19790},
        .view_limits = {19782, 19790},
        .pixel_extent = 960,
        .dpi = 100,
        .revision = 42,
        .coordinate_origin = 19782};
    DvzCalendarReadings out = {0}, previous = {0};
    DvzResult status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK);
    CHECK(out.count == 9 && out.positions[0] == 19782 && out.positions[8] == 19790);
    CHECK(strcmp(out.labels[0], "2024-02-29") == 0);
    CHECK(out.revision == 42 && out.coordinate_origin == 19782);
    CHECK(strcmp(out.epoch, spec.epoch) == 0);
    spec.formatter = DVZ_CALENDAR_CONCISE_DATE;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && strcmp(out.offset, "2024-Mar") == 0);
    CHECK(strcmp(out.labels[1], "Mar") == 0);
    input.view_limits[0] = 19790;
    input.view_limits[1] = 19782;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && strcmp(out.offset, "2024-Feb") == 0);
    previous = out;
    spec.max_ticks = 2;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_OVERFLOW && memcmp(&out, &previous, sizeof(out)) == 0);
    spec.max_ticks = 64;
    strcpy(spec.format, "%Q");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    strcpy(spec.format, "%Y");
    memset(spec.formats[0], 'x', sizeof(spec.formats[0]));
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED);
    spec = dvz_calendar_tick_spec();
    input.view_limits[0] = 0;
    input.view_limits[1] = .1 / 86400;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    spec.interval_multiples = 0;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED);
    spec = dvz_calendar_tick_spec();
    strcpy(spec.epoch, "0000-12-31T00:00:00");
    input.view_limits[0] = 2;
    input.view_limits[1] = 2 + 8. / 86400;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && out.count == 9 && out.positions[3] == 2.0000347222222223);
    spec = dvz_calendar_tick_spec();
    strcpy(spec.epoch, "2024-01-01T00:00:00");
    input.view_limits[0] = 0;
    input.view_limits[1] = 8. / 86400;
    memset(spec.format, 'x', 126);
    spec.format[126] = '%';
    spec.format[127] = 0;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED);
    strcpy(spec.format, "%B%B%B%B%B%B%B%B%B%B%B%B%B%B%B%B");
    input.view_limits[0] = 244;
    input.view_limits[1] = 252;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_OVERFLOW);
    /* Schema failures and unavailable configurations preserve an existing frame. */
    previous = out;
    spec = dvz_calendar_tick_spec();
    input.view_limits[0] = 0;
    input.view_limits[1] = 8. / 86400;
    spec.interval_counts[0] = 65;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_INVALID && memcmp(&out, &previous, sizeof(out)) == 0);
    spec = dvz_calendar_tick_spec();
    spec.format[0] = (char)0xed;
    spec.format[1] = (char)0xa0;
    spec.format[2] = (char)0x80;
    spec.format[3] = 0;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    spec = dvz_calendar_tick_spec();
    strcpy(spec.epoch, "2024-02-30T00:00:00");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_INVALID);
    spec = dvz_calendar_tick_spec();
    input.dpi = NAN;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_INVALID);
    input.dpi = 100;
    input.revision = UINT64_MAX;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_INVALID);
    status = dvz_calendar_resolve(NULL, &input, &out);
    CHECK(status == DVZ_CALENDAR_INVALID);
    status = dvz_calendar_tick_spec_default(NULL);
    CHECK(status == DVZ_CALENDAR_INVALID);
    return 0;
}
#ifdef DVZ_CALENDAR_STANDALONE_TEST
int main(void) { return _calendar_checks(); }
#else
static int test_calendar_resolver(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    return _calendar_checks();
}
int test_scene_calendar(TstSuite* suite)
{
    const char* tags = "scene";
    TST_MODULE(suite, "scene");
    TST_GROUP("calendar");
    TST_CASE(test_calendar_resolver);
    return 0;
}
#endif
