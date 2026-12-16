/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene types                                                                                  */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/font.h"
#include "datoviz/controller/camera.h"
#include "datoviz/geom/types.h"
#include "datoviz/math/dim.h"
#include "datoviz/math/types.h"
#include "datoviz/scene/enums.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_SCENE_LABEL_SIZE 128
#define DVZ_SCENE_MAX_NODE_RESOURCES 8
#define DVZ_SCENE_MAX_RENDER_VISUALS 128
#define DVZ_SCENE_MAX_DIAGNOSTICS 16
#define DVZ_SCENE_DIAGNOSTIC_SIZE 256
#define DVZ_SCENE_MAX_PANEL_LIGHTS 8
#define DVZ_STROKE_DASH_MAX_ENTRIES 16
#define DVZ_AXIS_MAX_MINOR_SUBS     16
#define DVZ_AXIS_MAX_MINOR_TICKS    128
#define DVZ_AXIS_MAX_MAJOR_STATE     32
#define DVZ_AXIS_MAJOR_LABEL_SIZE    32



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef struct DvzCapabilitySnapshot DvzCapabilitySnapshot;
typedef struct DvzDiagnosticReport DvzDiagnosticReport;
typedef struct DvzFramePlanEmitter DvzFramePlanEmitter;
typedef struct DvzFramePlanEmitConfig DvzFramePlanEmitConfig;
typedef struct DvzFramePlan DvzFramePlan;
typedef struct DvzFramePlanNode DvzFramePlanNode;
typedef struct DvzSceneFrameArtifact DvzSceneFrameArtifact;
typedef struct DvzVisualTransformDesc DvzVisualTransformDesc;
typedef struct DvzVisualShaderDesc DvzVisualShaderDesc;

/* Scene graph objects (opaque handles) */
typedef struct DvzScene             DvzScene;
typedef struct DvzFigure            DvzFigure;
typedef struct DvzGrid              DvzGrid;
typedef struct DvzPanel             DvzPanel;
typedef struct DvzLight             DvzLight;
typedef struct DvzPanelFrameSnapshot DvzPanelFrameSnapshot;
typedef struct DvzVisual            DvzVisual;
typedef struct DvzSceneCompute      DvzSceneCompute;
typedef struct DvzComposite         DvzComposite;
typedef struct DvzPolygon           DvzPolygon;
typedef struct DvzPolygons         DvzPolygons;
typedef struct DvzGraph             DvzGraph;
typedef struct DvzCamera            DvzCamera;
typedef struct DvzController        DvzController;
typedef struct DvzControllerLink    DvzControllerLink;
typedef struct DvzSampledField      DvzSampledField;
typedef struct DvzSceneBuffer       DvzSceneBuffer;
typedef struct DvzItemStateBuffer DvzItemStateBuffer;
typedef struct DvzInteractionPolicy DvzInteractionPolicy;
typedef struct DvzSelection         DvzSelection;
typedef struct DvzHover             DvzHover;
typedef struct DvzItemInteraction   DvzItemInteraction;
typedef struct DvzLinkChannel       DvzLinkChannel;
typedef struct DvzPinnedReadout     DvzPinnedReadout;
typedef struct DvzOverlay           DvzOverlay;
typedef struct DvzOverlayCard       DvzOverlayCard;
typedef struct DvzScale             DvzScale;
typedef struct DvzColormap          DvzColormap;
typedef struct DvzColorbar          DvzColorbar;
typedef struct DvzLegend            DvzLegend;
typedef struct DvzOrientationGizmo  DvzOrientationGizmo;
typedef struct DvzReferenceGrid     DvzReferenceGrid;
typedef struct DvzFont              DvzFont;
typedef struct DvzText              DvzText;
typedef struct DvzTextAtlas         DvzTextAtlas;
typedef struct DvzSymbolSet         DvzSymbolSet;
typedef struct DvzAnnotation        DvzAnnotation;
typedef struct DvzAnnotation        DvzScaleBar;
typedef struct DvzAnnotation        DvzPanelTitle;
typedef struct DvzGuideLine         DvzGuideLine;
typedef struct DvzGuideSpan         DvzGuideSpan;
typedef struct DvzBars              DvzBars;
typedef struct DvzBand              DvzBand;
typedef struct DvzAxis              DvzAxis;
typedef struct DvzAxes3D            DvzAxes3D;
typedef struct DvzPolarAxes         DvzPolarAxes;
typedef struct DvzUnitLadder        DvzUnitLadder;
typedef struct DvzUnits             DvzUnits;
typedef struct DvzDateTimeFormat    DvzDateTimeFormat;


typedef int64_t DvzCategoryId;
typedef int64_t DvzTimestamp; /* microseconds since Unix epoch UTC */
typedef uint32_t DvzSymbolId;

#define DVZ_SYMBOL_ID_INVALID UINT32_MAX



/*************************************************************************************************/
/*  Enums                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DVZ_UNIT_LADDER_METRIC_LENGTH = 0,
    DVZ_UNIT_LADDER_DURATION      = 1,
    DVZ_UNIT_LADDER_RAW           = 2,
} DvzUnitLadderBuiltin;


typedef enum
{
    DVZ_UNIT_DISPLAY_AUTO        = 0,
    DVZ_UNIT_DISPLAY_AXIS_STABLE = 1,
    DVZ_UNIT_DISPLAY_FIXED       = 2,
} DvzUnitDisplayMode;


typedef enum
{
    DVZ_TIME_INTERVAL_NANOSECOND  = 0,
    DVZ_TIME_INTERVAL_MICROSECOND = 1,
    DVZ_TIME_INTERVAL_MILLISECOND = 2,
    DVZ_TIME_INTERVAL_SECOND      = 3,
    DVZ_TIME_INTERVAL_MINUTE      = 4,
    DVZ_TIME_INTERVAL_HOUR        = 5,
    DVZ_TIME_INTERVAL_DAY         = 6,
    DVZ_TIME_INTERVAL_MONTH       = 7,
    DVZ_TIME_INTERVAL_YEAR        = 8,
} DvzTimeInterval;


typedef enum
{
    DVZ_DATETIME_FORMAT_CONCISE_UTC = 0,
    DVZ_DATETIME_FORMAT_ISO_UTC     = 1,
} DvzDateTimeBuiltin;


typedef uint32_t DvzDimMask;


typedef enum
{
    DVZ_DIM_MASK_NONE = 0x00u,
    DVZ_DIM_MASK_X    = 0x01u,
    DVZ_DIM_MASK_Y    = 0x02u,
    DVZ_DIM_MASK_Z    = 0x04u,
    DVZ_DIM_MASK_XY   = DVZ_DIM_MASK_X | DVZ_DIM_MASK_Y,
    DVZ_DIM_MASK_XYZ  = DVZ_DIM_MASK_X | DVZ_DIM_MASK_Y | DVZ_DIM_MASK_Z,
} DvzDimMaskFlag;


typedef enum
{
    DVZ_CONTROLLER_TYPE_NONE      = 0,
    DVZ_CONTROLLER_TYPE_PANZOOM   = 1,
    DVZ_CONTROLLER_TYPE_ARCBALL   = 2,
    DVZ_CONTROLLER_TYPE_FLY       = 3,
    DVZ_CONTROLLER_TYPE_TURNTABLE = 4,
} DvzControllerType;


typedef enum
{
    DVZ_SCENE_FRAME_ARTIFACT_STATUS_OK = 0,
    DVZ_SCENE_FRAME_ARTIFACT_STATUS_ENCODE_ERROR = 1,
} DvzSceneFrameArtifactStatus;


typedef enum
{
    DVZ_DIAGNOSTIC_SEVERITY_FATAL       = 0,
    DVZ_DIAGNOSTIC_SEVERITY_RECOVERABLE = 1,
    DVZ_DIAGNOSTIC_SEVERITY_WARNING     = 2,
    DVZ_DIAGNOSTIC_SEVERITY_INFO        = 3,
} DvzDiagnosticSeverity;


typedef enum
{
    DVZ_PANEL_VIEW_KIND_NONE = 0,
    DVZ_PANEL_VIEW_KIND_2D   = 1,
    DVZ_PANEL_VIEW_KIND_3D   = 2,
} DvzPanelViewKind;


typedef enum
{
    DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP = 0,
    DVZ_TEXT_ATLAS_BACKEND_FREETYPE_BITMAP,
    DVZ_TEXT_ATLAS_BACKEND_STB_SDF,
    DVZ_TEXT_ATLAS_BACKEND_MSDF,
} DvzTextAtlasBackend;


typedef enum
{
    DVZ_TEXT_ATLAS_ENCODING_BITMAP_ALPHA = 0,
    DVZ_TEXT_ATLAS_ENCODING_SDF_ALPHA,
    DVZ_TEXT_ATLAS_ENCODING_MSDF_RGB,
} DvzTextAtlasEncoding;



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

struct DvzCapabilitySnapshot
{
    uint32_t struct_size;
    uint32_t flags;
    uint64_t max_buffer_size;
    uint32_t max_texture_dimension_2d;
    uint32_t max_bind_groups;
    uint32_t max_vertex_buffers;
    uint32_t max_color_attachments;
    uint32_t max_color_sample_count;
    uint32_t max_depth_sample_count;
    bool shader_format_wgsl;
    bool shader_format_glsl;
    bool render_target_format_rgba16float;
    bool render_target_format_r16float;
    bool supports_render_target_sampling;
    bool supports_color_blending;
    bool supports_readback;
    uint32_t min_texture_copy_bytes_per_row_alignment;
    uint64_t max_readback_size;
    bool texture_format_r32uint;
    bool texture_format_rg32uint;
    bool render_target_format_r32uint;
    bool render_target_format_rg32uint;
    bool query_profile_u32_r32;
    bool query_profile_u64_rg32;
    bool query_profile_u64_2xr32;
};



struct DvzDiagnosticReport
{
    uint32_t count;
    DvzDiagnosticSeverity severities[DVZ_SCENE_MAX_DIAGNOSTICS];
    char messages[DVZ_SCENE_MAX_DIAGNOSTICS][DVZ_SCENE_DIAGNOSTIC_SIZE];
};


struct DvzFramePlanEmitConfig
{
    uint32_t struct_size;
    uint32_t flags;
    DvzSceneShaderFormat shader_format;
    DvzColorPipeline color_pipeline;
    bool external_color_target;
    uint64_t color_target_id;
    DvzFormat color_target_format;
    uint32_t target_width;
    uint32_t target_height;
    float device_scale_x;
    float device_scale_y;
    float render_scale;
    float user_scale;
    bool fullscreen_triangle;
    uint64_t runtime_resource_scope_id; /* Optional scope for mutable runtime intermediates. */
    float clear_color[4]; /* RGBA clear color for the render pass [0,1]; default opaque black */
};



