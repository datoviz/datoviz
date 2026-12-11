/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Polar navigation (ARCH-POLAR-1 P4)                                                           */
/*************************************************************************************************/

/*
 * Pointer gestures on a POLAR panel (spec section D):
 *
 * - right-drag and wheel zoom about the pole through the bound panzoom controller, isotropic;
 * - left-drag within pi/45 of the radius-label angle (DATA angle, Matplotlib `start_pan`) moves
 *   the radius labels;
 * - left-drag elsewhere rotates the plot by changing theta_offset; the plot box and the guide
 *   reserve keep their size during the drag and are refitted when it ends;
 * - plain pan is disabled: left-drags never reach the panzoom controller.
 *
 * None of these re-projects data: rotation changes the affine fit only, and the zoom bucket of
 * a polar panel does not depend on the rotation (`_panel_coord_bucket`).
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/polar_axes_internal.h"
#include "core/coord_transform_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define POLAR_NAV_TWO_PI 6.283185307179586476925286766559



/* Wrap an angle difference into (-pi, pi]. */
static double _polar_nav_wrap(double a) { return remainder(a, POLAR_NAV_TWO_PI); }



static bool _polar_nav_in_plot(const DvzPolarFrame* frame, const float pos[2])
{
    const DvzRect* p = &frame->plot;
    return pos[0] >= p->x && pos[1] >= p->y && pos[0] <= p->x + p->width &&
           pos[1] <= p->y + p->height;
}



/* DATA angle of a figure pixel on a polar frame (the projected-plane angle, unwrapped near 0). */
static double _polar_nav_data_angle(const DvzPolarFrame* frame, const float pos[2])
{
    double uv[2] = {0};
    _polar_frame_px_to_uv(frame, (const double[2]){pos[0], pos[1]}, uv);
    return atan2(uv[1], uv[0]);
}



/* Freeze or release the affine fit box of the panel (rotation drag). */
static void _polar_nav_freeze(DvzPanel* panel, bool freeze)
{
    if (!freeze)
    {
        if (!panel->polar_fit_frozen)
            return;
        panel->polar_fit_frozen = false;
        memset(panel->polar_frozen_box, 0, sizeof(panel->polar_frozen_box));
        _scene_panel_view_dirty(panel);
        _panel_mark_layout_changed(panel);
        _scene_notify_request_frame(panel->figure);
        return;
    }
    double box[4] = {0};
    if (_panel_polar_fit_box(panel, box))
    {
        memcpy(panel->polar_frozen_box, box, sizeof(box));
        panel->polar_fit_frozen = true;
    }
}



static bool _polar_nav_set_offset(DvzPanel* panel, double offset)
{
    DvzCoordTransformDesc desc = panel->coord_transform;
    // Keep the stored offset small: a whole number of turns does not change the plot.
    desc.params[DVZ_COORD_POLAR_THETA_OFFSET] = _polar_nav_wrap(offset);
    return dvz_panel_set_coord_transform(panel, &desc) == DVZ_OK;
}



static void _polar_nav_end(DvzPolarAxes* axes)
{
    if (axes == NULL)
        return;
    if (axes->drag == DVZ_POLAR_DRAG_ROTATE)
    {
        _polar_nav_freeze(axes->panel, false);
        // The guide reserve was held during the drag: lay out the labels and the reserve again.
        // The grid geometry does not depend on the offset and keeps its tessellation.
        _scene_polar_mark_relayout(axes);
    }
    axes->drag = DVZ_POLAR_DRAG_NONE;
}



void _scene_polar_nav_reset(DvzPolarAxes* axes) { _polar_nav_end(axes); }



/*************************************************************************************************/
/*  Dispatch                                                                                     */
/*************************************************************************************************/

