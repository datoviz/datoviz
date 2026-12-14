/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope: per-attachment planning, uploads, compute passes and draw substitution        */
/*************************************************************************************************/

/*
 * Runs once per path attachment and emission attempt, after the attachment's draws are in the
 * FramePlan (see _scene_stage_attach_draw_facts in core/figure_emit.c).
 *
 * An eligible ENVELOPE attachment gets:
 *   - visual-level uploads: packed positions, the run table and six style rows, each skipped
 *     when the committed emitter already holds that content (producer stamps);
 *   - when its cache key is not the stamp of its instance buffer in the committed emitter:
 *     a params upload and the compute nodes P0, P1 x W, P2 x W, P3, P4 x W, P4 stamping the
 *     instance buffer with the key;
 *   - its draw metadata rewritten, in every non-picking render node, to the instanced envelope
 *     draw, which requires that stamp in the candidate emitter.
 *
 * An ineligible one keeps its STROKED draw unchanged and stages REQUEST_FAILED with the reason.
 * Everything is staged with the attempt and committed by commit_attach on success only.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"
#include "_scene.h"
#include "_scene_resource_key.h"
#include "_shader_registry.h"
#include "_visual_internal.h"
#include "core/panel_layout_internal.h"
#include "frame_plan/emit.h"
#include "frame_plan/frame_plan.h"
#include "path/envelope.h"
#include "path/line_mode.h"
#include "registry/registry.h"
#include "scene_emit/internal.h"
#include "scene_emit/path_dash.h"
#include "scene_emit/scale_stage.h"
#include "scene_emit/path_envelope.h"
#include "scene_emit/path_envelope_layout.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/derived_upload.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define ENV_STYLE_ROWS       6u
#define ENV_STYLE_ROW_BYTES  8u
#define ENV_MAX_DRAWS        16u



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct
{
    uint32_t node;  /* render node index */
    uint32_t visual; /* metadata index in that node */
} EnvDraw;

typedef struct
{
    char position[DVZ_SCENE_LABEL_SIZE];
    char runs[DVZ_SCENE_LABEL_SIZE];
    char style[DVZ_SCENE_LABEL_SIZE];
    char params[DVZ_SCENE_LABEL_SIZE];
    char slots[DVZ_SCENE_LABEL_SIZE];
    char instances[DVZ_SCENE_LABEL_SIZE];
} EnvKeys;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return the producer stamp of one resource in the committed emitter, or zero.
 *
 * @param emitter the committed emitter, may be NULL
 * @param key the resource key
 * @return the stamp
 */
static uint64_t _env_emitter_stamp(DvzFramePlanEmitter* emitter, const char* key)
{
    if (emitter == NULL)
        return 0;
    ResourceId* resource = _resource_find(&emitter->resources, key);
    return resource != NULL ? resource->producer_stamp : 0;
}



/**
 * Return the byte size of one resource in the committed emitter, or zero.
 *
 * @param emitter the committed emitter, may be NULL
 * @param key the resource key
 * @return the byte size
 */
static uint64_t _env_emitter_size(DvzFramePlanEmitter* emitter, const char* key)
{
    if (emitter == NULL)
        return 0;
    ResourceId* resource = _resource_find(&emitter->resources, key);
    return resource != NULL ? resource->byte_size : 0;
}



/**
 * Mix one 64-bit word into an FNV-1a hash.
 *
 * @param hash the running hash
 * @param value the word
 * @return the new hash
 */
static uint64_t _env_hash_u64(uint64_t hash, uint64_t value)
{
    for (uint32_t i = 0; i < 8; i++)
    {
        hash ^= (value >> (8u * i)) & 0xFFu;
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}



/**
 * Mix one string into an FNV-1a hash.
 *
 * @param hash the running hash
 * @param text the string
 * @return the new hash
 */
static uint64_t _env_hash_str(uint64_t hash, const char* text)
{
    for (const char* c = text; c != NULL && *c != '\0'; c++)
    {
        hash ^= (uint8_t)*c;
        hash *= UINT64_C(1099511628211);
    }
    return _env_hash_u64(hash, 0);
}



/**
 * Return the float bits of one value.
 *
 * @param value the float
 * @return its bits
 */
static uint32_t _env_bits(float value)
{
    uint32_t bits = 0;
    dvz_memcpy(&bits, sizeof(bits), &value, sizeof(value));
    return bits;
}



/**
 * Return the 2D grid of 128-wide workgroups for one invocation count.
 *
 * Mirrors the planner: gx = min(groups, 65535), gy = ceil(groups / gx).
 *
 * @param count invocation count
 * @param out output grid
 * @return false when the grid does not fit (the planner already refused such views)
 */
static bool _env_grid(uint64_t count, uint32_t out[3])
{
    uint64_t groups = (count + DVZ_PATH_ENVELOPE_WORKGROUP - 1) / DVZ_PATH_ENVELOPE_WORKGROUP;
    uint64_t gx = groups < 65535 ? groups : 65535;
    gx = gx > 0 ? gx : 1;
    uint64_t gy = groups > 0 ? (groups + gx - 1) / gx : 1;
    if (gy > 65535)
        return false;
    out[0] = (uint32_t)gx;
    out[1] = (uint32_t)gy;
    out[2] = 1;
    return true;
}



/**
 * Format the resource keys of one attachment.
 *
 * Visual-level buffers are shared by the visual's attachments; per-attachment buffers are keyed
 * by the panel, which holds one attachment of the visual (checked by the status query).
 *
 * @param figure the figure
 * @param visual the path visual
 * @param visual_index the scene visual index
 * @param panel the panel
 * @param out output keys
 * @return whether every key fits
 */
static bool _env_keys(
    const DvzFigure* figure, const DvzVisual* visual, uint32_t visual_index,
    const DvzPanel* panel, EnvKeys* out)
{
    char name[64];
    bool ok =
        _scene_visual_attr_resource_key(
            figure, visual, visual_index, "envelope_position", out->position,
            sizeof(out->position)) &&
        _scene_visual_attr_resource_key(
            figure, visual, visual_index, "envelope_runs", out->runs, sizeof(out->runs)) &&
        _scene_visual_attr_resource_key(
            figure, visual, visual_index, "envelope_style", out->style, sizeof(out->style));
    const char* roles[3] = {"envelope_params", "envelope_slots", "envelope_instances"};
    char* dst[3] = {out->params, out->slots, out->instances};
    for (uint32_t i = 0; ok && i < 3; i++)
    {
        ok = dvz_snprintf(name, sizeof(name), "%s_p%" PRIu64, roles[i], (uint64_t)panel->id) > 0 &&
             _scene_visual_attr_resource_key(
                 figure, visual, visual_index, name, dst[i], DVZ_SCENE_LABEL_SIZE);
    }
    return ok;
}



/**
 * Resolve the view of one attachment draw, exactly as the draw emission will.
 *
 * The matrices are the float32 values the common uniform will hold; the viewport and scissor
 * are the draw's physical rectangles.
 *
 * @param plan the FramePlan
 * @param render the render node
 * @param vi the metadata index
 * @param cfg the emission configuration
 * @param reach_px stroke reach that widens the clip domain, in physical pixels
 * @param out output view
 * @param out_empty set when the draw covers no pixel column
 * @return NONE, UNSUPPORTED_VIEW, or RESOURCE_LIMIT when the widened domain does not fit
 */
static DvzPathEnvelopeVerdict _env_view(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, uint32_t vi,
    const DvzFramePlanEmitConfig* cfg, double reach_px, DvzPathEnvelopeView* out, bool* out_empty)
{
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    *out_empty = false;
    DvzPathEnvelopeVerdict unsupported = {.reason = DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW};
    DvzControllerMode mode = render->u.render.controller_modes != NULL
                                 ? render->u.render.controller_modes[vi]
                                 : DVZ_CONTROLLER_APPLY;
    // The isotropic and view-projection modes carry flags or matrices the predicate does not
    // model; only the default APPLY chain and FIXED attachments are supported.
    if (mode != DVZ_CONTROLLER_APPLY && mode != DVZ_CONTROLLER_FIXED)
        return unsupported;

    // Same selection as the common set: per-visual MVP, else identity for FIXED or no MVP,
    // else the panel MVP.
    DvzMVP identity = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        identity.model[i][i] = 1.0f;
        identity.view[i][i] = 1.0f;
        identity.proj[i][i] = 1.0f;
    }
    const DvzMVP* mvp = &render->u.render.apply_mvp;
    if (render->u.render.visual_has_mvp != NULL && render->u.render.visual_has_mvp[vi])
        mvp = &render->u.render.visual_mvp[vi];
    else if (mode == DVZ_CONTROLLER_FIXED || !render->u.render.has_mvp)
        mvp = &identity;
    dvz_memcpy(out->model, sizeof(out->model), mvp->model, sizeof(mvp->model));
    dvz_memcpy(out->view, sizeof(out->view), mvp->view, sizeof(mvp->view));
    dvz_memcpy(out->proj, sizeof(out->proj), mvp->proj, sizeof(mvp->proj));

    DvzPanelDesc viewport = {0};
    DvzPanelDesc scissor = {0};
    if (!_scene_frame_plan_draw_rects(plan, render, vi, cfg, &viewport, &scissor) ||
        !(viewport.width > 0) || !(viewport.height > 0))
        return unsupported;
    return _path_envelope_view_domain(
        viewport.x, viewport.y, viewport.width, viewport.height, scissor.x, scissor.y,
        scissor.width, scissor.height, reach_px, out, out_empty);
}