struct DvzPanelDesc
{
    float x, y;           /* top-left in normalized figure coords [0, 1] */
    float width, height;  /* extent in normalized figure coords */
};
typedef struct DvzPanelDesc DvzPanelDesc;


struct DvzVisualTransformDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzVisualTransformKind kind;
    DvzVisualTransformSpace input_space;
    DvzVisualTransformSpace output_space;
    uint64_t transform_id;
    const char* label;
    mat4 matrix;
};


struct DvzVisualShaderDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzVisualShaderKind kind;
    DvzVisualShaderSource vertex_source;
    DvzVisualShaderSource fragment_source;
    uint64_t shader_id;
    const char* family;
    const char* variant;
    const char* label;
    const void* vertex_code;
    uint64_t vertex_code_size;
    const void* fragment_code;
    uint64_t fragment_code_size;
};


struct DvzGridCell
{
    uint32_t row;
    uint32_t col;
    uint32_t row_span;
    uint32_t col_span;
};
typedef struct DvzGridCell DvzGridCell;


typedef enum
{
    DVZ_PANEL_BACKGROUND_NONE = 0,
    DVZ_PANEL_BACKGROUND_COLOR,
    DVZ_PANEL_BACKGROUND_LINEAR_GRADIENT,
    DVZ_PANEL_BACKGROUND_IMAGE,
} DvzPanelBackgroundType;


struct DvzPanelBackgroundGradient
{
    float start[2]; /* panel-local coordinates in [0, 1] */
    float end[2];   /* panel-local coordinates in [0, 1] */
    float color0[4];
    float color1[4];
};
typedef struct DvzPanelBackgroundGradient DvzPanelBackgroundGradient;


struct DvzPanelBackgroundImage
{
    const void* rgba; /* tightly packed RGBA8 pixels */
    uint32_t width;
    uint32_t height;
};
typedef struct DvzPanelBackgroundImage DvzPanelBackgroundImage;


struct DvzPanelBackgroundDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzPanelBackgroundType type;
    float color[4]; /* RGBA in [0, 1], used by DVZ_PANEL_BACKGROUND_COLOR */
    DvzPanelBackgroundGradient gradient;
    DvzPanelBackgroundImage image;
};
typedef struct DvzPanelBackgroundDesc DvzPanelBackgroundDesc;


typedef enum
{
    DVZ_GUIDE_ORIENTATION_HORIZONTAL = 0,
    DVZ_GUIDE_ORIENTATION_VERTICAL   = 1,
} DvzGuideOrientation;


typedef enum
{
    DVZ_PLOT_ROLE_FILL = 0,
    DVZ_PLOT_ROLE_LINE,
    DVZ_PLOT_ROLE_OUTLINE,
    DVZ_PLOT_ROLE_BOUNDS,
} DvzPlotRole;


struct DvzGuideLineDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzGuideOrientation orientation;
    double value;
    float stroke_width_px;
    DvzSegmentCap cap_start;
    DvzSegmentCap cap_end;
    DvzColor color;
    int32_t z_layer;
    const char* label;
};
typedef struct DvzGuideLineDesc DvzGuideLineDesc;


struct DvzGuideSpanDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzGuideOrientation orientation;
    double min_value;
    double max_value;
    DvzColor fill_color;
    DvzColor outline_color;
    float outline_width_px;
    int32_t z_layer;
    const char* label;
};
typedef struct DvzGuideSpanDesc DvzGuideSpanDesc;


typedef enum
{
    DVZ_BARS_ORIENTATION_VERTICAL = 0,
    DVZ_BARS_ORIENTATION_HORIZONTAL = 1,
} DvzBarsOrientation;


struct DvzBarsDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzBarsOrientation orientation;
    double baseline;
    float gap_fraction;
    DvzColor fill_color;
    DvzColor outline_color;
    float outline_width_px;
    int32_t z_layer;
};
typedef struct DvzBarsDesc DvzBarsDesc;


struct DvzBandDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzColor fill_color;
    DvzColor line_color;
    float line_width_px;
    bool show_line;
    bool show_bounds;
    DvzColor bound_color;
    float bound_width_px;
    int32_t z_layer;
};
typedef struct DvzBandDesc DvzBandDesc;


struct DvzPanelBorderDesc
{
    uint32_t struct_size;
    uint32_t flags;
    bool visible;
    DvzColor color;
    float width_px;
    float inset_px;
};
typedef struct DvzPanelBorderDesc DvzPanelBorderDesc;


struct DvzRect
{
    float x;
    float y;
    float width;
    float height;
};
typedef struct DvzRect DvzRect;


struct DvzPanelFrameInfo
{
    uint32_t struct_size;
    uint32_t flags;
    DvzId snapshot_id;
    DvzId figure_id;
    DvzId panel_id;
    DvzId view_id;
    DvzPanelViewKind view_kind;
    uint64_t panel_revision;
    uint64_t layout_revision;
    uint64_t view_revision;
    uint64_t guide_revision;
    uint64_t visual_revision;
    uint32_t logical_width_px;
    uint32_t logical_height_px;
    float framebuffer_width_px;
    float framebuffer_height_px;
    float device_scale_x;
    float device_scale_y;
    float user_scale;
    DvzRect panel_rect_px;
    DvzRect inner_rect_px;
    DvzRect plot_rect_px;
    DvzRect grid_clip_rect_px;
    float plot_view[4];
    float view_extent[4];
    float controller_extent[4];
    double source_data_x[2];
    double source_data_y[2];
    double visible_data_x[2];
    double visible_data_y[2];
    uint64_t data_to_view_padding;
    mat4 data_to_view;
    bool has_view2d;
    bool has_valid_source_x;
    bool has_valid_source_y;
    bool has_valid_visible_x;
    bool has_valid_visible_y;
    DvzDiagnosticReport diagnostics;
};
typedef struct DvzPanelFrameInfo DvzPanelFrameInfo;


/**
 * Committed line-mode status of one path visual in one panel.
 *
 * The status describes the last successful figure emission that drew the attachment. Counts
 * that do not apply to the effective mode are zero.
 */
struct DvzPathLineStatus
{
    uint32_t struct_size;
    uint32_t flags; /**< Reserved, zero. */
    DvzPathLineMode requested;
    DvzPathLineMode effective; /**< Never `DVZ_PATH_LINE_AUTO`. */
    DvzPathLineReason reason;
    uint32_t status_flags; /**< `DvzPathLineStatusFlags`. */
    uint64_t reason_detail[2];
    uint64_t emit_serial;        /**< Successful figure emission that committed the status. */
    uint64_t submitted_samples;  /**< Position rows bound by the draw. */
    uint64_t submitted_segments; /**< Line segments submitted to the rasterizer. */
    uint64_t columns;            /**< Physical pixel columns in the draw's viewport and scissor. */
    uint64_t submitted_runs;     /**< Finite runs with at least two rows. */
    uint64_t span_samples;
    uint64_t span_runs;
    uint64_t envelope_slots;
    uint64_t submitted_instances;
    uint64_t compute_passes;
    uint64_t envelope_gpu_bytes;
};
typedef struct DvzPathLineStatus DvzPathLineStatus;


typedef enum
{
    DVZ_GUIDE_KIND_NONE = 0,
    DVZ_GUIDE_KIND_AXIS,
    DVZ_GUIDE_KIND_COLORBAR,
    DVZ_GUIDE_KIND_LEGEND,
    DVZ_GUIDE_KIND_GUIDE_LINE,
    DVZ_GUIDE_KIND_GUIDE_SPAN,
    DVZ_GUIDE_KIND_PANEL_TEXT,
} DvzGuideKind;


