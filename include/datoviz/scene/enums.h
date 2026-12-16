/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene enums                                                                                  */
/*************************************************************************************************/

#pragma once

#include "datoviz/render_types.h" /* DvzPrimitiveTopology shared by scene and DRP2. */



/*************************************************************************************************/
/*  Enums                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DVZ_FRAME_PLAN_NODE_NONE,
    DVZ_FRAME_PLAN_NODE_UPLOAD,
    DVZ_FRAME_PLAN_NODE_COMPUTE,
    DVZ_FRAME_PLAN_NODE_RENDER,
    DVZ_FRAME_PLAN_NODE_CLEAR,
    DVZ_FRAME_PLAN_NODE_COPY,
    DVZ_FRAME_PLAN_NODE_READBACK,
} DvzFramePlanNodeType;



/** Optional frame-plan emission behavior. */
typedef enum
{
    DVZ_FRAME_PLAN_EMIT_NONE = 0,
    /** Finish figure composition before normalizing associated color into straight output. */
    DVZ_FRAME_PLAN_EMIT_TRANSPARENT = 1 << 0,
} DvzFramePlanEmitFlags;



/** Direction of a FramePlan copy node. */
typedef enum
{
    DVZ_FRAME_PLAN_COPY_TEXTURE_TO_BUFFER = 0,
    DVZ_FRAME_PLAN_COPY_BUFFER_TO_TEXTURE,
} DvzFramePlanCopyDirection;



/** Ambient-occlusion quality preset. */
typedef enum
{
    DVZ_AO_QUALITY_LOW = 0,
    DVZ_AO_QUALITY_MEDIUM,
    DVZ_AO_QUALITY_HIGH,
    DVZ_AO_QUALITY_ULTRA,
} DvzAoQuality;



/** Ambient-occlusion presentation mode. */
typedef enum
{
    DVZ_AO_DEBUG_NONE = 0,
    DVZ_AO_DEBUG_VISIBILITY,
} DvzAoDebugMode;



typedef enum
{
    DVZ_SCENE_SHADER_FORMAT_WGSL,
    DVZ_SCENE_SHADER_FORMAT_GLSL,
} DvzSceneShaderFormat;


typedef enum
{
    DVZ_COLOR_PIPELINE_LINEAR_SRGB = 0,
    DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND = 1,
} DvzColorPipeline;


/** Panel composition order for visuals that the panel draws. */
typedef enum
{
    DVZ_PANEL_PAINT_ORDER_PHASED = 0, /**< Alpha mode selects the pass: opaque, then blended. */
    DVZ_PANEL_PAINT_ORDER_SOURCE = 1, /**< 2D painter order: one ordered source-over pass. */
} DvzPanelPaintOrder;


/** Where an axis grid draws relative to the data of its panel. */
typedef enum
{
    DVZ_GRID_PAINT_BELOW_DATA = 0, /**< Default: below every data visual (unchanged behaviour). */
    DVZ_GRID_PAINT_ORDERED = 1,    /**< Joins the SOURCE ordered paint pass at a z-layer. */
} DvzGridPaintMode;


/** Render scopes that panel MSAA covers in this build, as bit flags. */
typedef enum
{
    DVZ_MSAA_SCOPE_OPAQUE = 0x1,       /**< Opaque scene color and depth. */
    DVZ_MSAA_SCOPE_SOURCE_PAINT = 0x2, /**< Ordered 2D paint of `DVZ_PANEL_PAINT_ORDER_SOURCE`. */
} DvzMsaaScope;


typedef enum
{
    DVZ_GRID_SIZE_WEIGHT = 0,
    DVZ_GRID_SIZE_FIXED_PX,
} DvzGridSizeMode;


/** Grid layout mode: how grid cells and panel reserves are resolved. */
typedef enum
{
    DVZ_GRID_ALIGN_NONE = 0,     /**< Cells from tracks only; each panel keeps its own reserves. */
    DVZ_GRID_ALIGN_RESERVES = 1, /**< Measured guide bands shared per row and column boundary. */
} DvzGridAlign;


/** Layout status of one panel after the last resolution. */
typedef enum
{
    DVZ_PANEL_LAYOUT_ALIGNED = 0x01,          /**< Plot edges come from aligned grid bands. */
    DVZ_PANEL_LAYOUT_MEASURED = 0x02,         /**< Bands come from measured text extents. */
    DVZ_PANEL_LAYOUT_ASPECT_SHRUNK = 0x04,    /**< A fixed plot aspect shrank the plot box. */
    DVZ_PANEL_LAYOUT_BAND_COMPRESSED = 0x08,  /**< Bands were scaled down in a small cell. */
    DVZ_PANEL_LAYOUT_SHRINK_PENDING = 0x10,   /**< A band waits for the view to stop moving. */
    DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW = 0x20, /**< Content still exceeds its band this frame. */
} DvzPanelLayoutFlags;


typedef enum
{
    DVZ_REFERENCE_GRID_XY = 0,
    DVZ_REFERENCE_GRID_XZ,
    DVZ_REFERENCE_GRID_YZ,
    DVZ_REFERENCE_GRID_CUSTOM,
} DvzReferenceGridPlane;



typedef enum
{
    DVZ_SCENE_BUFFER_USAGE_NONE = 0x00u,
    DVZ_SCENE_BUFFER_USAGE_VERTEX = 0x01u,
    DVZ_SCENE_BUFFER_USAGE_INDEX = 0x02u,
    DVZ_SCENE_BUFFER_USAGE_UNIFORM = 0x04u,
    DVZ_SCENE_BUFFER_USAGE_STORAGE = 0x08u,
    DVZ_SCENE_BUFFER_USAGE_COPY_SRC = 0x10u,
} DvzSceneBufferUsage;



typedef enum
{
    DVZ_VISUAL_ATTR_SOURCE_PER_ITEM = 0,
    DVZ_VISUAL_ATTR_SOURCE_CONSTANT,
    DVZ_VISUAL_ATTR_SOURCE_PER_SPAN,
    DVZ_VISUAL_ATTR_SOURCE_PER_GROUP,
} DvzVisualAttrSource;



typedef enum
{
    DVZ_VISUAL_ATTR_MUTABILITY_DYNAMIC = 0,
    DVZ_VISUAL_ATTR_MUTABILITY_STATIC,
    DVZ_VISUAL_ATTR_MUTABILITY_STREAMING,
} DvzVisualAttrMutability;


typedef enum
{
    DVZ_VISUAL_TRANSFORM_NONE = 0,
    DVZ_VISUAL_TRANSFORM_LINEAR,
    DVZ_VISUAL_TRANSFORM_NONLINEAR,
    DVZ_VISUAL_TRANSFORM_CUSTOM,
} DvzVisualTransformKind;


