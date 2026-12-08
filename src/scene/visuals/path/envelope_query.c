/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope: precise query blocker                                                         */
/*************************************************************************************************/

/*
 * A drawn envelope has no item identity, so queries treat it as a blocker near the request
 * pixel. Every fact describes one coherent current revision: the representation, view,
 * rectangles, source rows and style are resolved from current scene state as the next emission
 * would plan them (`_path_envelope_query_resolve`). The render capabilities and physical target,
 * the only facts a query cannot recompute, come from one known context chosen first
 * (`_scene_path_envelope_query_context`): the figure's latest successful emission, never an
 * attachment's own last draw. Nothing from the view of a committed frame is reused, so a pan,
 * width or source change, or a new ineligibility before the next emission, never mixes two
 * revisions.
 *
 * The request maps to the draw's attachment pixels through the draw's own viewport transform of
 * the request NDC, so owned products, their floor origin, PANEL/PLOT/TARGET selection and the
 * physical/logical ratio enter only through the shared raster helpers. Let delta be the blocker
 * reach (`_path_envelope_blocker_reach`), E the gated projection error. Over the members whose
 * screen x lies near the request:
 *   - one box per (run, column) over members within E of the column, spanning x
 *     [c - E - delta, c + 1 + E + delta] and y [ymin - E_y - delta, ymax + E_y + delta]; every
 *     same-column envelope segment lies inside it;
 *   - one capsule of radius delta + E per original segment (u, u + 1) whose endpoints are not
 *     provably in one column; every backward, crossing or edge segment is such a segment.
 * Each shape is an isolated round-capped path stroke in the stroked query pipeline, with one
 * token. Physical widths become query pixels through the smaller physical-per-query-pixel ratio
 * of the two axes, plus one query pixel per side.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_visual_internal.h"
#include "core/panel_layout_internal.h"
#include "core/raster_rect.h"
#include "frame_plan/emit.h"
#include "path/envelope.h"
#include "path/line_mode.h"
#include "scene_emit/path_envelope.h"
#include "scene_emit/path_envelope_layout.h"
#include "stroke/internal.h"
#include "../../query/internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define ENV_QUERY_MAX_COLUMNS 65536u



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct
{
    float p0[3];
    float p1[3];
    float width; /* query pixels, before the user scale the builder applies */
} EnvShape;

typedef struct
{
    EnvShape* items;
    uint64_t count;
    uint64_t capacity;
} EnvShapes;

typedef struct
{
    double tmin;
    double tmax;
    bool used;
} EnvBox;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Append one shape.
 *
 * @param shapes the shape list
 * @param p0 first endpoint
 * @param p1 second endpoint
 * @param width query width
 * @return false on allocation failure
 */
static bool _env_shape_push(EnvShapes* shapes, const float p0[3], const float p1[3], float width)
{
    if (shapes->count == shapes->capacity)
    {
        uint64_t capacity = shapes->capacity > 0 ? 2 * shapes->capacity : 64;
        if (capacity > SIZE_MAX / sizeof(EnvShape))
            return false;
        EnvShape* grown = (EnvShape*)dvz_realloc(shapes->items, capacity * sizeof(EnvShape));
        if (grown == NULL)
            return false;
        shapes->items = grown;
        shapes->capacity = capacity;
    }
    EnvShape* s = &shapes->items[shapes->count++];
    for (uint32_t c = 0; c < 3; c++)
    {
        s->p0[c] = p0[c];
        s->p1[c] = p1[c];
    }
    s->width = width;
    return true;
}



/**
 * Return the single attachment of a visual in a panel.
 *
 * @param panel the panel
 * @param visual the visual
 * @return the attachment, or NULL when the visual is attached zero times or more than once
 */
static const DvzPanelAttach* _env_query_attach(const DvzPanel* panel, const DvzVisual* visual)
{
    const DvzPanelAttach* found = NULL;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].visual != visual)
            continue;
        if (found != NULL)
            return NULL;
        found = &panel->visuals[i];
    }
    return found;
}



/**
 * Resolve the emission configuration and actual attachment of a current draw layout.
 *
 * @param layout the attachment's current layout, valid
 * @param context the query context the layout was planned in
 * @param out_cfg output emission configuration: the context's, target included
 * @param out_raster output attachment facts
 * @return whether the target and attachment are supported
 */