typedef enum
{
    DVZ_GUIDE_ROLE_NONE = 0,
    DVZ_GUIDE_ROLE_X_AXIS,
    DVZ_GUIDE_ROLE_Y_AXIS,
    DVZ_GUIDE_ROLE_AXIS_GRID,
    DVZ_GUIDE_ROLE_AXIS_TICK_LABEL,
    DVZ_GUIDE_ROLE_AXIS_LABEL,
    DVZ_GUIDE_ROLE_COLORBAR,
    DVZ_GUIDE_ROLE_COLORBAR_RAMP,
    DVZ_GUIDE_ROLE_COLORBAR_TICK_LABEL,
    DVZ_GUIDE_ROLE_COLORBAR_TITLE,
    DVZ_GUIDE_ROLE_LEGEND,
    DVZ_GUIDE_ROLE_LEGEND_ENTRY,
    DVZ_GUIDE_ROLE_LEGEND_TITLE,
    DVZ_GUIDE_ROLE_GUIDE_LINE,
    DVZ_GUIDE_ROLE_GUIDE_SPAN,
    DVZ_GUIDE_ROLE_GUIDE_LABEL,
    DVZ_GUIDE_ROLE_PANEL_TITLE,
} DvzGuideRole;


typedef enum
{
    DVZ_GUIDE_PART_NONE = 0,
    DVZ_GUIDE_PART_BOX,
    DVZ_GUIDE_PART_LINE,
    DVZ_GUIDE_PART_FILL,
    DVZ_GUIDE_PART_OUTLINE,
    DVZ_GUIDE_PART_TEXT,
    DVZ_GUIDE_PART_RAMP,
    DVZ_GUIDE_PART_TICK,
    DVZ_GUIDE_PART_GRID,
} DvzGuidePart;


typedef enum
{
    DVZ_RENDERED_CONTRIBUTION_NONE = 0,
    DVZ_RENDERED_CONTRIBUTION_VISUAL,
    DVZ_RENDERED_CONTRIBUTION_GUIDE,
} DvzRenderedContributionKind;


struct DvzGuideLayout
{
    uint32_t struct_size;
    uint32_t flags;
    DvzId snapshot_id;
    DvzId guide_id;
    DvzGuideKind kind;
    DvzGuideRole role;
    DvzGuidePart part;
    DvzRect box_px;
    float anchor_px[2];
    double data_value;
    uint32_t item_index;
    bool has_box;
    bool has_anchor;
    bool has_data_value;
    bool has_item_index;
    char label[DVZ_SCENE_LABEL_SIZE];
    /* Appended: the 2D axis guide this record belongs to, when has_axis. axis_role is 0 for a
     * primary axis, else a DvzAxisRole; axis_domain is the bound domain (0 primary, 1 twin), or a
     * secondary's parent domain. A struct_size of DVZ_GUIDE_LAYOUT_SIZE_V0 omits these fields. */
    uint32_t axis_role;
    DvzAxisSide axis_side;
    uint32_t axis_domain;
    bool has_axis;
};
typedef struct DvzGuideLayout DvzGuideLayout;

/* Size of DvzGuideLayout before the appended axis identity fields. */
#define DVZ_GUIDE_LAYOUT_SIZE_V0 208u


struct DvzGuideHit
{
    uint32_t struct_size;
    uint32_t flags;
    DvzId snapshot_id;
    DvzId guide_id;
    DvzGuideKind kind;
    DvzGuideRole role;
    DvzGuidePart part;
    DvzRect box_px;
    float point_px[2];
    double data_value;
    uint32_t item_index;
    bool hit;
    bool has_data_value;
    bool has_item_index;
    char label[DVZ_SCENE_LABEL_SIZE];
    /* Appended: the axis identity of the hit guide, as in DvzGuideLayout. A struct_size of
     * DVZ_GUIDE_HIT_SIZE_V0 omits these fields. */
    uint32_t axis_role;
    DvzAxisSide axis_side;
    uint32_t axis_domain;
    bool has_axis;
};
typedef struct DvzGuideHit DvzGuideHit;

/* Size of DvzGuideHit before the appended axis identity fields. */
#define DVZ_GUIDE_HIT_SIZE_V0 208u


struct DvzRenderedContribution
{
    uint32_t struct_size;
    uint32_t flags;
    DvzId snapshot_id;
    DvzId contribution_id;
    DvzId guide_id;
    DvzId visual_id;
    DvzRenderedContributionKind kind;
    DvzGuideRole role;
    DvzGuidePart part;
    DvzRect box_px;
    char label[DVZ_SCENE_LABEL_SIZE];
};
typedef struct DvzRenderedContribution DvzRenderedContribution;


struct DvzPanelReserve
{
    float left_px;
    float right_px;
    float top_px;
    float bottom_px;
};
typedef struct DvzPanelReserve DvzPanelReserve;


struct DvzDataDomain
{
    double min;
    double max;
};
typedef struct DvzDataDomain DvzDataDomain;


/**
 * Per-axis scale of a 2D panel.
 *
 * The scale function `f` maps DATA values to scaled values before the affine panel view fit:
 * `log` uses `log10(x)` for every base (the base only chooses the ticks), `symlog` follows
 * Matplotlib's `SymmetricalLogTransform`. Fields that do not apply to `kind` are ignored.
 */
struct DvzAxisScaleDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzAxisScaleKind kind;
    DvzAxisScaleNonpositive nonpositive; /* log only: x <= 0 clipped far away or masked */
    double base;                         /* log and symlog: > 1 */
    double linthresh;                    /* symlog only: > 0 */
    double linscale;                     /* symlog only: > 0 */
};
typedef struct DvzAxisScaleDesc DvzAxisScaleDesc;



/* One step of a secondary-axis converter: `kind` with its parameters `p` (see DvzAxisConvertKind). */
struct DvzAxisConvertStep
{
    DvzAxisConvertKind kind;
    uint32_t _reserved;
    double p[2];
};
typedef struct DvzAxisConvertStep DvzAxisConvertStep;


/* Converter of a secondary axis: 1 to 4 steps applied in order; the inverse runs the reversed
 * chain with each step inverted. */
struct DvzAxisConvertDesc
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t step_count;
    uint32_t _reserved;
    DvzAxisConvertStep steps[4];
};
typedef struct DvzAxisConvertDesc DvzAxisConvertDesc;


/* Extra 2D axis of a panel, created by dvz_panel_add_axis().
 *
 * A TWIN axis is a second data domain of `dim` (domain index 1): attachments bind to it with
 * DvzVisualAttachDesc.domain_x/domain_y. A SECONDARY axis is a guide whose ticks come from the
 * parent domain `parent_domain` through `convert`. Over a LOG parent with a positive converted
 * range its ticks are base-10 log ticks, as Matplotlib's secondary_axis; otherwise linear. Where
 * the converter is undefined in view (1/x across 0, log10 at or below 0), ticks cover only the
 * widest valid piece, at least 12 px from the singular point, and a warning is logged.
 *
 * `side` must differ from the side of every other axis of the panel on that dimension; DEFAULT
 * picks the free side (top or right). With one axis per side, the primary and a twin occupy both
 * sides of a dimension, so `parent_domain = 1` (a twin-parented secondary) is refused with
 * axis.side_duplicate in this version.
 */
struct DvzAxisDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzDim dim;
    DvzAxisRole role;
    DvzAxisSide side;
    uint32_t parent_domain;     /* SECONDARY only: 0 or 1 */
    DvzAxisConvertDesc convert; /* SECONDARY only */
};
typedef struct DvzAxisDesc DvzAxisDesc;
/* Panel coordinate projection descriptor.
 *
 * POLAR parameters: params[0] theta_offset (radians, counter-clockwise from +x, default 0),
 * params[1] theta_direction (+1 counter-clockwise, -1 clockwise, 0 read as +1), params[2]
 * r_origin (DATA units; NaN, the default, means the radius-domain minimum). Unused entries must
 * be 0. Spec: spec/scene/pipeline/TRANSFORM_PIPELINE.md "Coordinate Transform Stage".
 */
struct DvzCoordTransformDesc
{
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    DvzCoordTransformKind kind;
    uint32_t _reserved; /* must be 0 */
    double params[8];   /* per-kind layout; unused entries must be 0 */
};
typedef struct DvzCoordTransformDesc DvzCoordTransformDesc;


/** `DvzCoordAttachState.flags`: some tessellated edges stay farther than 0.25 device pixel from
 * the projected curve (subdivision depth limit); `worst_error_px` gives the largest distance. */
#define DVZ_COORD_ATTACH_DEPTH_LIMITED 0x01u
/** `DvzCoordAttachState.flags`: `hidden_items` image items are not drawn on the projection. */
#define DVZ_COORD_ATTACH_ITEMS_HIDDEN 0x02u
/** `DvzCoordAttachState.flags`: the geometry was tessellated (DATA interpolation). */
#define DVZ_COORD_ATTACH_TESSELLATED 0x04u


/**
 * Draw state of one attachment through its panel's coordinate chain, after the last frame that
 * built it: `status` is a DvzCoordAttachStatus. For tessellated attachments, `bucket` is the zoom
 * bucket, `source_rows` the authored rows, `derived_rows` the tessellated rows, and
 * `derived_vertices` and `derived_bytes` the drawn geometry (0 when not drawn).
 */
struct DvzCoordAttachState
{
    uint32_t struct_size;
    uint32_t flags; /* DVZ_COORD_ATTACH_* flags */
    uint32_t status;
    int32_t bucket;
    uint64_t source_rows;
    uint64_t derived_rows;
    uint64_t derived_vertices;
    uint64_t derived_bytes;
    double worst_error_px;
    uint32_t hidden_items;
    uint32_t _reserved;
};
typedef struct DvzCoordAttachState DvzCoordAttachState;