typedef enum
{
    DVZ_VISUAL_TRANSFORM_SPACE_DATA = 0,
    DVZ_VISUAL_TRANSFORM_SPACE_VISUAL,
    DVZ_VISUAL_TRANSFORM_SPACE_PANEL,
} DvzVisualTransformSpace;


/* Coordinate interpretation for retained visual positions when attached to a panel. */
typedef enum
{
    DVZ_VISUAL_COORD_VIEW = 0,  /* metric panel view coordinates */
    DVZ_VISUAL_COORD_DATA = 1,  /* default: positions are panel data/domain coordinates */
    DVZ_VISUAL_COORD_PANEL = 2, /* normalized panel coordinates, intentionally viewport-shaped */
    DVZ_VISUAL_COORD_PANEL_PIXEL = 3, /* panel-local logical pixels, top-left origin */
} DvzVisualCoordSpace;


/** Axis whose source positions are plot fractions on a mixed 2D attachment. */
typedef enum
{
    DVZ_PLOT_FRACTION_AXIS_NONE = 0,
    DVZ_PLOT_FRACTION_AXIS_X = 1,
    DVZ_PLOT_FRACTION_AXIS_Y = 2,
} DvzPlotFractionAxis;


/* Explicit scissor selection for a visual attached to a panel. */
typedef enum
{
    DVZ_VISUAL_CLIP_AUTO = 0,  /* derive from generated role, visual ops, and coordinate space */
    DVZ_VISUAL_CLIP_PANEL = 1, /* full panel scissor */
    DVZ_VISUAL_CLIP_PLOT = 2,  /* inner plot scissor */
} DvzVisualClipRect;


/* Explicit viewport selection for a visual attached to a panel. */
typedef enum
{
    DVZ_VISUAL_VIEWPORT_AUTO =
        0, /* derive from generated role, visual ops, and coordinate space */
    DVZ_VISUAL_VIEWPORT_PANEL = 1,  /* full panel viewport */
    DVZ_VISUAL_VIEWPORT_PLOT = 2,   /* inner plot viewport */
    DVZ_VISUAL_VIEWPORT_TARGET = 3, /* render target viewport */
} DvzVisualViewportRect;


/* How an attachment's segments follow a nonlinear coordinate chain. */
typedef enum
{
    /* Transform vertices; join them with straight screen segments (Matplotlib default). */
    DVZ_COORD_INTERPOLATION_CHORD = 0,
    /* Segments follow the transform. Accepted with no effect on Cartesian panels. */
    DVZ_COORD_INTERPOLATION_DATA = 1,
} DvzCoordInterpolation;


/* Panel coordinate projections applied after the per-axis scales (2D panels only). */
typedef enum
{
    /* No projection: the identity Cartesian chain. */
    DVZ_COORD_TRANSFORM_NONE = 0,
    /* Polar: X is the angle in radians, Y the radius; Matplotlib PolarTransform. */
    DVZ_COORD_TRANSFORM_POLAR = 1,
} DvzCoordTransformKind;


/* Draw status of one attachment through its panel's coordinate chain (DvzCoordAttachState). */
typedef enum
{
    /* Drawn (always on a linear panel and for non-DATA attachments). */
    DVZ_COORD_ATTACH_DRAWN = 0,
    /* Not drawn: the family, coordinate space or interpolation cannot draw on this panel. */
    DVZ_COORD_ATTACH_UNSUPPORTED = 1,
    /* Not drawn: the tessellated geometry exceeds the derived-vertex budget or buffer cap. */
    DVZ_COORD_ATTACH_BUDGET_EXCEEDED = 2,
    /* Supported, but no frame has built its geometry for the current view yet. */
    DVZ_COORD_ATTACH_PENDING = 3,
} DvzCoordAttachStatus;


/* Coordinate spaces for explicit panel point conversions. */
typedef enum
{
    DVZ_PANEL_COORD_FIGURE_PX = 0, /* figure logical pixels */
    DVZ_PANEL_COORD_PANEL_PX = 1,  /* panel-local logical pixels, origin at outer rect */
    DVZ_PANEL_COORD_INNER_PX = 2,  /* inner-rect logical pixels, after padding */
    DVZ_PANEL_COORD_PLOT_PX = 3,   /* plot-local logical pixels, after padding and reserve */
    DVZ_PANEL_COORD_DATA = 4,      /* panel data/domain coordinates */
    DVZ_PANEL_COORD_VIEW = 5,      /* panel view/visual coordinates */
} DvzPanelCoordSpace;


typedef enum
{
    DVZ_VISUAL_SHADER_NONE = 0,
    DVZ_VISUAL_SHADER_CUSTOM_FAMILY,
    DVZ_VISUAL_SHADER_BUILTIN_REPLACEMENT,
} DvzVisualShaderKind;


typedef enum
{
    DVZ_VISUAL_SHADER_SOURCE_NONE = 0,
    DVZ_VISUAL_SHADER_SOURCE_GLSL,
    DVZ_VISUAL_SHADER_SOURCE_WGSL,
    DVZ_VISUAL_SHADER_SOURCE_SPIRV,
} DvzVisualShaderSource;



/* Whether a visual is affected by its panel's controller (panzoom/arcball). */
typedef enum
{
    DVZ_CONTROLLER_APPLY = 0, /* default: panzoom/arcball MVP applies to the visual */
    DVZ_CONTROLLER_FIXED = 1, /* visual is unaffected by navigation; identity MVP */
    DVZ_CONTROLLER_APPLY_ISOTROPIC_LOCAL =
        2, /* apply MVP, keep shader-generated local offsets isotropic */
    DVZ_CONTROLLER_APPLY_VIEW_PROJ = 3, /* apply view/proj, ignore controller model */
} DvzControllerMode;


typedef enum
{
    DVZ_CONTROLLER_LINK_NONE = 0x00u,
    DVZ_CONTROLLER_LINK_ROTATION = 0x01u,
    DVZ_CONTROLLER_LINK_PAN = 0x02u,
    DVZ_CONTROLLER_LINK_ZOOM = 0x04u,
    DVZ_CONTROLLER_LINK_EXTENT_X = 0x08u,
    DVZ_CONTROLLER_LINK_EXTENT_Y = 0x10u,
    DVZ_CONTROLLER_LINK_CAMERA = 0x20u,
} DvzControllerLinkComponent;


typedef enum
{
    DVZ_CONTROLLER_LINK_ONE_WAY = 0,
    /* Propagate from whichever endpoint is actively interacting, source-to-target otherwise. */
    DVZ_CONTROLLER_LINK_TWO_WAY = 1,
} DvzControllerLinkMode;