/**
 * Return whether two attachment views are identical.
 *
 * @param a first view
 * @param b second view
 * @return whether every matrix bit and rectangle is equal
 */
static bool _env_view_equal(const DvzPathEnvelopeView* a, const DvzPathEnvelopeView* b)
{
    return memcmp(a->model, b->model, sizeof(a->model)) == 0 &&
           memcmp(a->view, b->view, sizeof(a->view)) == 0 &&
           memcmp(a->proj, b->proj, sizeof(a->proj)) == 0 && a->viewport_x == b->viewport_x &&
           a->viewport_y == b->viewport_y && a->viewport_width == b->viewport_width &&
           a->viewport_height == b->viewport_height && a->left == b->left && a->right == b->right;
}



/**
 * Append one storage upload node and return it.
 *
 * @param figure the figure, for fault injection
 * @param plan the FramePlan
 * @param key the resource key
 * @param offset byte offset
 * @param size byte size
 * @param tag data tag
 * @param data borrowed bytes, or NULL with `owned`
 * @param owned owned bytes, released by the plan
 * @param usage DRP2 buffer usage, 0 for the vertex default
 * @return the node, or NULL on failure
 */
static DvzFramePlanNode* _env_upload(
    const DvzFigure* figure, DvzFramePlan* plan, const char* key, uint64_t offset, uint64_t size,
    const char* tag, const void* data, void* owned, uint32_t usage)
{
    if (_scene_emit_payload_fault(figure, tag) ||
        !dvz_frame_plan_upload_bytes(plan, key, offset, size, tag, owned != NULL ? owned : data))
    {
        dvz_free(owned);
        return NULL;
    }
    DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
    node->u.upload.owned_data = owned;
    node->u.upload.buffer_usage = usage;
    return node;
}



/**
 * Append one envelope compute node with its bindings.
 *
 * @param plan the FramePlan
 * @param pass the pass
 * @param format the shader format
 * @param grid the workgroup grid
 * @param bindings the bindings
 * @param binding_count binding count
 * @return whether the node was appended
 */
static bool _env_compute(
    DvzFramePlan* plan, DvzPathEnvelopePass pass, DvzSceneShaderFormat format,
    const uint32_t grid[3], const DvzFramePlanComputeBinding* bindings, uint32_t binding_count)
{
    if (!dvz_frame_plan_compute(plan, _path_envelope_compute_key(pass), grid[0], grid[1], grid[2]))
        return false;
    DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
    node->u.compute.shader_format = format;
    if (format == DVZ_SCENE_SHADER_FORMAT_WGSL)
    {
        node->u.compute.shader_source = _path_envelope_compute_wgsl(pass);
    }
    else
    {
        node->u.compute.shader_source = _path_envelope_compute_glsl(pass);
        node->u.compute.spirv_key = _path_envelope_compute_key(pass);
    }
    if (node->u.compute.shader_source == NULL || binding_count > DVZ_SCENE_MAX_NODE_RESOURCES)
        return false;
    for (uint32_t i = 0; i < binding_count; i++)
    {
        node->u.compute.bindings[node->u.compute.binding_count++] = bindings[i];
        if (!dvz_frame_plan_compute_read(plan, bindings[i].resource_id))
            return false;
        if (bindings[i].access == DVZ_SCENE_COMPUTE_ACCESS_READ_WRITE &&
            !dvz_frame_plan_compute_write(plan, bindings[i].resource_id))
            return false;
    }
    return true;
}



/**
 * Fill one storage binding.
 *
 * @param binding binding index
 * @param key resource key
 * @param write whether the pass writes it
 * @param offset byte offset
 * @param size byte size
 * @param usage extra DRP2 usage
 * @return the binding
 */
static DvzFramePlanComputeBinding _env_binding(
    uint32_t binding, const char* key, bool write, uint64_t offset, uint64_t size, uint32_t usage)
{
    DvzFramePlanComputeBinding out = {0};
    out.binding = binding;
    dvz_strlcpy(out.resource_id, key, sizeof(out.resource_id));
    out.access = write ? DVZ_SCENE_COMPUTE_ACCESS_READ_WRITE : DVZ_SCENE_COMPUTE_ACCESS_READ;
    out.byte_offset = offset;
    out.byte_size = size;
    out.buffer_usage = usage;
    return out;
}



/**
 * Stage the exact STROKED draw of one ENVELOPE or AUTO attachment.
 *
 * The draws stay STROKED. A failed ENVELOPE request sets REQUEST_FAILED and logs an error once
 * per (attachment, reason); AUTO drawing STROKED is a decision, not a failure, and is logged
 * at debug level only.
 *
 * @param entry the status entry
 * @param requested the requested mode, ENVELOPE or AUTO
 * @param reason the reason
 * @param d0 first detail
 * @param d1 second detail
 */
static void _env_fallback(
    DvzPathLineAttachStatus* entry, DvzPathLineMode requested, DvzPathLineReason reason,
    uint64_t d0, uint64_t d1)
{
    DvzPathLineStatus status = {DVZ_STRUCT_INIT_FIELDS(DvzPathLineStatus)};
    status.requested = requested;
    status.effective = DVZ_PATH_LINE_STROKED;
    status.reason = reason;
    status.reason_detail[0] = d0;
    status.reason_detail[1] = d1;
    status.status_flags =
        requested == DVZ_PATH_LINE_ENVELOPE ? DVZ_PATH_LINE_STATUS_REQUEST_FAILED : 0;
    entry->staged = status;
    entry->staged_query = (DvzPathEnvelopeQueryFacts){0};
    if (entry->logged_reason != reason)
    {
        if (requested == DVZ_PATH_LINE_ENVELOPE)
            log_error(
                "path ENVELOPE attachment %" PRIu64 " draws STROKED: %s (%" PRIu64 ", %" PRIu64
                ")",
                entry->attach_serial, _path_line_reason_name(reason), d0, d1);
        else
            log_debug(
                "path AUTO attachment %" PRIu64 " draws STROKED: %s (%" PRIu64 ", %" PRIu64 ")",
                entry->attach_serial, _path_line_reason_name(reason), d0, d1);
        entry->logged_reason = reason;
    }
}



/**
 * Draw STROKED and record that the attempt needs the stroke bundle.
 *
 * The attachment's envelope buffers are retired by the figure's sweep, which sees the staged
 * STROKED status; the stroke bundle is built after planning if no earlier step built it. The
 * density warning is staged like any planned STROKED draw.
 *
 * @param figure the figure being emitted
 * @param visual the path visual
 * @param entry the status entry
 * @param reason the reason
 * @param d0 first detail
 * @param d1 second detail
 * @param known the valid view plan of an AUTO decision, reported with SPAN_KNOWN, or NULL
 * @return true
 */
static bool _env_fallback_attach(
    DvzFigure* figure, DvzVisual* visual, DvzPathLineAttachStatus* entry,
    DvzPathLineReason reason, uint64_t d0, uint64_t d1, const DvzPathEnvelopePlan* known)
{
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    if (line->envelope != NULL)
        line->envelope->stroke_attempt = figure->scene->emit_attempt_serial;
    entry->envelope_staged_capacity = 0;
    _env_fallback(entry, line->mode, reason, d0, d1);
    if (known != NULL)
    {
        entry->staged.status_flags |= DVZ_PATH_LINE_STATUS_SPAN_KNOWN;
        entry->staged.span_samples = known->span.span_samples;
        entry->staged.span_runs = known->span.span_runs;
    }
    _path_line_warn_stage(figure, visual, entry, known != NULL ? known->span.span_samples : 0);
    return true;
}



/**
 * Build the parameter records: record 0 for P0 and P3, record 1 + w for window w.
 *
 * @param plan the view plan, or a zeroed plan with slots = 1 for an empty span
 * @param left first domain column
 * @param right one past the last domain column
 * @param n row count
 * @param out output words, 64 per 256-byte record
 * @return whether every grid fits
 */
static bool _env_params(
    const DvzPathEnvelopePlan* plan, int64_t left, int64_t right, uint64_t n, uint32_t* out)
{
    const DvzPathEnvelopeSpan* span = &plan->span;
    uint32_t grid[3] = {0};
    uint32_t r_count = span->empty ? 0 : (uint32_t)(span->r_hi - span->r_lo + 1);
    for (uint64_t w = 0; w <= plan->window_count; w++)
    {
        uint32_t* rec = &out[w * (DVZ_PATH_ENVELOPE_PARAM_STRIDE / 4u)];
        uint64_t own_lo = span->p_lo, own_hi = span->p_hi + 1, base = 0;
        if (w == 0)
        {
            if (!_env_grid(plan->slots, grid))
                return false;
        }
        else
        {
            base = (plan->window_first + w - 1) * plan->window_samples;
            own_lo = span->p_lo > base ? span->p_lo : base;
            uint64_t end = base + plan->window_samples;
            own_hi = span->p_hi + 1 < end ? span->p_hi + 1 : end;
            if (!_env_grid(own_hi - own_lo, grid))
                return false;
        }
        (void)n;
        rec[0] = (uint32_t)span->p_lo;
        rec[1] = (uint32_t)span->p_hi;
        rec[2] = (uint32_t)own_lo;
        rec[3] = (uint32_t)own_hi;
        rec[4] = (uint32_t)base;
        rec[5] = (uint32_t)span->r_lo;
        rec[6] = r_count;
        rec[7] = (uint32_t)plan->bins;
        rec[8] = (uint32_t)plan->slots;
        rec[9] = (uint32_t)(int32_t)left;
        rec[10] = (uint32_t)(int32_t)right;
        rec[11] = (uint32_t)(int32_t)span->sigma;
        rec[12] = _env_bits(plan->projection.a);
        rec[13] = _env_bits(plan->projection.c);
        rec[14] = grid[0];
        rec[15] = 0;
    }
    return true;
}