typedef enum
{
    DVZ_PANEL_VIEW2D_NONE = 0,
    DVZ_PANEL_VIEW2D_CONTAIN,
} DvzPanelView2DMode;


typedef enum
{
    DVZ_PANEL_VIEW2D_ASPECT_FREE = 0,
    DVZ_PANEL_VIEW2D_ASPECT_EQUAL,
} DvzPanelView2DAspect;


struct DvzPanelView2DDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzPanelView2DMode mode;
    DvzPanelView2DAspect aspect;
    double padding;
    double domain_x[2];
    double domain_y[2];
    bool has_domain_x;
    bool has_domain_y;
};
typedef struct DvzPanelView2DDesc DvzPanelView2DDesc;


struct DvzPanelView2DState
{
    uint32_t struct_size;
    uint32_t flags;
    DvzId view_id;
    uint64_t revision;
    bool enabled;
    DvzPanelView2DMode mode;
    DvzPanelView2DAspect aspect;
    double padding;
    double domain_x[2];
    double domain_y[2];
    bool has_domain_x;
    bool has_domain_y;
    float view_extent[4];
    uint32_t data_to_view_padding[3];
    mat4 data_to_view;
    bool has_valid_source_x;
    bool has_valid_source_y;
};
typedef struct DvzPanelView2DState DvzPanelView2DState;


struct DvzPanelView3DDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzCameraView view;
    DvzCameraProjection projection;
};
typedef struct DvzPanelView3DDesc DvzPanelView3DDesc;


struct DvzPanelView3DState
{
    uint32_t struct_size;
    uint32_t flags;
    DvzId view_id;
    uint64_t revision;
    bool enabled;
    DvzCameraView view;
    DvzCameraProjection projection;
    bool has_explicit_orthographic_bounds;
    float orthographic_bounds[6]; /* left, right, bottom, top, near, far */
    /* Column-major like cglm. Plain float arrays (not mat4) so the record needs no 16-byte
     * alignment: same 64-bit offsets and size as before, reachable from every ctypes version.
     * The record is only 8-byte aligned: copy a matrix into a `mat4` before passing it to cglm
     * routines that may use aligned SIMD loads. model_matrix includes the arcball rotation the
     * panel draws with. */
    float model_matrix[4][4];
    float view_matrix[4][4];
    float projection_matrix[4][4];
};
typedef struct DvzPanelView3DState DvzPanelView3DState;


/**
 * DATA box of a 3D panel.
 *
 * DATA attachments of a 3D panel map into the box: `world_i = (x_i - lo_i) / (hi_i - lo_i) *
 * box_aspect_i`, with `lo_i = limits[i][0]` and `hi_i = limits[i][1]`. The retained data is never
 * modified. Limits are finite with `lo < hi`; reversed limits are refused in v1. `box_aspect` is
 * the world size of the box, every component finite and positive (default 1, 1, 1).
 */
struct DvzPanelDataBox3D
{
    uint32_t struct_size;
    uint32_t flags;
    double limits[3][2];  /* DATA units, lo < hi */
    double box_aspect[3]; /* world size of the box, all > 0 */
};
typedef struct DvzPanelDataBox3D DvzPanelDataBox3D;



struct DvzAxisTickPolicy
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t target_count;
    float min_pixel_spacing;
    uint32_t minor_per_interval;
    /* Log axes: requested major tick count (Matplotlib `numticks`), 0 for automatic. */
    uint32_t log_numticks;
    /* Minor tick locator; SUBDIVIDE (default) uses minor_per_interval. */
    DvzAxisMinorLocator minor_locator;
    /* AUTO on linear axes: divisions per major interval, 0 for Matplotlib's n='auto' (5 or 4). */
    uint32_t minor_ndivs;
    /* AUTO on symlog axes: multiples of each decade, 0 entries for Matplotlib's default [1]. */
    uint32_t minor_sub_count;
    double minor_subs[DVZ_AXIS_MAX_MINOR_SUBS];
    /* Major locator (DvzAxisMajorLocator); NICE for callers of the previous sizes. */
    uint32_t major_locator;
    /* Major label format (DvzAxisLabelFormat); DEFAULT for callers of the previous sizes. */
    uint32_t label_format;
    /* FIXED_V1 and PERCENT_V1 decimal places (0..15); -1 for PERCENT_V1's automatic rule. */
    int32_t label_decimals;
    /* Nonzero keeps the ASCII hyphen-minus ('-'); 0 uses U+2212 (axes.unicode_minus). */
    uint32_t label_ascii_minus;
    /* PERCENT_V1 symbol appended to each label, NUL-terminated (Matplotlib default "%"). */
    char label_symbol[8];
    /* PERCENT_V1 value shown as 100 percent (Matplotlib `xmax`), finite and nonzero. */
    double label_xmax;
    /* MULTIPLE_V1 major step (> 0) and offset; MULTIPLE minor step (> 0). 0 otherwise. */
    double major_base;
    double major_offset;
    double minor_base;
};
typedef struct DvzAxisTickPolicy DvzAxisTickPolicy;


struct DvzAxisTicks
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t count;
    const double* values;
    const char* const* labels;
};
typedef struct DvzAxisTicks DvzAxisTicks;


/**
 * Definition of an infinite straight line, Matplotlib's AxLine on a linear 2D panel.
 *
 * The anchor (and second point) are in `anchor_space`; `slope` is always in scaled data units,
 * also with a PLOT_FRACTION anchor. Set `struct_size` to sizeof(DvzInfiniteLineDesc).
 */
struct DvzInfiniteLineDesc
{
    uint32_t struct_size;
    uint32_t mode;         /* DvzInfiniteLineMode */
    uint32_t anchor_space; /* DvzInfiniteLineSpace */
    uint32_t flags;        /* reserved, must be 0 */
    double anchor[2];
    double through[2];     /* THROUGH mode */
    double slope;          /* SLOPE mode; +-inf allowed, NaN refused */
};
typedef struct DvzInfiniteLineDesc DvzInfiniteLineDesc;



/**
 * Committed segment of an infinite line for its panel's current view.
 *
 * `start` and `stop` are the float64 endpoints in data coordinates, in Matplotlib's order; the
 * drawn path stores them as float32 positions like every path. A float32 spacing greater than
 * a quarter of a plot pixel on either axis causes a PRECISION refusal. `view_x` and `view_y` are the
 * view limits used, in the panel's domain order.
 */
struct DvzInfiniteLineState
{
    uint32_t struct_size;
    uint32_t status;    /* DvzInfiniteLineStatus */
    uint32_t reason;    /* DvzInfiniteLineReason */
    uint32_t line_case; /* DvzInfiniteLineCase */
    uint64_t generation;
    double start[2];
    double stop[2];
    double view_x[2];
    double view_y[2];
};
typedef struct DvzInfiniteLineState DvzInfiniteLineState;



/**
 * Minor tick state of one axis for its current visible domain.
 */
struct DvzAxisMinorTickState
{
    /* Set by the caller to sizeof(DvzAxisMinorTickState). */
    uint32_t struct_size;
    /* OK, or OVERFLOW when the view needs more than `capacity` minors (none are drawn). */
    DvzAxisMinorStatus status;
    /* 1 when the minors are a resolved list; 0 for draw-time subdivision on linear axes. */
    uint32_t resolved;
    /* Minor ticks drawn for the current view (0 on overflow). */
    uint32_t count;
    /* Distinct visible minors the locator places in the view (> capacity on overflow). */
    uint32_t requested;
    /* Maximum visible minor ticks per axis (DVZ_AXIS_MAX_MINOR_TICKS). */
    uint32_t capacity;
    /* Resolved minor tick values drawn for the current view, ascending (first `count`); filled
     * only when `struct_size` covers this field. */
    double values[DVZ_AXIS_MAX_MINOR_TICKS];
};
typedef struct DvzAxisMinorTickState DvzAxisMinorTickState;


/**
 * Committed major ticks of one axis (see dvz_axis_major_tick_state()).
 *
 * The values and labels are the ones the tick marks, tick labels, grid and mirror marks of the
 * axis use for the current view, including the locator's bounding locations outside the view.
 */
struct DvzAxisMajorTickState
{
    /* Set by the caller to sizeof(DvzAxisMajorTickState). */
    uint32_t struct_size;
    uint32_t flags;
    uint32_t status;     /* DvzAxisMajorStatus */
    uint32_t reason;     /* DvzAxisMajorReason */
    uint32_t locator;    /* DvzAxisMajorLocator in effect */
    uint32_t count;      /* committed locations (0 unless status is OK) */
    uint64_t generation; /* incremented on every regeneration of the locator */
    double values[DVZ_AXIS_MAX_MAJOR_STATE];
    char labels[DVZ_AXIS_MAX_MAJOR_STATE][DVZ_AXIS_MAJOR_LABEL_SIZE];
};
typedef struct DvzAxisMajorTickState DvzAxisMajorTickState;


/**
 * Parts of an axis drawn on the opposite side of its plot (see dvz_axis_set_mirror()).
 */
struct DvzAxisMirrorDesc
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t parts; /* DvzAxisMirrorParts bits; 0 draws nothing on the opposite side */
};
typedef struct DvzAxisMirrorDesc DvzAxisMirrorDesc;


/**
 * Screen-space dash pattern of a stroked path or guide line.
 *
 * Lengths and the offset use logical pixels, like `stroke_width_px`. `count == 0` is a solid
 * stroke. The pattern alternates on and off lengths, starting with on; an odd count is repeated
 * once. `cap` is drawn at both ends of every dash.
 */