typedef enum
{
    DVZ_ALPHA_OPAQUE = 0,
    DVZ_ALPHA_BLENDED,
    DVZ_ALPHA_WBOIT,
    DVZ_ALPHA_DEPTH_PEEL,
    DVZ_ALPHA_MASK,
} DvzAlphaMode;


typedef enum
{
    DVZ_BLEND_SOURCE_OVER = 0,
    DVZ_BLEND_ADDITIVE,
} DvzBlendMode;


typedef enum
{
    DVZ_MATERIAL_MODEL_UNLIT = 0,
    DVZ_MATERIAL_MODEL_PHONG,
    DVZ_MATERIAL_MODEL_STANDARD,
    DVZ_MATERIAL_MODEL_LIMB,
    DVZ_MATERIAL_MODEL_LAMBERT,
} DvzMaterialModel;


typedef enum
{
    DVZ_LIGHT_AMBIENT = 0,
    DVZ_LIGHT_DIRECTIONAL,
} DvzLightType;


typedef enum
{
    DVZ_SPHERE_FLAGS_NONE = 0x0000,
    DVZ_SPHERE_FLAGS_LIGHTING = 0x0001,
} DvzSphereFlags;


typedef enum
{
    DVZ_SPHERE_MODE_FAST_IMPOSTOR = 0,
    DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR = 1,
} DvzSphereMode;


typedef enum
{
    DVZ_SEGMENT_CAP_NONE = 0,
    DVZ_SEGMENT_CAP_ROUND = 1,
    DVZ_SEGMENT_CAP_TRIANGLE_IN = 2,
    DVZ_SEGMENT_CAP_TRIANGLE_OUT = 3,
    DVZ_SEGMENT_CAP_SQUARE = 4,
    DVZ_SEGMENT_CAP_BUTT = 5,
} DvzSegmentCap;


typedef enum
{
    DVZ_VECTOR_ANCHOR_TAIL = 0,
    DVZ_VECTOR_ANCHOR_CENTER = 1,
    DVZ_VECTOR_ANCHOR_HEAD = 2,
} DvzVectorAnchor;


typedef enum
{
    DVZ_PATH_JOIN_MITER = 0,
    DVZ_PATH_JOIN_ROUND = 1,
    DVZ_PATH_JOIN_BEVEL = 2,
} DvzPathJoin;


/** Line representation requested for a path visual. */
typedef enum
{
    /** Default. Anti-aliased stroke with `line_width`, otherwise the primitive line strip. */
    DVZ_PATH_LINE_STROKED = 0,
    /** Every finite authored segment as a one-physical-pixel line list. */
    DVZ_PATH_LINE_THIN = 1,
    /** GPU series envelope for eligible paths; unsupported attachment views use STROKED. */
    DVZ_PATH_LINE_ENVELOPE = 2,
    /** Calibrated STROKED/ENVELOPE choice; unknown profiles use STROKED/UNCALIBRATED. */
    DVZ_PATH_LINE_AUTO = 3,
} DvzPathLineMode;


/** Why a path attachment draws its effective line mode. */
typedef enum
{
    DVZ_PATH_LINE_REASON_NONE = 0,
    DVZ_PATH_LINE_REASON_NOT_EMITTED,
    DVZ_PATH_LINE_REASON_UNSUPPORTED_VISUAL_STATE,
    DVZ_PATH_LINE_REASON_NOT_OPAQUE,
    DVZ_PATH_LINE_REASON_UNSUPPORTED_BLEND,
    DVZ_PATH_LINE_REASON_DEPTH_CUE,
    DVZ_PATH_LINE_REASON_NON_UNIFORM_STYLE,
    DVZ_PATH_LINE_REASON_CLOSED_SUBPATH,
    DVZ_PATH_LINE_REASON_ENDPOINT_GAPS,
    DVZ_PATH_LINE_REASON_NON_PLANAR_Z,
    DVZ_PATH_LINE_REASON_NON_MONOTONE_X,
    DVZ_PATH_LINE_REASON_NO_FINITE_RUNS,
    DVZ_PATH_LINE_REASON_SINGLETON_RUNS,
    DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM,
    DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW,
    DVZ_PATH_LINE_REASON_PRECISION_LIMIT,
    DVZ_PATH_LINE_REASON_RESOURCE_LIMIT,
    DVZ_PATH_LINE_REASON_UNCALIBRATED,
    DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER,
    DVZ_PATH_LINE_REASON_BELOW_THRESHOLD,
    DVZ_PATH_LINE_REASON_DASHED,
} DvzPathLineReason;


/** Flags reported in `DvzPathLineStatus.status_flags`. */
typedef enum
{
    /** `span_samples` and `span_runs` describe an eligible series. */
    DVZ_PATH_LINE_STATUS_SPAN_KNOWN = 1u << 0,
    /** The requested mode could not be drawn; `reason` says why. */
    DVZ_PATH_LINE_STATUS_REQUEST_FAILED = 1u << 1,
    /** The once-per-visual density warning has been logged. */
    DVZ_PATH_LINE_STATUS_DENSITY_WARNED = 1u << 2,
    /** The runtime emitter was reset after this status was committed. */
    DVZ_PATH_LINE_STATUS_GPU_STATE_DROPPED = 1u << 3,
} DvzPathLineStatusFlags;


/** Polygon overlap composition order within one composite view. */
typedef enum
{
    DVZ_POLYGON_ORDER_ITEMS = 0,      /**< Each region's fill followed by its stroke. */
    DVZ_POLYGON_ORDER_COLLECTION = 1, /**< All fills followed by all strokes. */
} DvzPolygonOrder;


typedef enum
{
    DVZ_GRAPH_EDGE_MODE_SEGMENT = 0,
    DVZ_GRAPH_EDGE_MODE_PATH = 1,
    DVZ_GRAPH_EDGE_MODE_BEZIER = 2,
} DvzGraphEdgeMode;


typedef enum
{
    DVZ_MARKER_STYLE_FLAGS_NONE = 0,
    DVZ_MARKER_STYLE_FLAGS_EDGE_FROM_FACE = 0x0001, // Use the item color on framed path outlines.
} DvzMarkerStyleFlags;


typedef enum
{
    DVZ_MARKER_SHAPE_DISC = 0,
    DVZ_MARKER_SHAPE_SQUARE,
    DVZ_MARKER_SHAPE_TRIANGLE,
    DVZ_MARKER_SHAPE_DIAMOND,
    DVZ_MARKER_SHAPE_CROSS,
    DVZ_MARKER_SHAPE_RING,
    DVZ_MARKER_SHAPE_TARGET,
    DVZ_MARKER_SHAPE_ASTERISK,
    DVZ_MARKER_SHAPE_CHEVRON,
    DVZ_MARKER_SHAPE_CLOVER,
    DVZ_MARKER_SHAPE_CLUB,
    DVZ_MARKER_SHAPE_ARROW,
    DVZ_MARKER_SHAPE_ELLIPSE,
    DVZ_MARKER_SHAPE_HBAR,
    DVZ_MARKER_SHAPE_HEART,
    DVZ_MARKER_SHAPE_INFINITY,
    DVZ_MARKER_SHAPE_PIN,
    DVZ_MARKER_SHAPE_SPADE,
    DVZ_MARKER_SHAPE_TAG,
    DVZ_MARKER_SHAPE_VBAR,
    DVZ_MARKER_SHAPE_ROUNDED_RECT,
    DVZ_MARKER_SHAPE_THIN_DIAMOND,
} DvzMarkerShape;