/**
 * Return whether the committed emitter lacks the current positions, and which rows to upload.
 *
 * A range update rewrites only the dirty rows of content the emitter already holds; anything
 * else uploads every row.
 *
 * @param emitter the committed emitter, may be NULL
 * @param state the envelope state
 * @param keys the resource keys
 * @param n row count
 * @param out_first first row to upload
 * @param out_count rows to upload
 * @param out_require producer stamp a range update requires, 0 for a full upload
 * @return whether an upload is needed
 */
static bool _env_position_upload(
    DvzFramePlanEmitter* emitter, const DvzPathEnvelopeState* state, const EnvKeys* keys,
    uint64_t n, uint64_t* out_first, uint64_t* out_count, uint64_t* out_require)
{
    uint64_t staged_position = _env_emitter_stamp(emitter, keys->position);
    *out_first = 0;
    *out_count = 0;
    *out_require = 0;
    if (staged_position == state->position_stamp)
        return false;
    uint64_t bytes = DVZ_PATH_ENVELOPE_POSITION_BYTES * n;
    bool range = staged_position != 0 && staged_position == state->gpu_position_stamp &&
                 state->dirty_count > 0 && state->dirty_first + state->dirty_count <= n &&
                 _env_emitter_size(emitter, keys->position) >= bytes;
    *out_first = range ? state->dirty_first : 0;
    *out_count = range ? state->dirty_count : n;
    *out_require = range ? staged_position : 0;
    return true;
}



/**
 * Plan the visual-level uploads once per visual and attempt.
 *
 * @param figure the figure
 * @param plan the FramePlan
 * @param visual the path visual
 * @param state the envelope state
 * @param keys the resource keys
 * @param rgba uniform colour
 * @param width_px uniform physical width
 * @param need_positions whether the passes read positions
 * @return whether the uploads were appended
 */
static bool _env_visual_uploads(
    DvzFigure* figure, DvzFramePlan* plan, DvzVisual* visual, DvzPathEnvelopeState* state,
    const EnvKeys* keys, uint32_t rgba, float width_px, bool need_positions)
{
    DvzScene* scene = figure->scene;
    DvzFramePlanEmitter* emitter = scene->emitter;
    uint64_t attempt = scene->emit_attempt_serial;
    const DvzPathSeriesIndex* index = &state->index;
    const float* position = NULL;
    uint64_t n = 0;
    if (!_path_line_position(visual, &position, &n) || n != index->point_count)
        return false;

    // Positions: skip, range-update known content, or upload everything.
    // Each shared buffer is planned once per attempt, by the first attachment that needs it.
    uint64_t first = 0, count = 0, require = 0;
    if (need_positions && state->positions_attempt != attempt &&
        _env_position_upload(emitter, state, keys, n, &first, &count, &require))
    {
        const uint32_t usage = DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST;
        DvzFramePlanNode* node = _env_upload(
            figure, plan, keys->position, DVZ_PATH_ENVELOPE_POSITION_BYTES * first,
            DVZ_PATH_ENVELOPE_POSITION_BYTES * count, "envelope_position", &position[3 * first],
            NULL, usage);
        if (node == NULL)
            return false;
        node->u.upload.item_stride = DVZ_PATH_ENVELOPE_POSITION_BYTES;
        node->u.upload.require_stamp = require;
        node->u.upload.producer_stamp = state->position_stamp;
    }
    if (need_positions && state->positions_attempt != attempt)
    {
        state->positions_attempt = attempt;
        state->staged_position_stamp = state->position_stamp;
    }

    // Run table: (start, end) u32 pairs of every run.
    if (state->runs_attempt != attempt &&
        _env_emitter_stamp(emitter, keys->runs) != state->runs_stamp)
    {
        uint64_t runs = index->run_count > 0 ? index->run_count : 1;
        uint64_t bytes = DVZ_PATH_ENVELOPE_RUN_BYTES * runs;
        uint32_t* table = (uint32_t*)dvz_calloc(1, (size_t)bytes);
        if (table == NULL)
            return false;
        for (uint64_t r = 0; r < index->run_count; r++)
        {
            table[2 * r + 0] = (uint32_t)index->run_start[r];
            table[2 * r + 1] = (uint32_t)index->run_end[r];
        }
        DvzFramePlanNode* node = _env_upload(
            figure, plan, keys->runs, 0, bytes, "envelope_runs", NULL, table,
            DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST);
        if (node == NULL)
            return false;
        node->u.upload.producer_stamp = state->runs_stamp;
    }
    state->runs_attempt = attempt;

    // Style rows: the stamp is the content itself, colour bits then width bits.
    uint64_t style_stamp = ((uint64_t)rgba << 32) | _env_bits(width_px);
    if (state->style_attempt != attempt &&
        _env_emitter_stamp(emitter, keys->style) != style_stamp)
    {
        uint32_t* rows = (uint32_t*)dvz_calloc(ENV_STYLE_ROWS, ENV_STYLE_ROW_BYTES);
        if (rows == NULL)
            return false;
        for (uint32_t i = 0; i < ENV_STYLE_ROWS; i++)
        {
            rows[2 * i + 0] = rgba;
            rows[2 * i + 1] = _env_bits(width_px);
        }
        DvzFramePlanNode* node = _env_upload(
            figure, plan, keys->style, 0, ENV_STYLE_ROWS * ENV_STYLE_ROW_BYTES, "envelope_style",
            NULL, rows, 0);
        if (node == NULL)
            return false;
        node->u.upload.item_stride = ENV_STYLE_ROW_BYTES;
        node->u.upload.producer_stamp = style_stamp;
    }
    state->style_attempt = attempt;
    return true;
}



/**
 * Append the params upload and the 3W + 2 compute nodes of one view.
 *
 * @param figure the figure
 * @param plan the FramePlan
 * @param cfg the emission configuration
 * @param keys the resource keys
 * @param vplan the view plan (slots = 1 and no window for an empty span)
 * @param view the view
 * @param n row count
 * @param runs run count of the complete table
 * @param stamp the cache key, recorded on the instance buffer by the last pass
 * @return whether the nodes were appended
 */