struct DvzStrokeDash
{
    uint32_t count;
    float pattern_px[DVZ_STROKE_DASH_MAX_ENTRIES];
    float offset_px;
    DvzSegmentCap cap;
};
typedef struct DvzStrokeDash DvzStrokeDash;


/**
 * Style of the 3D axes of a panel.
 *
 * Colors are RGBA. Panes are opaque in v1: a pane alpha below 255 is pre-blended with the figure
 * background and reported by `DVZ_AXES3D_SELECTION_PANE_PREBLENDED`. Lengths and sizes use
 * logical pixels; the figure user scale multiplies them. `grid_dash` is a screen-space pattern
 * applied on the GPU (`count == 0` is solid).
 */
struct DvzAxes3DStyle
{
    uint32_t struct_size;
    uint32_t flags;
    uint8_t pane_color[3][4]; /* pane normal to x, y, z */
    uint8_t grid_color[4];
    uint8_t axis_color[4]; /* axis lines, ticks and labels */
    float grid_width_px;
    float axis_width_px;
    float tick_length_px;
    float tick_width_px;
    float tick_label_size_px;
    float tick_label_gap_px;
    float axis_label_size_px;
    float axis_label_gap_px;
    DvzStrokeDash grid_dash;
};
typedef struct DvzAxes3DStyle DvzAxes3DStyle;


/** `DvzAxes3DSelection.flags`: a translucent pane color was pre-blended with the background. */
#define DVZ_AXES3D_SELECTION_PANE_PREBLENDED 0x01u


/**
 * Camera-side selection of one 3D axis for the last prepared frame.
 *
 * `status` is 0 (ok), 1 (a box corner is at or behind the camera eye plane, in either projection;
 * no axes drawn), 2 (degenerate camera or viewport) or 3 (no data box). `far_side` is the far face
 * of this axis (0 lo, 1 hi). `tick_edge` is the edge carrying the axis line, ticks and labels: bit
 * 0 is the side of the first other axis and bit 1 the side of the second one, in x, y, z order.
 * `outward_px` is the unit screen vector (y down) from the box towards the labels.
 */
struct DvzAxes3DSelection
{
    uint32_t struct_size;
    uint32_t flags;
    uint64_t camera_revision;
    uint32_t status;
    uint32_t far_side;
    uint32_t tick_edge;
    float outward_px[2];
    float edge_length_px;
    float label_angle_deg; /* counter-clockwise, folded into (-75, 105] */
    uint32_t tick_target;
    bool labels_hidden;
    uint32_t culled_labels;
};
typedef struct DvzAxes3DSelection DvzAxes3DSelection;


/** `DvzPolarAxesState.flags`: some label sizes were estimated because the font could not measure them. */
#define DVZ_POLAR_AXES_STATE_TEXT_ESTIMATED 0x01u


/**
 * State of the polar axes of a panel after the last prepared frame.
 *
 * `rlabel_angle` is the angle, in radians of the angle domain, of the ray that carries the radius
 * labels. `r_view` is the DATA radius drawn at the outer spine: the radius-domain maximum divided
 * by the navigation zoom about the pole (equal to the domain maximum without zoom). `status` is 0
 * when the guides were drawn, 1 when the panel has no polar projection (the guides are hidden and
 * keep their settings) and 2 when the view is degenerate. `revision` increases each time the
 * pixel overlay (tick labels and tick marks) is rebuilt.
 */
struct DvzPolarAxesState
{
    uint32_t struct_size;
    uint32_t flags;
    double rlabel_angle;
    double r_view;
    uint32_t theta_tick_count;
    uint32_t r_tick_count;
    uint32_t navigation; /* enabled DvzPolarNavigation gestures */
    uint32_t status;
    uint64_t revision;
};
typedef struct DvzPolarAxesState DvzPolarAxesState;


struct DvzAxisStyle
{
    uint32_t struct_size;
    uint32_t flags;
    float spine_width;
    float major_tick_width;
    float minor_tick_width;
    float grid_width;
    float major_tick_length;
    float minor_tick_length;
    float reserve_px;
    float tick_gap_px;
    float label_gap_px;
    float tick_size_px;
    float label_size_px;
    DvzTextRenderer text_renderer;
    float plot_margin_left;
    float plot_margin_right;
    float plot_margin_bottom;
    float plot_margin_top;
    uint8_t spine_color[4];
    uint8_t major_tick_color[4];
    uint8_t minor_tick_color[4];
    uint8_t grid_color[4];
    bool show_spine;
    bool show_major_ticks;
    bool show_minor_ticks;
    bool show_grid;
    bool show_tick_labels;
    float tick_label_angle;
    DvzAxisTickLabelAnchor tick_label_anchor;
    DvzStrokeDash grid_dash;
    DvzStrokeDash spine_dash;
    DvzStrokeDash major_tick_dash;
    DvzStrokeDash minor_tick_dash;
    DvzAxisTickDirection major_tick_direction;
    DvzAxisTickDirection minor_tick_direction;
    bool has_tick_label_color; /* false: tick labels use major_tick_color */
    bool has_axis_label_color; /* false: the axis label uses spine_color */
    bool show_minor_grid;
    uint8_t tick_label_color[4];
    uint8_t axis_label_color[4];
    uint8_t minor_grid_color[4];
    float minor_grid_width;
    DvzStrokeDash minor_grid_dash;
};
typedef struct DvzAxisStyle DvzAxisStyle;


struct DvzPanelAxes2DDesc
{
    uint32_t struct_size;
    uint32_t flags;
    const char* x_label;
    const char* y_label;
};
typedef struct DvzPanelAxes2DDesc DvzPanelAxes2DDesc;


struct DvzPlacement
{
    DvzPlacementSpace space;
    DvzHorizontalAnchor horizontal_anchor;
    DvzVerticalAnchor vertical_anchor;
    float offset_x_px;
    float offset_y_px;
    float width_px;
    float height_px;
};
typedef struct DvzPlacement DvzPlacement;


struct DvzOrientationGizmoDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzPlacement placement;
    bool show_axes;
    float axis_length;
    float axis_width_px;
    DvzColor x_color;
    DvzColor y_color;
    DvzColor z_color;
};
typedef struct DvzOrientationGizmoDesc DvzOrientationGizmoDesc;


struct DvzReferenceGridDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzReferenceGridPlane plane;
    vec3 origin;
    vec3 axis_u;
    vec3 axis_v;
    float size[2];
    float spacing;
    uint32_t major_every;
    DvzColor minor_color;
    DvzColor major_color;
    DvzColor axis_color;
    float minor_width_px;
    float major_width_px;
    float axis_width_px;
    bool show_minor;
    bool show_major;
    bool show_axes;
    bool depth_test;
};
typedef struct DvzReferenceGridDesc DvzReferenceGridDesc;


struct DvzEdlDesc
{
    uint32_t struct_size;
    uint32_t flags;
    float radius;
    float strength;
    float depth_scale;
};
typedef struct DvzEdlDesc DvzEdlDesc;


struct DvzMsaaDesc
{
    uint32_t struct_size;
    uint32_t flags;
    bool enabled;
    uint32_t sample_count;
    bool alpha_to_coverage;
};
typedef struct DvzMsaaDesc DvzMsaaDesc;


struct DvzAoDesc
{
    uint32_t struct_size;
    uint32_t flags;
    float radius;
    float intensity;
    float thickness;
    float min_visibility;
    DvzAoQuality quality;
    DvzAoDebugMode debug_mode;
};
typedef struct DvzAoDesc DvzAoDesc;


struct DvzVolumeOcclusionDesc
{
    uint32_t struct_size;
    uint32_t flags;
    bool enabled;
    float alpha_threshold;
    float fade_distance;
    float occluded_alpha;
};
typedef struct DvzVolumeOcclusionDesc DvzVolumeOcclusionDesc;


struct DvzSceneOcclusionDesc
{
    uint32_t struct_size;
    uint32_t flags;
    bool enabled;
    float depth_bias;
    float soft_edge;
    float hidden_alpha;
};
typedef struct DvzSceneOcclusionDesc DvzSceneOcclusionDesc;


struct DvzVectorStyle
{
    uint32_t struct_size;
    uint32_t flags;
    float scale;
    DvzVectorAnchor anchor;
    DvzSegmentCap start_cap;
    DvzSegmentCap end_cap;
    DvzPathJoin join;
    float miter_limit;
};
typedef struct DvzVectorStyle DvzVectorStyle;


struct DvzPolygonStyle
{
    uint32_t struct_size;
    uint32_t flags;
    bool visible;
    DvzColor fill_color;
    DvzColor stroke_color;
    float stroke_width_px;
    DvzSegmentCap stroke_start_cap;
    DvzSegmentCap stroke_end_cap;
    DvzPathJoin stroke_join;
    float stroke_miter_limit;
};
typedef struct DvzPolygonStyle DvzPolygonStyle;


struct DvzGraphEdgeStyle
{
    uint32_t struct_size;
    uint32_t flags;
    DvzGraphEdgeMode mode;
    uint32_t tessellation_segment_count;
    double tessellation_tolerance;
    DvzSegmentCap start_cap;
    DvzSegmentCap end_cap;
    DvzPathJoin join;
    float miter_limit;
};
typedef struct DvzGraphEdgeStyle DvzGraphEdgeStyle;


