/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query coordinates                                                                      */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "datoviz/math/_cglm.h"
#include "_assertions.h"
#include "_scene.h"
#include "core/raster_rect.h"
#include "frame_plan/emit.h"
#include "query/internal.h"



/*************************************************************************************************/
/*  Function prototypes                                                                          */
/*************************************************************************************************/

static void _scene_center_apply_mvp(DvzMVP* mvp, const vec2 ndc);



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Shift an apply MVP so one NDC coordinate becomes the centered request target.
 *
 * @param mvp the MVP to update
 * @param ndc the NDC delta
 */
static void _scene_center_apply_mvp(DvzMVP* mvp, const vec2 ndc)
{
    ANN(mvp);
    mvp->proj[3][0] -= ndc[0];
    mvp->proj[3][1] -= ndc[1];
}



/*************************************************************************************************/
/*  Panel coordinates                                                                            */
/*************************************************************************************************/

/**
 * Convert a panel-local request coordinate to NDC.
 *
 * @param figure the figure
 * @param panel the panel
 * @param x the panel-local x coordinate
 * @param y the panel-local y coordinate
 * @param out_ndc the output NDC coordinate
 * @return true when the request is inside the panel
 */
bool _scene_query_request_ndc(
    const DvzFigure* figure, const DvzPanel* panel, double x, double y, vec2 out_ndc)
{
    ANN(figure);
    ANN(panel);
    ANN(out_ndc);
    if (figure->width == 0 || figure->height == 0)
        return false;

    double panel_width = panel->desc.width * (double)figure->width;
    double panel_height = panel->desc.height * (double)figure->height;
    if (panel_width <= 0.0 || panel_height <= 0.0)
        return false;

    double px = x / panel_width;
    double py = y / panel_height;
    if (px < 0.0 || px > 1.0 || py < 0.0 || py > 1.0)
        return false;

    out_ndc[0] = (float)(2.0 * px - 1.0);
    out_ndc[1] = (float)(1.0 - 2.0 * py);
    return true;
}



/**
 * Resolve the stable public panel id within one figure.
 *
 * @param figure the figure
 * @param panel the panel
 * @return the public panel id, or zero when absent
 */
uint64_t _scene_panel_public_id(const DvzFigure* figure, const DvzPanel* panel)
{
    ANN(figure);
    ANN(panel);
    return panel->figure == figure ? panel->id : DVZ_ID_NONE;
}



/**
 * Build an apply MVP that recenters one panel-local request onto the readback pixel.
 *
 * Image sample queries read back one pixel from a synthetic 1x1 target. The request coordinate is
 * therefore shifted onto the target center.
 *
 * @param panel the panel
 * @param request_ndc the requested panel-local NDC coordinate
 * @param out the destination MVP
 */
void _scene_request_apply_mvp(const DvzPanel* panel, const vec2 request_ndc, DvzMVP* out)
{
    ANN(panel);
    ANN(request_ndc);
    ANN(out);
    _scene_panel_apply_mvp(panel, out);
    vec2 target_ndc = {0.0f, 0.0f};
    vec2 delta = {request_ndc[0] - target_ndc[0], request_ndc[1] - target_ndc[1]};
    _scene_center_apply_mvp(out, delta);
}



/**
 * Return the pixel rectangle of one panel frame, snapped like the renderer's viewport and
 * scissor (nearest integer edges on the figure grid).
 *
 * @param figure the figure
 * @param panel the panel
 * @param plot whether the plot rectangle (inside padding) is requested
 * @param out output rectangle in figure pixels, top-left origin
 * @return whether the rectangle is non-empty
 */
bool _scene_query_frame_rect(
    const DvzFigure* figure, const DvzPanel* panel, bool plot, DvzPanelDesc* out)
{
    ANN(figure);
    ANN(panel);
    ANN(out);
    const DvzPanelDesc f = plot ? _scene_panel_plot_desc(panel) : panel->desc;
    const double w = (double)figure->width, h = (double)figure->height;
    const double x0 = floor(f.x * w + 0.5), x1 = floor((f.x + f.width) * w + 0.5);
    const double y0 = floor(f.y * h + 0.5), y1 = floor((f.y + f.height) * h + 0.5);
    *out = (DvzPanelDesc){
        .x = (float)x0, .y = (float)y0, .width = (float)(x1 - x0), .height = (float)(y1 - y0)};
    return out->width > 0 && out->height > 0;
}