static bool _env_compute_nodes(
    const DvzFigure* figure, DvzFramePlan* plan, const DvzFramePlanEmitConfig* cfg,
    const EnvKeys* keys, const DvzPathEnvelopePlan* vplan, const DvzPathEnvelopeView* view,
    uint64_t n, uint64_t runs, uint64_t stamp)
{
    const uint64_t record = DVZ_PATH_ENVELOPE_PARAM_STRIDE;
    const uint64_t record_bytes = 4u * DVZ_PATH_ENVELOPE_PARAM_WORDS;
    uint64_t params_bytes = record * (vplan->window_count + 1);
    uint32_t* params = (uint32_t*)dvz_calloc(1, (size_t)params_bytes);
    if (params == NULL)
        return false;
    if (!_env_params(vplan, view->left, view->right, n, params))
    {
        dvz_free(params);
        return false;
    }
    if (_env_upload(
            figure, plan, keys->params, 0, params_bytes, "envelope_params", NULL, params,
            DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST) == NULL)
        return false;

    DvzSceneShaderFormat format =
        cfg != NULL ? cfg->shader_format : DVZ_SCENE_SHADER_FORMAT_GLSL;
    uint64_t cap = vplan->capacity;
    uint64_t slot_bytes = DVZ_PATH_ENVELOPE_SLOT_BYTES * cap;
    uint64_t inst_bytes =
        DVZ_PATH_ENVELOPE_INSTANCE_BYTES * DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT * cap;
    uint64_t run_bytes = DVZ_PATH_ENVELOPE_RUN_BYTES * (runs > 0 ? runs : 1);
    const uint32_t vertex = DVZ_DRP2_BUFFER_USAGE_VERTEX;
    uint32_t grid[3] = {0};
    DvzFramePlanComputeBinding b[4];

    // P0: clear the slots.
    b[0] = _env_binding(0, keys->params, false, 0, record_bytes, 0);
    b[1] = _env_binding(3, keys->slots, true, 0, slot_bytes, 0);
    if (!_env_grid(vplan->slots, grid) ||
        !_env_compute(plan, DVZ_PATH_ENVELOPE_PASS_CLEAR, format, grid, b, 2))
        return false;

    // P1 then P2, one node per window, each on its own record and position window.
    DvzPathEnvelopePass reduce_passes[2] = {DVZ_PATH_ENVELOPE_PASS_REDUCE, DVZ_PATH_ENVELOPE_PASS_ARG};
    for (uint32_t p = 0; p < 2; p++)
    {
        for (uint64_t w = 0; w < vplan->window_count; w++)
        {
            const uint32_t* rec = &params[(w + 1) * (record / 4u)];
            uint64_t base = rec[4];
            uint64_t window_rows = n - base < vplan->window_samples ? n - base : vplan->window_samples;
            b[0] = _env_binding(0, keys->params, false, record * (w + 1), record_bytes, 0);
            b[1] = _env_binding(
                1, keys->position, false, DVZ_PATH_ENVELOPE_POSITION_BYTES * base,
                DVZ_PATH_ENVELOPE_POSITION_BYTES * window_rows, 0);
            b[2] = _env_binding(2, keys->runs, false, 0, run_bytes, 0);
            b[3] = _env_binding(3, keys->slots, true, 0, slot_bytes, 0);
            if (!_env_grid((uint64_t)rec[3] - rec[2], grid) ||
                !_env_compute(plan, reduce_passes[p], format, grid, b, 4))
                return false;
        }
    }

    // P3: emit four instances per slot. With no window it is also the stamping pass.
    b[0] = _env_binding(0, keys->params, false, 0, record_bytes, 0);
    b[1] = _env_binding(2, keys->runs, false, 0, run_bytes, 0);
    b[2] = _env_binding(3, keys->slots, true, 0, slot_bytes, 0);
    b[3] = _env_binding(4, keys->instances, true, 0, inst_bytes, vertex);
    if (!_env_grid(vplan->slots, grid) ||
        !_env_compute(plan, DVZ_PATH_ENVELOPE_PASS_EMIT, format, grid, b, 4))
        return false;
    DvzFramePlanNode* last = &plan->nodes[plan->count - 1];

    // P4: resolve the endpoints each window owns.
    for (uint64_t w = 0; w < vplan->window_count; w++)
    {
        const uint32_t* rec = &params[(w + 1) * (record / 4u)];
        uint64_t base = rec[4];
        uint64_t window_rows = n - base < vplan->window_samples ? n - base : vplan->window_samples;
        b[0] = _env_binding(0, keys->params, false, record * (w + 1), record_bytes, 0);
        b[1] = _env_binding(
            1, keys->position, false, DVZ_PATH_ENVELOPE_POSITION_BYTES * base,
            DVZ_PATH_ENVELOPE_POSITION_BYTES * window_rows, 0);
        b[2] = _env_binding(4, keys->instances, true, 0, inst_bytes, vertex);
        if (!_env_grid(DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT * vplan->slots, grid) ||
            !_env_compute(plan, DVZ_PATH_ENVELOPE_PASS_RESOLVE, format, grid, b, 3))
            return false;
        last = &plan->nodes[plan->count - 1];
    }
    last->u.compute.producer_stamp = stamp;
    dvz_strlcpy(
        last->u.compute.stamp_resource_id, keys->instances,
        sizeof(last->u.compute.stamp_resource_id));
    return true;
}



/**
 * Return the cache key of one attachment's instances.
 *
 * Covers the data the passes read (position and run content stamps), every parameter word
 * (affine bits, domain, span, run range, bins, slots, windows), the capacity and the buffer
 * keys. The style is read by the draw only and is not part of the key.
 *
 * @param state the envelope state
 * @param vplan the view plan
 * @param view the view
 * @param keys the resource keys
 * @return a non-zero key
 */
static uint64_t _env_cache_key(
    const DvzPathEnvelopeState* state, const DvzPathEnvelopePlan* vplan,
    const DvzPathEnvelopeView* view, const EnvKeys* keys)
{
    uint64_t h = UINT64_C(1469598103934665603);
    h = _env_hash_u64(h, state->position_stamp);
    h = _env_hash_u64(h, state->runs_stamp);
    h = _env_hash_u64(h, _env_bits(vplan->projection.a));
    h = _env_hash_u64(h, _env_bits(vplan->projection.c));
    h = _env_hash_u64(h, (uint64_t)view->left);
    h = _env_hash_u64(h, (uint64_t)view->right);
    h = _env_hash_u64(h, vplan->span.empty);
    h = _env_hash_u64(h, (uint64_t)(int64_t)vplan->span.sigma);
    h = _env_hash_u64(h, vplan->span.p_lo);
    h = _env_hash_u64(h, vplan->span.p_hi);
    h = _env_hash_u64(h, vplan->span.r_lo);
    h = _env_hash_u64(h, vplan->span.r_hi);
    h = _env_hash_u64(h, vplan->bins);
    h = _env_hash_u64(h, vplan->slots);
    h = _env_hash_u64(h, vplan->capacity);
    h = _env_hash_u64(h, vplan->window_samples);
    h = _env_hash_u64(h, vplan->window_first);
    h = _env_hash_u64(h, vplan->window_count);
    h = _env_hash_str(h, keys->position);
    h = _env_hash_str(h, keys->runs);
    h = _env_hash_str(h, keys->params);
    h = _env_hash_str(h, keys->slots);
    h = _env_hash_str(h, keys->instances);
    return h != 0 ? h : 1;
}



/**
 * Return the device limits that bound one envelope path in the current emission attempt.
 *
 * The portable WebGPU floor, lowered to the buffer size of the capabilities this attempt was
 * given when that is smaller, so a view accepted on one backend is accepted on every supported
 * one. The scene's default snapshot is not used: a smaller supplied snapshot refuses the
 * envelope before any allocation, and a later larger one recovers without a source edit.
 *
 * @param figure the figure being emitted
 * @return the limits
 */
