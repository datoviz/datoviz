/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path AUTO line mode: pure profile validation and decision                                   */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>
#include <stddef.h>

#include "auto_core.h"



/*************************************************************************************************/
/*  Internal functions                                                                           */
/*************************************************************************************************/

/**
 * Return whether a double is finite and non-negative.
 *
 * @param v the value
 * @return whether v is in [0, +inf)
 */
static bool _auto_cost_ok(double v) { return isfinite(v) && v >= 0.0; }



/**
 * Multiply two counts, reporting overflow.
 *
 * @param a first factor
 * @param b second factor
 * @param out product, unchanged on overflow
 * @return whether the product overflows
 */
static bool _auto_mul_overflows(uint64_t a, uint64_t b, uint64_t* out)
{
    if (a != 0 && b > UINT64_MAX / a)
        return true;
    *out = a * b;
    return false;
}



/**
 * Convert a predicted cost to whole nanoseconds for a status detail, saturating.
 *
 * @param v a finite non-negative cost
 * @return the rounded value
 */
static uint64_t _auto_ns(double v)
{
    if (!(v > 0.0))
        return 0;
    // 2^64: the largest double below it plus one half rounds back to that double.
    if (!(v < 18446744073709551616.0))
        return UINT64_MAX;
    return (uint64_t)(v + 0.5);
}



/**
 * Return a STROKED decision with a reason and details.
 *
 * @param reason the reason
 * @param d0 first detail
 * @param d1 second detail
 * @return the decision
 */