static bool _env_query_target(
    const DvzPathLineDrawLayout* layout, const DvzPathEnvelopeQueryContext* context,
    DvzFramePlanEmitConfig* out_cfg, DvzSceneRasterTarget* out_raster)
{
    if (!layout->valid || layout->target_width != context->cfg.target_width ||
        layout->target_height != context->cfg.target_height)
        return false;
    const DvzSceneRasterTarget raster = {
        .width = layout->raster_width,
        .height = layout->raster_height,
        .panel_local = layout->panel_local,
        .origin_x = layout->origin_x,
        .origin_y = layout->origin_y,
        .global_width = layout->global_width,
        .global_height = layout->global_height,
    };
    if (!context->target_supported || !_scene_raster_target_supported(raster))
        return false;
    *out_cfg = context->cfg;
    *out_raster = raster;
    return true;
}



/**
 * Apply the AUTO decision to a resolved envelope plan of a query.
 *
 * Same decision as the producer: a STROKED decision clears `envelope` and reports its reason.
 *
 * @param figure the figure
 * @param panel the panel holding the attachment
 * @param visual the path visual
 * @param entry the attachment status, may be NULL
 * @param vplan the valid view plan, or the empty-view plan
 * @param out the resolution, with `view` and `envelope` set
 * @return false when the decision facts cannot be resolved
 */