/** Fixed-size copied state words. NULL words initializes every slot to zero. */
struct DvzItemStateBufferDesc
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t slot_count;
    const uint32_t* words;
};
typedef struct DvzItemStateBufferDesc DvzItemStateBufferDesc;


struct DvzSceneBufferDesc
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t usage;
    uint32_t stride;
    uint64_t byte_size;
};
typedef struct DvzSceneBufferDesc DvzSceneBufferDesc;


struct DvzLightDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzLightType type;
    float color[3];
    float intensity;
    float direction[3];
};
typedef struct DvzLightDesc DvzLightDesc;


typedef enum
{
    DVZ_SCENE_COMPUTE_ACCESS_READ = 0,
    DVZ_SCENE_COMPUTE_ACCESS_READ_WRITE,
} DvzSceneComputeAccess;


struct DvzSceneComputeDesc
{
    uint32_t struct_size;
    uint32_t flags;
    const char* label;
    DvzSceneShaderFormat shader_format;
    const char* shader_source;
    const char* entry_point;
    uint32_t dispatch[3];
};
typedef struct DvzSceneComputeDesc DvzSceneComputeDesc;


struct DvzPhongMaterial
{
    float ambient;
    float diffuse;
    float specular;
    float shininess;
};
typedef struct DvzPhongMaterial DvzPhongMaterial;


struct DvzStandardMaterial
{
    float roughness;
    float specular;
    float metallic;
    float emissive[3];
    float rim_strength;
};
typedef struct DvzStandardMaterial DvzStandardMaterial;


struct DvzLimbMaterial
{
    float falloff;
    float sun_bias;
    float terminator_width;
    float night_factor;
};
typedef struct DvzLimbMaterial DvzLimbMaterial;


struct DvzMaterialDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzMaterialModel model;
    DvzAlphaMode alpha_mode;
    float opacity;
    float base_color_factor[4];
    DvzPhongMaterial phong;
    DvzStandardMaterial standard;
    DvzLimbMaterial limb;
};
typedef struct DvzMaterialDesc DvzMaterialDesc;


struct DvzDepthCueDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzDepthCueMode mode;
    DvzDepthCueMetric metric;
    DvzDepthCueFalloff falloff;
    float near_depth;
    float far_depth;
    float strength;
    float density;
    float background_color[4];
};
typedef struct DvzDepthCueDesc DvzDepthCueDesc;


struct DvzPointStyleDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzColor edge_color;
    float stroke_width_px;
    DvzShapeAspect aspect;
};
typedef struct DvzPointStyleDesc DvzPointStyleDesc;



/** V1 profile and origin values have fixed-width descriptor storage. */
typedef uint32_t DvzStockMarkerProfileV1;
typedef uint32_t DvzStockMarkerOriginV1;

typedef struct DvzStockMarkerF64SpanV1
{
    const double* data;
    uint64_t byte_size;
} DvzStockMarkerF64SpanV1;

typedef struct DvzStockMarkerU32SpanV1
{
    const uint32_t* data;
    uint64_t byte_size;
} DvzStockMarkerU32SpanV1;

typedef struct DvzStockMarkerRGBA8SpanV1
{
    const uint8_t* data;
    uint64_t byte_size;
} DvzStockMarkerRGBA8SpanV1;

typedef struct DvzStockMarkerStyleV1
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t profile;
    uint32_t quarter_turns;
    uint32_t origin;
    uint32_t antialiased;
    uint32_t reserved[2];
    double stroke_width_px;
} DvzStockMarkerStyleV1;

typedef struct DvzStockMarkerDescV1
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t flags;
    uint32_t item_count;
    uint32_t source_count;
    uint32_t reserved[3];
    DvzStockMarkerStyleV1 style;
    uint64_t revision;
    double canvas_to_logical_scale;
    DvzStockMarkerF64SpanV1 positions;
    DvzStockMarkerU32SpanV1 source_indices;
    DvzStockMarkerF64SpanV1 nominal_sizes_px;
    DvzStockMarkerRGBA8SpanV1 face_rgba8;
    DvzStockMarkerRGBA8SpanV1 edge_rgba8;
} DvzStockMarkerDescV1;

/** Outline topology of a V1 stock symbol; descriptor fields use uint32_t storage. */
typedef enum DvzStockSymbolTopologyCodeV1
{
    DVZ_STOCK_SYMBOL_TOPOLOGY_V1_DISC = 0,
    DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED = 1,
    DVZ_STOCK_SYMBOL_TOPOLOGY_V1_OPEN = 2,
    DVZ_STOCK_SYMBOL_TOPOLOGY_V1_SEGMENTS = 3,
    // Close only the fill, retaining independent end caps on the stroke.
    DVZ_STOCK_SYMBOL_TOPOLOGY_V1_OPEN_POLYGON = 4,
} DvzStockSymbolTopologyCodeV1;

/** Stroke join at the shared vertices of a V1 stock symbol. */
typedef enum DvzStockSymbolJoinCodeV1
{
    DVZ_STOCK_SYMBOL_JOIN_V1_ROUND = 0,
    DVZ_STOCK_SYMBOL_JOIN_V1_MITER = 1,
    DVZ_STOCK_SYMBOL_JOIN_V1_BEVEL = 2,
} DvzStockSymbolJoinCodeV1;

/** Stroke cap at the free ends of a V1 stock symbol. */
typedef enum DvzStockSymbolCapCodeV1
{
    DVZ_STOCK_SYMBOL_CAP_V1_BUTT = 0,
    DVZ_STOCK_SYMBOL_CAP_V1_PROJECTING = 1,
    DVZ_STOCK_SYMBOL_CAP_V1_ROUND = 2,
} DvzStockSymbolCapCodeV1;

/** Half of a V1 stock symbol disc that keeps the item face color, before rotation. */
typedef enum DvzStockSymbolSplitCodeV1
{
    DVZ_STOCK_SYMBOL_SPLIT_V1_NONE = 0,
    DVZ_STOCK_SYMBOL_SPLIT_V1_LEFT = 1,
    DVZ_STOCK_SYMBOL_SPLIT_V1_RIGHT = 2,
    DVZ_STOCK_SYMBOL_SPLIT_V1_TOP = 3,
    DVZ_STOCK_SYMBOL_SPLIT_V1_BOTTOM = 4,
} DvzStockSymbolSplitCodeV1;

typedef struct DvzStockSymbolStyleV1
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t topology;
    uint32_t join;
    uint32_t cap;
    uint32_t split;
    uint32_t vertex_count;
    uint8_t alternate_rgba8[4];
    double stroke_width_px;
    double vertices[32];
} DvzStockSymbolStyleV1;

typedef struct DvzStockSymbolDescV1
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t flags;
    uint32_t item_count;
    DvzStockSymbolStyleV1 style;
    DvzStockMarkerF64SpanV1 positions;
    DvzStockMarkerF64SpanV1 nominal_sizes_px;
    DvzStockMarkerF64SpanV1 angles_rad;
    DvzStockMarkerRGBA8SpanV1 face_rgba8;
    DvzStockMarkerRGBA8SpanV1 edge_rgba8;
} DvzStockSymbolDescV1;

struct DvzMarkerStyle
{
    uint32_t struct_size;
    uint32_t flags;
    DvzColor edge_color;
    float stroke_width_px;
    DvzShapeAspect aspect;
};
typedef struct DvzMarkerStyle DvzMarkerStyle;


struct DvzSymbolImageDesc
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t row_stride;
    float distance_range_px;
};
typedef struct DvzSymbolImageDesc DvzSymbolImageDesc;


struct DvzVolumeAlphaStop
{
    double position;
    float alpha;
};
typedef struct DvzVolumeAlphaStop DvzVolumeAlphaStop;


struct DvzVolumeState
{
    float opacity;
    DvzVolumeSamplingMode sampling;
    DvzVolumeRenderMode render_mode;
    DvzVolumeAxis slice_axis;
    double slice_position;
    bool clipping_enabled;
    double clip_min[3];
    double clip_max[3];
    bool clip_plane_enabled;
    bool clip_plane_keep_positive;
    double clip_plane_point[3];
    double clip_plane_normal[3];
    double bounds_min[3];
    double bounds_max[3];
    uint32_t axis_order[3];
    bool axis_flip[3];
    double value_min;
    double value_max;
    DvzVolumeAlphaStop alpha_stops[8];
    uint32_t alpha_stop_count;
    uint32_t step_count;
    uint64_t version;
};
typedef struct DvzVolumeState DvzVolumeState;


#define DVZ_LABELS_MAX_HIDDEN 256


struct DvzLabelsState
{
    float opacity;
    DvzCategoryId background_id;
    bool selected_enabled;
    DvzCategoryId selected_id;
    DvzCategoryId hidden_ids[DVZ_LABELS_MAX_HIDDEN];
    uint32_t hidden_count;
    bool boundary_enabled;
    float boundary_width_px;
    DvzColor boundary_color;
    uint32_t fallback_seed;
    DvzVolumeAxis slice_axis;
    double slice_position;
    uint64_t version;
};
typedef struct DvzLabelsState DvzLabelsState;