static DvzPathEnvelopeLimits _env_limits(const DvzFigure* figure)
{
    return _path_envelope_limits_for(
        figure->emit_target_active ? figure->emit_max_buffer_size : 0);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the plan of a view that no row can reach.
 *
 * One cleared slot, four dead instances, P0 and P3 only. Shared by the producer and the query
 * so that both resolve the same work for an AUTO decision.
 *
 * @param projection the projection of the view, kept for the query blocker
 * @param committed_capacity slot capacity of the committed envelope buffers
 * @return the plan
 */
DvzPathEnvelopePlan _scene_path_envelope_empty_plan(
    const DvzPathEnvelopeProjection* projection, uint64_t committed_capacity)
{
    DvzPathEnvelopePlan vplan;
    dvz_memset(&vplan, sizeof(vplan), 0, sizeof(vplan));
    if (projection != NULL)
        vplan.projection = *projection;
    vplan.span.empty = true;
    vplan.slots = 1;
    vplan.capacity = committed_capacity > 0 ? committed_capacity : 1;
    vplan.submitted_instances = DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT;
    vplan.compute_passes = 2;
    vplan.gpu_bytes =
        (DVZ_PATH_ENVELOPE_SLOT_BYTES +
         DVZ_PATH_ENVELOPE_INSTANCE_BYTES * DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT) *
            vplan.capacity +
        DVZ_PATH_ENVELOPE_PARAM_STRIDE;
    return vplan;
}



/**
 * Count requested bytes and objects whose committed GPU buffer is absent or too small.
 *
 * @param emitter committed emitter
 * @param key buffer key
 * @param needed requested size
 * @param bytes accumulated requested allocation bytes
 * @param count accumulated buffer allocation count
 */
static void _env_auto_allocation(
    DvzFramePlanEmitter* emitter, const char* key, uint64_t needed,
    uint64_t* bytes, uint32_t* count)
{
    if (needed > 0 && _env_emitter_size(emitter, key) < needed)
    {
        *bytes += needed;
        (*count)++;
    }
}



/**
 * Collect representation-specific costs without preparing or warming a source/layout cache.
 *
 * @param figure figure
 * @param panel panel
 * @param visual eligible path with an already resolved index/style
 * @param entry committed attachment history
 * @param vplan already resolved view plan
 * @param view current view
 * @param render actual current draw settings
 * @param screen_scale chosen context scale
 * @param in_attempt whether to include CPU preparation actually performed in this attempt
 * @param out copied facts, borrowed pointers excluded
 * @return whether the facts were available
 */
bool _scene_path_envelope_auto_collect(
    const DvzFigure* figure, const DvzPanel* panel, DvzVisual* visual,
    const DvzPathLineAttachStatus* entry, const DvzPathEnvelopePlan* vplan,
    const DvzPathEnvelopeView* view, const DvzPathAutoRenderFacts* render, float screen_scale,
    bool in_attempt, DvzPathAutoInput* out)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(panel);
    ANN(visual);
    ANN(vplan);
    ANN(view);
    ANN(render);
    ANN(out);
    DvzScene* scene = figure->scene;
    const DvzPathEnvelopeState* state = _visual_family_state(visual)->path.line.envelope;
    if (state == NULL || visual < scene->visuals || visual >= scene->visuals + scene->visual_count)
        return false;
    uint32_t vi = (uint32_t)(visual - scene->visuals);
    EnvKeys keys = {0};
    if (!_env_keys(figure, visual, vi, panel, &keys))
        return false;
    const float* position = NULL;
    uint64_t n = 0;
    if (!_path_line_position(visual, &position, &n))
        return false;
    DvzFramePlanEmitter* emitter = scene->emitter;
    DvzPathAutoInput in = {0};
    // A single-attachment measurement cannot price a mixed representation: another draw may
    // still require the shared STROKED rebuild. Count hidden attachments conservatively too.
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        const DvzFigure* f = &scene->figures[fi];
        if (f->scene != scene)
            continue;
        for (uint32_t pi = 0; pi < f->panel_count; pi++)
        {
            const DvzPanel* p = &f->panels[pi];
            if (p->figure != f)
                continue;
            for (uint32_t ai = 0; ai < p->visual_count; ai++)
                if (p->visuals[ai].visual == visual)
                    in.attachment_count++;
        }
    }
    in.work_known = true;
    in.span_samples = vplan->span.span_samples;
    in.slots = vplan->slots;
    in.capacity = vplan->capacity;
    in.windows = vplan->window_count;
    if (!state->scan.valid || !state->scan.uniform_width || !state->scan.uniform_color ||
        state->index.singleton_count != 0 || state->index.finite_count < state->index.run_count)
        return false;
    in.stroke_segments = state->index.finite_count - state->index.run_count;
    in.cache_hit =
        _env_emitter_stamp(emitter, keys.instances) == _env_cache_key(state, vplan, view, &keys);
    in.committed_envelope = entry != NULL && entry->has_committed &&
                            entry->committed.effective == DVZ_PATH_LINE_ENVELOPE;
    in.render = *render;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    _path_auto_render_style(
        &in.render, path->cap_start, path->cap_end, path->join, path->miter_limit);
    uint32_t rgba = state->scan.rgba;
    float width = state->scan.width;
    in.render.width_px = (double)(float)((double)width * screen_scale);
    bool setup_ready = entry != NULL && entry->has_committed &&
        entry->committed.effective == DVZ_PATH_LINE_ENVELOPE &&
        (entry->committed.status_flags & DVZ_PATH_LINE_STATUS_GPU_STATE_DROPPED) == 0 &&
        _env_emitter_stamp(emitter, keys.instances) != 0 &&
        _path_auto_render_same(&entry->layout.auto_render, &in.render);
    in.setup_draws = setup_ready ? 0 : in.render.draws;
    // Include work actually performed by the real emission. Query setup has already warmed
    // its source caches, so the next emission will not repeat that CPU preparation.
    if (in_attempt && state->auto_cost_attempt == scene->emit_attempt_serial)
    {
        in.prepare_samples = state->auto_prepare_samples;
        in.style_samples = state->auto_style_samples;
    }

    uint64_t first = 0, count = 0, require = 0;
    if (!vplan->span.empty &&
        _env_position_upload(emitter, state, &keys, n, &first, &count, &require))
        in.cold_bytes += DVZ_PATH_ENVELOPE_POSITION_BYTES * count;
    uint64_t runs = state->index.run_count > 0 ? state->index.run_count : 1;
    if (_env_emitter_stamp(emitter, keys.runs) != state->runs_stamp)
        in.cold_bytes += DVZ_PATH_ENVELOPE_RUN_BYTES * runs;
    uint64_t style_stamp = ((uint64_t)rgba << 32) | _env_bits((float)in.render.width_px);
    if (_env_emitter_stamp(emitter, keys.style) != style_stamp)
        in.cold_bytes += ENV_STYLE_ROWS * ENV_STYLE_ROW_BYTES;
    uint64_t params = DVZ_PATH_ENVELOPE_PARAM_STRIDE * (vplan->window_count + 1);
    if (!in.cache_hit)
        in.cold_bytes += params;
    _env_auto_allocation(emitter, keys.runs, DVZ_PATH_ENVELOPE_RUN_BYTES * runs,
                         &in.allocation_bytes, &in.allocation_count);
    if (!vplan->span.empty)
        _env_auto_allocation(emitter, keys.position, DVZ_PATH_ENVELOPE_POSITION_BYTES * n,
                             &in.allocation_bytes, &in.allocation_count);
    _env_auto_allocation(emitter, keys.style, ENV_STYLE_ROWS * ENV_STYLE_ROW_BYTES,
                         &in.allocation_bytes, &in.allocation_count);
    if (!in.cache_hit)
    {
        _env_auto_allocation(emitter, keys.params, params,
                             &in.allocation_bytes, &in.allocation_count);
        _env_auto_allocation(emitter, keys.slots, DVZ_PATH_ENVELOPE_SLOT_BYTES * vplan->capacity,
                             &in.allocation_bytes, &in.allocation_count);
        _env_auto_allocation(
            emitter, keys.instances,
            DVZ_PATH_ENVELOPE_INSTANCE_BYTES * DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT * vplan->capacity,
            &in.allocation_bytes, &in.allocation_count);
    }
    in.cold_alloc = in.allocation_count > 0;

    // The eligible AUTO series is an open stroked path. Its exact nine payload sizes follow
    // the same finite-edge count as lowering; CPU rebuild work is charged over all source rows.
    const DvzPathGpuCache* stroke = &_visual_family_state(visual)->path.gpu;
    bool rebuild = stroke->dirty || stroke->invalid_skip || stroke->content_serial == 0 ||
                   _scene_visual_attrs_dirty(visual);
    bool upload = rebuild || _path_stroke_upload_uncommitted(visual);
    in.stroke_rebuild_samples = rebuild ? n : 0;
    const char* names[] = {"position_start", "position", "position_end", "position_next", "color",
                           "line_width", "path_flags", "path_distance", "index"};
    const uint64_t strides[] = {12, 12, 12, 12, sizeof(DvzColor),
                                DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float), sizeof(uint32_t),
                                DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float), sizeof(uint32_t)};
    uint64_t vertices = 4 * in.stroke_segments;
    for (uint32_t i = 0; i < 9; i++)
    {
        char key[DVZ_SCENE_LABEL_SIZE];
        uint64_t rows = i == 8 ? 6 * in.stroke_segments : vertices;
        uint64_t bytes = 0;
        if (_dvz_mul_u64_overflows(rows, strides[i], &bytes) ||
            !_scene_visual_attr_resource_key(figure, visual, vi, names[i], key, sizeof(key)))
            return false;
        if (upload)
            in.stroke_upload_bytes += bytes;
        _env_auto_allocation(emitter, key, bytes,
                             &in.stroke_allocation_bytes, &in.stroke_allocation_count);
    }
    // A missing destination without a pending bundle is not a priced valid alternative.
    if (in.stroke_allocation_count > 0 && !upload)
        in.work_known = false;
    *out = in;
    return true;
}



/**
 * Decide from the canonical nonmutating work collector.
 *
 * @param figure figure
 * @param panel panel
 * @param visual path visual
 * @param entry committed attachment history
 * @param vplan current view plan
 * @param view current view
 * @param exec verified execution scope
 * @param render actual current draw settings
 * @param screen_scale scale of the chosen context
 * @param out decision
 * @return whether the facts could be resolved
 */
bool _scene_path_envelope_auto_decide(
    const DvzFigure* figure, const DvzPanel* panel, DvzVisual* visual,
    const DvzPathLineAttachStatus* entry, const DvzPathEnvelopePlan* vplan,
    const DvzPathEnvelopeView* view, const DvzSceneExecKey* exec,
    const DvzPathAutoRenderFacts* render, float screen_scale, DvzPathAutoDecision* out)
{
    DvzPathAutoInput input = {0};
    if (!_scene_path_envelope_auto_collect(
            figure, panel, visual, entry, vplan, view, render, screen_scale, false, &input))
        return false;
    *out = _path_auto_decide(_path_auto_profile_for(figure->scene, exec, &input.render), &input);
    return true;
}


/**
 * Plan the representation of one path attachment for the current emission attempt.
 *
 * @param figure the figure being emitted
 * @param plan the FramePlan, with the attachment's draws already planned
 * @param panel the panel holding the attachment
 * @param attach the attachment
 * @param cfg the emission configuration
 * @return false on failure, which fails the emission
 */
