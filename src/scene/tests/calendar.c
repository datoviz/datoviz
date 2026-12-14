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
static int _calendar_auto_checks(void)
{
    CHECK(sizeof(DvzCalendarTickSpec) == 4320);
    CHECK(sizeof(DvzCalendarResolverInput) == 64);
    CHECK(sizeof(DvzCalendarReadings) == 8888);
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    spec.formatter = DVZ_CALENDAR_AUTO_DATE;
    spec.format[0] = 0;
    const char* sentinels[] = {"YEAR", "MONTH", "DAY", "HOUR", "MINUTE", "SECOND"};
    const int frequencies[] = {0, 1, 3, 4, 5, 6};
    const double spans[] = {40. * 365, 730, 37, 1.5, 60. / 1440, 60. / 86400};
    for (int j = 0; j < 6; j++)
    {
        strcpy(spec.formats[j], sentinels[j]);
        strcpy(spec.zero_formats[j], "WRONG-ZERO");
        strcpy(spec.offset_formats[j], "WRONG-OFFSET");
    }
    DvzCalendarResolverInput input = {
        .data_limits = {0, 10},
        .view_limits = {0, 10},
        .pixel_extent = 960,
        .dpi = 100,
        .revision = 42};
    DvzCalendarReadings out = {0};
    for (int slot = 0; slot < 6; slot++)
    {
        input.view_limits[1] = spans[slot];
        DvzResult status = dvz_calendar_resolve(&spec, &input, &out);
        CHECK(
            status == DVZ_OK && out.count > 0 &&
            out.selected_frequency == (uint32_t)frequencies[slot]);
        CHECK(out.offset[0] == 0 && out.revision == 42);
        for (uint32_t i = 0; i < out.count; i++)
            CHECK(strcmp(out.labels[i], sentinels[slot]) == 0);
    }
    input.view_limits[0] = 0;
    input.view_limits[1] = 10;
    memset(spec.formats[2], 'x', 127);
    spec.formats[2][127] = 0;
    DvzResult status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && strlen(out.labels[0]) == 127);
    for (int i = 0; i < 63; i++)
    {
        spec.formats[2][2 * i] = (char)0xc3;
        spec.formats[2][2 * i + 1] = (char)0xa9;
    }
    spec.formats[2][126] = 'z';
    spec.formats[2][127] = 0;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && strlen(out.labels[0]) == 127);
    DvzCalendarReadings previous = out;
    memset(spec.formats[2], 'x', 128);
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    for (int i = 0; i < 64; i++)
    {
        spec.formats[2][2 * i] = (char)0xc3;
        spec.formats[2][2 * i + 1] = (char)0xa9;
    }
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    memset(spec.formats[2], 0, 128);
    spec.formats[2][0] = (char)0xc3;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    strcpy(spec.formats[2], "%f%f%f%f%f%f%f%f%f%f%f%f%f%f%f%f%f%f%f%f%f");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && strlen(out.labels[0]) == 126 && out.labels[0][125] == '0');
    previous = out;
    strcat(spec.formats[2], "%f");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_OVERFLOW && memcmp(&out, &previous, sizeof(out)) == 0);
    input.view_limits[0] = 243;
    input.view_limits[1] = 253;
    strcpy(spec.formats[2], "%B%B%B%B%B%B%B%B%B%B%B%B%B%B");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && strlen(out.labels[0]) == 126);
    strcat(spec.formats[2], "x");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_OK && strlen(out.labels[0]) == 127);
    previous = out;
    strcat(spec.formats[2], "x");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_OVERFLOW && memcmp(&out, &previous, sizeof(out)) == 0);
    strcpy(spec.formats[2], "%B%B%B%B%B%B%B%B%B%B%B%B%B%B%B");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_OVERFLOW && memcmp(&out, &previous, sizeof(out)) == 0);
    strcpy(spec.formats[2], "DAY");
    strcpy(spec.zero_formats[0], "%Q");
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    strcpy(spec.zero_formats[0], "valid");
    spec.formatter = (DvzCalendarFormatter)3;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_INVALID && memcmp(&out, &previous, sizeof(out)) == 0);
    spec.formatter = DVZ_CALENDAR_AUTO_DATE;
    spec.max_ticks = 2;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_OVERFLOW && memcmp(&out, &previous, sizeof(out)) == 0);
    spec.max_ticks = 64;
    input.view_limits[0] = 0;
    input.view_limits[1] = .1 / 86400;
    status = dvz_calendar_resolve(&spec, &input, &out);
    CHECK(status == DVZ_CALENDAR_UNSUPPORTED && memcmp(&out, &previous, sizeof(out)) == 0);
    return 0;
}

#ifdef DVZ_CALENDAR_STANDALONE_TEST
int main(void)
{
    int result = _calendar_checks();
    return result ? result : _calendar_auto_checks();
}
#else
static int test_calendar_resolver(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    return _calendar_checks();
}
static int test_calendar_auto(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    return _calendar_auto_checks();
}
int test_scene_calendar(TstSuite* suite)
{
    const char* tags = "scene";
    TST_MODULE(suite, "scene");
    TST_GROUP("calendar");
    TST_CASE(test_calendar_resolver);
    TST_CASE(test_calendar_auto);
    return 0;
}
#endif
