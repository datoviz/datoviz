/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Panel coordinate projections: registry entries, panel slot and float64 chain helpers         */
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

/* POLAR parameter slots of DvzCoordTransformDesc.params. */
#define DVZ_COORD_POLAR_THETA_OFFSET    0
#define DVZ_COORD_POLAR_THETA_DIRECTION 1
#define DVZ_COORD_POLAR_R_ORIGIN        2

/* POLAR validity: |theta| above this maps to NaN (cos/sin lose float64 precision). */
#define DVZ_COORD_POLAR_THETA_MAX 1e6

/* POLAR read-out: rho below this fraction of the largest radius is the pole. */
#define DVZ_COORD_POLAR_POLE_REL 1e-12

/* Tessellation (X2): screen tolerance and default derived-vertex budget per attachment. */
#define DVZ_COORD_TESS_TOLERANCE_PX   0.25
#define DVZ_COORD_TESS_DEFAULT_BUDGET UINT64_C(4000000)
/* Derived vertices per tessellated row (a stroke quad): bounds the rows built against the
 * derived-vertex budget before the family counts its exact derived geometry (XA1). */
#define DVZ_COORD_TESS_VERTICES_PER_ROW 4u

/* Capacity of _coord_projection_extreme_points(): four corners and up to five axis crossings. */
#define DVZ_COORD_EXTREME_POINTS 12



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzPanel DvzPanel;
typedef struct DvzPanelAttach DvzPanelAttach;
typedef struct DvzVisual DvzVisual;


/* Resolved Stage A projection of one panel: what the float64 chain applies after the scales. */
typedef struct DvzCoordProjection
{
    DvzCoordTransformKind kind; /* NONE: identity */
    double rho0;                /* POLAR: scaled radius of r_origin, f_r(r_origin) */
} DvzCoordProjection;


/* The float64 Stage A chain of one attachment: per-axis scales, then the projection. */
typedef struct DvzCoordChain
{
    DvzAxisScaleDesc scales[2];
    DvzCoordProjection projection;
    /* DATA interpolation on a projected panel for a family that tessellates (X2). */
    bool tessellate;
    int32_t bucket;     /* zoom bucket: floor(log2(device pixels per projected unit)) */
    double px_per_unit; /* largest device pixels per projected unit of the bucket, 2^(b+1) */
    /* Largest upload buffer of the emitting figure's capability snapshot, 0 when unknown: the
     * derived geometry of one tessellated attachment must fit (XA1). */
    uint64_t max_buffer_size;
} DvzCoordChain;


/* A tessellated polyline: projected float32 rows with their source edge and parameter. */
typedef struct DvzCoordTessPolyline
{
    uint64_t count;
    float* position;           /* count vec3 rows */
    uint64_t* src_row;         /* source row starting the edge holding each row */
    float* src_t;              /* parameter along that edge, 0 for source rows */
    uint32_t* subpath_lengths; /* tessellated lengths, one per source subpath */
    uint32_t subpath_count;    /* the source subpath count (0: one implicit subpath) */
    bool budget_exceeded;      /* above the budget: nothing returned, not drawn */
    bool depth_limited;        /* some edge needed more than depth 8 */
    double worst_error_px;     /* worst remaining error of depth-limited edges */
} DvzCoordTessPolyline;


/* A tessellated triangle fill: indexed projected triangles with their source triangle. */
typedef struct DvzCoordTessFill
{
    uint64_t vertex_count;
    uint64_t index_count;
    float* position;       /* vertex_count vec3 projected rows */
    float* weight;         /* vertex_count barycentric weights of the source triangle corners */
    uint32_t* src_tri;     /* source triangle of each derived vertex */
    uint32_t* index;       /* index_count triangle-list indices */
    uint64_t tri_count;    /* source triangles */
    uint64_t hidden;       /* source triangles with a corner outside the projection domain */
    bool budget_exceeded;  /* above the vertex budget: nothing returned, not drawn */
    bool depth_limited;    /* some edge needed more than depth 8 */
    double worst_error_px; /* worst remaining error of depth-limited edges */
} DvzCoordTessFill;


/* Tessellation diagnostics of one derived variant (internal introspection, no public channel). */
typedef struct DvzCoordTessReport
{
    bool tessellated;      /* the variant was built from a tessellated polyline */
    int32_t bucket;        /* zoom bucket of the build */
    uint64_t source_rows;  /* authored rows */
    uint64_t rows;         /* tessellated rows, 0 above the budget */
    uint64_t vertices;     /* derived vertices drawn, 0 when not drawn */
    uint64_t bytes;        /* derived upload bytes, 0 when not drawn */
    bool budget_exceeded;  /* not drawn: logged as coord.tessellation.budget_exceeded */
    bool depth_limited;    /* some edge needed more than depth 8 */
    double worst_error_px; /* worst remaining error of depth-limited edges */
    uint32_t hidden_items; /* items not drawn: collapsed or over-turn image items, fill triangles
                              outside the projection domain */
} DvzCoordTessReport;


