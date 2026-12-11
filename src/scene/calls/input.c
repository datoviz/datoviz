/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene-call player input: selected figure, panzoom binding, panel picking                     */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_alloc.h"
#include "_scene.h"
#include "calls.h"
#include "calls_internal.h"
#include "datoviz/controller/panzoom.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/* Return the live session panel with this id, or NULL. */
static DvzPanel* _sc_panel(const DvzSceneCallSession* s, uint32_t id)
{
    uint32_t type = 0;
    DvzPanel* panel = (DvzPanel*)dvz_scene_call_session_object(s, id, &type);
    return type == DVZ_SC_OBJ_PANEL ? panel : NULL;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool dvz_scene_call_session_select_figure(
    DvzSceneCallSession* s, uint32_t object_id, DvzInputRouter* router)
{
    if (!_sc_session_input_ready(s) || router == NULL)
        return false;
    DvzFigure* figure = dvz_scene_call_session_figure(s, object_id);
    if (figure == NULL)
        return false;
    uint32_t width = 0, height = 0;
    dvz_figure_size(figure, &width, &height);
    if (width == 0 || height == 0)
        return false;
    DvzScene* scene = figure->scene;
    const uint32_t count = dvz_scene_call_session_object_count(s);

    // Phase 1: bind a panzoom controller to each panel of the figure that has none yet. Remember
    // the controllers created here so a failure can destroy them (which detaches their panels).
    DvzController** created = (DvzController**)dvz_calloc(count + 1, sizeof(DvzController*));
    if (created == NULL)
        return false;
    uint32_t created_count = 0;
    bool ok = true;
    for (uint32_t id = 1; id <= count && ok; id++)
    {
        DvzPanel* panel = _sc_panel(s, id);
        if (panel == NULL || panel->figure != figure || dvz_panel_controller(panel, DVZ_DIM_X))
            continue;
        DvzPanzoomDesc desc = dvz_panzoom_desc();
        desc.width = (float)width;
        desc.height = (float)height;
        DvzController* controller = dvz_panzoom(scene, &desc);
        if (controller == NULL)
        {
            ok = false;
            break;
        }
        created[created_count++] = controller;
        ok = dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0;
    }
    if (!ok)
    {
        for (uint32_t i = 0; i < created_count; i++)
            dvz_controller_destroy(created[i]);
        dvz_free(created);
        return false;
    }
    dvz_free(created);

    // Phase 2: connect the figure's panels. Only the selected figure's panels are ever connected,
    // so a router that refuses a subscription leaves the previous figure connected: disconnect
    // this figure's panels again and keep the previous selection.
    const bool reselect = dvz_scene_call_session_selected_figure(s) == object_id;
    for (uint32_t id = 1; id <= count; id++)
    {
        DvzPanel* panel = _sc_panel(s, id);
        if (panel == NULL || panel->figure != figure)
            continue;
        if (dvz_panel_connect_input(panel, router) != 0 ||
            panel->input_subscription_id == DVZ_CALLBACK_ID_NONE)
        {
            for (uint32_t j = 1; !reselect && j <= count; j++)
            {
                DvzPanel* other = _sc_panel(s, j);
                if (other != NULL && other->figure == figure)
                    dvz_panel_connect_input(other, NULL);
            }
            return false;
        }
    }
    for (uint32_t id = 1; id <= count; id++)
    {
        DvzPanel* panel = _sc_panel(s, id);
        if (panel != NULL && panel->figure != figure && panel->input_router == router)
            dvz_panel_connect_input(panel, NULL);
    }
    _sc_session_set_selected_figure(s, object_id);
    return true;
}



DvzPanel* dvz_scene_call_session_panel_at(
    const DvzSceneCallSession* s, float x, float y, double* out_panel_px)
{
    DvzFigure* figure =
        dvz_scene_call_session_figure(s, dvz_scene_call_session_selected_figure(s));
    if (figure == NULL)
        return NULL;
    const uint32_t count = dvz_scene_call_session_object_count(s);
    for (uint32_t id = 1; id <= count; id++)
    {
        DvzPanel* panel = _sc_panel(s, id);
        if (panel == NULL || panel->figure != figure)
            continue;
        DvzRect rect = {0};
        if (!dvz_panel_inner_rect_px(panel, &rect) || x < rect.x || y < rect.y ||
            x >= rect.x + rect.width || y >= rect.y + rect.height)
            continue;
        double pos[2] = {0};
        if (!dvz_panel_transform_point(
                panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX,
                (const double[2]){x, y}, pos))
            continue;
        if (out_panel_px != NULL)
        {
            out_panel_px[0] = pos[0];
            out_panel_px[1] = pos[1];
        }
        return panel;
    }
    return NULL;
}