bool _scene_path_visual_plan_attach(
    DvzFigure* figure, DvzFramePlan* plan, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzFramePlanEmitConfig* cfg)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(plan);
    ANN(panel);
    ANN(attach);
    DvzVisual* visual = attach->visual;
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
        return true;
    if (_visual_family_state(visual)->path.rectangle_paint &&
        (attach->coord_space != DVZ_VISUAL_COORD_DATA || panel->camera || panel->arcball ||
         panel->fly || panel->coord_transform.kind != DVZ_COORD_TRANSFORM_NONE))
    {
        log_error("rectangle paint requires affine 2D DATA coordinates");
        return false;
    }
    DvzScene* scene = figure->scene;
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    DvzPathLineAttachStatus* entry = _path_line_status_find(line, attach->attach_serial);
    if (entry == NULL || entry->staged_attempt != scene->emit_attempt_serial)
        return false;
    if (entry->decided)
        return true;
    entry->decided = true;

    // Collect the attachment's draws: every render node may hold it once (opaque, surface
    // capture). A picking draw would write authored IDs from the stroked lane, which an
    // effective envelope must never expose, so any picking draw forces the exact STROKED
    // fallback below, before any effect.
    uint64_t attempt = scene->emit_attempt_serial;
    EnvDraw draws[ENV_MAX_DRAWS];
    uint32_t draw_count = 0;
    uint32_t picking_draws = 0;
    uint32_t scaled_draws = 0;
    bool too_many = false;
    uint32_t visual_index = UINT32_MAX;
    for (uint32_t ni = 0; ni < plan->count; ni++)
    {
        const DvzFramePlanNode* node = &plan->nodes[ni];
        if (node->type != DVZ_FRAME_PLAN_NODE_RENDER)
            continue;
        for (uint32_t vi = 0; vi < node->u.render.visual_count; vi++)
        {
            const DvzFramePlanVisualMeta* meta = &node->u.render.visual_metadata[vi];
            if (meta->source_attach_serial != attach->attach_serial)
                continue;
            if (meta->scale_signature != 0)
                scaled_draws++;
            if (node->u.render.picking)
            {
                picking_draws++;
                continue;
            }
            visual_index = meta->visual_index;
            if (draw_count == ENV_MAX_DRAWS)
                too_many = true;
            else
                draws[draw_count++] = (EnvDraw){ni, vi};
        }
    }
    if (visual_index == UINT32_MAX)
        return true;

    DvzPathAutoRenderFacts render_facts = {0};
    for (uint32_t d = 0; d < draw_count; d++)
        if (!_scene_path_auto_render_accumulate(
                plan, &plan->nodes[draws[d].node], draws[d].visual, cfg, &render_facts))
            return false;
    entry->staged_layout.auto_render = render_facts;

    // A dashed path draws STROKED in every mode (the envelope refuses it with DASHED below);
    // its non-picking draws read per-view GPU arcs.
    if (!_scene_path_dash_plan_attach(
            figure, plan, panel, visual, entry, attach->attach_serial, cfg))
        return false;

    if (!_path_line_uses_envelope(line->mode))
    {
        // Leaving ENVELOPE: the figure's sweep retires what the last envelope draw left.
        entry->envelope_staged_capacity = 0;
        if (line->mode == DVZ_PATH_LINE_STROKED)
            _path_line_warn_stage(figure, visual, entry, 0);
        return true;
    }

    EnvKeys keys = {0};
    if (!_env_keys(figure, visual, visual_index, panel, &keys))
        return false;
    if (picking_draws > 0)
        return _env_fallback_attach(
            figure, visual, entry, DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, picking_draws, 0,
            NULL);
    // Nonlinear axes: the attachment draws the stroke bundle of its scaled geometry variant.
    // The envelope reduces source positions, so it would not match that geometry.
    if (scaled_draws > 0)
        return _env_fallback_attach(
            figure, visual, entry, DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, scaled_draws, 0, NULL);
    DvzPathEnvelopeState* state = line->envelope;
    if (state == NULL)
        return _env_fallback_attach(
            figure, visual, entry, DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, 0, 0, NULL);

    // View-independent eligibility and limits, resolved once per attempt before any stroke
    // payload was built. A failed index build fails the emission and keeps its retry demand.
    DvzPathEnvelopeLimits limits = _env_limits(figure);
    DvzPathEnvelopeVerdict verdict = {0};
    DvzPathEnvelopeSeriesResult series =
        _path_envelope_resolve_series(visual, &limits, attempt, &verdict);
    if (series == DVZ_PATH_ENVELOPE_SERIES_FAILED)
    {
        log_error(
            "path ENVELOPE attachment %" PRIu64 ": the series index could not be built",
            attach->attach_serial);
        return false;
    }
    if (series != DVZ_PATH_ENVELOPE_SERIES_ELIGIBLE)
        return _env_fallback_attach(
            figure, visual, entry, verdict.reason, verdict.detail[0], verdict.detail[1], NULL);
    if (too_many)
        return _env_fallback_attach(
            figure, visual, entry, DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, draw_count,
            ENV_MAX_DRAWS, NULL);

    DvzPathEnvelopeStyle style = {0};
    uint32_t rgba = 0;
    float width = 0.0f;
    (void)_path_envelope_style_facts(visual, state, &style, &rgba, &width);
    const DvzPathState* path = &_visual_family_state(visual)->path;
    // The physical width is formed in double and must fit a finite float32 before the style
    // row narrows it; a width that does not is a RESOURCE_LIMIT, never an infinite float.
    double width_px_d = (double)width * (double)_scene_screen_scale(figure);
    if (!isfinite(width_px_d) || !(width_px_d >= 0.0) || width_px_d > (double)FLT_MAX)
        return _env_fallback_attach(
            figure, visual, entry, DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, UINT64_MAX,
            UINT64_MAX, NULL);
    float width_px = (float)width_px_d;
    double reach = _path_envelope_blocker_reach(path->cap_start, path->cap_end, width_px_d);
    // NaN marks an unsupported cap type; an infinite reach is a resource limit, checked below.
    if (isnan(reach))
        return _env_fallback_attach(
            figure, visual, entry, DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, 0, 0, NULL);

    // One view for all the attachment's draws.
    DvzPathEnvelopeView view = {0};
    bool empty = false;
    for (uint32_t d = 0; d < draw_count; d++)
    {
        DvzPathEnvelopeView v = {0};
        bool e = false;
        DvzPathEnvelopeVerdict vv =
            _env_view(plan, &plan->nodes[draws[d].node], draws[d].visual, cfg, reach, &v, &e);
        if (vv.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT)
            return _env_fallback_attach(
                figure, visual, entry, vv.reason, vv.detail[0], vv.detail[1], NULL);
        if (vv.reason == DVZ_PATH_LINE_REASON_NONE && d > 0 &&
            (e != empty || !_env_view_equal(&v, &view)))
            vv.reason = DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW;
        if (vv.reason != DVZ_PATH_LINE_REASON_NONE)
            return _env_fallback_attach(
                figure, visual, entry, vv.reason, d, draw_count, NULL);
        view = v;
        empty = e;
    }

    const float* position = NULL;
    uint64_t n = 0;
    if (!_path_line_position(visual, &position, &n))
        return false;
    DvzPathEnvelopePlan vplan = {0};
    if (!empty)
    {
        vplan = _path_envelope_plan_view(
            &state->index, position, &view, &limits, entry->envelope_capacity);
        if (vplan.verdict.reason != DVZ_PATH_LINE_REASON_NONE)
            return _env_fallback_attach(
                figure, visual, entry, vplan.verdict.reason, vplan.verdict.detail[0],
                vplan.verdict.detail[1], NULL);
        empty = vplan.span.empty;
    }
    if (empty)
    {
        // Nothing can reach the draw: one cleared slot, four dead instances, P0 and P3 only.
        DvzPathEnvelopeProjection projection = vplan.projection;
        vplan = _scene_path_envelope_empty_plan(&projection, entry->envelope_capacity);
    }

    // The draw count is a uint32: refuse before any upload rather than narrow it.
    if (vplan.submitted_instances == 0 || vplan.submitted_instances > UINT32_MAX)
        return _env_fallback_attach(
            figure, visual, entry, DVZ_PATH_LINE_REASON_RESOURCE_LIMIT,
            vplan.submitted_instances, UINT32_MAX, NULL);

    DvzPathAutoInput input = {0};
    if (!_scene_path_envelope_auto_collect(
            figure, panel, visual, entry, &vplan, &view, &render_facts,
            _scene_screen_scale(figure), true, &input))
        return false;
    entry->staged_layout.auto_render = input.render;
    if (scene->test.auto_observe != NULL)
        scene->test.auto_observe(
            visual->id, attach->attach_serial, line->mode, &input, scene->test.auto_observe_data);
    // AUTO: the plan is valid, so the measured decision runs before any upload or compute node.
    if (line->mode == DVZ_PATH_LINE_AUTO)
    {
        DvzPathAutoDecision decision = {0};
        decision = _path_auto_decide(_path_auto_profile_for(scene, &figure->emit_exec, &input.render), &input);
        if (decision.effective != DVZ_PATH_LINE_ENVELOPE)
            return _env_fallback_attach(
                figure, visual, entry, decision.reason, decision.detail[0], decision.detail[1],
                &vplan);
    }

    if (!_env_visual_uploads(figure, plan, visual, state, &keys, rgba, width_px, !empty))
        return false;

    uint64_t stamp = _env_cache_key(state, &vplan, &view, &keys);
    bool cached = _env_emitter_stamp(scene->emitter, keys.instances) == stamp;
    if (!cached &&
        !_env_compute_nodes(figure, plan, cfg, &keys, &vplan, &view, n, state->index.run_count, stamp))
        return false;

    // Substitute every non-picking draw of the attachment.
    for (uint32_t d = 0; d < draw_count; d++)
    {
        DvzFramePlanVisualMeta* meta =
            &plan->nodes[draws[d].node].u.render.visual_metadata[draws[d].visual];
        meta->path_envelope_stamp = stamp;
        meta->path_envelope_instance_count = (uint32_t)vplan.submitted_instances;
        dvz_strlcpy(
            meta->path_envelope_instance_id, keys.instances,
            sizeof(meta->path_envelope_instance_id));
        dvz_strlcpy(
            meta->path_envelope_style_id, keys.style, sizeof(meta->path_envelope_style_id));
    }

    DvzPathLineStatus status = {DVZ_STRUCT_INIT_FIELDS(DvzPathLineStatus)};
    status.requested = line->mode;
    status.effective = DVZ_PATH_LINE_ENVELOPE;
    status.reason = DVZ_PATH_LINE_REASON_NONE;
    status.status_flags = DVZ_PATH_LINE_STATUS_SPAN_KNOWN;
    status.submitted_samples = vplan.span.span_samples;
    status.submitted_segments = vplan.submitted_instances;
    status.submitted_runs = vplan.span.span_runs;
    status.span_samples = vplan.span.span_samples;
    status.span_runs = vplan.span.span_runs;
    status.envelope_slots = vplan.slots;
    status.submitted_instances = vplan.submitted_instances;
    // Passes this emission ran: zero when the committed instances were reused.
    status.compute_passes = cached ? 0 : 3 * vplan.window_count + 2;
    status.envelope_gpu_bytes = vplan.gpu_bytes;
    entry->staged = status;
    entry->envelope_staged_capacity = vplan.capacity;
    entry->logged_reason = DVZ_PATH_LINE_REASON_NONE;

    // The query blocker reproduces this view; an empty draw blocks nothing.
    DvzPathEnvelopeQueryFacts facts = {0};
    if (!vplan.span.empty || vplan.projection.alpha != 0.0)
    {
        double target_w = cfg != NULL && cfg->target_width > 0 ? cfg->target_width : 0.0;
        double target_h = cfg != NULL && cfg->target_height > 0 ? cfg->target_height : 0.0;
        facts.valid = vplan.projection.alpha != 0.0 && figure->width > 0 && figure->height > 0 &&
                      target_w > 0.0 && target_h > 0.0;
        facts.alpha = vplan.projection.alpha;
        facts.beta = vplan.projection.beta;
        facts.gamma = vplan.projection.gamma;
        facts.delta = vplan.projection.delta;
        facts.e_x = vplan.projection.e_x;
        facts.e_y = vplan.projection.e_y;
        facts.width_px = width_px;
        facts.flip_y = 2.0 * view.viewport_y + view.viewport_height;
        facts.px_per_logical_x = facts.valid ? target_w / (double)figure->width : 0.0;
        facts.px_per_logical_y = facts.valid ? target_h / (double)figure->height : 0.0;
    }
    entry->staged_query = facts;
    return true;
}