/* Resolved affine fit of a projected panel: VIEW = M * (u, v) + t, plus the read-out frame. */
typedef struct DvzCoordProjectedFit
{
    double theta_offset;
    double theta_direction; /* +1 or -1 */
    double theta_min;       /* DATA angle-domain minimum (read-out wrap origin) */
    double rho_max;         /* largest projected radius of the domain (pole tolerance) */
    double box[4];          /* projected bounding box after rotation: xmin, xmax, ymin, ymax */
} DvzCoordProjectedFit;



/*
 * Polar drawing frame of a projected POLAR panel for the current view (ARCH-POLAR-1): the map
 * between the projected plane (u, v) and figure logical pixels (y down), and the drawn region.
 * The drawn region is the annular sector rho in [rho_in, rho_view], angle in the angle domain;
 * rho_view is the domain outer radius divided by the isotropic navigation zoom about the pole, so
 * the outer spine keeps its pixel size when zooming, like Matplotlib's rmax zoom.
 */
typedef struct DvzPolarFrame
{
    DvzCoordChain chain;       /* panel primary chain: DATA -> projected plane */
    double uv_to_px[2][3];     /* px = M (u, v) + t, figure logical pixels */
    double px_to_uv[2][3];     /* inverse */
    double theta[2];           /* angle domain, radians (the angle scale is linear) */
    bool full;                 /* the angle domain covers at least one turn */
    double rho_in;             /* inner radius of the drawn region, 0 without a hole */
    double rho_max;            /* outer radius of the domain */
    double rho_view;           /* outer radius drawn at the spine */
    double zoom;               /* isotropic navigation zoom (1 without panzoom) */
    double r_in;               /* DATA radius at rho_in */
    double r_view;             /* DATA radius at rho_view */
    double theta_offset;       /* affine rotation */
    double theta_direction;    /* +1 or -1 */
    double px_per_unit;        /* logical pixels per projected unit (isotropic) */
    double pole_px[2];         /* figure logical pixel of the pole */
    DvzRect plot;              /* plot rectangle, figure logical pixels */
    bool navigated;            /* the navigation extent differs from the view extent */
    double px_to_rest[2][3];   /* figure pixel -> its navigation-free pixel (identity at rest) */
} DvzPolarFrame;


/* Polar clip of one DATA draw: figure fraction (y down) -> projected plane, and the region. */
typedef struct DvzPolarClip
{
    double fig_to_uv[2][3];
    double rho_in;
    double rho_view;
    double theta0; /* in [0, 2 pi) */
    double extent; /* angle extent, radians */
    bool full;
} DvzPolarClip;



/*************************************************************************************************/
/*  Registry                                                                                     */
/*************************************************************************************************/

/**
 * Return whether a projection descriptor is valid (ABI, kind, parameters).
 *
 * @param desc the descriptor
 * @param log whether to log the reason of a refusal
 * @return whether the descriptor is valid
 */
bool _coord_transform_desc_valid(const DvzCoordTransformDesc* desc, bool log);


/**
 * Return the canonical form of a valid descriptor (theta_direction 0 read as +1).
 *
 * @param desc a valid descriptor
 * @return the canonical descriptor
 */
DvzCoordTransformDesc _coord_transform_canonical(const DvzCoordTransformDesc* desc);


/**
 * Map one scaled point through a resolved projection (Stage A), in float64.
 *
 * @param proj the projection (NONE copies)
 * @param in scaled point
 * @param out projected point, NaN when outside the validity domain; may alias `in`
 */
void _coord_projection_forward(const DvzCoordProjection* proj, const double in[2], double out[2]);


/**
 * Invert one projected point to scaled values, in float64.
 *
 * POLAR reports theta in [theta_min, theta_min + 2 pi) and theta_min at the pole
 * (rho < pole_rho). NONE copies.
 *
 * @param proj the projection
 * @param theta_min wrap origin of the angle
 * @param pole_rho radius below which the point is the pole
 * @param in projected point
 * @param out scaled point; may alias `in`
 */
void _coord_projection_inverse(
    const DvzCoordProjection* proj, double theta_min, double pole_rho, const double in[2],
    double out[2]);



/*************************************************************************************************/
/*  Panel slot                                                                                   */
/*************************************************************************************************/

/**
 * Return whether a panel has a coordinate projection.
 *
 * @param panel the panel
 * @return whether the panel is projected
 */