bool _scene_polar_dispatch_pointer(
    DvzPanel* panel, const DvzPointerEvent* ev, DvzPolarZoomForward forward)
{
    ANN(panel);
    ANN(ev);
    if (panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR)
        return false;
    DvzPolarAxes* axes = panel->polar_axes;
    const uint32_t nav = axes != NULL ? axes->navigation : DVZ_POLAR_NAV_ZOOM;
    DvzPolarFrame frame = {0};
    const bool has_frame = _panel_polar_frame(panel, &frame);

    // Gesture end and cancel: always finish what started, wherever the pointer is.
    if (ev->type == DVZ_POINTER_EVENT_CANCEL)
    {
        _polar_nav_end(axes);
        return forward != NULL && forward(panel, ev);
    }
    if (!has_frame)
        return false;

    const float pole[2] = {(float)frame.pole_px[0], (float)frame.pole_px[1]};
    switch (ev->type)
    {
    case DVZ_POINTER_EVENT_WHEEL:
    {
        if (!(nav & DVZ_POLAR_NAV_ZOOM) || !_polar_nav_in_plot(&frame, ev->pos) || forward == NULL)
            return false;
        DvzPointerEvent zoom = *ev;
        zoom.pos[0] = pole[0];
        zoom.pos[1] = pole[1];
        return forward(panel, &zoom);
    }

    case DVZ_POINTER_EVENT_DOUBLE_CLICK:
        // Reset the zoom (the rotation is a projection parameter, kept).
        if (!(nav & DVZ_POLAR_NAV_ZOOM) || !_polar_nav_in_plot(&frame, ev->pos) || forward == NULL)
            return false;
        return forward(panel, ev);

    case DVZ_POINTER_EVENT_DRAG_START:
    case DVZ_POINTER_EVENT_DRAG:
    case DVZ_POINTER_EVENT_DRAG_STOP:
        break;

    default:
        // Press, release, move and clicks: no polar gesture, and no pan.
        return false;
    }

    if (ev->button == DVZ_POINTER_BUTTON_RIGHT)
    {
        if (!(nav & DVZ_POLAR_NAV_ZOOM) || forward == NULL)
            return false;
        if (ev->type == DVZ_POINTER_EVENT_DRAG_START &&
            !_polar_nav_in_plot(&frame, ev->content.d.press_pos))
            return false;
        // Zoom about the pole: the drag acts as if it had started on the pole.
        DvzPointerEvent zoom = *ev;
        zoom.content.d.press_pos[0] = pole[0];
        zoom.content.d.press_pos[1] = pole[1];
        return forward(panel, &zoom);
    }
    if (ev->button != DVZ_POINTER_BUTTON_LEFT || axes == NULL)
        return false;

    if (ev->type == DVZ_POINTER_EVENT_DRAG_START)
    {
        _polar_nav_end(axes);
        if (!_polar_nav_in_plot(&frame, ev->content.d.press_pos))
            return false;
        const double press_theta = _polar_nav_data_angle(&frame, ev->content.d.press_pos);
        const double band = _polar_nav_wrap(press_theta - axes->rlabel_angle);
        if ((nav & DVZ_POLAR_NAV_RLABEL_DRAG) && axes->visible &&
            fabs(band) <= DVZ_POLAR_RLABEL_BAND_RAD)
        {
            axes->drag = DVZ_POLAR_DRAG_RLABEL;
            axes->drag_start_angle = press_theta;
            axes->drag_start_value = axes->rlabel_angle;
            return true;
        }
        if (!(nav & DVZ_POLAR_NAV_ROTATE))
            return false;
        const double press[2] = {ev->content.d.press_pos[0], ev->content.d.press_pos[1]};
        axes->drag = DVZ_POLAR_DRAG_ROTATE;
        axes->drag_start_angle = _polar_screen_angle(frame.pole_px, press);
        axes->drag_start_value = frame.theta_offset;
        _polar_nav_freeze(panel, true);
        return true;
    }

    if (axes->drag == DVZ_POLAR_DRAG_NONE)
        return false;
    if (ev->type == DVZ_POINTER_EVENT_DRAG_STOP)
    {
        _polar_nav_end(axes);
        return true;
    }
    if (axes->drag == DVZ_POLAR_DRAG_RLABEL)
    {
        const double theta = _polar_nav_data_angle(&frame, ev->pos);
        const double next =
            axes->drag_start_value + _polar_nav_wrap(theta - axes->drag_start_angle);
        return dvz_polar_axes_set_rlabel_angle(axes, next) == DVZ_OK;
    }
    // Rotation: the screen angle swept about the pole adds to theta_offset (y-up angles).
    const double pos[2] = {ev->pos[0], ev->pos[1]};
    const double angle = _polar_screen_angle(frame.pole_px, pos);
    return _polar_nav_set_offset(
        panel, axes->drag_start_value + _polar_nav_wrap(angle - axes->drag_start_angle));
}