/*************************************************************************************************/
/*  Representation and resource lifecycle                                                        */
/*************************************************************************************************/

/* The stroke bundle of a path: every payload of _path_stroke_upload_payloads(). The material
 * parameters are shared with the envelope draw and are not part of it. */
static const char* const ENV_STROKE_PAYLOADS[] = {
    "position_start", "position",   "position_end",  "position_next", "color",
    "line_width",     "path_flags", "path_distance", "index",
};
#define ENV_STROKE_PAYLOAD_COUNT (sizeof(ENV_STROKE_PAYLOADS) / sizeof(ENV_STROKE_PAYLOADS[0]))

/* Envelope resource roles, as formatted by _env_keys(). */
typedef enum
{
    ENV_ROLE_POSITION = 0,
    ENV_ROLE_RUNS,
    ENV_ROLE_STYLE,
    ENV_ROLE_PARAMS,
    ENV_ROLE_SLOTS,
    ENV_ROLE_INSTANCES,
    ENV_ROLE_COUNT,
} EnvRole;

static const char* const ENV_ROLE_NAMES[ENV_ROLE_COUNT] = {
    "position", "runs", "style", "params", "slots", "instances",
};



/**
 * Resolve whether a visual's derived uploads must build the expanded stroke bundle now.
 *
 * Runs before any stroke payload is allocated. A STROKED path, or an ENVELOPE path that no
 * attachment can draw as an envelope (ineligible series or a series over this attempt's
 * limits), builds it now. An eligible ENVELOPE path defers it: the attachments resolve their
 * views first and _scene_path_envelope_finish_plan() builds it only if one falls back.
 *
 * @param figure the figure being emitted
 * @param visual the visual
 * @return BUILD, DEFER, or FAILED when the series index could not be built
 */
DvzPathStrokeNeed _scene_path_envelope_stroke_need(const DvzFigure* figure, DvzVisual* visual)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_PATH)
        return DVZ_PATH_STROKE_NEED_BUILD;
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    DvzPathEnvelopeState* state = line->envelope;
    if (!_path_line_uses_envelope(line->mode) || state == NULL)
        return DVZ_PATH_STROKE_NEED_BUILD;
    uint64_t attempt = figure->scene->emit_attempt_serial;
    DvzPathEnvelopeLimits limits = _env_limits(figure);
    DvzPathEnvelopeVerdict verdict = {0};
    switch (_path_envelope_resolve_series(visual, &limits, attempt, &verdict))
    {
    case DVZ_PATH_ENVELOPE_SERIES_ELIGIBLE:
        return DVZ_PATH_STROKE_NEED_DEFER;
    case DVZ_PATH_ENVELOPE_SERIES_FAILED:
        return DVZ_PATH_STROKE_NEED_FAILED;
    default:
        // Every attachment draws the exact STROKED fallback: the caller builds it now.
        state->stroke_attempt = attempt;
        state->stroke_built_attempt = attempt;
        return DVZ_PATH_STROKE_NEED_BUILD;
    }
}



/**
 * Build and append the stroke bundle of an ENVELOPE path after some attachment fell back.
 *
 * Same payloads and staging as the derived-upload step. The draw metadata was resolved before
 * the bundle existed, so the vertex and index counts of the visual's STROKED draws are set
 * from the built bundle; substituted envelope draws keep theirs.
 *
 * @param figure the figure being emitted
 * @param plan the FramePlan
 * @param visual the path visual
 * @param visual_index the scene visual index
 * @return whether the bundle was built and appended
 */
static bool _env_build_stroke(
    const DvzFigure* figure, DvzFramePlan* plan, DvzVisual* visual, uint32_t visual_index)
{
    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering) ||
        lowering.renderable_kind != DVZ_RENDERABLE_PATH_STROKE)
        return false;
    DvzVisualUploadPayload payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
    uint32_t payload_count = 0;
    if (!_path_stroke_derived_upload_payloads(
            visual, lowering.needs_vector_params_sync, _scene_visual_attrs_dirty(visual),
            payloads, &payload_count))
        return false;
    if (payload_count > 0)
    {
        if (!_scene_emit_visual_buffer_payloads(
                figure, plan, visual, visual_index, payloads, payload_count, 0))
            return false;
        _path_stroke_upload_stage(visual);
    }
    const DvzPathGpuCache* cache = &_visual_family_state(visual)->path.gpu;
    if (cache->vertex_count > UINT32_MAX || cache->index_count > UINT32_MAX)
        return false;
    for (uint32_t ni = 0; ni < plan->count; ni++)
    {
        DvzFramePlanNode* node = &plan->nodes[ni];
        if (node->type != DVZ_FRAME_PLAN_NODE_RENDER)
            continue;
        for (uint32_t vi = 0; vi < node->u.render.visual_count; vi++)
        {
            DvzFramePlanVisualMeta* meta = &node->u.render.visual_metadata[vi];
            // Scaled attachments keep the counts of their own variant bundle.
            if (meta->visual_index != visual_index || meta->source_attach_serial == 0 ||
                meta->path_envelope_stamp != 0 || meta->scale_signature != 0)
                continue;
            meta->vertex_count = (uint32_t)cache->vertex_count;
            meta->index_count = (uint32_t)cache->index_count;
        }
    }
    return true;
}



/**
 * Retire the resident stroke bundle of a visual, all payloads or none.
 *
 * @param figure the figure being emitted
 * @param plan the FramePlan
 * @param visual the path visual
 * @param visual_index the scene visual index
 * @param out_more set when the plan had no room left; the retirement waits for a later emission
 * @return false only when a key cannot be formatted
 */
static bool _env_retire_stroke(
    const DvzFigure* figure, DvzFramePlan* plan, const DvzVisual* visual, uint32_t visual_index,
    bool* out_more)
{
    if (plan->retirement_count + ENV_STROKE_PAYLOAD_COUNT > DVZ_FRAME_PLAN_MAX_RETIREMENTS)
    {
        *out_more = true;
        return true;
    }
    for (uint32_t i = 0; i < ENV_STROKE_PAYLOAD_COUNT; i++)
    {
        char key[DVZ_SCENE_LABEL_SIZE];
        if (!_scene_visual_attr_resource_key(
                figure, visual, visual_index, ENV_STROKE_PAYLOADS[i], key, sizeof(key)) ||
            !_frame_plan_retire_resource(plan, key, DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER, 0))
            return false;
    }
    return true;
}



/**
 * Parse an envelope resource key `v<visual>_envelope_<role>[_p<panel>]`.
 *
 * @param key the emitter resource key
 * @param out_visual output scene visual index
 * @param out_role output role
 * @param out_panel output panel id, zero for visual-level roles
 * @return whether the key is an envelope key
 */