/**
 * Map a panel-NDC request into one pixel rectangle's NDC.
 *
 * @param figure the figure
 * @param panel the panel
 * @param rect target rectangle in figure pixels
 * @param panel_ndc request in panel NDC
 * @param out_ndc output request in rectangle NDC, or NULL
 * @return whether the request lies inside the rectangle
 */
bool _scene_query_rect_ndc(
    const DvzFigure* figure, const DvzPanel* panel, DvzPanelDesc rect, const vec2 panel_ndc,
    vec2 out_ndc)
{
    ANN(figure);
    ANN(panel);
    ANN(panel_ndc);
    if (!(rect.width > 0) || !(rect.height > 0))
        return false;
    const double fx =
        (panel->desc.x + 0.5 * (panel_ndc[0] + 1.0) * panel->desc.width) * figure->width;
    const double fy =
        (panel->desc.y + 0.5 * (1.0 - panel_ndc[1]) * panel->desc.height) * figure->height;
    const double u = (fx - rect.x) / rect.width;
    const double v = (fy - rect.y) / rect.height;
    if (out_ndc != NULL)
    {
        out_ndc[0] = (float)(2.0 * u - 1.0);
        out_ndc[1] = (float)(1.0 - 2.0 * v);
    }
    return u >= 0.0 && u < 1.0 && v >= 0.0 && v < 1.0;
}



/**
 * Return the attachment of one visual in a panel.
 *
 * @param panel the panel
 * @param visual the visual, or NULL
 * @return the attachment, or NULL when the visual is absent
 */
const DvzPanelAttach* _scene_query_visual_attach(const DvzPanel* panel, const DvzVisual* visual)
{
    ANN(panel);
    if (visual == NULL)
        return NULL;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].visual == visual)
            return &panel->visuals[i];
    }
    return NULL;
}



/**
 * Return the attachment a query draws: the given one when it belongs to the visual, else the
 * visual's first attachment (callers that do not route an attachment).
 *
 * @param panel the panel
 * @param visual the visual, or NULL
 * @param attach the routed attachment, or NULL
 * @return the attachment, or NULL when the visual is absent
 */
const DvzPanelAttach* _scene_query_resolve_attach(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach)
{
    if (attach != NULL && visual != NULL && attach->visual == visual)
        return attach;
    return _scene_query_visual_attach(panel, visual);
}



/**
 * Express one attachment's clip space in the panel query frame.
 *
 * The renderer draws each attachment in its own viewport (the plot rectangle inside the padding
 * for data and view coordinates) and scissors it to its clip rectangle. Queries rasterize in a
 * panel-sized frame, so this maps the attachment viewport onto the panel and pushes the whole
 * attachment outside the frame when its clip rectangle excludes the request.
 *
 * @param panel the panel receiving the query
 * @param visual the queried visual
 * @param attach the visual attachment
 * @param request_ndc request coordinate in panel-local NDC
 * @param mvp attachment MVP, updated in place
 */
void _scene_query_attachment_frame(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    const vec2 request_ndc, DvzMVP* mvp)
{
    ANN(panel);
    ANN(request_ndc);
    ANN(mvp);
    const DvzFigure* figure = panel->figure;
    if (figure == NULL || visual == NULL || attach == NULL || figure->width == 0 ||
        figure->height == 0)
        return;

    DvzPanelDesc clip = {0};
    const bool plot_clip =
        _scene_visual_clip_rect(panel, visual, attach) == DVZ_FRAME_PLAN_CLIP_RECT_PLOT;
    if (!_scene_query_frame_rect(figure, panel, plot_clip, &clip) ||
        !_scene_query_rect_ndc(figure, panel, clip, request_ndc, NULL))
    {
        // Clip in depth as well. A large screen-space quad can extend back into the
        // frame from any finite x offset, but expansion preserves clip-space z and w.
        for (uint32_t col = 0; col < 4; col++)
        {
            mvp->proj[col][0] = 64.0f * mvp->proj[col][3];
            mvp->proj[col][2] = 2.0f * mvp->proj[col][3];
        }
        return;
    }

    const DvzFramePlanViewportRect selection = _scene_visual_viewport_rect(panel, visual, attach);
    if (selection == DVZ_FRAME_PLAN_VIEWPORT_PANEL)
        return;
    DvzPanelDesc viewport = {.width = (float)figure->width, .height = (float)figure->height};
    if (selection == DVZ_FRAME_PLAN_VIEWPORT_PLOT &&
        !_scene_query_frame_rect(figure, panel, true, &viewport))
        return;

    // Affine map from viewport NDC to panel NDC, applied to the clip coordinates.
    const double pw = panel->desc.width * (double)figure->width;
    const double ph = panel->desc.height * (double)figure->height;
    if (!(pw > 0.0) || !(ph > 0.0))
        return;
    const double sx = viewport.width / pw;
    const double sy = viewport.height / ph;
    const double ox = sx + 2.0 * (viewport.x - panel->desc.x * (double)figure->width) / pw - 1.0;
    const double oy = 1.0 - 2.0 * (viewport.y - panel->desc.y * (double)figure->height) / ph - sy;
    for (uint32_t col = 0; col < 4; col++)
    {
        const double x = mvp->proj[col][0], y = mvp->proj[col][1], w = mvp->proj[col][3];
        mvp->proj[col][0] = (float)(sx * x + ox * w);
        mvp->proj[col][1] = (float)(sy * y + oy * w);
    }
}



