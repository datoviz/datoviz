/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */
#pragma once
#include "datoviz/common/macros.h"
#include "datoviz/common/types.h"
EXTERN_C_ON
#define DVZ_CALENDAR_ALGORITHM "matplotlib-3.11.2"
#define DVZ_CALENDAR_MAX_TICKS 64
#define DVZ_CALENDAR_TEXT_SIZE 128
/* Recoverable resolver failures, with output left byte-for-byte unchanged. */
#define DVZ_CALENDAR_INVALID     ((DvzResult) - 2)
#define DVZ_CALENDAR_UNSUPPORTED ((DvzResult) - 3)
#define DVZ_CALENDAR_OVERFLOW    ((DvzResult) - 4)
typedef enum DvzCalendarFormatter
{
    DVZ_CALENDAR_DATE_FORMAT = 0,
    DVZ_CALENDAR_CONCISE_DATE = 1,
    DVZ_CALENDAR_AUTO_DATE = 2,
} DvzCalendarFormatter;
/* UTC proleptic Gregorian float64 days; detached C locale tables only.
 * Frequency slots are YEARLY=0, MONTHLY=1, DAILY=3, HOURLY=4,
 * MINUTELY=5, SECONDLY=6, MICROSECONDLY=7, in that order. */
typedef struct DvzCalendarTickSpec
{
    char epoch[20];
    uint32_t minticks, max_ticks, interval_multiples;
    uint32_t maxticks[7], interval_counts[7], intervals[7][64];
    DvzCalendarFormatter formatter;
    uint32_t show_offset;
    /* AUTO_DATE uses formats as final literals for selected YEAR/MONTH/DAY/HOUR/MINUTE/SECOND
     * frequencies (codes 0/1/3/4/5/6). It ignores concise zero rules and always emits no offset.
     * Every literal and expanded label is bounded to 127 UTF-8 bytes plus NUL. */
    char format[128], formats[6][128], zero_formats[6][128], offset_formats[6][128];
} DvzCalendarTickSpec;
typedef struct DvzCalendarResolverInput
{
    double data_limits[2], view_limits[2], pixel_extent, dpi;
    uint64_t revision;
    /* Metadata only: positions always retain the original epoch and units. */
    double coordinate_origin;
} DvzCalendarResolverInput;
typedef struct DvzCalendarReadings
{
    uint32_t count;
    double positions[64];
    char labels[64][128], offset[128];
    uint64_t revision;
    char epoch[20];
    double coordinate_origin;
    uint32_t selected_frequency, selected_interval;
} DvzCalendarReadings;
/**
 * Create a calendar tick descriptor with UTC dates and C locale labels.
 *
 * @return the default descriptor by value
 */
DVZ_EXPORT DvzCalendarTickSpec dvz_calendar_tick_spec(void);
/**
 * Write the defaults for callers that cannot receive a struct by value.
 *
 * @param spec destination for the default descriptor
 * @return DVZ_OK on success or DVZ_CALENDAR_INVALID if spec is NULL
 */
DVZ_EXPORT DvzResult dvz_calendar_tick_spec_default(DvzCalendarTickSpec* spec);
/** Resolve an immutable request into original epoch-day positions and UTF-8 labels.
 *
 * Supports seconds through years. Microsecond locators and non-multiple alignment
 * return DVZ_CALENDAR_UNSUPPORTED. Invalid requests return DVZ_CALENDAR_INVALID;
 * output count, text, or iteration bounds return DVZ_CALENDAR_OVERFLOW. On any
 * failure readings remains unchanged. No allocation, callbacks, timezone state,
 * platform date functions, locale changes, or renderer mutation occur.
 *
 * @param spec tick intervals and label formats
 * @param input data and view limits, display geometry and revision
 * @param readings destination for tick positions, labels and offset
 * @return DVZ_OK on success or the calendar error described above
 */
DVZ_EXPORT DvzResult dvz_calendar_resolve(
    const DvzCalendarTickSpec* spec, const DvzCalendarResolverInput* input,
    DvzCalendarReadings* readings);
EXTERN_C_OFF