typedef enum
{
    DVZ_SYMBOL_DISC = DVZ_MARKER_SHAPE_DISC,
    DVZ_SYMBOL_SQUARE = DVZ_MARKER_SHAPE_SQUARE,
    DVZ_SYMBOL_TRIANGLE = DVZ_MARKER_SHAPE_TRIANGLE,
    DVZ_SYMBOL_DIAMOND = DVZ_MARKER_SHAPE_DIAMOND,
    DVZ_SYMBOL_CROSS = DVZ_MARKER_SHAPE_CROSS,
    DVZ_SYMBOL_RING = DVZ_MARKER_SHAPE_RING,
    DVZ_SYMBOL_TARGET = DVZ_MARKER_SHAPE_TARGET,
    DVZ_SYMBOL_ASTERISK = DVZ_MARKER_SHAPE_ASTERISK,
    DVZ_SYMBOL_CHEVRON = DVZ_MARKER_SHAPE_CHEVRON,
    DVZ_SYMBOL_CLOVER = DVZ_MARKER_SHAPE_CLOVER,
    DVZ_SYMBOL_CLUB = DVZ_MARKER_SHAPE_CLUB,
    DVZ_SYMBOL_ARROW = DVZ_MARKER_SHAPE_ARROW,
    DVZ_SYMBOL_ELLIPSE = DVZ_MARKER_SHAPE_ELLIPSE,
    DVZ_SYMBOL_HBAR = DVZ_MARKER_SHAPE_HBAR,
    DVZ_SYMBOL_HEART = DVZ_MARKER_SHAPE_HEART,
    DVZ_SYMBOL_INFINITY = DVZ_MARKER_SHAPE_INFINITY,
    DVZ_SYMBOL_PIN = DVZ_MARKER_SHAPE_PIN,
    DVZ_SYMBOL_SPADE = DVZ_MARKER_SHAPE_SPADE,
    DVZ_SYMBOL_TAG = DVZ_MARKER_SHAPE_TAG,
    DVZ_SYMBOL_VBAR = DVZ_MARKER_SHAPE_VBAR,
    DVZ_SYMBOL_ROUNDED_RECT = DVZ_MARKER_SHAPE_ROUNDED_RECT,
    DVZ_SYMBOL_THIN_DIAMOND = DVZ_MARKER_SHAPE_THIN_DIAMOND,
} DvzSymbolBuiltin;


typedef enum
{
    DVZ_SYMBOL_SOURCE_NONE = 0,
    DVZ_SYMBOL_SOURCE_BUILTIN,
    DVZ_SYMBOL_SOURCE_BITMAP,
    DVZ_SYMBOL_SOURCE_SDF,
    DVZ_SYMBOL_SOURCE_MSDF,
} DvzSymbolSourceKind;


typedef enum
{
    DVZ_SHAPE_ASPECT_FILLED = 0,
    DVZ_SHAPE_ASPECT_STROKE = 1,
    DVZ_SHAPE_ASPECT_OUTLINE = 2,
} DvzShapeAspect;


typedef enum
{
    DVZ_DEPTH_CUE_NONE = 0,
    DVZ_DEPTH_CUE_FADE_TO_BACKGROUND,
    DVZ_DEPTH_CUE_DESATURATE,
    DVZ_DEPTH_CUE_DARKEN,
} DvzDepthCueMode;


typedef enum
{
    DVZ_DEPTH_CUE_METRIC_CLIP_DEPTH = 0,
    DVZ_DEPTH_CUE_METRIC_EYE_DISTANCE,
    DVZ_DEPTH_CUE_METRIC_WORLD_DISTANCE,
} DvzDepthCueMetric;


typedef enum
{
    DVZ_DEPTH_CUE_FALLOFF_LINEAR = 0,
    DVZ_DEPTH_CUE_FALLOFF_EXPONENTIAL,
} DvzDepthCueFalloff;


typedef enum
{
    DVZ_IMAGE_SAMPLING_LINEAR = 0,
    DVZ_IMAGE_SAMPLING_NEAREST,
    DVZ_IMAGE_SAMPLING_HANNING,
} DvzImageSampling;


typedef enum
{
    DVZ_VOLUME_SAMPLING_LINEAR = 0,
    DVZ_VOLUME_SAMPLING_NEAREST,
} DvzVolumeSamplingMode;


typedef enum
{
    DVZ_VOLUME_RENDER_SLICE = 0,
    DVZ_VOLUME_RENDER_MIP,
    DVZ_VOLUME_RENDER_COMPOSITE,
} DvzVolumeRenderMode;



typedef enum
{
    DVZ_VOLUME_AXIS_X = 0,
    DVZ_VOLUME_AXIS_Y = 1,
    DVZ_VOLUME_AXIS_Z = 2,
} DvzVolumeAxis;



typedef enum
{
    DVZ_SCENE_TARGET_NONE = 0,
    DVZ_SCENE_TARGET_OBJECT,
    DVZ_SCENE_TARGET_ITEM,
    DVZ_SCENE_TARGET_VERTEX,
    DVZ_SCENE_TARGET_FACE,
    DVZ_SCENE_TARGET_PIXEL,
    DVZ_SCENE_TARGET_SAMPLE,
    DVZ_SCENE_TARGET_STRIP,
    DVZ_SCENE_TARGET_SEGMENT,
    DVZ_SCENE_TARGET_TRIANGLE,
    DVZ_SCENE_TARGET_TEXT,
    DVZ_SCENE_TARGET_ANNOTATION,
    DVZ_SCENE_TARGET_GUIDE,
    DVZ_SCENE_TARGET_ALL_RENDERED,
} DvzSceneTargetKind;