/* Per-visual attachment options.
 *
 * Passed to dvz_panel_add_visual() to control draw order, controller behavior, coordinate
 * interpretation, and optional scissor/viewport selection for a visual within a panel. Pass NULL
 * to use defaults (z_layer=0, controller_mode=APPLY, coord_space=DATA, clip_rect=AUTO,
 * viewport_rect=AUTO, domain_x=domain_y=0, interpolation=CHORD). A caller-built descriptor with
 * struct_size DVZ_VISUAL_ATTACH_DESC_SIZE_V0 is accepted and its appended fields take defaults.
 * dvz_visual_attach_desc() returns the current size by value, so binaries calling it must match
 * the library headers; old binaries calling it against a newer library are not supported.
 *
 * Spec: spec/scene/pipeline/TRANSFORM_PIPELINE.md "Visual Attachment And Coordinate Space".
 */
struct DvzVisualAttachDesc
{
    uint32_t struct_size;
    uint32_t flags;
    int32_t           z_layer;          /* signed; lower draws behind, higher in front; default 0 */
    DvzControllerMode controller_mode;  /* APPLY (default), FIXED, VIEW_PROJ, or isotropic */
    DvzVisualCoordSpace coord_space;    /* DATA (default), VIEW, PANEL, or PANEL_PIXEL */
    DvzVisualClipRect clip_rect;        /* AUTO (default), PANEL, or PLOT scissor */
    DvzVisualViewportRect viewport_rect; /* AUTO (default), PANEL, PLOT, or TARGET viewport */
    /* Appended fields; a struct_size of DVZ_VISUAL_ATTACH_DESC_SIZE_V0 leaves them at 0. */
    uint32_t domain_x; /* bound X domain: 0 primary (default), 1 the panel's X twin */
    uint32_t domain_y; /* bound Y domain: 0 primary (default), 1 the panel's Y twin */
    DvzCoordInterpolation interpolation; /* CHORD (default) or DATA (no effect on Cartesian) */
};
typedef struct DvzVisualAttachDesc DvzVisualAttachDesc;

/* Size of DvzVisualAttachDesc before domain_x, domain_y and interpolation were appended. */
#define DVZ_VISUAL_ATTACH_DESC_SIZE_V0 28u


/* Placement of an axis grid in its panel's paint order (dvz_axis_set_grid_paint()). */
struct DvzGridPaintDesc
{
    uint32_t struct_size;  /* sizeof(DvzGridPaintDesc), set by dvz_grid_paint_desc() */
    DvzGridPaintMode mode; /* BELOW_DATA (default) or ORDERED */
    int32_t z_layer;       /* ORDERED: after the data at this z_layer, before higher ones */
    uint32_t flags;        /* reserved, must be 0 */
};
typedef struct DvzGridPaintDesc DvzGridPaintDesc;


/* Requested and effective grid placement of one axis (dvz_axis_grid_paint_state()). */
struct DvzGridPaintState
{
    DvzGridPaintDesc requested; /* last accepted descriptor */
    bool effective;             /* the panel honours an ORDERED placement right now */
};
typedef struct DvzGridPaintState DvzGridPaintState;


struct DvzVisualDataUpdate
{
    const char* attr_name;
    const void* data;
    uint32_t item_count;
};
typedef struct DvzVisualDataUpdate DvzVisualDataUpdate;


struct DvzVisualDataView
{
    const void* data;
    uint64_t item_count;
    uint32_t item_size;
    DvzVisualAttrSource source;
    DvzVisualAttrMutability mutability;
    uint64_t version;
};
typedef struct DvzVisualDataView DvzVisualDataView;


struct DvzVisualAttrInfo
{
    const char* name;
    uint32_t item_size;
    uint32_t source_mask;
    DvzVisualAttrFormat default_format;
    bool instance;
};
typedef struct DvzVisualAttrInfo DvzVisualAttrInfo;


struct DvzItemRange
{
    uint32_t first_item;
    uint32_t item_count;
};
typedef struct DvzItemRange DvzItemRange;


typedef enum
{
    DVZ_BOUNDS_SPACE_VISUAL = 0,
    DVZ_BOUNDS_SPACE_SCREEN = 1,
} DvzBoundsSpace;


struct DvzBounds
{
    bool valid;
    uint32_t dims;
    double min[3];
    double max[3];
};
typedef struct DvzBounds DvzBounds;



struct DvzFormatDesc
{
    uint32_t struct_size;
    uint32_t flags;
    int32_t precision;
    bool scientific;
    bool trim_trailing_zeros;
    bool show_unit;
    const char* unit;
    const char* prefix;
    const char* suffix;
};
typedef struct DvzFormatDesc DvzFormatDesc;


/** Selection behavior flags. */
typedef enum
{
    DVZ_SELECTION_FLAGS_NONE = 0,
    /** Disable the automatic metadata card; preserve selection and highlighting. */
    DVZ_SELECTION_FLAGS_NO_CARD = 0x0001,
} DvzSelectionFlags;


struct DvzSelectionDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzSelectMode mode;
    DvzSceneTargetKind target;
    uint32_t selection_flags; /* DvzSelectionFlags bitmask; defaults to NONE. */
};
typedef struct DvzSelectionDesc DvzSelectionDesc;


struct DvzItemStateVisualStyle
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t visual_flags;
    float alpha;
    DvzColor tint;
    float tint_mix;
    float scale;
};
typedef struct DvzItemStateVisualStyle DvzItemStateVisualStyle;


struct DvzSelectionVisualStyle
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t selected_visual_flags;
    float selected_alpha;
    DvzColor selected_tint;
    float selected_tint_mix;
    float selected_scale;
    uint32_t unselected_visual_flags;
    float unselected_alpha;
    DvzColor unselected_tint;
    float unselected_tint_mix;
    float unselected_scale;
};
typedef struct DvzSelectionVisualStyle DvzSelectionVisualStyle;


struct DvzHoverDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzSceneTargetKind target;
    DvzQueryHitPolicy hit_policy;
    uint32_t hover_flags;
};
typedef struct DvzHoverDesc DvzHoverDesc;


struct DvzItemInteractionDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzHover* hover;
    DvzSelection* selection;
    bool hover_enabled;
    bool selection_enabled;
    DvzSelectMode select_mode;
    DvzSceneTargetKind target;
    DvzQueryHitPolicy hit_policy;
    bool clear_hover_on_miss;
    bool clear_selection_on_miss;
};
typedef struct DvzItemInteractionDesc DvzItemInteractionDesc;


struct DvzSelectionItem
{
    uint64_t visual_id;
    DvzSceneTargetKind target;
    uint32_t link_channel;
    uint64_t target_id;
    uint64_t link_key;
};
typedef struct DvzSelectionItem DvzSelectionItem;


struct DvzQueryRequest
{
    uint32_t struct_size;
    uint32_t flags;
    uint64_t request_id;
    DvzSceneTargetKind target;
    DvzQueryHitPolicy hit_policy;
    DvzQueryProfile profile;
};
typedef struct DvzQueryRequest DvzQueryRequest;


struct DvzQueryResult
{
    uint64_t request_id;
    uint64_t freshness_serial;
    DvzQueryStatus status;
    bool hit;
    DvzId scene_id;
    DvzId figure_id;
    uint64_t panel_id;
    /* Panel-local logical pixels, origin at the outer panel rectangle. */
    double panel_position[2];
    uint32_t framebuffer_position[2];
    uint64_t visual_id;
    DvzSceneVisualFamily visual_family;
    DvzQueryProfile profile;
    uint32_t payload_version;
    DvzSceneTargetKind raw_parent_target;
    uint64_t raw_parent_id;
    DvzSceneTargetKind raw_target;
    uint64_t raw_id;
    DvzSceneTargetKind resolved_parent_target;
    uint64_t resolved_parent_id;
    DvzSceneTargetKind resolved_target;
    uint64_t resolved_id;
    uint64_t item_id;
    uint64_t group_id;
    uint64_t auxiliary_id;
    uint64_t instance_id;
    uint64_t face_id;
    uint64_t primitive_id;
    uint64_t vertex_id;
    uint64_t voxel_id;
    uint64_t texel_id;
    uint64_t link_key;
    uint32_t link_channel;
    bool has_visual_position;
    double visual_position[3];
    bool has_data_position;
    double data_position[3];
    bool has_uvw;
    double uvw[3];
    bool has_depth;
    double depth;
    bool has_display_rgba;
    double display_rgba[4];
    DvzQueryValueKind value_kind;
    double scalar;
    double vector[4];
    DvzCategoryId category_id;
    char label[DVZ_SCENE_LABEL_SIZE];
    char unit[32];
    /* Borrowed scene-owned scale associated with the result, or NULL. Valid only while the source
     * scene and scale remain alive; do not use across scenes or after scale destruction. */
    DvzScale* scale;
};
typedef struct DvzQueryResult DvzQueryResult;


struct DvzHoverState
{
    bool active;
    DvzLinkChannel* link_channel;
    DvzQueryResult query;
};
typedef struct DvzHoverState DvzHoverState;


struct DvzScaleDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzScaleKind kind;
    const char* label;
    const char* unit;
};
typedef struct DvzScaleDesc DvzScaleDesc;


struct DvzScaleCategory
{
    DvzCategoryId category_id;
    uint32_t order;
    const char* label;
    DvzColor color;
    uint32_t flags;
};
typedef struct DvzScaleCategory DvzScaleCategory;


struct DvzColormapStop
{
    double position;
    uint8_t rgba[4];
};
typedef struct DvzColormapStop DvzColormapStop;


struct DvzColormapDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzColormapKind kind;
    DvzBuiltinColormap builtin;
    double center;
    const char* label;
};
typedef struct DvzColormapDesc DvzColormapDesc;