bool _panel_projected(const DvzPanel* panel);


/**
 * Resolve the Stage A projection of a panel from its descriptor, domains and radius scale.
 *
 * @param panel the panel
 * @param out output projection (NONE when the panel is not projected)
 * @return false when the panel is projected but its projection does not resolve (rho0 NaN)
 */
bool _panel_projection_resolve(const DvzPanel* panel, DvzCoordProjection* out);


/**
 * Return projected points whose bounding box, after any rotation by theta_offset and mirror by
 * theta_direction, equals the bounding box of the projected scaled box (POLAR: an annular
 * sector): the sector corners and the outer-arc points on the rotated axes.
 *
 * @param proj the projection
 * @param theta_offset rotation of the affine fit
 * @param theta_direction mirror of the affine fit (+1 or -1)
 * @param scaled_x scaled angle endpoints
 * @param scaled_y scaled radius endpoints
 * @param out output (u, v) points before the rotation
 * @return the point count, 0 when the sector is degenerate or the projection is NONE
 */
uint32_t _coord_projection_extreme_points(
    const DvzCoordProjection* proj, double theta_offset, double theta_direction,
    const double scaled_x[2], const double scaled_y[2], double out[DVZ_COORD_EXTREME_POINTS][2]);


/**
 * Resolve the projected bounding box and read-out frame of a projected panel.
 *
 * @param panel a projected panel
 * @param scaled_x scaled angle-domain endpoints
 * @param scaled_y scaled radius-domain endpoints
 * @param out output fit
 * @return whether the projected sector is non-degenerate
 */
bool _panel_projected_fit(
    const DvzPanel* panel, const double scaled_x[2], const double scaled_y[2],
    DvzCoordProjectedFit* out);


/**
 * Return the coordinate chain an attachment draws with.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param out output chain (linear scales and NONE projection when not bound)
 */
void _attach_coord_chain(const DvzPanel* panel, const DvzPanelAttach* attach, DvzCoordChain* out);


/**
 * Map one DATA point through a coordinate chain (scales then projection), in float64.
 *
 * @param chain the chain
 * @param in DATA point (after the local transform)
 * @param out projected point; may alias `in`
 */
void _coord_chain_forward(const DvzCoordChain* chain, const double in[2], double out[2]);


/**
 * Combine a scale signature with a resolved projection: the scale signature when NONE.
 *
 * @param scale_signature signature of the bound scales
 * @param proj the resolved projection
 * @return the coordinate signature, non-zero when projected
 */
uint64_t _coord_projection_signature(uint64_t scale_signature, const DvzCoordProjection* proj);


/**
 * Return the panel-level coordinate signature: scales of the primary domains and projection.
 *
 * @param panel the panel
 * @return the signature, 0 for an identity chain
 */
uint64_t _panel_coord_signature(const DvzPanel* panel);


/**
 * Return whether a domain is allowed on a dimension of a projected panel (not reversed, angle
 * within the validity domain). Always true on unprojected panels.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param min first endpoint
 * @param max second endpoint
 * @return whether the domain is allowed
 */
bool _panel_coord_domain_valid(const DvzPanel* panel, DvzDim dim, double min, double max);


/**
 * Return whether a scale is allowed on a dimension of a projected panel (POLAR: linear angle; a
 * log radius needs a positive explicit r_origin). Always true on unprojected panels.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param scale the canonical scale
 * @return whether the scale is allowed
 */
bool _panel_coord_scale_valid(const DvzPanel* panel, DvzDim dim, const DvzAxisScaleDesc* scale);



/*************************************************************************************************/
/*  Tessellation (X2)                                                                            */
/*************************************************************************************************/

/**
 * Return whether an attachment tessellates: DATA interpolation of a tessellating family on a
 * projected panel.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return whether the attachment draws tessellated geometry
 */
bool _attach_coord_tessellates(const DvzPanel* panel, const DvzPanelAttach* attach);


/**
 * Return the zoom bucket of a projected panel from its affine fit, plot size, navigation extent
 * and device scale.
 *
 * @param panel a projected panel
 * @param out_bucket output bucket, floor(log2(device pixels per projected unit))
 * @param out_ppu optional output: current device pixels per projected unit (largest direction)
 * @return whether the bucket resolves
 */
bool _panel_coord_bucket(const DvzPanel* panel, int32_t* out_bucket, double* out_ppu);


/**
 * Tessellate polyline rows through a chain with DATA interpolation (see coord_tessellate.c).
 *
 * @param visual the visual (local transform), or NULL
 * @param chain a tessellating chain
 * @param rows source vec3 rows
 * @param count row count
 * @param subpath_lengths source subpath lengths, or NULL
 * @param subpath_count source subpath count (0: one subpath)
 * @param out output polyline, freed with _coord_tess_polyline_free()
 * @return false on allocation failure; a budget overflow returns true with budget_exceeded
 */