typedef enum
{
    DVZ_SCENE_VISUAL_FAMILY_NONE = 0,
    DVZ_SCENE_VISUAL_FAMILY_POINT,
    DVZ_SCENE_VISUAL_FAMILY_PIXEL,
    DVZ_SCENE_VISUAL_FAMILY_MARKER,
    DVZ_SCENE_VISUAL_FAMILY_SEGMENT,
    DVZ_SCENE_VISUAL_FAMILY_VECTOR,
    DVZ_SCENE_VISUAL_FAMILY_PATH,
    DVZ_SCENE_VISUAL_FAMILY_IMAGE,
    DVZ_SCENE_VISUAL_FAMILY_MESH,
    DVZ_SCENE_VISUAL_FAMILY_VOLUME,
    DVZ_SCENE_VISUAL_FAMILY_PRIMITIVE,
    DVZ_SCENE_VISUAL_FAMILY_SPHERE,
    DVZ_SCENE_VISUAL_FAMILY_GLYPH,
    DVZ_SCENE_VISUAL_FAMILY_TEXT,
    DVZ_SCENE_VISUAL_FAMILY_LABELS,
    DVZ_SCENE_VISUAL_FAMILY_SPLAT,
    DVZ_SCENE_VISUAL_FAMILY_STOCK_MARKER = 16,
} DvzSceneVisualFamily;



typedef enum
{
    DVZ_QUERY_HIT_FRONTMOST = 0,
    DVZ_QUERY_HIT_OPAQUE_PREFERRED,
    DVZ_QUERY_HIT_ALL,
} DvzQueryHitPolicy;


typedef enum
{
    DVZ_QUERY_PROFILE_UNSUPPORTED = 0,
    DVZ_QUERY_PROFILE_U32_R32,
    DVZ_QUERY_PROFILE_U64_RG32,
    DVZ_QUERY_PROFILE_U64_2XR32,
} DvzQueryProfile;


typedef enum
{
    DVZ_QUERY_STATUS_UNKNOWN = 0,
    DVZ_QUERY_STATUS_HIT,
    DVZ_QUERY_STATUS_MISS,
    DVZ_QUERY_STATUS_OUTSIDE_PANEL,
    DVZ_QUERY_STATUS_STALE_DROPPED,
    DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL,
    DVZ_QUERY_STATUS_UNSUPPORTED_TARGET,
    DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY,
    DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE,
    DVZ_QUERY_STATUS_UNSUPPORTED_GPU_FORMAT,
    DVZ_QUERY_STATUS_GPU_EXEC_FAILED,
    DVZ_QUERY_STATUS_READBACK_FAILED,
    DVZ_QUERY_STATUS_DECODE_FAILED,
    /** The request pixel is covered by a path drawn as a series envelope, which keeps no item
     * identity. `visual_id` names the path; lower visuals are not reported. */
    DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION,
} DvzQueryStatus;


typedef enum
{
    DVZ_QUERY_VALUE_NONE = 0,
    DVZ_QUERY_VALUE_SCALAR,
    DVZ_QUERY_VALUE_VEC2,
    DVZ_QUERY_VALUE_VEC3,
    DVZ_QUERY_VALUE_VEC4,
    DVZ_QUERY_VALUE_CATEGORY,
    DVZ_QUERY_VALUE_TEXT,
    DVZ_QUERY_VALUE_OPAQUE_FAMILY_PAYLOAD,
} DvzQueryValueKind;



typedef enum
{
    DVZ_SELECT_REPLACE = 0,
    DVZ_SELECT_ADDITIVE,
    DVZ_SELECT_SUBTRACT,
    DVZ_SELECT_TOGGLE,
} DvzSelectMode;


typedef enum
{
    DVZ_ITEM_STATE_NONE = 0,
    DVZ_ITEM_STATE_HOVERED = 1u << 0,
    DVZ_ITEM_STATE_SELECTED = 1u << 1,
    DVZ_ITEM_STATE_ACTIVE = 1u << 2,
    DVZ_ITEM_STATE_LINKED = 1u << 3,
    DVZ_ITEM_STATE_FILTERED = 1u << 4,
    DVZ_ITEM_STATE_DISABLED = 1u << 5,
} DvzItemStateKind;


typedef enum
{
    DVZ_ITEM_STATE_VISUAL_NONE = 0,
    DVZ_ITEM_STATE_VISUAL_ALPHA = 1u << 0,
    DVZ_ITEM_STATE_VISUAL_TINT = 1u << 1,
    DVZ_ITEM_STATE_VISUAL_SCALE = 1u << 2,
} DvzItemStateVisualFlag;


typedef enum
{
    DVZ_VISUAL_ATTR_FORMAT_DEFAULT = 0,
    DVZ_VISUAL_ATTR_FORMAT_RGBA_U8,
    DVZ_VISUAL_ATTR_FORMAT_SCALAR_F32,
} DvzVisualAttrFormat;



typedef enum
{
    DVZ_SCALE_CONTINUOUS = 0,
    DVZ_SCALE_CATEGORICAL,
} DvzScaleKind;



typedef enum
{
    DVZ_COLORMAP_CONTINUOUS = 0,
    DVZ_COLORMAP_CATEGORICAL,
} DvzColormapKind;



typedef enum
{
    DVZ_BUILTIN_COLORMAP_NONE = 0,
    DVZ_BUILTIN_COLORMAP_VIRIDIS,
    DVZ_BUILTIN_COLORMAP_MAGMA,
    DVZ_BUILTIN_COLORMAP_PLASMA,
    DVZ_BUILTIN_COLORMAP_INFERNO,
    DVZ_BUILTIN_COLORMAP_CIVIDIS,
    DVZ_BUILTIN_COLORMAP_TURBO,
    DVZ_BUILTIN_COLORMAP_GRAY,
} DvzBuiltinColormap;



typedef enum
{
    DVZ_COLORBAR_ORIENTATION_VERTICAL = 0,
    DVZ_COLORBAR_ORIENTATION_HORIZONTAL,
} DvzColorbarOrientation;


typedef enum
{
    DVZ_COLORBAR_PLACEMENT_ATTACHED = 0,
    DVZ_COLORBAR_PLACEMENT_DETACHED,
} DvzColorbarPlacementMode;


typedef enum
{
    DVZ_LEGEND_PLACEMENT_ATTACHED = 0,
    DVZ_LEGEND_PLACEMENT_DETACHED,
} DvzLegendPlacementMode;



typedef enum
{
    DVZ_PLACEMENT_SPACE_PANEL = 0,
    DVZ_PLACEMENT_SPACE_FIGURE,
} DvzPlacementSpace;



typedef enum
{
    DVZ_HORIZONTAL_ANCHOR_LEFT = 0,
    DVZ_HORIZONTAL_ANCHOR_CENTER,
    DVZ_HORIZONTAL_ANCHOR_RIGHT,
} DvzHorizontalAnchor;



typedef enum
{
    DVZ_VERTICAL_ANCHOR_TOP = 0,
    DVZ_VERTICAL_ANCHOR_CENTER,
    DVZ_VERTICAL_ANCHOR_BOTTOM,
} DvzVerticalAnchor;