/**
 * Return the rectangle one attachment was drawn into, in logical figure pixels.
 *
 * Resolves the attachment's viewport selection (PLOT, PANEL or TARGET) and snaps it on the
 * committed physical target grid exactly as draw emission does, then converts the integer edges
 * back to logical figure pixels. Before any frame is committed (queries resolved without a view),
 * the grid is the logical figure, which is the frame the query itself rasterizes in.
 *
 * @param panel the panel
 * @param visual the attached visual
 * @param attach the attachment
 * @param out output x, y, width, height in logical figure pixels, top-left origin
 * @return whether the rectangle is non-empty
 */
bool _scene_query_attach_drawn_viewport(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach, double out[4])
{
    ANN(panel);
    ANN(out);
    const DvzFigure* figure = panel->figure;
    if (figure == NULL || visual == NULL || attach == NULL || figure->width == 0 ||
        figure->height == 0)
        return false;
    const bool committed =
        figure->committed_target_width != 0 && figure->committed_target_height != 0;
    const uint32_t target_width = committed ? figure->committed_target_width : figure->width;
    const uint32_t target_height = committed ? figure->committed_target_height : figure->height;
    DvzPanelDesc rect = {.width = (float)target_width, .height = (float)target_height};
    const DvzFramePlanViewportRect selection = _scene_visual_viewport_rect(panel, visual, attach);
    if (selection != DVZ_FRAME_PLAN_VIEWPORT_TARGET)
    {
        // Same float products as draw emission, then the shared global-grid snap.
        const DvzPanelDesc norm = selection == DVZ_FRAME_PLAN_VIEWPORT_PLOT
                                      ? _scene_panel_plot_desc(panel)
                                      : panel->desc;
        const float w = (float)target_width, h = (float)target_height;
        const DvzPanelDesc global = {
            .x = norm.x * w, .y = norm.y * h, .width = norm.width * w, .height = norm.height * h};
        rect = _scene_raster_domain_rect(
            global, (DvzSceneRasterTarget){.width = target_width, .height = target_height});
    }
    if (!(rect.width > 0) || !(rect.height > 0))
        return false;
    const double kx = (double)figure->width / (double)target_width;
    const double ky = (double)figure->height / (double)target_height;
    out[0] = (double)rect.x * kx;
    out[1] = (double)rect.y * ky;
    out[2] = (double)rect.width * kx;
    out[3] = (double)rect.height * ky;
    return true;
}



/**
 * Build a request MVP including a visual-local model transform.
 *
 * @param panel panel receiving the query
 * @param visual visual being queried, or NULL
 * @param routed the queried attachment, or NULL for the visual's first
 * @param request_ndc request coordinate in panel-local NDC
 * @param out destination MVP
 */
void _scene_request_visual_mvp(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* routed,
    const vec2 request_ndc, DvzMVP* out)
{
    ANN(panel);
    ANN(request_ndc);
    ANN(out);
    const DvzPanelAttach* attach = _scene_query_resolve_attach(panel, visual, routed);
    if (attach == NULL || !_scene_panel_attachment_mvp(panel, visual, attach, NULL, out))
        _scene_panel_apply_mvp(panel, out);
    _scene_query_attachment_frame(panel, visual, attach, request_ndc, out);

    vec2 target_ndc = {0.0f, 0.0f};
    vec2 delta = {request_ndc[0] - target_ndc[0], request_ndc[1] - target_ndc[1]};
    _scene_center_apply_mvp(out, delta);
}
