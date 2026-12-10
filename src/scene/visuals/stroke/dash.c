/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Stroke dash patterns: validation and normalization                                           */
/*************************************************************************************************/

/*
 * One normalization shared by path visuals and axis guides. The resolved pattern is even, at
 * most DVZ_STROKE_DASH_MAX_ENTRIES entries, in logical pixels, with the offset reduced to
 * [0, period). Dash coverage itself is evaluated on the GPU (path_dash.glsl / path_dash.wgsl);
 * nothing here splits geometry.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the solid dash descriptor.
 *
 * @return a dash descriptor with no entries and butt dash caps
 */
DvzStrokeDash dvz_stroke_dash(void)
{
    DvzStrokeDash dash;
    memset(&dash, 0, sizeof(dash));
    dash.cap = DVZ_SEGMENT_CAP_BUTT;
    return dash;
}



/**
 * Validate and normalize one public dash descriptor.
 *
 * @param dash the public descriptor, NULL for solid
 * @param who caller name for diagnostics
 * @param out resolved pattern; unchanged on failure
 * @return whether the descriptor is valid
 */
bool _stroke_dash_resolve(const DvzStrokeDash* dash, const char* who, DvzStrokeDashResolved* out)
{
    ANN(out);
    DvzStrokeDashResolved resolved;
    memset(&resolved, 0, sizeof(resolved));
    resolved.cap = DVZ_SEGMENT_CAP_BUTT;
    if (dash == NULL || dash->count == 0)
    {
        if (dash != NULL && !_stroke_cap_valid(dash->cap))
        {
            log_error("%s: invalid dash cap %d", who, (int)dash->cap);
            return false;
        }
        if (dash != NULL)
            resolved.cap = dash->cap;
        *out = resolved;
        return true;
    }
    const uint32_t count = dash->count;
    const uint32_t stored = (count % 2u) == 1u ? 2u * count : count;
    if (count > DVZ_STROKE_DASH_MAX_ENTRIES || stored > DVZ_STROKE_DASH_MAX_ENTRIES)
    {
        log_error(
            "%s: dash pattern has %u entries (%u after odd repetition), the maximum is %u", who,
            count, stored, (uint32_t)DVZ_STROKE_DASH_MAX_ENTRIES);
        return false;
    }
    if (!_stroke_cap_valid(dash->cap))
    {
        log_error("%s: invalid dash cap %d", who, (int)dash->cap);
        return false;
    }
    double period = 0.0;
    for (uint32_t i = 0; i < count; i++)
    {
        const float v = dash->pattern_px[i];
        if (!isfinite(v) || v < 0.0f)
        {
            log_error("%s: dash entry %u must be finite and nonnegative", who, i);
            return false;
        }
        period += (double)v;
    }
    if (stored != count)
        period *= 2.0;
    if (!(period > 0.0) || !isfinite(period) || period > 1e30)
    {
        log_error("%s: dash period must be positive; use count 0 for a solid stroke", who);
        return false;
    }
    if (!isfinite(dash->offset_px))
    {
        log_error("%s: dash offset must be finite", who);
        return false;
    }
    for (uint32_t i = 0; i < stored; i++)
        resolved.pattern[i] = dash->pattern_px[i % count];
    resolved.count = stored;
    resolved.period = (float)period;
    double offset = fmod((double)dash->offset_px, period);
    if (offset < 0.0)
        offset += period;
    if (offset >= period)
        offset = 0.0;
    resolved.offset = (float)offset;
    resolved.cap = dash->cap;
    *out = resolved;
    return true;
}



/**
 * Return whether two resolved patterns draw the same dashes.
 *
 * @param a first pattern
 * @param b second pattern
 * @return whether every field is equal
 */
bool _stroke_dash_equal(const DvzStrokeDashResolved* a, const DvzStrokeDashResolved* b)
{
    ANN(a);
    ANN(b);
    if (a->count != b->count || a->cap != b->cap)
        return false;
    if (a->count == 0)
        return true;
    return a->period == b->period && a->offset == b->offset &&
           memcmp(a->pattern, b->pattern, a->count * sizeof(float)) == 0;
}



/**
 * Store one resolved pattern into the path material payload.
 *
 * Row 0 holds the even entry count, the period, the offset and the dash cap; rows 1-4 hold the
 * entries. Period, offset and entries are logical pixels here; the path lowering declares them
 * as logical-pixel fields so uploads scale them to physical pixels like stroke widths.
 *
 * @param dash the resolved pattern
 * @param out the material payload
 */
void _stroke_dash_material(const DvzStrokeDashResolved* dash, DvzSceneMaterialParams* out)
{
    ANN(dash);
    ANN(out);
    memset(out->path_dash, 0, sizeof(out->path_dash));
    out->path_dash[0][0] = (float)dash->count;
    out->path_dash[0][1] = dash->count > 0 ? dash->period : 0.0f;
    out->path_dash[0][2] = dash->count > 0 ? dash->offset : 0.0f;
    out->path_dash[0][3] = (float)dash->cap;
    for (uint32_t i = 0; i < dash->count && i < DVZ_STROKE_DASH_MAX_ENTRIES; i++)
        out->path_dash[1 + i / 4][i % 4] = dash->pattern[i];
}