/**
 * Horizontal anchor of a rotated X-axis tick-label box on its tick.
 *
 * The rotated label's axis-aligned bounding box puts this edge on the tick position.
 * Zero is the centre so zero-initialised styles keep centred labels.
 */
typedef enum
{
    DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER = 0,
    DVZ_AXIS_TICK_LABEL_ANCHOR_LEFT,
    DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT,
} DvzAxisTickLabelAnchor;



/**
 * Side of the plot edge that axis tick marks extend to.
 *
 * Outward ticks start on the plot edge and point away from the plot, like Matplotlib's default.
 * In-and-out ticks put half their length on each side. Zero is outward so zero-initialised
 * styles get outward ticks.
 */
typedef enum
{
    DVZ_AXIS_TICK_DIRECTION_OUT = 0,
    DVZ_AXIS_TICK_DIRECTION_IN,
    DVZ_AXIS_TICK_DIRECTION_INOUT,
} DvzAxisTickDirection;


/** Parts of one 3D axis, as a bit mask. */
typedef enum
{
    DVZ_AXES3D_PART_AXIS = 0x01, /**< Axis line, ticks, tick labels and axis label. */
    DVZ_AXES3D_PART_GRID = 0x02, /**< Grid lines on the two far panes that hold this axis. */
    DVZ_AXES3D_PART_PANE = 0x04, /**< The far pane normal to this axis. */
} DvzAxes3DPart;



/** Gestures of the polar axes navigation, as a bit mask. */
typedef enum
{
    DVZ_POLAR_NAV_ZOOM = 0x01,        /**< Right-drag and wheel zoom about the pole. */
    DVZ_POLAR_NAV_ROTATE = 0x02,      /**< Left-drag outside the radius labels rotates. */
    DVZ_POLAR_NAV_RLABEL_DRAG = 0x04, /**< Left-drag on the radius labels moves them. */
} DvzPolarNavigation;



/**
 * Minor tick locator of an axis.
 *
 * `SUBDIVIDE` splits each interval between consecutive major ticks into `minor_per_interval + 1`
 * equal parts on linear axes; log axes keep their `LogLocator(subs='auto')` minors and symlog
 * axes draw none. `AUTO` follows Matplotlib's minor locator for the axis scale and recomputes it
 * from the visible range in every frame: `AutoMinorLocator` on linear axes, including minors
 * between the view edges and the outer majors, and `SymmetricalLogLocator(subs)` on symlog axes.
 */
typedef enum
{
    DVZ_AXIS_MINOR_LOCATOR_SUBDIVIDE = 0,
    DVZ_AXIS_MINOR_LOCATOR_AUTO,
    /* Matplotlib `MultipleLocator(minor_base)` minors; needs the MULTIPLE_V1 major locator. */
    DVZ_AXIS_MINOR_LOCATOR_MULTIPLE,
} DvzAxisMinorLocator;



/**
 * Minor tick status of an axis for its current view.
 *
 * `OVERFLOW` means the minor locator places more than `DVZ_AXIS_MAX_MINOR_TICKS` distinct minors
 * in the view: no minor ticks are drawn on the axis for that view rather than a partial set.
 */
typedef enum
{
    DVZ_AXIS_MINOR_STATUS_OK = 0,
    DVZ_AXIS_MINOR_STATUS_OVERFLOW,
} DvzAxisMinorStatus;



/**
 * Major tick locator of a 2D linear axis.
 *
 * `NICE` is the default automatic locator. `MAXN_INTEGER_V1` is Matplotlib 3.11
 * `MaxNLocator(nbins=9, steps=[1, 2, 5, 10], integer=True)` with `ScalarFormatter` labels
 * (no offset, no scientific notation), as `matshow` and `spy` install. It takes no parameters
 * and is refused on log, symlog, calendar, datetime, unit, 3D and polar axes and with explicit
 * or minor ticks. A view outside its domain draws no major ticks, labels, grid or mirror marks
 * and dvz_axis_major_tick_state() reports `DVZ_AXIS_MAJOR_STATUS_REFUSED`.
 */
typedef enum
{
    DVZ_AXIS_MAJOR_LOCATOR_NICE = 0,
    DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1 = 1,
    /* Matplotlib 3.11 `MultipleLocator(major_base, major_offset)`: the ticks Matplotlib draws
     * for the view (locator output inside the view, 1e-10 relative slack). Needs a non-default
     * label format; same axis restrictions as MAXN_INTEGER_V1. */
    DVZ_AXIS_MAJOR_LOCATOR_MULTIPLE_V1 = 2,
} DvzAxisMajorLocator;



/**
 * Major tick label format of a 2D linear axis (see DvzAxisTickPolicy).
 *
 * `FIXED_V1` is Python's `format(x, ".Nf")` (Matplotlib `StrMethodFormatter('{x:.Nf}')`) with
 * `label_decimals` = N. `PERCENT_V1` is Matplotlib `PercentFormatter(xmax, decimals, symbol)`:
 * `100.0 * (x / xmax)` with `label_decimals` places, or with -1 its automatic rule from the
 * view span. Both replace '-' with U+2212 unless `label_ascii_minus` is set
 * (`axes.unicode_minus` False). A formatted axis commits its major ticks and labels (see
 * dvz_axis_major_tick_state()).
 */
typedef enum
{
    DVZ_AXIS_LABEL_FORMAT_DEFAULT = 0,
    DVZ_AXIS_LABEL_FORMAT_FIXED_V1 = 1,
    DVZ_AXIS_LABEL_FORMAT_PERCENT_V1 = 2,
} DvzAxisLabelFormat;



/** How an infinite line is defined (dvz_panel_add_visual_infinite_line()). */
typedef enum
{
    DVZ_INFINITE_LINE_THROUGH = 1, /* through anchor and a second point, in the anchor space */
    DVZ_INFINITE_LINE_SLOPE = 2,   /* through anchor with a slope in scaled data units */
} DvzInfiniteLineMode;



/** Coordinate space of an infinite line's anchor and second point. */
typedef enum
{
    DVZ_INFINITE_LINE_SPACE_DATA = 1,          /* primary data coordinates */
    DVZ_INFINITE_LINE_SPACE_PLOT_FRACTION = 2, /* 0..1 across the plot, both axes */
} DvzInfiniteLineSpace;



/** Status of an infinite line for its panel's current view. */
typedef enum
{
    DVZ_INFINITE_LINE_PENDING = 0, /* not computed yet (no prepared frame or state call) */
    DVZ_INFINITE_LINE_OK = 1,      /* the segment is committed and drawn */
    DVZ_INFINITE_LINE_REFUSED = 2, /* the view or definition is unsupported; nothing is drawn */
} DvzInfiniteLineStatus;