static bool _env_query_auto(
    const DvzFigure* figure, const DvzPanel* panel, DvzVisual* visual,
    const DvzPathLineAttachStatus* entry, const DvzPathEnvelopePlan* vplan,
    const DvzSceneExecKey* exec, const DvzPathAutoRenderFacts* render, float screen_scale,
    DvzPathEnvelopeQueryResolve* out)
{
    if (_visual_family_state(visual)->path.line.mode != DVZ_PATH_LINE_AUTO)
        return true;
    DvzPathAutoDecision decision = {0};
    if (!_scene_path_envelope_auto_decide(
            figure, panel, visual, entry, vplan, &out->view, exec, render, screen_scale, &decision))
        return false;
    if (decision.effective != DVZ_PATH_LINE_ENVELOPE)
    {
        out->envelope = false;
        out->empty = false;
        out->reason = decision.reason;
    }
    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve the current representation and draw view of one path attachment in a request scope.
 *
 * The render context comes first: the figure's latest successful capabilities and physical
 * target, or the defined default before its first success (`_scene_path_envelope_query_context`).
 * Series limits, the screen scale and the current panel layout all derive from it. The steps
 * and their order then follow `_scene_path_visual_plan_attach`, from current state: requested
 * mode, envelope state, view-independent eligibility, controller mode, style and reach, the
 * attachment MVP, the draw's viewport and scissor in its current attachment, the checked
 * domain, then the precision, span and resource plan. AUTO then applies the producer's
 * decision (_scene_path_envelope_auto_decide) with the attachment's committed effective mode
 * as hysteresis input and the execution scope of the figure's latest successful emission.
 * Before the first successful figure emission that scope is UNKNOWN.
 *
 * @param layouts request-scoped context and panel layouts; NULL uses a scope of this call
 * @param figure the figure
 * @param panel the panel holding the attachment
 * @param visual the visual; its envelope index cache may be refreshed
 * @param out output resolution; `envelope` false when the attachment draws STROKED or THIN
 * @return false when the current state cannot be resolved (allocation failure, missing CPU
 *         positions, ambiguous attachment, no current layout); callers must then fail closed
 */
static bool _env_query_resolve_scoped(
    DvzPathEnvelopeLayoutScope* layouts, const DvzFigure* figure, const DvzPanel* panel,
    DvzVisual* visual, DvzPathEnvelopeQueryResolve* out)
{
    ANN(out);
    if (layouts == NULL)
        return _path_envelope_query_resolve(figure, panel, visual, out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    out->reason = DVZ_PATH_LINE_REASON_NONE;
    if (figure == NULL || panel == NULL || visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
        return true;
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    if (!_path_line_uses_envelope(line->mode))
        return true;
    const DvzPanelAttach* attach = _env_query_attach(panel, visual);
    if (attach == NULL)
        return false;
    DvzPathEnvelopeState* state = line->envelope;
    if (state == NULL)
    {
        out->reason = DVZ_PATH_LINE_REASON_RESOURCE_LIMIT;
        return true;
    }
    if (panel->figure != figure)
        return false;
    // One known render context before anything derived from it; never the entry's last draw.
    const DvzPathEnvelopeQueryContext* context =
        _scene_path_envelope_scope_context(layouts, figure);
    const DvzPathLineAttachStatus* entry = _path_line_status_find(line, attach->attach_serial);
    const DvzPathEnvelopeLimits limits = context->limits;
    DvzPathEnvelopeVerdict verdict = {0};
    DvzPathEnvelopeSeriesResult series =
        _path_envelope_resolve_series(visual, &limits, 0, &verdict);
    if (series == DVZ_PATH_ENVELOPE_SERIES_FAILED)
        return false;
    if (series != DVZ_PATH_ENVELOPE_SERIES_ELIGIBLE)
    {
        out->reason = verdict.reason;
        return true;
    }
    if (attach->controller_mode != DVZ_CONTROLLER_APPLY &&
        attach->controller_mode != DVZ_CONTROLLER_FIXED)
    {
        out->reason = DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW;
        return true;
    }

    DvzPathEnvelopeStyle style = {0};
    uint32_t rgba = 0;
    float width = 0.0f;
    (void)_path_envelope_style_facts(visual, state, &style, &rgba, &width);
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const double width_px =
        (double)width * (double)_scene_path_envelope_context_screen_scale(context);
    if (!isfinite(width_px) || !(width_px >= 0.0) || width_px > (double)FLT_MAX)
    {
        out->reason = DVZ_PATH_LINE_REASON_RESOURCE_LIMIT;
        return true;
    }
    const double reach = _path_envelope_blocker_reach(path->cap_start, path->cap_end, width_px);

    // The MVP the draw's common uniform holds: the attachment MVP over the panel APPLY MVP.
    DvzMVP apply = {0};
    _scene_panel_apply_mvp(panel, &apply);
    DvzMVP mvp = {0};
    if (!_scene_panel_attachment_mvp(panel, visual, attach, &apply, &mvp))
    {
        out->reason = DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW;
        return true;
    }

    // The draw's rectangles in its current attachment, planned once per panel and request in
    // the same context: current composition, allocation and provider, never the old draw's.
    DvzPathLineDrawLayout layout = {0};
    if (!_scene_path_envelope_scope_layout(layouts, panel, attach, &layout))
        return false;
    if (!layout.uniform)
    {
        out->reason = DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW;
        return true;
    }
    DvzFramePlanEmitConfig cfg;
    DvzSceneRasterTarget raster = {0};
    if (!_env_query_target(&layout, context, &cfg, &raster))
        return false;
    const DvzPanelDesc plot = _scene_panel_plot_desc(panel);
    const DvzPanelDesc viewport = _scene_raster_viewport_rect(
        &panel->desc, &plot, _scene_visual_viewport_rect(panel, visual, attach), &cfg, raster);
    const DvzPanelDesc scissor = _scene_raster_scissor_rect(
        &panel->desc, &plot, _scene_visual_clip_rect(panel, visual, attach), &cfg, raster);

    dvz_memcpy(out->view.model, sizeof(out->view.model), mvp.model, sizeof(mvp.model));
    dvz_memcpy(out->view.view, sizeof(out->view.view), mvp.view, sizeof(mvp.view));
    dvz_memcpy(out->view.proj, sizeof(out->view.proj), mvp.proj, sizeof(mvp.proj));
    bool empty = false;
    verdict = _path_envelope_view_domain(
        viewport.x, viewport.y, viewport.width, viewport.height, scissor.x, scissor.y,
        scissor.width, scissor.height, reach, &out->view, &empty);
    if (verdict.reason != DVZ_PATH_LINE_REASON_NONE)
    {
        out->reason = verdict.reason;
        return true;
    }
    out->scissor[0] = scissor.x;
    out->scissor[1] = scissor.y;
    out->scissor[2] = scissor.width;
    out->scissor[3] = scissor.height;
    out->reach_px = reach;
    out->target_width = cfg.target_width;
    out->target_height = cfg.target_height;
    out->origin_x = raster.panel_local ? raster.origin_x : 0;
    out->origin_y = raster.panel_local ? raster.origin_y : 0;
    if (empty)
    {
        out->envelope = true;
        out->empty = true;
        DvzPathEnvelopePlan none =
            _scene_path_envelope_empty_plan(NULL, entry != NULL ? entry->envelope_capacity : 0);
        return _env_query_auto(
            figure, panel, visual, entry, &none, &context->exec, &layout.auto_render,
            _scene_path_envelope_context_screen_scale(context), out);
    }

    const float* position = NULL;
    uint64_t n = 0;
    if (!_path_line_position(visual, &position, &n))
        return false;
    DvzPathEnvelopePlan vplan = _path_envelope_plan_view(
        &state->index, position, &out->view, &limits,
        entry != NULL ? entry->envelope_capacity : 0);
    if (vplan.verdict.reason != DVZ_PATH_LINE_REASON_NONE)
    {
        out->reason = vplan.verdict.reason;
        return true;
    }
    out->projection = vplan.projection;
    out->envelope = true;
    out->empty = vplan.span.empty;
    if (vplan.span.empty)
        vplan = _scene_path_envelope_empty_plan(
            &vplan.projection, entry != NULL ? entry->envelope_capacity : 0);
    return _env_query_auto(
        figure, panel, visual, entry, &vplan, &context->exec, &layout.auto_render,
        _scene_path_envelope_context_screen_scale(context), out);
}



/* Keep scale-dependent panel transforms and PLOT rectangles in the same context as width and
 * target. A failed emission may have changed the figure's live scales; planning must not inherit
 * those attempted values or leave temporary values behind. No visual cache preparation runs. */
bool _path_envelope_query_resolve_in(
    DvzPathEnvelopeLayoutScope* layouts, const DvzFigure* figure, const DvzPanel* panel,
    DvzVisual* visual, DvzPathEnvelopeQueryResolve* out)
{
    if (layouts == NULL)
        return _path_envelope_query_resolve(figure, panel, visual, out);
    if (figure == NULL || panel == NULL || panel->figure != figure)
        return _env_query_resolve_scoped(layouts, figure, panel, visual, out);
    const DvzPathEnvelopeQueryContext* context =
        _scene_path_envelope_scope_context(layouts, figure);
    DvzFigure* mutable_figure = panel->figure;
    const float sx = figure->device_scale_x;
    const float sy = figure->device_scale_y;
    const float render = figure->render_scale;
    const float user = figure->user_scale;
    mutable_figure->device_scale_x = _scene_scale_or_one(context->cfg.device_scale_x);
    mutable_figure->device_scale_y = _scene_scale_or_one(context->cfg.device_scale_y);
    mutable_figure->render_scale = _scene_scale_or_one(context->cfg.render_scale);
    mutable_figure->user_scale = _scene_scale_or_one(context->cfg.user_scale);
    const bool ok = _env_query_resolve_scoped(layouts, figure, panel, visual, out);
    mutable_figure->device_scale_x = sx;
    mutable_figure->device_scale_y = sy;
    mutable_figure->render_scale = render;
    mutable_figure->user_scale = user;
    return ok;
}



/**
 * Resolve the current representation of one path attachment in a scope of this call.
 *
 * @param figure the figure
 * @param panel the panel holding the attachment
 * @param visual the visual; its envelope index cache may be refreshed
 * @param out output resolution
 * @return false when the current state cannot be resolved; callers must then fail closed
 */
bool _path_envelope_query_resolve(
    const DvzFigure* figure, const DvzPanel* panel, DvzVisual* visual,
    DvzPathEnvelopeQueryResolve* out)
{
    ANN(out);
    DvzPathEnvelopeLayoutScope layouts;
    _scene_path_envelope_layout_scope_init(&layouts);
    bool ok = _path_envelope_query_resolve_in(&layouts, figure, panel, visual, out);
    _scene_path_envelope_layout_scope_destroy(&layouts);
    return ok;
}



/**
 * Return whether one path attachment currently draws its envelope, in a request scope.
 *
 * @param layouts request-scoped context and panel layouts; NULL uses a scope of this call
 * @param panel the panel
 * @param visual the visual
 * @return whether queries must treat the attachment as an envelope blocker; an unresolvable
 *         ENVELOPE request also counts, so that the query fails closed instead of exposing IDs
 */
bool _path_envelope_query_active_in(
    DvzPathEnvelopeLayoutScope* layouts, const DvzPanel* panel, const DvzVisual* visual)
{
    if (panel == NULL || visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
        return false;
    if (!_path_line_uses_envelope(_visual_family_state(visual)->path.line.mode))
        return false;
    // The panel holds the visual mutably; the resolution refreshes only its lazy CPU caches.
    const DvzPanelAttach* attach = _env_query_attach(panel, visual);
    DvzPathEnvelopeQueryResolve resolve = {0};
    if (attach == NULL ||
        !_path_envelope_query_resolve_in(
            layouts, panel->figure, panel, attach->visual, &resolve))
        return true;
    return resolve.envelope;
}



/**
 * Return whether one path attachment currently draws its envelope, in a scope of this call.
 *
 * @param panel the panel
 * @param visual the visual
 * @return whether queries must treat the attachment as an envelope blocker
 */
bool _path_envelope_query_active(const DvzPanel* panel, const DvzVisual* visual)
{
    return _path_envelope_query_active_in(NULL, panel, visual);
}



/**
 * Return the column of a screen coordinate, clamped one column outside the window.
 *
 * @param s screen coordinate, finite
 * @param left first window column
 * @param right one past the last window column
 * @return floor(s) when it lies in the window, left - 1 below it, right above it
 */
static int64_t _env_query_column(double s, int64_t left, int64_t right)
{
    if (!(s >= (double)left))
        return left - 1;
    if (!(s < (double)right))
        return right;
    return (int64_t)floor(s);
}



/**
 * Collect the blocker shapes of a resolved, non-empty envelope near the request.
 *
 * @param ctx build context
 * @param r current resolution
 * @param index series index of the current rows
 * @param position current positions
 * @param shapes output shapes
 * @return false on invalid state or allocation failure
 */
static bool _env_query_shapes(
    const DvzSceneQueryBuildContext* ctx, const DvzPathEnvelopeQueryResolve* r,
    DvzPathSeriesIndex* index, const float* position, EnvShapes* shapes)
{
    // The request centre in the draw's attachment pixels, through the draw's viewport transform
    // of the request NDC the query raster uses. The device flips the clip y.
    vec2 ndc = {0};
    if (!_scene_query_request_ndc(ctx->figure, ctx->panel, ctx->pending->x, ctx->pending->y, ndc))
        return true;
    uint32_t qw = 0, qh = 0;
    if (!_dvz_scene_query_target_extent(ctx->figure, ctx->panel, &qw, &qh))
        return false;
    const DvzPathEnvelopeView* v = &r->view;
    // The request is a logical panel pixel, regardless of the visual's viewport selection.
    // Convert that same framebuffer pixel to the draw attachment, without moving it into PLOT.
    const double global_x = ctx->panel->desc.x * (double)r->target_width;
    const double global_y = ctx->panel->desc.y * (double)r->target_height;
    const double kx = ctx->panel->desc.width * (double)r->target_width / (double)qw;
    const double ky = ctx->panel->desc.height * (double)r->target_height / (double)qh;
    const double kmin = fmin(kx, ky);
    if (!isfinite(kx) || !isfinite(ky) || !(kmin > 0.0))
        return false;
    const double sx = global_x + ctx->pending->x * (double)r->target_width /
                                      (double)ctx->figure->width - r->origin_x;
    const double sy = global_y + ctx->pending->y * (double)r->target_height /
                                      (double)ctx->figure->height - r->origin_y;

    // The draw is clipped to its viewport and scissor: outside them nothing blocks.
    const double reach = r->reach_px;
    const double ex = r->projection.e_x;
    const double ey = r->projection.e_y;
    const double pad = 0.5 * fmax(kx, ky) + 1.0;
    const double cx0 = fmax(v->viewport_x, r->scissor[0]);
    const double cx1 = fmin(v->viewport_x + v->viewport_width, r->scissor[0] + r->scissor[2]);
    const double cy0 = fmax(v->viewport_y, r->scissor[1]);
    const double cy1 = fmin(v->viewport_y + v->viewport_height, r->scissor[1] + r->scissor[3]);
    if (!(sx >= cx0 - pad) || !(sx <= cx1 + pad) || !(sy >= cy0 - pad) || !(sy <= cy1 + pad))
        return true;

    // Columns whose envelope can reach the request pixel. Every bound is checked before its
    // conversion: sx lies within the clip, reach and E within the planned limits.
    const double margin = reach + ex + 2.0;
    const double half = 0.5 * kx;
    int64_t left = 0, right_neg = 0;
    if (!_path_envelope_floor_i64(sx - half - margin, &left) ||
        !_path_envelope_floor_i64(-(sx + half + margin), &right_neg))
        return false;
    const int64_t right = -right_neg;
    if (right <= left || (uint64_t)(right - left) > ENV_QUERY_MAX_COLUMNS)
        return false;
    const uint64_t columns = (uint64_t)(right - left);

    DvzPathEnvelopeSpan span = {0};
    if (!_path_envelope_find_span(index, position, &r->projection, left, right, &span))
        return false;
    if (span.empty)
        return true;

    const float user = _scene_scale_or_one(ctx->figure->user_scale);
    const double alpha = r->projection.alpha;
    const double beta = r->projection.beta;
    const double gamma = fabs(r->projection.gamma);
    if (!(fabs(alpha) > 0.0) || !(gamma > 0.0))
        return false;
    const double dy = (ey + reach) / gamma;
    const float box_w = (float)((2.0 * (0.5 + ex + reach) / kmin + 2.0) / user);
    const float capsule_w = (float)((2.0 * (reach + ex) / kmin + 2.0) / user);
    const float z = index->z_ref;
    EnvBox* boxes = (EnvBox*)dvz_calloc(columns, sizeof(EnvBox));
    uint32_t* touched = (uint32_t*)dvz_calloc(columns, sizeof(uint32_t));
    bool ok = boxes != NULL && touched != NULL;
    for (uint64_t run = span.r_lo; ok && run <= span.r_hi; run++)
    {
        uint64_t lo = index->run_start[run] > span.p_lo ? index->run_start[run] : span.p_lo;
        uint64_t hi = index->run_end[run] - 1 < span.p_hi ? index->run_end[run] - 1 : span.p_hi;
        uint32_t touched_count = 0;
        for (uint64_t i = lo; ok && i <= hi; i++)
        {
            const double s = alpha * position[3 * i] + beta;
            const double y = position[3 * i + 1];
            const int64_t c0 = _env_query_column(s - ex, left, right);
            const int64_t c1 = _env_query_column(s + ex, left, right);
            for (int64_t c = c0 < left ? left : c0; c <= c1 && c < right; c++)
            {
                EnvBox* box = &boxes[c - left];
                if (!box->used)
                {
                    box->used = true;
                    box->tmin = y;
                    box->tmax = y;
                    touched[touched_count++] = (uint32_t)(c - left);
                }
                box->tmin = fmin(box->tmin, y);
                box->tmax = fmax(box->tmax, y);
            }
            if (i + 1 > hi)
                continue;
            const double s1 = alpha * position[3 * (i + 1)] + beta;
            const bool one_column = c0 == c1 && _env_query_column(s1 - ex, left, right) == c0 &&
                                    _env_query_column(s1 + ex, left, right) == c0;
            // Both ends beyond the same window edge cannot reach the request either.
            if (!one_column)
                ok = _env_shape_push(shapes, &position[3 * i], &position[3 * (i + 1)], capsule_w);
        }
        for (uint32_t k = 0; ok && k < touched_count; k++)
        {
            EnvBox* box = &boxes[touched[k]];
            const double xd = ((double)left + touched[k] + 0.5 - beta) / alpha;
            const float p0[3] = {(float)xd, (float)(box->tmin - dy), z};
            const float p1[3] = {(float)xd, (float)(box->tmax + dy), z};
            ok = _env_shape_push(shapes, p0, p1, box_w);
            *box = (EnvBox){0};
        }
    }
    dvz_free(boxes);
    dvz_free(touched);
    return ok;
}



/**
 * Map generated blocker endpoints into the full-panel query transform.
 *
 * The rendering viewport may be PLOT or TARGET. Query rendering uses the panel viewport, so
 * inverse-map each generated endpoint through the original separable MVP to land at the same
 * framebuffer pixel. Depth stays unchanged. Refuse an unrepresentable remap instead of exposing
 * authored identity. The blocker already includes a one-query-pixel rounding allowance.
 *
 * @param ctx query context
 * @param r resolved draw mapping
 * @param shapes generated source-space blocker shapes, modified in place
 * @return whether the mapping is finite and its float32 endpoint error is below 1/8 query pixel
 */
static bool _env_query_remap_shapes(
    const DvzSceneQueryBuildContext* ctx, const DvzPathEnvelopeQueryResolve* r, EnvShapes* shapes)
{
    uint32_t qw = 0, qh = 0;
    if (!_dvz_scene_query_target_extent(ctx->figure, ctx->panel, &qw, &qh))
        return false;
    const double count[2] = {(double)qw, (double)qh};
    const double viewport[2] = {r->view.viewport_x, r->view.viewport_y};
    const double extent[2] = {r->view.viewport_width, r->view.viewport_height};
    const double scale[2] = {r->projection.alpha, r->projection.gamma};
    const double offset[2] = {r->projection.beta, r->projection.delta};
    const double global[2] = {ctx->panel->desc.x * r->target_width,
                              ctx->panel->desc.y * r->target_height};
    const double origin[2] = {(double)r->origin_x, (double)r->origin_y};
    const double pixels[2] = {ctx->panel->desc.width * r->target_width / count[0],
                              ctx->panel->desc.height * r->target_height / count[1]};
    for (uint32_t axis = 0; axis < 2; axis++)
    {
        double query_a = scale[axis] * count[axis] / extent[axis];
        double query_b = (offset[axis] - viewport[axis]) * count[axis] / extent[axis];
        if (!isfinite(query_a) || query_a == 0.0 || !(pixels[axis] > 0.0))
            return false;
        for (uint64_t i = 0; i < shapes->count; i++)
        {
            for (uint32_t end = 0; end < 2; end++)
            {
                float* point = end == 0 ? shapes->items[i].p0 : shapes->items[i].p1;
                double draw = scale[axis] * point[axis] + offset[axis];
                // Projection's y increases upward; the actual framebuffer viewport flips it.
                if (axis == 1)
                    draw = 2.0 * viewport[axis] + extent[axis] - draw;
                double target = (draw + origin[axis] - global[axis]) / pixels[axis];
                if (axis == 1)
                    target = count[axis] - target;
                double value = (target - query_b) / query_a;
                if (!isfinite(value) || fabs(value) > (double)FLT_MAX)
                    return false;
                float mapped = (float)value;
                if (!isfinite(mapped) || fabs(query_a * mapped + query_b - target) > 0.125)
                    return false;
                point[axis] = mapped;
            }
        }
    }
    return true;
}



/**
 * Build the blocker geometry of one envelope attachment near the request pixel.
 *
 * @param ctx build context
 * @param scratch output geometry
 * @param out_vertex_count output vertex count
 * @param out_index_count output index count
 * @return false on invalid state or allocation failure
 */
bool _path_envelope_query_geometry(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryScratch* scratch,
    uint64_t* out_vertex_count, uint64_t* out_index_count)
{
    ANN(ctx);
    ANN(ctx->figure);
    ANN(ctx->panel);
    ANN(ctx->visual);
    ANN(ctx->pending);
    ANN(scratch);
    DvzVisual* visual = ctx->visual;
    DvzPathEnvelopeQueryResolve resolve = {0};
    if (!_path_envelope_query_resolve_in(
            ctx->layouts, ctx->figure, ctx->panel, visual, &resolve) ||
        !resolve.envelope)
        return false;

    EnvShapes shapes = {0};
    if (!resolve.empty)
    {
        DvzPathEnvelopeState* state = _visual_family_state(visual)->path.line.envelope;
        const float* position = NULL;
        uint64_t n = 0;
        if (state == NULL || !_path_line_position(visual, &position, &n) ||
            !_env_query_shapes(ctx, &resolve, &state->index, position, &shapes) ||
            !_env_query_remap_shapes(ctx, &resolve, &shapes))
        {
            dvz_free(shapes.items);
            return false;
        }
    }

    // One inert placeholder when nothing can block, as the stroked geometry does.
    uint64_t count = shapes.count > 0 ? shapes.count : 1;
    uint64_t vertex_count = 4 * count;
    uint64_t index_count = 6 * count;
    if (vertex_count > UINT32_MAX ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_position_start, vertex_count,
            3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_position_curr, vertex_count,
            3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_position_end, vertex_count,
            3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_position_next, vertex_count,
            3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_ids, vertex_count, sizeof(uint32_t)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_line_width, vertex_count,
            DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_path_flags, vertex_count, sizeof(uint32_t)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_path_distance, vertex_count,
            DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float)) ||
        !_stroke_query_alloc(
            "path envelope", (void**)&scratch->query_indices, index_count, sizeof(uint32_t)))
    {
        dvz_free(shapes.items);
        return false;
    }
    for (uint64_t k = 0; k < count; k++)
    {
        const EnvShape* s = shapes.count > 0 ? &shapes.items[k] : NULL;
        float zero[3] = {0, 0, 0};
        const float* p0 = s != NULL ? s->p0 : zero;
        const float* p1 = s != NULL ? s->p1 : zero;
        float dx = p1[0] - p0[0], dy = p1[1] - p0[1], dz = p1[2] - p0[2];
        float length = sqrtf(dx * dx + dy * dy + dz * dz);
        for (uint32_t j = 0; j < 4; j++)
        {
            uint64_t dst = 4 * k + j;
            bool endpoint_end = j >= 2;
            uint32_t flags = (j == 1 || j == 2 ? DVZ_PATH_VERTEX_SIDE_NEGATIVE : 0u) |
                             (endpoint_end ? DVZ_PATH_VERTEX_ENDPOINT_END
                                           : DVZ_PATH_VERTEX_SUBPATH_START) |
                             (endpoint_end ? DVZ_PATH_VERTEX_SUBPATH_END : 0u);
            for (uint32_t c = 0; c < 3; c++)
            {
                scratch->query_position_start[3 * dst + c] = p0[c];
                scratch->query_position_curr[3 * dst + c] = p0[c];
                scratch->query_position_end[3 * dst + c] = p1[c];
                scratch->query_position_next[3 * dst + c] = p1[c];
            }
            scratch->query_ids[dst] = s != NULL ? 1u : 0u;
            for (uint32_t w = 0; w < DVZ_PATH_VERTEX_WIDTH_FLOATS; w++)
                scratch->query_line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * dst + w] =
                    s != NULL ? s->width : 0.0f;
            scratch->query_path_flags[dst] = s != NULL ? flags : 0u;
            float* data = &scratch->query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * dst];
            for (uint32_t w = 0; w < DVZ_PATH_VERTEX_DATA_FLOATS; w++)
                data[w] = 0.0f;
            data[0] = endpoint_end ? length : 0.0f;
        }
        uint32_t base = (uint32_t)(4 * k);
        uint32_t quad[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
        for (uint32_t q = 0; q < 6; q++)
            scratch->query_indices[6 * k + q] = quad[q];
    }
    dvz_free(shapes.items);
    *out_vertex_count = vertex_count;
    *out_index_count = index_count;
    return true;
}



/**
 * Return the material parameters of the blocker: round caps at both ends of every shape.
 *
 * @param visual the path visual
 * @param out output parameters
 */
void _path_envelope_query_material(const DvzVisual* visual, DvzSceneMaterialParams* out)
{
    ANN(visual);
    ANN(out);
    *out = _visual_family_state(visual)->material_params;
    out->params[0] = (float)DVZ_SEGMENT_CAP_ROUND;
    out->params[1] = (float)DVZ_SEGMENT_CAP_ROUND;
}