static bool _env_parse_key(
    const char* key, uint32_t* out_visual, EnvRole* out_role, uint64_t* out_panel)
{
    const char* c = key;
    if (c == NULL || *c++ != 'v' || *c < '0' || *c > '9')
        return false;
    uint64_t visual = 0;
    while (*c >= '0' && *c <= '9')
    {
        visual = 10 * visual + (uint64_t)(*c++ - '0');
        if (visual >= DVZ_SCENE_MAX_VISUALS)
            return false;
    }
    const char* prefix = "_envelope_";
    size_t prefix_len = strlen(prefix);
    if (strncmp(c, prefix, prefix_len) != 0)
        return false;
    c += prefix_len;
    for (uint32_t r = 0; r < ENV_ROLE_COUNT; r++)
    {
        size_t len = strlen(ENV_ROLE_NAMES[r]);
        if (strncmp(c, ENV_ROLE_NAMES[r], len) != 0)
            continue;
        const char* rest = c + len;
        uint64_t panel = 0;
        if (r < ENV_ROLE_PARAMS)
        {
            if (*rest != '\0')
                continue;
        }
        else
        {
            if (rest[0] != '_' || rest[1] != 'p' || rest[2] < '0' || rest[2] > '9')
                continue;
            rest += 2;
            while (*rest >= '0' && *rest <= '9')
            {
                uint64_t digit = (uint64_t)(*rest++ - '0');
                if (panel > (UINT64_MAX - digit) / 10)
                    return false;
                panel = 10 * panel + digit;
            }
            if (*rest != '\0')
                continue;
        }
        *out_visual = (uint32_t)visual;
        *out_role = (EnvRole)r;
        *out_panel = panel;
        return true;
    }
    return false;
}



/**
 * Return the envelope state of a scene visual that currently requests ENVELOPE and is visible.
 *
 * @param scene the scene
 * @param visual_index the scene visual index
 * @return the state, or NULL
 */
static DvzPathEnvelopeState* _env_live_state(DvzScene* scene, uint32_t visual_index)
{
    if (visual_index >= scene->visual_count)
        return NULL;
    DvzVisual* visual = &scene->visuals[visual_index];
    if (visual->scene != scene || visual->type != DVZ_VISUAL_TYPE_PATH || !visual->visible)
        return NULL;
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    return _path_line_uses_envelope(line->mode) ? line->envelope : NULL;
}



/**
 * Return whether one per-attachment envelope resource still backs an envelope draw.
 *
 * The attachment must still exist: its panel alive and holding the visual. In the emitted
 * figure, only an attachment whose draw this attempt staged as ENVELOPE keeps its buffers; a
 * detached, hidden, undrawn or fallen-back attachment loses them. Another figure's attachment
 * keeps them while its last committed draw was an envelope; that figure's own emissions
 * decide it.
 *
 * @param figure the figure being emitted
 * @param visual_index the scene visual index
 * @param panel_id the panel id of the key
 * @return whether the resource is live
 */
static bool _env_attach_live(DvzFigure* figure, uint32_t visual_index, uint64_t panel_id)
{
    DvzScene* scene = figure->scene;
    if (_env_live_state(scene, visual_index) == NULL)
        return false;
    DvzVisual* visual = &scene->visuals[visual_index];
    const DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        const DvzFigure* f = &scene->figures[fi];
        if (f->scene != scene)
            continue;
        for (uint32_t pi = 0; pi < f->panel_count; pi++)
        {
            const DvzPanel* panel = &f->panels[pi];
            if (panel->figure == NULL || panel->id != panel_id)
                continue;
            for (uint32_t ai = 0; ai < panel->visual_count; ai++)
            {
                const DvzPanelAttach* attach = &panel->visuals[ai];
                if (attach->visual != visual)
                    continue;
                const DvzPathLineAttachStatus* entry =
                    _path_line_status_find(line, attach->attach_serial);
                if (entry == NULL)
                    return false;
                if (f == figure)
                    return entry->staged_attempt == scene->emit_attempt_serial &&
                           entry->decided && _path_line_uses_envelope(entry->staged.requested) &&
                           entry->staged.effective == DVZ_PATH_LINE_ENVELOPE;
                return entry->envelope_capacity > 0;
            }
            return false;
        }
    }
    return false;
}



/**
 * Retire every envelope resource that no longer backs an envelope draw.
 *
 * One scene-wide liveness pass over the emitter's envelope keys: a key is kept only while an
 * attachment that still exists draws, or last committed, an envelope with it (see
 * _env_attach_live()), and a visual-level key while one of its attachment keys is kept or this
 * attempt planned it. Detach, panel or figure destruction, hiding, loss of the draw, fallback
 * and mode changes all end there. Retirements are deferred DestroyBuffer commands that respect
 * outstanding recordings; a failed attempt retires nothing and the next one sweeps again.
 *
 * @param figure the figure being emitted
 * @param plan the FramePlan
 * @param out_more set when the plan had no room for every retirement
 * @return whether the retirements were appended
 */
static bool _env_sweep(DvzFigure* figure, DvzFramePlan* plan, bool* out_more)
{
    DvzScene* scene = figure->scene;
    DvzFramePlanEmitter* emitter = scene->emitter;
    if (emitter == NULL)
        return true;
    uint64_t attempt = scene->emit_attempt_serial;
    const ConverterState* resources = &emitter->resources;
    bool keep_visual[DVZ_SCENE_MAX_VISUALS] = {0};
    for (uint32_t v = 0; v < scene->visual_count && v < DVZ_SCENE_MAX_VISUALS; v++)
    {
        DvzPathEnvelopeState* state = _env_live_state(scene, v);
        keep_visual[v] = state != NULL && state->runs_attempt == attempt;
    }

    // Per-attachment keys first: a live one keeps its visual's shared buffers.
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        for (uint32_t i = 0; i < resources->count; i++)
        {
            const char* key = resources->resources[i].key;
            uint32_t visual_index = 0;
            EnvRole role = ENV_ROLE_COUNT;
            uint64_t panel_id = 0;
            if (!_env_parse_key(key, &visual_index, &role, &panel_id))
                continue;
            bool attach_role = role >= ENV_ROLE_PARAMS;
            if (attach_role != (pass == 0))
                continue;
            bool live = attach_role ? _env_attach_live(figure, visual_index, panel_id)
                                    : keep_visual[visual_index];
            if (live)
            {
                keep_visual[visual_index] = true;
                continue;
            }
            if (plan->retirement_count >= DVZ_FRAME_PLAN_MAX_RETIREMENTS)
            {
                *out_more = true;
                return true;
            }
            if (!_frame_plan_retire_resource(plan, key, DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER, 0))
                return false;
            // A destroyed visual slot is zeroed: it has no family state left to update.
            if (!attach_role && visual_index < scene->visual_count &&
                scene->visuals[visual_index].scene == scene &&
                scene->visuals[visual_index].type == DVZ_VISUAL_TYPE_PATH)
            {
                DvzPathEnvelopeState* state =
                    _visual_family_state(&scene->visuals[visual_index])->path.line.envelope;
                if (state != NULL)
                    state->retire_attempt = attempt;
            }
        }
    }
    return true;
}



/**
 * Finish the representation of the figure's ENVELOPE paths once every attachment is planned.
 *
 * Builds the exact STROKED bundle of a path only if one of its attachments fell back in this
 * attempt and the derived-upload step did not build it; otherwise the resident bundle and its
 * CPU expansion are retired at commit (picking does not keep it). Then sweeps the envelope
 * resources of the scene.
 *
 * @param figure the figure being emitted
 * @param plan the FramePlan
 * @return false on failure, which fails the emission
 */
bool _scene_path_envelope_finish_plan(DvzFigure* figure, DvzFramePlan* plan)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(plan);
    DvzScene* scene = figure->scene;
    uint64_t attempt = scene->emit_attempt_serial;
    bool more = false;
    for (uint32_t vidx = 0; vidx < scene->visual_count; vidx++)
    {
        DvzVisual* visual = &scene->visuals[vidx];
        if (visual->scene != scene || visual->type != DVZ_VISUAL_TYPE_PATH)
            continue;
        DvzPathState* path = &_visual_family_state(visual)->path;
        DvzPathEnvelopeState* state = path->line.envelope;
        if (!_path_line_uses_envelope(path->line.mode) || state == NULL ||
            state->series_attempt != attempt)
            continue;
        if (state->stroke_attempt == attempt)
        {
            if (state->stroke_built_attempt != attempt)
            {
                if (!_env_build_stroke(figure, plan, visual, vidx))
                {
                    log_error("path ENVELOPE fallback: the stroke bundle could not be built");
                    return false;
                }
                state->stroke_built_attempt = attempt;
            }
            continue;
        }
        // An attachment in another figure may still own the shared expansion. Retain it
        // without rebuilding here; that figure settles its own current source on emission.
        if (_path_envelope_stroke_needed_any(visual, attempt))
            continue;
        // No attachment draws STROKED. The CPU expansion is released at commit; a resident
        // bundle is retired with it, all payloads or none.
        bool deferred = false;
        if (path->gpu.committed_serial != 0 &&
            !_env_retire_stroke(figure, plan, visual, vidx, &deferred))
            return false;
        if (deferred)
            more = true;
        else
            state->stroke_retire_attempt = attempt;
    }
    if (!_env_sweep(figure, plan, &more))
        return false;
    if (!_scene_path_dash_sweep(figure, plan, &more))
        return false;
    if (!_scene_scale_stage_sweep(figure, plan, &more))
        return false;
    figure->envelope_sweep_staged = more;
    return true;
}
