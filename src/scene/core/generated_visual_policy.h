/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

#ifndef DVZ_SCENE_GENERATED_VISUAL_POLICY_HEADER
#define DVZ_SCENE_GENERATED_VISUAL_POLICY_HEADER

/*************************************************************************************************/
/*  Scene generated visual role policy                                                           */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "frame_plan/frame_plan.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct
{
    DvzGeneratedVisualRole role;
    int32_t z_layer;
    DvzControllerMode controller_mode;
    DvzVisualCoordSpace coord_space;
    DvzFramePlanClipRect clip_rect;
    DvzFramePlanViewportRect viewport_rect;
    bool depth_test;
    DvzAlphaMode alpha_mode;
} DvzGeneratedVisualPolicy;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

static inline DvzGeneratedVisualPolicy
_scene_generated_visual_policy(DvzGeneratedVisualRole role)
{
    switch (role)
    {
    case DVZ_GENERATED_VISUAL_PANEL_BACKGROUND:
        /* The opaque panel background is the bottom-most layer: plot face, guide fills, grids,
         * 3D panes and every authored data layer (including negative ones) paint above it. */
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = -(INT32_MAX / 8),
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_PANEL_BORDER:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = INT32_MAX / 8,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_PLOT_FACE:
        // The plot face fills the plot viewport, below guide fills, grids (2D and 3D) and data.
        // The panel background policy layer is below it.
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = -30,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_GUIDE_FILL:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = -20,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_DATA,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_AXIS_GRID:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = -10,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_GUIDE_LINE:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 10,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_DATA,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_GUIDE_OUTLINE:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 11,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_DATA,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_AXIS_MARKS:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1000,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_AXIS_TEXT:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1001,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_COLORBAR_RAMP:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1000,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_COLORBAR_MARKS:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1001,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_COLORBAR_TEXT:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1002,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_LEGEND_MARKS:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1002,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_LEGEND_TEXT:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1003,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_SCALEBAR_LINE:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = INT32_MAX / 4 - 1,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_SCALEBAR_TEXT:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = INT32_MAX / 4,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_OVERLAY_CARD:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = INT32_MAX / 4 - 2,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_OVERLAY_TEXT:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = INT32_MAX / 4 - 1,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_BOUNDS_OVERLAY:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 9500,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_DATA,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = true,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_AXES3D_PANE:
        // 3D panes and grids: opaque phase, below the data, depth test and write off. Their
        // vertices are box-world positions mapped from DATA in float64 (camera-only VIEW
        // attachment), so offset DATA ranges do not lose float32 precision.
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = -12,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_AXES3D_GRID:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = -11,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_VIEW,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_AXES3D_LINE:
        // 3D axis lines, ticks and labels: overlay phase, panel pixels, after the data.
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1000,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_AXES3D_TEXT:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1001,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_POLAR_GRID:
        // Polar grid rings and rays: DATA paths with DATA interpolation, below the data.
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = -10,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_DATA,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_POLAR_SPINE:
        // Polar spine: DATA path with DATA interpolation, overlay phase above the data. It may
        // reach past the plot box by half its width, so it clips to the panel.
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 999,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_DATA,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_POLAR_MARKS:
        // Angle tick marks: panel pixels, overlay phase.
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1000,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    case DVZ_GENERATED_VISUAL_POLAR_TEXT:
        return (DvzGeneratedVisualPolicy){
            .role = role,
            .z_layer = 1001,
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PANEL,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PANEL,
            .depth_test = false,
            .alpha_mode = DVZ_ALPHA_BLENDED,
        };
    case DVZ_GENERATED_VISUAL_DATA_DEFAULT:
    default:
        return (DvzGeneratedVisualPolicy){
            .role = DVZ_GENERATED_VISUAL_DATA_DEFAULT,
            .z_layer = 0,
            .controller_mode = DVZ_CONTROLLER_APPLY,
            .coord_space = DVZ_VISUAL_COORD_DATA,
            .clip_rect = DVZ_FRAME_PLAN_CLIP_RECT_PLOT,
            .viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_PLOT,
            .depth_test = true,
            .alpha_mode = DVZ_ALPHA_OPAQUE,
        };
    }
}


