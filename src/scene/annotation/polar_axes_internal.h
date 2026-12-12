/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Polar axes internals (ARCH-POLAR-1 P2/P4)                                                    */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_POLAR_MAX_TICKS  64u
#define DVZ_POLAR_LABEL_SIZE 64u
#define DVZ_POLAR_NAV_ALL    0x07u

/* Default radius-label angle: Matplotlib `_r_label_position` translate(22.5, 0), degrees. */
#define DVZ_POLAR_RLABEL_DEFAULT_DEG 22.5

/* Radius-label drag band: Matplotlib `PolarAxes.start_pan` accepts +/- pi/45 (4 degrees). */
#define DVZ_POLAR_RLABEL_BAND_RAD (3.14159265358979323846 / 45.0)

/* DvzPolarAxesState.status */
#define DVZ_POLAR_AXES_STATUS_OK         0u
#define DVZ_POLAR_AXES_STATUS_NO_POLAR   1u
#define DVZ_POLAR_AXES_STATUS_DEGENERATE 2u

/* Reserve fixed point: at most this many layouts per prepare, stable within half a pixel. */
#define DVZ_POLAR_RESERVE_ITERATIONS 6u
#define DVZ_POLAR_RESERVE_TOL_PX     0.5f

/*
 * Outer clearance, logical pixels, added to each side of the reserve where guide ink (labels,
 * tick marks, the spine stroke) extends past the plot box. Antialiased glyph and stroke edges
 * then stay off the panel edge, and so off the outermost canvas pixels of an edge panel.
 */
#define DVZ_POLAR_OUTER_CLEARANCE_PX 2.0f



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzPanel DvzPanel;
typedef struct DvzVisual DvzVisual;
typedef struct DvzAxis DvzAxis;


/* Resolved ticks of one polar dimension: values in DATA units (radians for the angle). */
typedef struct DvzPolarTicks
{
    uint32_t count;
    double values[DVZ_POLAR_MAX_TICKS];
    char labels[DVZ_POLAR_MAX_TICKS][DVZ_POLAR_LABEL_SIZE];
} DvzPolarTicks;


/* Gesture in progress on a polar panel (P4). */
typedef enum
{
    DVZ_POLAR_DRAG_NONE = 0,
    DVZ_POLAR_DRAG_ROTATE,
    DVZ_POLAR_DRAG_RLABEL,
    DVZ_POLAR_DRAG_ZOOM,
} DvzPolarDrag;


struct DvzPolarAxes
{
    DvzPanel* panel;
    bool visible;
    DvzAxisStyle style[2];            /* angle (X) and radius (Y) */
    DvzAxisTickPolicy tick_policy[2]; /* angle (X) and radius (Y) */
    bool grid[2];                     /* rays (X) and rings (Y) */
    bool explicit_ticks[2];
    bool explicit_labels[2];
    uint32_t explicit_count[2];
    double explicit_values[2][DVZ_POLAR_MAX_TICKS];
    char explicit_text[2][DVZ_POLAR_MAX_TICKS][DVZ_POLAR_LABEL_SIZE];
    double rlabel_angle; /* radians of the angle domain */
    uint32_t navigation; /* DvzPolarNavigation mask */

    DvzAxis* label_axis; /* private radius-label formatter (scale-aware, never attached) */
    DvzVisual* rays;
    DvzVisual* rings;
    DvzVisual* spine;
    DvzVisual* marks;
    DvzVisual* text;

    /* Resolved ticks of the last prepared frame. */
    DvzPolarTicks ticks[2];
    /* Label boxes of the last prepared frame, per tick (figure logical pixels; size 0 when the
     * tick has no drawn label). */
    double label_center[2][DVZ_POLAR_MAX_TICKS][2];
    double label_size[2][DVZ_POLAR_MAX_TICKS][2];

    /* Reserve contribution, logical pixels (scaled by user_scale in panel geometry). */
    DvzPanelReserve reserve;
    bool has_reserve;

    /* Change detection. */
    bool dirty;
    bool geometry_valid;
    double key_theta[2];
    double key_r[2];
    double key_rho0;
    uint32_t key_count[2];
    double key_values[2][DVZ_POLAR_MAX_TICKS];
    bool key_full;
    bool overlay_valid;
    double key_uv_to_px[2][3];
    float key_panel_px[4];
    float key_user_scale;
    float key_screen_scale;

    /* State. */
    uint32_t status;
    uint32_t flags;
    double r_view;
    uint64_t revision;
    uint64_t geometry_rebuilds;

    /* Gesture state (P4). */
    DvzPolarDrag drag;
    double drag_start_angle; /* screen angle of the press about the pole */
    double drag_start_value; /* theta_offset or rlabel_angle at the press */
    double drag_last_px[2];
    bool drag_saved_viewport;
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Add the polar-axes reserve of a panel to an axis reserve.
 *
 * @param panel the panel
 * @param reserve the reserve, grown in place (logical pixels)
 * @return whether the panel has an active polar reserve
 */
bool _scene_panel_polar_reserve_add(const DvzPanel* panel, DvzPanelReserve* reserve);


/**
 * Lay out a panel's polar axes and refresh their reserve on its current plot box.
 *
 * An aligned grid calls this in each of its measure passes, as it lays out the Cartesian axes,
 * so the grid bands include the polar label bands in the frame that draws them. The frame's
 * polar prepare then finds the same key and keeps the layout.
 *
 * @param panel the panel; no-op without polar axes
 */
void _scene_panel_polar_prepare(DvzPanel* panel);


/**
 * Format an angle tick label in degrees (Matplotlib `ThetaFormatter`).
 *
 * @param theta the angle, radians
 * @param span_deg the angle-domain span, degrees
 * @param out output string
 * @param size output capacity
 */
void _polar_format_theta(double theta, double span_deg, char* out, uint32_t size);


/**
 * Return the screen angle, in radians (y up), of a figure pixel about the pole of a frame.
 */
double _polar_screen_angle(const double pole_px[2], const double px[2]);


/* Forward a (rewritten) zoom event to the panel's panzoom controllers, isotropically. */
typedef bool (*DvzPolarZoomForward)(DvzPanel* panel, const DvzPointerEvent* event);


/**
 * Dispatch one pointer event to the polar navigation of a POLAR panel (P4).
 *
 * Zoom gestures are rewritten about the pole and forwarded; rotation and radius-label drags need
 * the panel's polar axes. Left-drags never pan.
 *
 * @param panel the panel
 * @param event the pointer event, figure coordinates
 * @param forward the zoom forwarder (the panel's controller dispatch)
 * @return whether the polar navigation consumed the event
 */
bool _scene_polar_dispatch_pointer(
    DvzPanel* panel, const DvzPointerEvent* event, DvzPolarZoomForward forward);


/**
 * Request a new label and reserve layout of polar axes, keeping their DATA grid geometry.
 *
 * @param axes the polar axes
 */
void _scene_polar_mark_relayout(DvzPolarAxes* axes);


/**
 * End the gesture in progress on polar axes (releases a frozen rotation fit).
 *
 * @param axes the polar axes
 */
void _scene_polar_nav_reset(DvzPolarAxes* axes);