/** Why an infinite line was refused. */
typedef enum
{
    DVZ_INFINITE_LINE_REASON_NONE = 0,
    DVZ_INFINITE_LINE_REASON_SCALE,     /* a non-linear axis scale */
    DVZ_INFINITE_LINE_REASON_PANEL,     /* a projected, 3D or view-less panel, or a twin binding */
    DVZ_INFINITE_LINE_REASON_NONFINITE, /* a non-finite input, view or endpoint */
    DVZ_INFINITE_LINE_REASON_IDENTICAL, /* the two points coincide */
    DVZ_INFINITE_LINE_REASON_PRECISION, /* float32 projection exceeds the pixel error bound */
} DvzInfiniteLineReason;



/** Which of Matplotlib's three AxLine cases produced the segment. */
typedef enum
{
    DVZ_INFINITE_LINE_CASE_NONE = 0,
    DVZ_INFINITE_LINE_CASE_HORIZONTAL = 1, /* slope 0 */
    DVZ_INFINITE_LINE_CASE_VERTICAL = 2,   /* infinite slope */
    DVZ_INFINITE_LINE_CASE_GENERAL = 3,    /* middle two of the four view intersections */
} DvzInfiniteLineCase;



/**
 * Status of the committed major ticks of an axis (see dvz_axis_major_tick_state()).
 */
typedef enum
{
    DVZ_AXIS_MAJOR_STATUS_NOT_APPLICABLE = 0, /* the axis does not use a stateful locator */
    DVZ_AXIS_MAJOR_STATUS_OK,                 /* readings committed for the current view */
    DVZ_AXIS_MAJOR_STATUS_REFUSED,            /* the current view was refused; nothing drawn */
    DVZ_AXIS_MAJOR_STATUS_PENDING,            /* no view resolved since the policy was set */
} DvzAxisMajorStatus;



/**
 * Reason of a refused major tick view.
 */
typedef enum
{
    DVZ_AXIS_MAJOR_REASON_NONE = 0,
    DVZ_AXIS_MAJOR_REASON_DOMAIN,     /* nonfinite limit or |limit| > 32768 */
    DVZ_AXIS_MAJOR_REASON_SPAN,       /* span below 1e-4 */
    DVZ_AXIS_MAJOR_REASON_CENTER,     /* |center| >= 100 * span */
    DVZ_AXIS_MAJOR_REASON_COUNT,      /* more locations than DVZ_AXIS_MAX_MAJOR_STATE, or < 2 */
    DVZ_AXIS_MAJOR_REASON_LABEL,      /* labels need an offset, scientific form or > 7 places */
    DVZ_AXIS_MAJOR_REASON_LOCALE,     /* the C decimal point is not "." */
    DVZ_AXIS_MAJOR_REASON_PARAMETERS, /* the axis state is incompatible with the locator */
    DVZ_AXIS_MAJOR_REASON_FORMAT,     /* a label is not finite or does not fit the label size */
} DvzAxisMajorReason;



/**
 * Parts of an axis drawn on the opposite side of its plot (see dvz_axis_set_mirror()).
 */
typedef enum
{
    DVZ_AXIS_MIRROR_MAJOR_MARKS = 0x1, /* the major tick marks of the same committed ticks */
    DVZ_AXIS_MIRROR_SPINE = 0x2,       /* the spine, with the axis spine style */
} DvzAxisMirrorParts;



/**
 * Per-axis scale of a 2D panel dimension.
 *
 * The scale maps DATA values to scaled values before the affine panel view. Ranges, tick values
 * and retained positions stay in DATA units. `DVZ_SCALE_*` names belong to colour scales.
 */
typedef enum
{
    /** Identity: the panel maps DATA values affinely, as before scales existed. */
    DVZ_AXIS_SCALE_LINEAR = 0,
    /** Logarithmic: `log10(x)` for every base; the base only places ticks. */
    DVZ_AXIS_SCALE_LOG = 1,
    /** Symmetric logarithm, Matplotlib's `SymmetricalLogTransform`. */
    DVZ_AXIS_SCALE_SYMLOG = 2,
} DvzAxisScaleKind;



/** Treatment of non-positive DATA values on a logarithmic axis. */
typedef enum
{
    /** Map `x <= 0` to `-1000 * log10(base)`, Matplotlib's default `nonpositive='clip'`. */
    DVZ_AXIS_SCALE_NONPOSITIVE_CLIP = 0,
    /** Map `x <= 0` to NaN, which breaks a path run like a non-finite row. */
    DVZ_AXIS_SCALE_NONPOSITIVE_MASK = 1,
} DvzAxisScaleNonpositive;



/** Side of the plot that carries one 2D axis guide (at most one guide per side). */
typedef enum
{
    /** X at the bottom, Y at the left for the primary axis; the free side for an extra axis. */
    DVZ_AXIS_SIDE_DEFAULT = 0,
    DVZ_AXIS_SIDE_BOTTOM = 1,
    DVZ_AXIS_SIDE_TOP = 2,
    DVZ_AXIS_SIDE_LEFT = 3,
    DVZ_AXIS_SIDE_RIGHT = 4,
} DvzAxisSide;



/** Physical along-span position of a 2D axis label or colorbar title. */
typedef enum
{
    DVZ_GUIDE_LABEL_POSITION_CENTRE = 0,
    DVZ_GUIDE_LABEL_POSITION_START = 1,
    DVZ_GUIDE_LABEL_POSITION_END = 2,
} DvzGuideLabelPosition;



/** Direction of the text along a colorbar ramp, independent of scale inversion. */
typedef enum
{
    DVZ_COLORBAR_TITLE_DIRECTION_FORWARD = 0,
    DVZ_COLORBAR_TITLE_DIRECTION_REVERSE = 1,
} DvzColorbarTitleDirection;



/** Step of a secondary-axis converter chain (ARCH-AXES-2 tier-1D registry). */
typedef enum
{
    /** `y = p0 * x + p1`, `p0 != 0`. */
    DVZ_AXIS_CONVERT_AFFINE = 0,
    /** `y = p0 / x`, `p0 != 0`; undefined at `x = 0`. */
    DVZ_AXIS_CONVERT_RECIPROCAL = 1,
    /** `y = log10(x)`; undefined for `x <= 0`. */
    DVZ_AXIS_CONVERT_LOG10 = 2,
    /** `y = 10^x`. */
    DVZ_AXIS_CONVERT_EXP10 = 3,
} DvzAxisConvertKind;



/** Role of an axis added with dvz_panel_add_axis(). */
typedef enum
{
    /** A second data domain of one dimension: attachments can bind to it. */
    DVZ_AXIS_ROLE_TWIN = 1,
    /** A guide derived from a parent domain through a converter; it has no data. */
    DVZ_AXIS_ROLE_SECONDARY = 2,
} DvzAxisRole;