static inline DvzVisualAttachDesc
_scene_generated_visual_attach_desc(const DvzGeneratedVisualPolicy* policy, int32_t z_offset)
{
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    if (policy == NULL)
        return attach;
    attach.z_layer = policy->z_layer + z_offset;
    attach.controller_mode = policy->controller_mode;
    attach.coord_space = policy->coord_space;
    attach.clip_rect = policy->clip_rect == DVZ_FRAME_PLAN_CLIP_RECT_PANEL
                           ? DVZ_VISUAL_CLIP_PANEL
                           : DVZ_VISUAL_CLIP_PLOT;
    switch (policy->viewport_rect)
    {
    case DVZ_FRAME_PLAN_VIEWPORT_PANEL:
        attach.viewport_rect = DVZ_VISUAL_VIEWPORT_PANEL;
        break;
    case DVZ_FRAME_PLAN_VIEWPORT_PLOT:
        attach.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
        break;
    case DVZ_FRAME_PLAN_VIEWPORT_TARGET:
        attach.viewport_rect = DVZ_VISUAL_VIEWPORT_TARGET;
        break;
    default:
        attach.viewport_rect = DVZ_VISUAL_VIEWPORT_AUTO;
        break;
    }
    return attach;
}


static inline int _scene_panel_add_generated_visual(
    DvzPanel* panel, DvzVisual* visual, DvzGeneratedVisualRole role, int32_t z_offset)
{
    ANN(panel);
    ANN(visual);
    DvzGeneratedVisualPolicy policy = _scene_generated_visual_policy(role);
    DvzVisualAttachDesc attach = _scene_generated_visual_attach_desc(&policy, z_offset);
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        DvzPanelAttach* slot = &panel->visuals[i];
        if (slot->visual != visual)
            continue;
        const int32_t z_before = slot->z_layer;
        bool changed = slot->controller_mode != attach.controller_mode ||
                       slot->coord_space != attach.coord_space ||
                       slot->clip_rect != attach.clip_rect ||
                       slot->viewport_rect != attach.viewport_rect;
        slot->z_layer = attach.z_layer;
        slot->controller_mode = attach.controller_mode;
        slot->coord_space = attach.coord_space;
        slot->clip_rect = attach.clip_rect;
        slot->viewport_rect = attach.viewport_rect;
        changed = _scene_panel_attach_set_role(panel, slot, true, role) || changed;
        // An axis grid keeps its placement: the policy z_layer applies only below the data.
        if (role == DVZ_GENERATED_VISUAL_AXIS_GRID)
            changed = _scene_panel_grid_slot_place(panel, slot, attach.z_layer) || changed;
        changed = changed || slot->z_layer != z_before;
        if (changed)
            _scene_notify_request_frame(panel->figure);
        return 0;
    }
    if (dvz_panel_add_visual(panel, visual, &attach) != 0)
        return -1;
    DvzPanelAttach* slot = &panel->visuals[panel->visual_count - 1];
    _scene_panel_attach_set_role(panel, slot, true, role);
    if (role == DVZ_GENERATED_VISUAL_AXIS_GRID)
        (void)_scene_panel_grid_slot_place(panel, slot, attach.z_layer);
    return 0;
}


static inline DvzAlphaMode
_scene_generated_visual_alpha_mode(const DvzGeneratedVisualPolicy* policy, uint8_t alpha)
{
    DvzAlphaMode mode = policy != NULL ? policy->alpha_mode : DVZ_ALPHA_OPAQUE;
    if (alpha < 255)
        mode = DVZ_ALPHA_BLENDED;
    return mode;
}


static inline bool _scene_generated_visual_rgba_is_translucent(const uint8_t rgba[4])
{
    return rgba != NULL && rgba[3] < 255;
}


static inline int _scene_generated_visual_apply_defaults(
    DvzVisual* visual, const DvzGeneratedVisualPolicy* policy, uint8_t alpha)
{
    if (visual == NULL || policy == NULL)
        return -1;
    if (visual->depth_test_enabled != policy->depth_test &&
        dvz_visual_set_depth_test(visual, policy->depth_test) != 0)
    {
        return -1;
    }
    DvzAlphaMode alpha_mode = _scene_generated_visual_alpha_mode(policy, alpha);
    if (visual->alpha_mode != alpha_mode && dvz_visual_set_alpha_mode(visual, alpha_mode) != 0)
        return -1;
    return 0;
}

#endif