static DvzPathAutoDecision _auto_stroked(DvzPathLineReason reason, uint64_t d0, uint64_t d1)
{
    DvzPathAutoDecision d = {0};
    d.effective = DVZ_PATH_LINE_STROKED;
    d.reason = reason;
    d.detail[0] = d0;
    d.detail[1] = d1;
    return d;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether an execution key names a known executor and a regime of that executor.
 *
 * @param key the key, may be NULL
 * @return whether the key can match a profile row
 */
bool _path_exec_key_known(const DvzSceneExecKey* key)
{
    if (key == NULL)
        return false;
    switch (key->executor)
    {
    case DVZ_SCENE_EXECUTOR_VKLITE:
        return (key->regime == DVZ_SCENE_EXEC_REGIME_NATIVE_OWNED ||
                key->regime == DVZ_SCENE_EXEC_REGIME_NATIVE_BORROWED) &&
               (key->validation == 1 || key->validation == 2) &&
               key->memory_layout != 0 && key->device_settings != 0;
    case DVZ_SCENE_EXECUTOR_WEBGPU:
        return key->regime == DVZ_SCENE_EXEC_REGIME_WEBGPU_RETIRE ||
               key->regime == DVZ_SCENE_EXEC_REGIME_WEBGPU_NO_RETIRE;
    default:
        return false;
    }
}



/**
 * Return whether two execution keys name the same scope, field by field.
 *
 * @param a first key
 * @param b second key
 * @return whether every field is equal
 */
bool _path_exec_key_equal(const DvzSceneExecKey* a, const DvzSceneExecKey* b)
{
    if (a == NULL || b == NULL)
        return false;
    return a->executor == b->executor && a->regime == b->regime &&
           a->vendor_id == b->vendor_id && a->device_id == b->device_id &&
           a->driver_version == b->driver_version && a->api_version == b->api_version &&
           a->validation == b->validation && a->memory_layout == b->memory_layout &&
           a->device_settings == b->device_settings;
}



/**
 * Validate finite positive canonical Scene raster extents, independent of categorical setup.
 *
 * @param render actual per-draw extent extrema, or profile bounds
 * @return whether every extent and ordering is supported
 */
bool _path_auto_render_dimensions_valid(const DvzPathAutoRenderFacts* render)
{
    if (render == NULL)
        return false;
    const double values[] = {render->raster_width_min, render->raster_width_max,
                             render->raster_height_min, render->raster_height_max};
    for (uint32_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        if (!isfinite(values[i]) || !(values[i] > 0) ||
            values[i] > DVZ_PATH_AUTO_RASTER_MAX_EXTENT || floor(values[i]) != values[i])
            return false;
    return render->raster_width_min <= render->raster_width_max &&
           render->raster_height_min <= render->raster_height_max;
}



/**
 * Validate one measured row's scope, finite nonnegative costs and nonempty numeric domain.
 *
 * @param profile row, may be NULL
 * @return whether the row may drive a decision
 */
bool _path_auto_profile_valid(const DvzPathAutoProfile* profile)
{
    if (profile == NULL || !_path_exec_key_known(&profile->key))
        return false;
    if (profile->min_span_samples > profile->max_span_samples ||
        profile->max_span_samples == 0 || profile->max_slots == 0 ||
        profile->max_windows == 0 || profile->max_segments == 0 || profile->max_capacity == 0 ||
        !profile->render.known || !_path_auto_render_dimensions_valid(&profile->render) ||
        profile->render.draws == 0 ||
        profile->render.color_count == 0 || profile->render.color_count > DVZ_PATH_AUTO_FORMATS ||
        profile->render.depth_count > DVZ_PATH_AUTO_FORMATS ||
        (profile->exact_render && profile->render.tuple_signature == 0) ||
        !isfinite(profile->min_width_px) || !isfinite(profile->max_width_px) ||
        profile->min_width_px < 0 || profile->max_width_px < profile->min_width_px)
        return false;
    const DvzPathAutoRenderFacts dimensions = {
        .raster_width_min = profile->min_raster_width,
        .raster_width_max = profile->max_raster_width,
        .raster_height_min = profile->min_raster_height,
        .raster_height_max = profile->max_raster_height,
    };
    if (!_path_auto_render_dimensions_valid(&dimensions))
        return false;
    const double costs[] = {
        profile->draw_fixed,   profile->draw_instance, profile->view_fixed,
        profile->scan_sample,  profile->slot,          profile->resolve_check,
        profile->pass,         profile->stroke_fixed,  profile->stroke_segment,
    };
    for (uint32_t i = 0; i < sizeof(costs) / sizeof(costs[0]); i++)
        if (!_auto_cost_ok(costs[i]))
            return false;
    if (!(profile->stroke_segment > 0.0))
        return false;
    if (profile->cold_measured &&
        (!_auto_cost_ok(profile->upload_byte) || !_auto_cost_ok(profile->alloc_fixed) ||
         !_auto_cost_ok(profile->alloc_byte)))
        return false;
    if (profile->cold_measured &&
        (!_auto_cost_ok(profile->prepare_sample) || !_auto_cost_ok(profile->style_sample)))
        return false;
    if (profile->stroke_cold_measured &&
        (!_auto_cost_ok(profile->stroke_rebuild_sample) ||
         !_auto_cost_ok(profile->stroke_upload_byte) ||
         !_auto_cost_ok(profile->stroke_alloc_fixed) || !_auto_cost_ok(profile->stroke_alloc_byte)))
        return false;
    if (profile->setup_measured && !_auto_cost_ok(profile->setup_fixed))
        return false;
    if (!isfinite(profile->enter) || !isfinite(profile->stay) || !(profile->enter > 0.0) ||
        !(profile->enter <= profile->stay))
        return false;
    return _auto_cost_ok(profile->t_warn);
}



/**
 * Mix a named scalar setting into a deterministic private signature.
 *
 * @param hash accumulated signature, zero initially
 * @param value semantic scalar value
 * @return nonzero signature
 */
uint64_t _path_auto_settings_mix(uint64_t hash, uint64_t value)
{
    if (hash == 0)
        hash = UINT64_C(1469598103934665603);
    for (uint32_t i = 0; i < 8; i++)
        hash = (hash ^ ((value >> (8u * i)) & 255u)) * UINT64_C(1099511628211);
    return hash != 0 ? hash : 1;
}



/**
 * Append one normalized draw without discarding its categorical arrangement.
 *
 * @param aggregate accumulated draws in execution order
 * @param draw one draw; attachment order and samples are included in its settings signature
 * @return whether the bounded facts could be accumulated
 */
bool _path_auto_render_add_draw(
    DvzPathAutoRenderFacts* aggregate, const DvzPathAutoRenderFacts* draw)
{
    if (aggregate == NULL || draw == NULL || draw->draws != 1 ||
        aggregate->draws == UINT32_MAX || draw->color_count > DVZ_PATH_AUTO_FORMATS ||
        draw->depth_count > DVZ_PATH_AUTO_FORMATS ||
        aggregate->color_count > DVZ_PATH_AUTO_FORMATS ||
        aggregate->depth_count > DVZ_PATH_AUTO_FORMATS ||
        draw->raster_pixels > UINT64_MAX - aggregate->raster_pixels)
        return false;
    const uint64_t tuple[] = {
        draw->settings_signature, draw->flags, draw->pass_mask, draw->sample_mask,
        draw->depth_compare_mask, draw->max_color_attachments, draw->color_count,
    };
    uint64_t signature = aggregate->tuple_signature;
    for (uint32_t i = 0; i < sizeof(tuple) / sizeof(tuple[0]); i++)
        signature = _path_auto_settings_mix(signature, tuple[i]);
    for (uint32_t i = 0; i < draw->color_count; i++)
        signature = _path_auto_settings_mix(signature, draw->colors[i]);
    signature = _path_auto_settings_mix(signature, draw->depth_count);
    for (uint32_t i = 0; i < draw->depth_count; i++)
        signature = _path_auto_settings_mix(signature, draw->depths[i]);
    aggregate->tuple_signature = signature;
    aggregate->settings_signature =
        _path_auto_settings_mix(aggregate->settings_signature, draw->settings_signature);
    aggregate->known = draw->known && (aggregate->draws == 0 || aggregate->known);
    aggregate->known = aggregate->known && _path_auto_render_dimensions_valid(draw);
    if (aggregate->draws == 0)
    {
        aggregate->raster_width_min = draw->raster_width_min;
        aggregate->raster_width_max = draw->raster_width_max;
        aggregate->raster_height_min = draw->raster_height_min;
        aggregate->raster_height_max = draw->raster_height_max;
    }
    else
    {
        aggregate->raster_width_min = fmin(aggregate->raster_width_min, draw->raster_width_min);
        aggregate->raster_width_max = fmax(aggregate->raster_width_max, draw->raster_width_max);
        aggregate->raster_height_min = fmin(aggregate->raster_height_min, draw->raster_height_min);
        aggregate->raster_height_max = fmax(aggregate->raster_height_max, draw->raster_height_max);
    }
    aggregate->draws++;
    aggregate->flags |= draw->flags;
    aggregate->pass_mask |= draw->pass_mask;
    aggregate->sample_mask |= draw->sample_mask;
    aggregate->depth_compare_mask |= draw->depth_compare_mask;
    if (draw->max_color_attachments > aggregate->max_color_attachments)
        aggregate->max_color_attachments = draw->max_color_attachments;
    aggregate->raster_pixels += draw->raster_pixels;
    for (uint32_t kind = 0; kind < 2; kind++)
    {
        const uint32_t* formats = kind == 0 ? draw->colors : draw->depths;
        uint32_t count = kind == 0 ? draw->color_count : draw->depth_count;
        uint32_t* destination = kind == 0 ? aggregate->colors : aggregate->depths;
        uint32_t* destination_count = kind == 0 ? &aggregate->color_count : &aggregate->depth_count;
        for (uint32_t i = 0; i < count; i++)
        {
            bool found = false;
            for (uint32_t j = 0; j < *destination_count; j++)
                found |= destination[j] == formats[i];
            if (found)
                continue;
            if (*destination_count >= DVZ_PATH_AUTO_FORMATS)
                aggregate->known = false;
            else
                destination[(*destination_count)++] = formats[i];
        }
    }
    return true;
}



/**
 * Include scalar authored cap/join settings in an exact rendering domain.
 *
 * @param render normalized draw settings
 * @param cap_start start cap enum
 * @param cap_end end cap enum
 * @param join join enum
 * @param miter_limit finite authored miter limit
 */
void _path_auto_render_style(
    DvzPathAutoRenderFacts* render, uint32_t cap_start, uint32_t cap_end,
    uint32_t join, float miter_limit)
{
    if (render->styled)
        return;
    render->styled = true;
    if (!isfinite(miter_limit))
        render->known = false;
    uint32_t bits = 0;
    memcpy(&bits, &miter_limit, sizeof(bits));
    render->settings_signature = _path_auto_settings_mix(render->settings_signature, cap_start);
    render->settings_signature = _path_auto_settings_mix(render->settings_signature, cap_end);
    render->settings_signature = _path_auto_settings_mix(render->settings_signature, join);
    render->settings_signature = _path_auto_settings_mix(render->settings_signature, bits);
}



/**
 * Check every actual draw against the declared measured rendering domain.
 *
 * @param profile measured row
 * @param render actual attachment draw facts
 * @return whether the row covers the actual settings and footprint
 */
bool _path_auto_render_in_domain(
    const DvzPathAutoProfile* profile, const DvzPathAutoRenderFacts* render)
{
    if (!_path_auto_profile_valid(profile) || render == NULL || !render->known ||
        !_path_auto_render_dimensions_valid(render) ||
        render->draws == 0 || render->sample_mask == 0 || render->pass_mask == 0 ||
        render->draws > profile->render.draws ||
        (render->flags & ~profile->render.flags) != 0 ||
        (render->pass_mask & ~profile->render.pass_mask) != 0 ||
        (render->sample_mask & ~profile->render.sample_mask) != 0 ||
        (render->depth_compare_mask & ~profile->render.depth_compare_mask) != 0 ||
        render->max_color_attachments > profile->render.max_color_attachments ||
        render->raster_pixels > profile->render.raster_pixels || !isfinite(render->width_px) ||
        !(render->width_px > 0) ||
        render->width_px < profile->min_width_px || render->width_px > profile->max_width_px ||
        render->raster_width_min < profile->min_raster_width ||
        render->raster_width_max > profile->max_raster_width ||
        render->raster_height_min < profile->min_raster_height ||
        render->raster_height_max > profile->max_raster_height ||
        render->color_count > DVZ_PATH_AUTO_FORMATS || render->depth_count > DVZ_PATH_AUTO_FORMATS)
        return false;
    if (profile->exact_render &&
        (render->draws != profile->render.draws || render->flags != profile->render.flags ||
         render->pass_mask != profile->render.pass_mask ||
         render->sample_mask != profile->render.sample_mask ||
         render->depth_compare_mask != profile->render.depth_compare_mask ||
         render->max_color_attachments != profile->render.max_color_attachments ||
         render->settings_signature != profile->render.settings_signature ||
         render->tuple_signature != profile->render.tuple_signature ||
         render->color_count != profile->render.color_count ||
         render->depth_count != profile->render.depth_count))
        return false;
    for (uint32_t kind = 0; kind < 2; kind++)
    {
        const uint32_t* actual = kind == 0 ? render->colors : render->depths;
        const uint32_t* allowed = kind == 0 ? profile->render.colors : profile->render.depths;
        uint32_t count = kind == 0 ? render->color_count : render->depth_count;
        uint32_t allowed_count = kind == 0 ? profile->render.color_count : profile->render.depth_count;
        for (uint32_t i = 0; i < count; i++)
        {
            bool found = false;
            for (uint32_t j = 0; j < allowed_count; j++)
                found |= actual[i] == allowed[j];
            if (!found)
                return false;
        }
    }
    return true;
}



/**
 * Compare categorical draw settings; footprint and physical width remain numeric domains.
 *
 * @param a first settings
 * @param b second settings
 * @return whether the same renderer setup is described
 */
bool _path_auto_render_same(const DvzPathAutoRenderFacts* a, const DvzPathAutoRenderFacts* b)
{
    if (!a->known || !b->known || a->tuple_signature == 0 || b->tuple_signature == 0 ||
        a->draws != b->draws || a->flags != b->flags ||
        a->pass_mask != b->pass_mask || a->sample_mask != b->sample_mask ||
        a->depth_compare_mask != b->depth_compare_mask ||
        a->max_color_attachments != b->max_color_attachments ||
        a->settings_signature != b->settings_signature || a->color_count != b->color_count ||
        a->tuple_signature != b->tuple_signature ||
        a->depth_count != b->depth_count || a->color_count > DVZ_PATH_AUTO_FORMATS ||
        a->depth_count > DVZ_PATH_AUTO_FORMATS)
        return false;
    for (uint32_t kind = 0; kind < 2; kind++)
    {
        uint32_t count = kind == 0 ? a->color_count : a->depth_count;
        const uint32_t* aa = kind == 0 ? a->colors : a->depths;
        const uint32_t* bb = kind == 0 ? b->colors : b->depths;
        for (uint32_t i = 0; i < count; i++)
        {
            bool found = false;
            for (uint32_t j = 0; j < count; j++)
                found |= aa[i] == bb[j];
            if (!found)
                return false;
        }
    }
    return true;
}



/**
 * Find a measured rendering domain within an exact execution scope.
 *
 * @param rows the rows, may be NULL when row_count is 0
 * @param row_count the row count
 * @param key the scope of the emission
 * @param render actual draw facts, or NULL for scope-only inspection
 * @return a render-matching row, otherwise the first scope row for detailed refusal reasons
 */
const DvzPathAutoProfile* _path_auto_profile_match(
    const DvzPathAutoProfile* rows, uint32_t row_count, const DvzSceneExecKey* key,
    const DvzPathAutoRenderFacts* render)
{
    if (rows == NULL || !_path_exec_key_known(key))
        return NULL;
    const DvzPathAutoProfile* fallback = NULL;
    for (uint32_t i = 0; i < row_count; i++)
    {
        if (!_path_exec_key_equal(&rows[i].key, key))
            continue;
        if (fallback == NULL)
            fallback = &rows[i];
        if (render == NULL || _path_auto_render_in_domain(&rows[i], render))
            return &rows[i];
    }
    return fallback;
}



/**
 * Decide the effective mode of one AUTO attachment.
 *
 * Deterministic precedence: the eligibility or plan failure, then OUTPUT_NOT_SMALLER when the
 * 4S submitted instances are not fewer than the STROKED submitted segments, then UNCALIBRATED
 * (no row, invalid row, out-of-domain workload, unmeasured cold work, nonfinite prediction),
 * then the measured comparison without division: ENVELOPE when the predicted envelope cost is
 * at most `enter` (or `stay` after a committed ENVELOPE) times the predicted STROKED cost,
 * otherwise BELOW_THRESHOLD. Never returns THIN.
 *
 * @param profile the matched row, or NULL
 * @param in the attachment facts
 * @return the decision
 */
DvzPathAutoDecision
_path_auto_decide(const DvzPathAutoProfile* profile, const DvzPathAutoInput* in)
{
    if (in == NULL)
        return _auto_stroked(DVZ_PATH_LINE_REASON_UNCALIBRATED, DVZ_PATH_AUTO_NO_PROFILE, 0);
    if (in->reason != DVZ_PATH_LINE_REASON_NONE)
        return _auto_stroked(in->reason, in->detail[0], in->detail[1]);

    uint64_t instances = 0;
    if (_auto_mul_overflows(in->slots, 4, &instances))
        return _auto_stroked(
            DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER, UINT64_MAX, in->stroke_segments);
    if (instances >= in->stroke_segments)
        return _auto_stroked(
            DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER, instances, in->stroke_segments);

    const DvzPathLineReason uncal = DVZ_PATH_LINE_REASON_UNCALIBRATED;
    if (profile == NULL)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_NO_PROFILE, 0);
    if (!_path_auto_profile_valid(profile))
        return _auto_stroked(uncal, DVZ_PATH_AUTO_INVALID_PROFILE, 0);
    if (profile->max_attachments > 0 &&
        (in->attachment_count == 0 || in->attachment_count > profile->max_attachments))
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 12);
    if (in->span_samples < profile->min_span_samples || in->span_samples > profile->max_span_samples)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 1);
    if (in->slots == 0 || in->slots > profile->max_slots)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 2);
    if (in->windows > profile->max_windows)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 3);
    if (in->stroke_segments > profile->max_segments)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 4);
    if (!in->work_known)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 6);
    if (!_path_auto_render_in_domain(profile, &in->render))
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 7);
    if (in->setup_draws > in->render.draws)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 6);
    if (in->setup_draws > 0 && !profile->setup_measured)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_SETUP_UNMEASURED, in->setup_draws);
    if (in->capacity < in->slots || in->capacity > profile->max_capacity)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 8);
    if (in->prepare_samples > profile->max_prepare_samples ||
        in->style_samples > profile->max_style_samples)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 11);
    if (in->cold_bytes > profile->max_upload_bytes ||
        in->allocation_bytes > profile->max_allocation_bytes)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 9);
    if (in->stroke_rebuild_samples > profile->max_stroke_rebuild_samples ||
        in->stroke_upload_bytes > profile->max_stroke_upload_bytes ||
        in->stroke_allocation_bytes > profile->max_stroke_allocation_bytes)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 10);
    const bool cold = in->cold_bytes > 0 || in->cold_alloc || in->allocation_count > 0 ||
                      in->allocation_bytes > 0 || in->prepare_samples > 0 ||
                      in->style_samples > 0;
    if (cold && !profile->cold_measured)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_COLD_UNMEASURED, in->cold_bytes);
    const bool stroke_cold = in->stroke_rebuild_samples > 0 || in->stroke_upload_bytes > 0 ||
                             in->stroke_allocation_bytes > 0 || in->stroke_allocation_count > 0;
    const bool stroke_lower_bound = stroke_cold && !profile->stroke_cold_measured;

    // §6 work counts of one changed view, checked.
    uint64_t scanned = 0, checks = 0, passes = 0;
    if (_auto_mul_overflows(in->span_samples, 2, &scanned) ||
        _auto_mul_overflows(instances, 2, &checks) ||
        _auto_mul_overflows(checks, in->windows, &checks) ||
        _auto_mul_overflows(in->windows, 3, &passes) || passes > UINT64_MAX - 2)
        return _auto_stroked(uncal, DVZ_PATH_AUTO_OUT_OF_DOMAIN, 5);
    passes += 2;

    double draws = in->render.draws;
    double envelope = draws * (profile->draw_fixed + profile->draw_instance * (double)instances);
    if (in->setup_draws > 0)
        envelope += profile->setup_fixed * (double)in->setup_draws;
    if (!in->cache_hit)
        envelope += profile->view_fixed + profile->scan_sample * (double)scanned +
                    profile->slot * (double)in->slots + profile->resolve_check * (double)checks +
                    profile->pass * (double)passes;
    if (cold)
        envelope += profile->upload_byte * (double)in->cold_bytes +
                    profile->prepare_sample * (double)in->prepare_samples +
                    profile->style_sample * (double)in->style_samples +
                    profile->alloc_byte * (double)in->allocation_bytes + profile->alloc_fixed *
                    (double)(in->allocation_count > 0 ? in->allocation_count : in->cold_alloc);
    double stroked = draws *
        (profile->stroke_fixed + profile->stroke_segment * (double)in->stroke_segments);
    if (stroke_cold && profile->stroke_cold_measured)
        stroked += profile->stroke_rebuild_sample * (double)in->stroke_rebuild_samples +
                   profile->stroke_upload_byte * (double)in->stroke_upload_bytes +
                   profile->stroke_alloc_byte * (double)in->stroke_allocation_bytes +
                   profile->stroke_alloc_fixed * (double)in->stroke_allocation_count;
    double ratio = in->committed_envelope ? profile->stay : profile->enter;
    double limit = ratio * stroked;
    if (!isfinite(envelope) || !isfinite(stroked) || !isfinite(limit))
        return _auto_stroked(uncal, DVZ_PATH_AUTO_NONFINITE, 0);

    DvzPathAutoDecision d = {0};
    d.envelope_ns = envelope;
    d.limit_ns = limit;
    d.stroke_lower_bound = stroke_lower_bound;
    if (envelope <= limit)
    {
        d.effective = DVZ_PATH_LINE_ENVELOPE;
        d.reason = DVZ_PATH_LINE_REASON_NONE;
        return d;
    }
    d.effective = DVZ_PATH_LINE_STROKED;
    d.reason = stroke_lower_bound ? uncal : DVZ_PATH_LINE_REASON_BELOW_THRESHOLD;
    d.detail[0] = stroke_lower_bound ? DVZ_PATH_AUTO_STROKE_COLD_UNMEASURED : _auto_ns(envelope);
    d.detail[1] = stroke_lower_bound ? in->stroke_upload_bytes : _auto_ns(limit);
    return d;
}



/**
 * Return whether a STROKED draw reaches the warning density of a measured row.
 *
 * Submitted density is submitted_samples / columns; it is compared as a product so that an
 * empty draw never divides by zero. A row without a measured boundary never warns.
 *
 * @param profile the matched row, or NULL
 * @param submitted_samples position rows the STROKED draw submits
 * @param columns physical pixel columns of the draw
 * @return whether the density is at or above `t_warn`
 */
bool _path_auto_density_reached(
    const DvzPathAutoProfile* profile, uint64_t submitted_samples, uint64_t columns)
{
    if (!_path_auto_profile_valid(profile) || !(profile->t_warn > 0.0) || columns == 0 ||
        submitted_samples == 0 || submitted_samples < profile->min_span_samples)
        return false;
    double limit = profile->t_warn * (double)columns;
    return isfinite(limit) && (double)submitted_samples >= limit;
}
