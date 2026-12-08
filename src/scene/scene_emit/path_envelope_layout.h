/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene path envelope query context and request-scoped panel layouts                           */
/*************************************************************************************************/

/*
 * A query resolves a path attachment as the next emission would plan it. Two facts cannot be
 * recomputed from scene state: the render capabilities and the physical target. A query takes
 * both from one known context, chosen before anything else: the figure's latest successful
 * emission, or a defined default before the first one. Series limits, the screen scale and the
 * current panel layout all derive from that context; an attachment's own last draw never
 * overrides it.
 *
 * The current panel layout comes from the ordinary panel render-plan builder. One request (an
 * identity pass, a per-family attempt, a browser query setup) plans each panel once and shares
 * the attachment layouts across representation status, build and geometry. The scope belongs to
 * the request: it lives on the request's stack, is destroyed when the request returns, and is
 * never stored in a plan or a pending browser query.
 */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "frame_plan/frame_plan.h"
#include "path/envelope_core.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

/* The one render context a query reasons in. */
typedef struct DvzPathEnvelopeQueryContext
{
    bool committed;              /* from the latest successful emission */
    bool target_supported;       /* the physical target is a supported raster extent */
    DvzCapabilitySnapshot caps;  /* render capabilities */
    DvzFramePlanEmitConfig cfg;  /* physical target and scales */
    DvzSceneExecKey exec;        /* same successful emission, UNKNOWN before first success */
    DvzPathEnvelopeLimits limits; /* series and view limits derived from `caps` */
} DvzPathEnvelopeQueryContext;

/* Current layout of one panel attachment, in the scope's context. */
typedef struct DvzPathEnvelopeLayoutSlot
{
    uint64_t attach_serial;
    bool failed; /* a draw target of this attachment could not be resolved */
    DvzPathLineDrawLayout layout;
} DvzPathEnvelopeLayoutSlot;

/* Request-scoped context and panel layouts. Zero-initialized storage is a valid empty scope. */
typedef struct DvzPathEnvelopeLayoutScope
{
    const DvzFigure* figure; /* figure of `context`, NULL before first use */
    const DvzPanel* panel;   /* panel of `slots`, NULL before planning */
    bool planned;            /* the panel layout was attempted in this scope */
    bool ok;                 /* and the panel render plan succeeded */
    DvzPathEnvelopeQueryContext context;
    DvzPathEnvelopeLayoutSlot* slots; /* one per panel attachment, owned */
    uint32_t slot_count;
} DvzPathEnvelopeLayoutScope;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzPathEnvelopeQueryContext _scene_path_envelope_query_context(const DvzFigure* figure);

float _scene_path_envelope_context_screen_scale(const DvzPathEnvelopeQueryContext* context);

void _scene_path_envelope_layout_scope_init(DvzPathEnvelopeLayoutScope* scope);

void _scene_path_envelope_layout_scope_destroy(DvzPathEnvelopeLayoutScope* scope);

const DvzPathEnvelopeQueryContext*
_scene_path_envelope_scope_context(DvzPathEnvelopeLayoutScope* scope, const DvzFigure* figure);

bool _scene_path_envelope_scope_layout(
    DvzPathEnvelopeLayoutScope* scope, const DvzPanel* panel, const DvzPanelAttach* attach,
    DvzPathLineDrawLayout* out);

bool _scene_path_auto_render_accumulate(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, uint32_t visual_index,
    const DvzFramePlanEmitConfig* cfg, DvzPathAutoRenderFacts* out);