bool _coord_tessellate_polyline(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* rows, uint64_t count,
    const uint32_t* subpath_lengths, uint32_t subpath_count, DvzCoordTessPolyline* out);


/**
 * Free a tessellated polyline.
 *
 * @param tess the polyline
 */
void _coord_tess_polyline_free(DvzCoordTessPolyline* tess);


/**
 * Tessellate source triangles with DATA interpolation on a projected panel (XA4).
 *
 * Each edge is split, in scaled space, into a power-of-two number of pieces until the projected
 * chord error is below the tolerance of the chain's bucket. The count depends only on the edge, so
 * two triangles sharing an edge draw the same projected polyline along it (no crack). Each
 * triangle is then split into a regular grid whose level is the largest of its three edges; grid
 * points on an edge snap to that edge's polyline vertices.
 *
 * @param visual the visual (local transform), or NULL
 * @param chain a tessellating chain
 * @param rows source vec3 rows
 * @param row_count row count
 * @param tri_index three source rows per triangle, or NULL for consecutive rows
 * @param tri_count source triangle count
 * @param out output fill, freed with _coord_tess_fill_free()
 * @return false on allocation failure; a budget overflow returns true with budget_exceeded
 */
bool _coord_tessellate_triangles(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* rows, uint64_t row_count,
    const uint32_t* tri_index, uint64_t tri_count, DvzCoordTessFill* out);


/**
 * Free a tessellated triangle fill.
 *
 * @param fill the fill
 */
void _coord_tess_fill_free(DvzCoordTessFill* fill);


/**
 * Return the number of polylines tessellated since startup (render and query builds).
 *
 * @return the build count
 */
uint64_t _coord_tessellation_build_count(void);


/**
 * Set the derived-vertex budget per tessellated attachment (internal; 0 restores the default).
 *
 * @param budget the budget
 * @return the previous budget
 */
uint64_t _coord_tessellation_set_budget(uint64_t budget);


/**
 * Return the derived-vertex budget per tessellated attachment.
 *
 * @return the budget
 */
uint64_t _coord_tessellation_budget(void);


/**
 * Resolve the polar drawing frame of a POLAR panel for the current view.
 *
 * @param panel the panel
 * @param out output frame
 * @return whether the panel is a resolvable POLAR panel
 */
bool _panel_polar_frame(const DvzPanel* panel, DvzPolarFrame* out);


/**
 * Map a projected-plane point to figure logical pixels through a polar frame.
 */
void _polar_frame_uv_to_px(const DvzPolarFrame* frame, const double uv[2], double px[2]);


/**
 * Map a figure logical pixel to the projected plane through a polar frame.
 */
void _polar_frame_px_to_uv(const DvzPolarFrame* frame, const double px[2], double uv[2]);


/**
 * Return whether a figure logical pixel lies in the drawn region of a polar frame: the same test
 * as the fragment clip, in float64.
 */
bool _polar_frame_contains_px(const DvzPolarFrame* frame, const double px[2]);


/**
 * Return the current (unfrozen) projected bounding box of a polar panel's affine fit.
 *
 * @param panel the panel
 * @param box output box: xmin, xmax, ymin, ymax in the rotated projected plane
 * @return whether the panel has a polar fit
 */
bool _panel_polar_fit_box(const DvzPanel* panel, double box[4]);



/**
 * Return the plot-box aspect of a POLAR panel: the bounding box of its projected sector after the
 * affine rotation, with the view padding (Matplotlib `aspect='equal', adjustable='box'`). During
 * a rotation drag the box frozen at the start of the drag is used.
 *
 * @param panel the panel
 * @param out_aspect output width / height
 * @return whether the panel is POLAR and its box resolves
 */
bool _panel_polar_box_aspect(const DvzPanel* panel, float* out_aspect);


/**
 * Return whether an attachment draws with the polar clip when its panel frame resolves: a DATA
 * attachment of a user visual on a POLAR panel. Generated guides and non-DATA attachments are
 * not clipped.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return whether the attachment's draws need a polar clip fragment
 */
bool _panel_attach_polar_clipped(const DvzPanel* panel, const DvzPanelAttach* attach);


/**
 * Resolve the polar clip of one attachment: DATA draws of user visuals on a resolvable POLAR
 * panel. Generated guides and non-DATA attachments are not clipped.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param out output clip
 * @return whether the attachment draws with the polar clip
 */
bool _panel_polar_clip(const DvzPanel* panel, const DvzPanelAttach* attach, DvzPolarClip* out);