struct DvzColorbarDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzColorbarPlacementMode placement_mode;
    DvzColorbarOrientation orientation;
    DvzSceneAnchor anchor;
    const char* title;
    float reserve_px;
    float ramp_width_px;
    float edge_offset_px;
    float plot_gap_px;
    float tick_length_px;
    float label_gap_px;
    DvzTextRenderer text_renderer;
    DvzPlacement placement;
    uint32_t colorbar_flags;
};
typedef struct DvzColorbarDesc DvzColorbarDesc;


struct DvzColorbarTicks
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t count;
    const double* values;
    const char* const* labels;
};
typedef struct DvzColorbarTicks DvzColorbarTicks;


/** Flat color intervals and positioned ticks. All pointers are copied by dvz_colorbar_set_plan. */
struct DvzColorbarPlan
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t count;                 /* 1..65536 rows */
    const double* edges;            /* count + 1 strictly increasing fractions, 0 to 1 */
    const DvzColor* colors;         /* count straight RGBA8 rows */
    uint32_t tick_count;            /* up to 16 labeled ticks */
    const double* tick_values;      /* original data values */
    const double* tick_positions;   /* body fractions, independent of data values */
    const char* const* tick_labels; /* optional labels */
    const uint8_t* tick_markup;     /* optional DvzTextMarkup per label */
    uint32_t minor_count;           /* up to 256 unlabeled ticks */
    const double* minor_positions;  /* body fractions */
    double low_fraction;            /* end length relative to body, zero disables */
    double high_fraction;
    DvzColor low_color;
    DvzColor high_color;
    bool rectangular;
    bool inverted;
    double length_fraction;         /* attached total length as a fraction of available span */
    double anchor_fraction;         /* offset within free space from bottom or left */
    double min_length_px;           /* lower bound, capped at available span */
    float minor_tick_length_px;
    float minor_tick_width_px;
    float minor_tick_label_size_px;
    const uint8_t* tick_is_minor;   /* optional 0/1 marker for each labeled tick */
};
typedef struct DvzColorbarPlan DvzColorbarPlan;


struct DvzLegendDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzLegendPlacementMode placement_mode;
    DvzSceneAnchor anchor;
    const char* title;
    float reserve_px;
    float edge_offset_px;
    float plot_gap_px;
    float entry_gap_px;
    float mark_size_px;
    float mark_label_gap_px;
    DvzTextRenderer text_renderer;
    DvzPlacement placement;
    uint32_t legend_flags;
};
typedef struct DvzLegendDesc DvzLegendDesc;


struct DvzTextStyle
{
    uint32_t struct_size;
    uint32_t flags;
    DvzFont* font;
    float size_px;
    DvzTextRenderer renderer;
    uint8_t color[4];
    uint32_t style_flags;
    bool bold;
    bool italic;
    bool underline;
    /* DvzTextMarkup; appended in v0.4 RC4 (dvz_text_style() sets DVZ_TEXT_MARKUP_PLAIN). */
    uint32_t markup;
    /* Must be zero. Keeps `struct_size` distinct from DVZ_TEXT_STYLE_SIZE_V0 on 64-bit targets. */
    uint32_t reserved0;
};
typedef struct DvzTextStyle DvzTextStyle;

/*
 * Size of DvzTextStyle before `markup` and `reserved0` were appended: 40 bytes on 64-bit targets,
 * 32 on 32-bit targets such as wasm32. Style setters and dvz_text_measure() also accept a style
 * whose `struct_size` is this value: they read only these bytes, ignore the trailing padding and
 * use plain markup. This covers styles that callers build themselves. dvz_text_style() returns
 * the current size by value, so code that calls it needs matching headers and library.
 */
#define DVZ_TEXT_STYLE_SIZE_V0 ((uint32_t)(sizeof(void*) == 8 ? 40u : 32u))



/* Result of `dvz_text_markup_check()`. */
struct DvzTextMarkupCheck
{
    uint32_t struct_size;
    uint32_t flags;
    /* DVZ_OK when the string is supported, DVZ_ERROR when it is refused. */
    DvzResult status;
    /* Stable machine code, e.g. "text.mathtext.unsupported" ("" when supported). */
    char code[64];
    /* Refused construct, e.g. "matrix", "newcommand", "unknown_command". */
    char construct[32];
    /* Byte offset where the refusal starts in the string. */
    uint32_t byte_offset;
    char message[128];
};
typedef struct DvzTextMarkupCheck DvzTextMarkupCheck;



/* Result of `dvz_text_measure()`, in logical pixels. */
struct DvzTextExtent
{
    uint32_t struct_size;
    uint32_t flags;
    float width_px;
    /* Above the baseline. */
    float ascent_px;
    /* Below the baseline, positive. */
    float descent_px;
    /* Line box above the baseline, as reserved when drawn; appended in v0.4 RC4. */
    float box_ascent_px;
    /* Line box below the baseline, positive, as reserved when drawn; appended in v0.4 RC4. */
    float box_descent_px;
};
typedef struct DvzTextExtent DvzTextExtent;

/*
 * Size of DvzTextExtent before `box_ascent_px` and `box_descent_px` were appended (20 bytes on all
 * targets). dvz_text_measure() accepts it and then writes only the first three fields.
 */
#define DVZ_TEXT_EXTENT_SIZE_V0 ((uint32_t)20u)


struct DvzTextAtlasSpec
{
    DvzTextAtlasBackend backend;
    float em_px;
    float distance_range_px;
    uint32_t flags;
};
typedef struct DvzTextAtlasSpec DvzTextAtlasSpec;


struct DvzTextAtlasInfo
{
    DvzTextAtlasSpec spec;
    DvzTextAtlasBackend backend;
    DvzTextAtlasEncoding encoding;
    uint32_t width;
    uint32_t height;
    uint32_t glyph_count;
    uint32_t channels;
    float em_px;
    float distance_range_px;
    float ascent;
    float descent;
    float line_gap;
    float line_height;
    uint32_t missing_glyph_count;
    uint64_t generation;
};
typedef struct DvzTextAtlasInfo DvzTextAtlasInfo;


struct DvzTextAtlasGlyph
{
    uint32_t codepoint;
    uint32_t glyph_id;
    float advance;
    float xoff;
    float yoff;
    float width;
    float height;
    float plane_bounds[4];
    float atlas_bounds[4];
    float uv[4];
    bool valid;
};
typedef struct DvzTextAtlasGlyph DvzTextAtlasGlyph;


/* Retained text placement.
 *
 * DATA placement reads position in the X and Y domains named by domain_x and domain_y: 0 the
 * primary domain (default), 1 the panel's twin domain on that dimension. Nonzero domains need DATA
 * placement and an existing twin axis. A caller-built descriptor with struct_size
 * DVZ_TEXT_PLACEMENT_SIZE_V0 is accepted and its appended domains take 0.
 */
struct DvzTextPlacement
{
    uint32_t struct_size;
    uint32_t flags;
    DvzTextPlacementMode mode;
    DvzSceneAnchor anchor;
    double position[3];
    float offset[2];
    float text_anchor[2];
    bool has_text_anchor;
    float angle;
    bool depth_test;
    /* Appended fields; a struct_size of DVZ_TEXT_PLACEMENT_SIZE_V0 leaves them at 0. */
    uint32_t domain_x; /* DATA X domain: 0 primary (default), 1 the panel's X twin */
    uint32_t domain_y; /* DATA Y domain: 0 primary (default), 1 the panel's Y twin */
};
typedef struct DvzTextPlacement DvzTextPlacement;

/* Size of DvzTextPlacement before domain_x and domain_y were appended. */
#define DVZ_TEXT_PLACEMENT_SIZE_V0 72u


struct DvzTextItem
{
    uint32_t struct_size;
    uint32_t flags;
    const char* string;
    double position[3];
    float offset[2];
    float anchor[2];
    float size_px;
    DvzColor color;
    float angle;
};
typedef struct DvzTextItem DvzTextItem;


struct DvzTextLayout
{
    uint32_t struct_size;
    uint32_t flags;
    float line_height;
    float line_gap_px;
    float wrap_width_px;
    DvzTextAlign align;
};
typedef struct DvzTextLayout DvzTextLayout;


struct DvzPanelTitleDesc
{
    uint32_t struct_size;
    uint32_t flags;
    const char* text;
    float reserve_px;
    float gap_px;
    uint32_t title_flags;
};
typedef struct DvzPanelTitleDesc DvzPanelTitleDesc;



struct DvzAnnotationDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzAnnotationKind kind;
    const char* text;
    uint32_t annotation_flags;
};
typedef struct DvzAnnotationDesc DvzAnnotationDesc;


struct DvzLabelDesc
{
    uint32_t struct_size;
    uint32_t flags;
    const char* text;
    uint32_t label_flags;
};
typedef struct DvzLabelDesc DvzLabelDesc;


struct DvzScaleBarDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzDim dimension;
    DvzSceneAnchor anchor;
    DvzScaleBarReferenceMode reference_mode;
    DvzScaleBarLabelPosition label_position;
    const char* unit;
    double data_to_unit;
    double reference_position[3];
    double reference_direction[3];
    float target_length_px;
    float min_length_px;
    float max_length_px;
    float offset_px[2];
    float tick_length_px;
    float line_width_px;
    uint8_t line_color[4];
    uint8_t background_color[4];
    uint32_t scalebar_flags;
};
typedef struct DvzScaleBarDesc DvzScaleBarDesc;