typedef enum
{
    DVZ_SCENE_ANCHOR_NONE = 0,
    DVZ_SCENE_ANCHOR_PANEL_TOP_LEFT,
    DVZ_SCENE_ANCHOR_PANEL_TOP,
    DVZ_SCENE_ANCHOR_PANEL_TOP_RIGHT,
    DVZ_SCENE_ANCHOR_PANEL_LEFT,
    DVZ_SCENE_ANCHOR_PANEL_CENTER,
    DVZ_SCENE_ANCHOR_PANEL_RIGHT,
    DVZ_SCENE_ANCHOR_PANEL_BOTTOM_LEFT,
    DVZ_SCENE_ANCHOR_PANEL_BOTTOM,
    DVZ_SCENE_ANCHOR_PANEL_BOTTOM_RIGHT,
    DVZ_SCENE_ANCHOR_TOP_LEFT = DVZ_SCENE_ANCHOR_PANEL_TOP_LEFT,
    DVZ_SCENE_ANCHOR_TOP = DVZ_SCENE_ANCHOR_PANEL_TOP,
    DVZ_SCENE_ANCHOR_TOP_RIGHT = DVZ_SCENE_ANCHOR_PANEL_TOP_RIGHT,
    DVZ_SCENE_ANCHOR_LEFT = DVZ_SCENE_ANCHOR_PANEL_LEFT,
    DVZ_SCENE_ANCHOR_CENTER = DVZ_SCENE_ANCHOR_PANEL_CENTER,
    DVZ_SCENE_ANCHOR_RIGHT = DVZ_SCENE_ANCHOR_PANEL_RIGHT,
    DVZ_SCENE_ANCHOR_BOTTOM_LEFT = DVZ_SCENE_ANCHOR_PANEL_BOTTOM_LEFT,
    DVZ_SCENE_ANCHOR_BOTTOM = DVZ_SCENE_ANCHOR_PANEL_BOTTOM,
    DVZ_SCENE_ANCHOR_BOTTOM_RIGHT = DVZ_SCENE_ANCHOR_PANEL_BOTTOM_RIGHT,
    DVZ_SCENE_ANCHOR_DATA,
    DVZ_SCENE_ANCHOR_WORLD,
    DVZ_SCENE_ANCHOR_SCREEN,
    DVZ_SCENE_ANCHOR_PLOT,
} DvzSceneAnchor;



typedef enum
{
    DVZ_TEXT_PLACEMENT_SCREEN = 0,
    DVZ_TEXT_PLACEMENT_DATA,
    DVZ_TEXT_PLACEMENT_WORLD,
} DvzTextPlacementMode;



/* Flags for `DvzTextPlacement::flags`. */
typedef enum
{
    DVZ_TEXT_PLACEMENT_FLAGS_NONE = 0x0000,
    /* DATA placement only: clip glyphs to the panel instead of the plot rectangle. */
    DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP = 0x0001,
} DvzTextPlacementFlags;



typedef enum
{
    DVZ_TEXT_RENDERER_AUTO = 0,
    DVZ_TEXT_RENDERER_SMALL_BITMAP_ATLAS,
    DVZ_TEXT_RENDERER_BITMAP_ATLAS,
    DVZ_TEXT_RENDERER_MSDF_ATLAS,
    DVZ_TEXT_RENDERER_VECTOR_GPU,
} DvzTextRenderer;



/* Text markup for `DvzTextStyle::markup` and the guide label markup setters. */
typedef enum
{
    /* Strings are drawn as written. */
    DVZ_TEXT_MARKUP_PLAIN = 0,
    /* `$...$` segments use the Matplotlib mathtext subset (formula engine v1). */
    DVZ_TEXT_MARKUP_MATHTEXT = 1,
} DvzTextMarkup;


typedef enum
{
    DVZ_TEXT_ALIGN_LEFT = 0,
    DVZ_TEXT_ALIGN_CENTER,
    DVZ_TEXT_ALIGN_RIGHT,
} DvzTextAlign;



typedef enum
{
    DVZ_ANNOTATION_LABEL = 0,
    DVZ_ANNOTATION_CALLOUT,
    DVZ_ANNOTATION_SCALEBAR,
    DVZ_ANNOTATION_DIMENSION,
    DVZ_ANNOTATION_PINNED_READOUT,
    DVZ_ANNOTATION_PANEL_TITLE,
} DvzAnnotationKind;


typedef enum
{
    DVZ_PANEL_TITLE_NONE = 0,
    DVZ_PANEL_TITLE_HIDDEN = 1u << 0,
    DVZ_PANEL_TITLE_ALIGN_LEFT = 1u << 1,
    DVZ_PANEL_TITLE_ALIGN_RIGHT = 1u << 2,
} DvzPanelTitleFlags;



typedef enum
{
    DVZ_SCALEBAR_LABEL_ABOVE = 0,
    DVZ_SCALEBAR_LABEL_BELOW,
} DvzScaleBarLabelPosition;


typedef enum
{
    DVZ_SCALEBAR_REFERENCE_PANEL_DOMAIN = 0,
    DVZ_SCALEBAR_REFERENCE_WORLD_POINT,
    DVZ_SCALEBAR_REFERENCE_VIEW_PLANE,
} DvzScaleBarReferenceMode;



typedef enum
{
    DVZ_QUERY_CAPABILITY_OBJECT = 0x01u,
    DVZ_QUERY_CAPABILITY_ITEM = 0x02u,
    DVZ_QUERY_CAPABILITY_VERTEX = 0x04u,
    DVZ_QUERY_CAPABILITY_FACE = 0x08u,
    DVZ_QUERY_CAPABILITY_PIXEL = 0x10u,
    DVZ_QUERY_CAPABILITY_SAMPLE = 0x20u,
    DVZ_QUERY_CAPABILITY_GROUP = 0x40u,
} DvzQueryCapabilityFlag;


/** Stock marker profile constants; descriptor fields use uint32_t storage. */
typedef enum DvzStockMarkerProfileCodeV1
{
    DVZ_STOCK_MARKER_PROFILE_V1_DISC = 1,
    DVZ_STOCK_MARKER_PROFILE_V1_OPEN_PLUS = 2,
    DVZ_STOCK_MARKER_PROFILE_V1_TRIANGLE_ROUND = 3,
    DVZ_STOCK_MARKER_PROFILE_V1_TRIANGLE_MITER = 4,
} DvzStockMarkerProfileCodeV1;

/** Stock marker source origin constants. */
typedef enum DvzStockMarkerOriginCodeV1
{
    DVZ_STOCK_MARKER_ORIGIN_V1_SOURCE_OFFSET = 1,
} DvzStockMarkerOriginCodeV1;
