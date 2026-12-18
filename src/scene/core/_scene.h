/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene internal types                                                                         */
/*************************************************************************************************/

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "frame_plan/frame_plan.h"
#include "visuals/path/auto_core.h"
#include "datoviz/drp2/runtime.h"
#include "datoviz/drp2/types.h"
#include "datoviz/geom/types.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/input/router.h"
#include "datoviz/scene/animation.h"
#include "datoviz/scene/calendar.h"
#include "datoviz/controller/arcball.h"
#include "datoviz/controller/camera.h"
#include "datoviz/scene/enums.h"
#include "datoviz/controller/fly.h"
#include "datoviz/scene/frame_plan.h"
#include "datoviz/scene/overlay.h"
#include "datoviz/controller/panzoom.h"
#include "datoviz/controller/turntable.h"
#include "datoviz/scene/types.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_SCENE_MAX_FIGURES    16
#define DVZ_SCENE_MAX_GRIDS      16
#define DVZ_SCENE_MAX_GRID_ROWS  32
#define DVZ_SCENE_MAX_GRID_COLS  32
#define DVZ_SCENE_MAX_PANELS     64
#define DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT 12
#define DVZ_SCENE_MAX_VISUALS    256
#define DVZ_SCENE_MAX_LIGHTS     64
#define DVZ_SCENE_MAX_COMPOSITES 128
#define DVZ_SCENE_MAX_POLYGONS   64
#define DVZ_SCENE_MAX_POLYGON_SETS 32
#define DVZ_SCENE_MAX_GRAPHS     64
#define DVZ_SCENE_MAX_FIELDS     128
#define DVZ_SCENE_MAX_BUFFERS    128
#define DVZ_SCENE_MAX_BUFFER_RETIREMENTS 128
#define DVZ_SCENE_MAX_COMPUTES   64
#define DVZ_SCENE_MAX_SCALES     64
#define DVZ_SCENE_MAX_COLORMAPS  64
#define DVZ_SCENE_MAX_COLORBARS  64
#define DVZ_SCENE_MAX_LEGENDS    64
#define DVZ_SCENE_MAX_ORIENTATION_GIZMOS 64
#define DVZ_SCENE_MAX_REFERENCE_GRIDS    64
#define DVZ_SCENE_MAX_SCALE_CATEGORIES 4096
#define DVZ_SCENE_MAX_LEGEND_TEXTS (DVZ_SCENE_MAX_SCALE_CATEGORIES + 1)
#define DVZ_SCENE_MAX_INTERACTIONS 64
#define DVZ_SCENE_MAX_SELECTIONS 64
#define DVZ_SCENE_MAX_HOVERS 64
#define DVZ_SCENE_MAX_ITEM_INTERACTIONS 64
#define DVZ_SCENE_MAX_LINK_CHANNELS 64
#define DVZ_SCENE_MAX_PINNED_READOUTS 128
#define DVZ_SCENE_MAX_OVERLAYS 64
#define DVZ_SCENE_MAX_OVERLAY_CARDS 128
#define DVZ_SCENE_MAX_FONTS 64
#define DVZ_SCENE_MAX_TEXTS 128
#define DVZ_SCENE_MAX_SYMBOL_SETS 64
#define DVZ_SCENE_MAX_ANNOTATIONS 128
// Retained panel title slots: centred, left-aligned and right-aligned.
#define DVZ_PANEL_TITLE_SLOT_COUNT 3
// Title line advance as a multiple of the font size (Matplotlib linespacing default).
#define DVZ_PANEL_TITLE_LINE_SPACING              1.2f
#define DVZ_PANEL_TITLE_SLOT_CENTER 0u
#define DVZ_PANEL_TITLE_SLOT_LEFT 1u
#define DVZ_PANEL_TITLE_SLOT_RIGHT 2u
#define DVZ_SCENE_MAX_GUIDE_LINES 128
#define DVZ_SCENE_MAX_GUIDE_SPANS 64
#define DVZ_SCENE_MAX_BARS 64
#define DVZ_SCENE_MAX_BANDS 64
#define DVZ_SCENE_MAX_PANEL_COLORBARS 16
#define DVZ_SCENE_MAX_PANEL_LEGENDS 16
#define DVZ_SCENE_MAX_COLORBAR_TICKS 16
#define DVZ_SCENE_MAX_COLORBAR_TEXTS (DVZ_SCENE_MAX_COLORBAR_TICKS + 1)
#define DVZ_SCENE_MAX_COLOR_STOPS 32
#define DVZ_SCENE_MAX_UNIT_LADDERS 64
#define DVZ_SCENE_MAX_UNIT_LADDER_ENTRIES 16
#define DVZ_SCENE_MAX_UNITS 128
#define DVZ_SCENE_MAX_DATETIME_FORMATS 64
#define DVZ_SCENE_MAX_ITEM_ATTRS 8
#define DVZ_SCENE_MAX_VISUAL_BINDINGS 3
#define DVZ_SCENE_MAX_SELECTION_ITEMS 1024
#define DVZ_SCENE_MAX_PICK_RESULTS 128
#define DVZ_SCENE_MAX_PROBE_RESULTS 128
#define DVZ_SCENE_MAX_QUERY_RESULTS 128
#define DVZ_SCENE_MAX_PENDING_REQUESTS 128
#define DVZ_SCENE_MAX_REQUEST_SCOPES 256
#define DVZ_SCENE_MAX_ANIMATIONS 128
#define DVZ_SCENE_MAX_AXIS_TICKS 64
#define DVZ_SCENE_MAX_AXIS_TEXTS (DVZ_SCENE_MAX_AXIS_TICKS + 2)
#define DVZ_SCENE_MAX_AXIS_MINOR_TICKS 8
// Visible minor ticks per axis and view (public DVZ_AXIS_MAX_MINOR_TICKS); more is an overflow.
#define DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS DVZ_AXIS_MAX_MINOR_TICKS
#define DVZ_SCENE_MAX_REQUEST_FRAME_SUBSCRIPTIONS 16
#define DVZ_SCENE_MAX_CONTROLLERS 128
#define DVZ_SCENE_MAX_CONTROLLER_LINKS 128
#define DVZ_SCENE_MAX_AXIS_LINES                                                                  \
    ((2 + DVZ_SCENE_MAX_AXIS_MINOR_TICKS) * DVZ_SCENE_MAX_AXIS_TICKS + 1)
#define DVZ_SCENE_TEXT_ATLAS_MAX_GLYPHS 256
#define DVZ_SCENE_MAX_TEXT_ATLASES_PER_FONT 32
#define DVZ_SCENE_TEXT_BLOCK_SOURCE_SIZE 1024
#define DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE   1024
#define DVZ_SCENE_TEXT_BLOCK_MAX_RUNS    64
#define DVZ_SCENE_MAX_SYMBOLS_PER_SET 256
#define DVZ_COMPOSITE_MAX_VISUALS 8
#define DVZ_COMPOSITE_ROLE_SIZE   32



/*************************************************************************************************/
/*  Enums                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DVZ_VISUAL_TYPE_NONE      = 0,
    DVZ_VISUAL_TYPE_POINT     = 1,
    DVZ_VISUAL_TYPE_PIXEL     = 2,
    DVZ_VISUAL_TYPE_MARKER    = 3,
    DVZ_VISUAL_TYPE_SEGMENT   = 4,
    DVZ_VISUAL_TYPE_PATH      = 5,
    DVZ_VISUAL_TYPE_IMAGE     = 6,
    DVZ_VISUAL_TYPE_MESH      = 7,
    DVZ_VISUAL_TYPE_VOLUME    = 8,
    DVZ_VISUAL_TYPE_PRIMITIVE = 9,
    DVZ_VISUAL_TYPE_SPHERE    = 10,
    DVZ_VISUAL_TYPE_GLYPH     = 11,
    DVZ_VISUAL_TYPE_TEXT      = 12,
    DVZ_VISUAL_TYPE_LABELS    = 13,
    DVZ_VISUAL_TYPE_SPLAT     = 14,
    DVZ_VISUAL_TYPE_VECTOR    = 15,
    DVZ_VISUAL_TYPE_STOCK_MARKER = 16,
} DvzVisualType;



typedef enum
{
    DVZ_COMPOSITE_TYPE_NONE,
    DVZ_COMPOSITE_TYPE_POLYGON,
    DVZ_COMPOSITE_TYPE_POLYGON_SET,
    DVZ_COMPOSITE_TYPE_GRAPH,
} DvzCompositeType;



typedef struct DvzPolygonStoredRing DvzPolygonStoredRing;
typedef struct DvzPolygonsItem DvzPolygonsItem;
typedef struct DvzGraphNode DvzGraphNode;
typedef struct DvzGraphEdgeRecord DvzGraphEdgeRecord;
typedef struct DvzCompositeVisual DvzCompositeVisual;



struct DvzPolygonStoredRing
{
    dvec2* xy;
    uint32_t count;
};

struct DvzPolygon
{
    DvzScene* scene;
    uint32_t flags;
    bool active;
    DvzPolygonStoredRing outer;
    DvzPolygonStoredRing* holes;
    uint32_t hole_count;
    uint64_t user_id;
    bool visible;
    DvzColor fill_color;
    DvzColor stroke_color;
    float stroke_width_px;
    DvzSegmentCap stroke_cap_start;
    DvzSegmentCap stroke_cap_end;
    DvzPathJoin stroke_join;
    float stroke_miter_limit;
    uint64_t version;
    uint64_t geometry_version;
};



struct DvzPolygonsItem
{
    bool active;
    DvzPolygonStoredRing outer;
    DvzPolygonStoredRing* holes;
    uint32_t hole_count;
    uint64_t user_id;
    bool visible;
    DvzColor fill_color;
    DvzColor stroke_color;
    float stroke_width_px;
    uint64_t version;
    uint64_t geometry_version;
};



struct DvzPolygons
{
    DvzScene* scene;
    uint32_t flags;
    bool active;
    DvzPolygonsItem* polygons;
    uint32_t polygon_count;
    uint32_t polygon_capacity;
    DvzSegmentCap stroke_cap_start;
    DvzSegmentCap stroke_cap_end;
    DvzPathJoin stroke_join;
    float stroke_miter_limit;
    uint64_t version;
};



struct DvzGraphNode
{
    dvec3 position;
    uint64_t user_id;
    DvzColor color;
    float size;
    DvzMarkerShape shape;
    float angle;
    bool visible;
};



struct DvzGraphEdgeRecord
{
    uint32_t source;
    uint32_t target;
    uint64_t user_id;
    dvec3 control0;
    dvec3 control1;
    bool has_controls;
    DvzColor color;
    float width;
    bool visible;
};



struct DvzGraph
{
    DvzScene* scene;
    uint32_t flags;
    bool active;
    DvzGraphNode* nodes;
    uint32_t node_count;
    DvzGraphEdgeRecord* edges;
    uint32_t edge_count;
    DvzGraphEdgeMode edge_mode;
    DvzBezierTessellationDesc tessellation;
    DvzSegmentCap edge_cap_start;
    DvzSegmentCap edge_cap_end;
    DvzPathJoin edge_join;
    float edge_miter_limit;
    uint64_t version;
};



typedef struct DvzVisualDrawSpan
{
    uint32_t item_index;
    uint32_t first_index;
    uint32_t index_count;
} DvzVisualDrawSpan;


struct DvzCompositeVisual
{
    char role[DVZ_COMPOSITE_ROLE_SIZE];
    DvzVisual* visual;
    int32_t z_offset;
    bool dirty;
};



struct DvzComposite
{
    DvzScene* scene;
    DvzCompositeType type;
    uint32_t flags;
    bool active;
    bool dirty;
    void* source;
    uint64_t source_version_seen;
    uint32_t visual_count;
    DvzCompositeVisual visuals[DVZ_COMPOSITE_MAX_VISUALS];
    uint32_t polygon_order;
    void* polygon_cache;
};



/* Image texture payload cache (field -> runtime texture realization). */
typedef struct DvzVisualTexture DvzVisualTexture;
struct DvzVisualTexture
{
    void* rgba;                 /* owned RGBA8 staging for scalar textures */
    uint64_t rgba_size;         /* bytes */
    void* label_lookup;         /* owned sparse label lookup staging buffer */
    uint64_t label_lookup_size; /* bytes */
    void* upload;               /* owned tightly-packed upload scratch for partial texture writes */
    uint64_t upload_size;       /* bytes */
    uint32_t width;             /* pixels */
    uint32_t height;            /* pixels */
    bool dirty;                 /* needs upload on next emit */
    bool field_dirty;
    bool field_dirty_full;
    DvzFieldRegion field_dirty_region;
    uint64_t version;           /* increments when texture payload semantics change */
};



/*************************************************************************************************/
/*  Forward declarations                                                                         */
/*************************************************************************************************/

typedef struct DvzScene   DvzScene;
typedef struct DvzFigure  DvzFigure;
typedef struct DvzGrid    DvzGrid;
typedef struct DvzPanel   DvzPanel;
typedef struct DvzLight   DvzLight;
typedef struct DvzPanelAttach DvzPanelAttach;
typedef struct DvzVisual  DvzVisual;
typedef struct DvzVisualFamilyOps DvzVisualFamilyOps;
typedef struct DvzSampledField DvzSampledField;
typedef struct DvzSceneBuffer DvzSceneBuffer;
typedef struct DvzSceneCompute DvzSceneCompute;
typedef struct DvzScale   DvzScale;
typedef struct DvzColormap DvzColormap;
typedef struct DvzColorbar DvzColorbar;
typedef struct DvzLegend DvzLegend;
typedef struct DvzInteractionPolicy DvzInteractionPolicy;
typedef struct DvzSelection DvzSelection;
typedef struct DvzLinkChannel DvzLinkChannel;
typedef struct DvzPinnedReadout DvzPinnedReadout;
typedef struct DvzFont DvzFont;
typedef struct DvzText DvzText;
typedef struct DvzSymbolSet DvzSymbolSet;
typedef struct DvzAnnotation DvzAnnotation;
typedef struct DvzGuideLine DvzGuideLine;
typedef struct DvzGuideSpan DvzGuideSpan;
typedef struct DvzBars DvzBars;
typedef struct DvzBand DvzBand;
typedef struct DvzAxis DvzAxis;
typedef struct DvzAnimation DvzAnimation;
typedef struct DvzTextShapedGlyph DvzTextShapedGlyph;
typedef struct DvzTextLayoutMetrics DvzTextLayoutMetrics;
typedef struct DvzTextGlyphInstance DvzTextGlyphInstance;
typedef struct DvzTextBlockRun DvzTextBlockRun;
typedef struct DvzTextBlockLayout DvzTextBlockLayout;
typedef struct DvzTextBlockRasterDesc DvzTextBlockRasterDesc;
typedef struct DvzTextBlockImageDesc DvzTextBlockImageDesc;


typedef enum
{
    DVZ_GENERATED_VISUAL_PANEL_BACKGROUND = 0,
    DVZ_GENERATED_VISUAL_PANEL_BORDER,
    DVZ_GENERATED_VISUAL_GUIDE_FILL,
    DVZ_GENERATED_VISUAL_AXIS_GRID,
    DVZ_GENERATED_VISUAL_DATA_DEFAULT,
    DVZ_GENERATED_VISUAL_GUIDE_LINE,
    DVZ_GENERATED_VISUAL_GUIDE_OUTLINE,
    DVZ_GENERATED_VISUAL_AXIS_MARKS,
    DVZ_GENERATED_VISUAL_AXIS_TEXT,
    DVZ_GENERATED_VISUAL_COLORBAR_RAMP,
    DVZ_GENERATED_VISUAL_COLORBAR_MARKS,
    DVZ_GENERATED_VISUAL_COLORBAR_TEXT,
    DVZ_GENERATED_VISUAL_LEGEND_MARKS,
    DVZ_GENERATED_VISUAL_LEGEND_TEXT,
    DVZ_GENERATED_VISUAL_SCALEBAR_LINE,
    DVZ_GENERATED_VISUAL_SCALEBAR_TEXT,
    DVZ_GENERATED_VISUAL_OVERLAY_CARD,
    DVZ_GENERATED_VISUAL_OVERLAY_TEXT,
    DVZ_GENERATED_VISUAL_BOUNDS_OVERLAY,
    DVZ_GENERATED_VISUAL_AXES3D_PANE,
    DVZ_GENERATED_VISUAL_AXES3D_GRID,
    DVZ_GENERATED_VISUAL_AXES3D_LINE,
    DVZ_GENERATED_VISUAL_AXES3D_TEXT,
    DVZ_GENERATED_VISUAL_PLOT_FACE,
    DVZ_GENERATED_VISUAL_POLAR_GRID,
    DVZ_GENERATED_VISUAL_POLAR_SPINE,
    DVZ_GENERATED_VISUAL_POLAR_MARKS,
    DVZ_GENERATED_VISUAL_POLAR_TEXT,
} DvzGeneratedVisualRole;
typedef struct DvzTextBlock DvzTextBlock;

typedef void (*DvzSceneRequestFrameCallback)(DvzFigure* figure, void* user_data);

typedef struct DvzSceneRequestFrameSubscription DvzSceneRequestFrameSubscription;
typedef struct DvzPanelView2DResolved DvzPanelView2DResolved;

DvzId _scene_next_id(DvzScene* scene);

bool _scene_runtime_emitter_reset(DvzScene* scene);

struct DvzPanelView2DResolved
{
    float view_extent[4];
    /* Resolved domain endpoints in SCALED space (equal to DATA on a linear axis); the affine
     * data_to_view maps scaled values to VIEW. */
    double scaled_x[2];
    double scaled_y[2];
    mat4 data_to_view;
    /* Projected panels (ARCH-XFORM-1): data_to_view maps projected rows (u, v) to VIEW through
     * the theta rotation and mirror; scaled_x/scaled_y keep the scaled angle and radius domains. */
    bool projected;
    double theta_min; /* read-out wrap origin of the angle */
    double rho_max;   /* largest projected radius (pole tolerance) */
};

struct DvzController
{
    DvzScene* scene;
    DvzId id;
    DvzControllerType type;
    bool active;
    DvzPanzoom* panzoom;
    DvzArcball* arcball;
    DvzFly* fly;
    DvzTurntable* turntable;
};


struct DvzControllerLink
{
    DvzScene* scene;
    DvzController* source;
    DvzController* target;
    uint32_t components;
    DvzControllerLinkMode mode;
    bool active;
};


void _dvz_scene_controller_links_propagate(DvzScene* scene);

void _scene_panel_view_dirty(DvzPanel* panel);

void _scene_panel_view3d_dirty(DvzPanel* panel);



/*************************************************************************************************/
/*  Request frame subscriptions                                                                  */
/*************************************************************************************************/

struct DvzSceneRequestFrameSubscription
{
    DvzSceneRequestFrameCallback callback;
    void* user_data;
    bool active;
};



/*************************************************************************************************/
/*  Shared helpers                                                                               */
/*************************************************************************************************/


void _scene_panel_pixel_rect(
    const DvzPanel* panel, float* out_x, float* out_y, float* out_width, float* out_height);

void _scene_panel_inner_pixel_rect(
    const DvzPanel* panel, float* out_x, float* out_y, float* out_width, float* out_height);

void _scene_panel_plot_visual_rect(const DvzPanel* panel, float out[4]);

void _scene_panel_plot_pixel_rect(
    const DvzPanel* panel, float* out_x, float* out_y, float* out_width, float* out_height);

DvzPanelDesc _scene_panel_plot_desc(const DvzPanel* panel);

typedef struct DvzPanelFrameResolved
{
    DvzRect panel_px;
    DvzRect inner_px;
    DvzRect plot_px;
    float plot_view[4];
    float view_extent[4];
    float controller_extent[4];
    double source_data_x[2];
    double source_data_y[2];
    double visible_data_x[2];
    double visible_data_y[2];
    mat4 data_to_view;
    bool has_view2d;
    bool has_valid_source_x;
    bool has_valid_source_y;
    bool has_valid_visible_x;
    bool has_valid_visible_y;
} DvzPanelFrameResolved;

bool _scene_panel_frame_snapshot(const DvzPanel* panel, DvzPanelFrameResolved* out);

bool _scene_figure_resolve_layouts(DvzFigure* figure);
bool _scene_figure_resolve_panel_descs(DvzFigure* figure);
DvzPanelDesc _scene_figure_content_desc(const DvzFigure* figure, DvzPanelDesc desc);

void _scene_panel_set_axis_reserve(DvzPanel* panel, const DvzPanelReserve* reserve);

void _scene_panel_set_colorbar_reserve(DvzPanel* panel, const DvzPanelReserve* reserve);

void _scene_panel_set_title_reserve(DvzPanel* panel, const DvzPanelReserve* reserve);

void _scene_panel_refresh_title_reserve(DvzPanel* panel);

bool _scene_panel_title_style_valid(const DvzAnnotation* title, const DvzTextStyle* style);

void _scene_panel_title_anchor_offset(const DvzAnnotation* title, double* out_x, double* out_y);
bool _scene_panel_title_only(const DvzPanel* panel);
float _scene_panel_center_title_width(const DvzPanel* panel);
void _scene_panel_title_resolve_anchor(DvzAnnotation* title);

void _scene_panel_set_legend_reserve(DvzPanel* panel, const DvzPanelReserve* reserve);

void _scene_panel_refresh_axis_reserve(DvzPanel* panel);

void _scene_panel_measure_natural(DvzPanel* panel);

void _scene_panel_refresh_colorbar_reserve(DvzPanel* panel);

void _scene_panel_colorbar_overhang(DvzPanel* panel, DvzPanelReserve* out);

void _scene_panel_refresh_legend_reserve(DvzPanel* panel);

int _scene_item_state_sync(DvzScene* scene, const char* reason);



/*************************************************************************************************/
/*  Shared retained-object state                                                                 */
/*************************************************************************************************/

typedef struct DvzSceneFormatState DvzSceneFormatState;
typedef struct DvzSceneCard DvzSceneCard;
typedef struct DvzUnitLadderEntry DvzUnitLadderEntry;


typedef enum
{
    DVZ_SCENE_CARD_CONTENT_TEXT = 0,
    DVZ_SCENE_CARD_CONTENT_IMAGE,
} DvzSceneCardContent;


struct DvzSceneFormatState
{
    int32_t precision;
    bool scientific;
    bool trim_trailing_zeros;
    bool show_unit;
    char unit[32];
    char prefix[DVZ_SCENE_LABEL_SIZE];
    char suffix[DVZ_SCENE_LABEL_SIZE];
};


struct DvzUnitLadderEntry
{
    double factor;
    char label[32];
};


struct DvzUnitLadder
{
    DvzScene* scene;
    bool active;
    bool builtin;
    DvzUnitLadderBuiltin builtin_kind;
    char canonical_unit[32];
    uint32_t entry_count;
    DvzUnitLadderEntry entries[DVZ_SCENE_MAX_UNIT_LADDER_ENTRIES];
};


struct DvzUnits
{
    DvzScene* scene;
    bool active;
    double data_to_canonical;
    DvzUnitLadder* ladder;
    DvzUnitDisplayMode display_mode;
    char fixed_label[32];
};


struct DvzDateTimeFormat
{
    DvzScene* scene;
    bool active;
    bool builtin;
    DvzDateTimeBuiltin builtin_kind;
    char timezone[32];
    char rules[DVZ_TIME_INTERVAL_YEAR + 1][32];
};


struct DvzSceneCard
{
    DvzPanel* panel;
    DvzVisual* background_visual;
    DvzVisual* text_visual;
    DvzSceneCardContent content;
    char text[DVZ_SCENE_LABEL_SIZE];
    char realized_text[DVZ_SCENE_LABEL_SIZE];
    DvzOverlayCardPlacement placement;
    float anchor_px[2];
    float offset_px[2];
    float padding_px[2];
    float min_width_px;
    float height_px;
    float glyph_advance_px;
    float text_size_px;
    DvzTextRenderer text_renderer;
    uint32_t max_text_chars;
    DvzColor background_color;
    DvzColor text_color;
    float content_size_px[2];
    float realized_rect_px[4];
    uint32_t figure_width;
    uint32_t figure_height;
    bool dirty;
    bool visible;
};


typedef enum
{
    DVZ_TEXT_DIRTY_NONE = 0x00u,
    DVZ_TEXT_DIRTY_STRING = 0x01u,
    DVZ_TEXT_DIRTY_STYLE = 0x02u,
    DVZ_TEXT_DIRTY_PLACEMENT = 0x04u,
    DVZ_TEXT_DIRTY_LAYOUT = 0x08u,
    DVZ_TEXT_DIRTY_RENDER = 0x10u,
    DVZ_TEXT_DIRTY_ALL = 0x1fu,
} DvzTextDirtyFlag;


struct DvzTextShapedGlyph
{
    uint32_t glyph_id;
    uint32_t cluster;
    uint32_t font_index;
    float advance[2];
    float offset[2];
};


struct DvzTextLayoutMetrics
{
    float advance[2];
    float ink_bounds[4];
    float layout_bounds[4];
    float baseline;
    float ascender;
    float descender;
    float line_height;
};


struct DvzTextGlyphInstance
{
    double anchor[3];
    float offset[2];
    float size[2];
    float uv[4];
    float angle;
    uint8_t color[4];
    uint32_t text_index;
    uint32_t glyph_index;
};


struct DvzTextAtlas
{
    DvzTextAtlasSpec spec;
    DvzTextAtlasBackend backend;
    DvzTextAtlasEncoding encoding;
    DvzSampledField* field;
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
    DvzTextAtlasGlyph glyphs[DVZ_SCENE_TEXT_ATLAS_MAX_GLYPHS];
};


typedef enum
{
    DVZ_TEXT_BLOCK_STYLE_NONE = 0x00u,
    DVZ_TEXT_BLOCK_STYLE_BOLD = 0x01u,
    DVZ_TEXT_BLOCK_STYLE_ITALIC = 0x02u,
    DVZ_TEXT_BLOCK_STYLE_UNDERLINE = 0x04u,
} DvzTextBlockStyleFlag;


typedef enum
{
    DVZ_TEXT_BLOCK_FACE_REGULAR = 0,
    DVZ_TEXT_BLOCK_FACE_BOLD,
    DVZ_TEXT_BLOCK_FACE_ITALIC,
    DVZ_TEXT_BLOCK_FACE_BOLD_ITALIC,
    DVZ_TEXT_BLOCK_FACE_COUNT,
} DvzTextBlockFaceSlot;


struct DvzTextBlockRun
{
    uint32_t source_start;
    uint32_t source_end;
    uint32_t text_start;
    uint32_t text_end;
    uint32_t style_flags;
    bool has_color;
    DvzColor color;
};


struct DvzTextBlockLayout
{
    DvzScene* scene;
    DvzFont* font;
    DvzFont* bold_font;
    DvzFont* italic_font;
    DvzFont* bold_italic_font;
    float font_size_px;
    float max_width_px;
    float char_width_px;
    float line_height_px;
    float padding_px[2];
};


struct DvzTextBlockRasterDesc
{
    DvzScene* scene;
    DvzFont* font;
    DvzColor text_color;
    DvzColor background_color;
    float font_size_px;
    float scale;
};


struct DvzTextBlockImageDesc
{
    vec3 position;
    vec2 extent;
    vec3 position_px;
    vec2 extent_px;
    vec2 anchor;
    bool pixel_space;
    int32_t z_layer;
    DvzControllerMode controller_mode;
};


struct DvzTextBlock
{
    char source[DVZ_SCENE_TEXT_BLOCK_SOURCE_SIZE];
    char text[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    char diagnostic[DVZ_SCENE_LABEL_SIZE];
    uint32_t source_size;
    uint32_t text_size;
    uint32_t run_count;
    DvzTextBlockRun runs[DVZ_SCENE_TEXT_BLOCK_MAX_RUNS];
    DvzTextBlockLayout layout;
    DvzTextLayoutMetrics metrics;
    uint32_t layout_x[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    uint32_t layout_y[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    uint32_t layout_text_start[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    uint32_t layout_text_end[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    uint32_t layout_codepoint[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    uint32_t layout_glyph_index[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    uint32_t layout_style_flags[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    uint32_t layout_face_slot[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    float layout_pos_x[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    float layout_baseline_y[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    float layout_advance[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    DvzColor layout_color[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    bool layout_visible[DVZ_SCENE_TEXT_BLOCK_TEXT_SIZE];
    DvzFont* layout_fonts[DVZ_TEXT_BLOCK_FACE_COUNT];
    uint32_t layout_glyph_count;
    uint32_t layout_line_count;
    uint32_t missing_style_flags;
    uint8_t* rgba;
    uint64_t rgba_size;
    uint32_t raster_width;
    uint32_t raster_height;
    float raster_scale;
    uint64_t raster_version;
    DvzVisual* image_visual;
    DvzSampledField* image_field;
    uint32_t image_width;
    uint32_t image_height;
    uint64_t image_raster_version;
    DvzTextBlockImageDesc image_desc;
    bool image_desc_valid;
    bool image_attached;
    bool valid;
};



/*************************************************************************************************/
/*  Animation                                                                                    */
/*************************************************************************************************/

typedef enum
{
    DVZ_ANIMATION_NONE = 0,
    DVZ_ANIMATION_TIMER,
    DVZ_ANIMATION_PHASE,
    DVZ_ANIMATION_TRACK,
    DVZ_ANIMATION_VISUAL_TRANSFORM,
    DVZ_ANIMATION_CAMERA_MOTION,
} DvzAnimationType;



typedef struct DvzSceneClock DvzSceneClock;

struct DvzSceneClock
{
    DvzSceneClockMode mode;
    double t;
    double dt;
    double fps;
    uint64_t last_wall_time_ns;
    bool initialized;
};



struct DvzAnimation
{
    DvzScene* scene;
    DvzAnimationType type;
    bool active;
    double t_start;
    double local_t;
    float speed;
    DvzTimerMode timer_mode;
    double period_s;
    double next_fire_t;
    uint64_t timer_tick;
    uint32_t max_catch_up;
    DvzAnimTimerCallback timer_callback;
    DvzAnimPhaseCallback phase_callback;
    void* user_data;
    float phase_value;
    float phase_speed;
    float phase_wrap_min;
    float phase_wrap_max;
    const DvzTrack* track;
    DvzTrackApplyCallback track_callback;
    DvzVisual* visual;
    DvzCamera* camera;
    DvzTransformMotionDesc transform_motion;
    DvzCameraMotionDesc camera_motion;
    DvzController* interaction_controller;
    DvzAnimInteractionPolicy interaction_policy;
    double interaction_idle_s;
    double last_interaction_t;
};



/*************************************************************************************************/
void _scene_panel_sync_camera_viewport(const DvzPanel* panel);
void _scene_panel_apply_mvp(const DvzPanel* panel, DvzMVP* out);
bool _scene_panel_data_model(const DvzPanel* panel, mat4 out);
bool _scene_panel_has_active_data_box3d(const DvzPanel* panel);
void _scene_data_box3d_to_world(const DvzPanelDataBox3D* box, const double in[3], double out[3]);
void _scene_data_box3d_matrix(const DvzPanelDataBox3D* box, double out[4][4]);
void _scene_panel_axes3d_release(DvzPanel* panel);
void _scene_panel_polar_axes_release(DvzPanel* panel);
bool _scene_panel_attachment_mvp(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    const DvzMVP* apply_mvp, DvzMVP* out);
bool _scene_panel_view2d_resolve(const DvzPanel* panel, DvzPanelView2DResolved* out);
bool _scene_panel_view2d_resolve_at(
    const DvzPanel* panel, uint32_t x_index, uint32_t y_index, DvzPanelView2DResolved* out);
bool _scene_panel_data_model_at(
    const DvzPanel* panel, uint32_t x_index, uint32_t y_index, mat4 out);
bool _scene_axis_view2d_resolve(const DvzAxis* axis, DvzPanelView2DResolved* out);
bool _scene_axis_data_model(const DvzAxis* axis, mat4 out);
bool _scene_panel_domain_exists(const DvzPanel* panel, DvzDim dim, uint32_t index);
DvzAxis* _scene_panel_twin_axis(const DvzPanel* panel, DvzDim dim);
void _scene_panel_extra_axes_release(DvzPanel* panel);
bool _scene_panel_refuse_projection(const DvzPanel* panel, const char* what);
bool _panel_domain_settable(DvzPanel* panel, DvzDim dim, double min, double max);
bool _scene_panel_domains_to_position(
    DvzPanel* panel, uint32_t x_index, uint32_t y_index, const double data[2],
    DvzPanelCoordSpace to, double out[2]);
uint32_t _scene_panel_axis_list(DvzPanel* panel, DvzAxis** out);
bool _scene_panel_source_domains(
    const DvzPanel* panel, DvzDataDomain* out_x, DvzDataDomain* out_y);
bool _scene_panel_attach_viewport_to_data(
    DvzPanel* panel, const DvzPanelAttach* attach, const double viewport[4],
    const double figure_px[2], double out_data[2]);
bool _scene_panel_panzoom_active(const DvzPanel* panel);
bool _scene_panel_panzoom_extent(const DvzPanel* panel, float out[4]);
bool _scene_panel_has_mixed_geometry(const DvzPanel* panel);
void _scene_panel_panzoom_zoom(const DvzPanel* panel, double out[2]);
void _scene_panel_pixel_size(const DvzPanel* panel, float* out_width, float* out_height);
bool _panel_padding_valid(const DvzPanel* panel, const DvzPanelReserve* padding);
DvzPanelReserve _scene_panel_scaled_reserve(const DvzPanel* panel, const DvzPanelReserve* reserve);
bool _panel_reserve_valid(const DvzPanel* panel, const DvzPanelReserve* reserve);
float _scene_scale_or_one(float scale);
void _scene_figure_mark_screen_space_dirty(DvzFigure* figure);
void _panel_mark_layout_changed(DvzPanel* panel);
bool _panel_desc_valid(DvzPanelDesc desc);
bool _scene_panel_set_desc_internal(DvzPanel* panel, DvzPanelDesc desc);
bool _scene_grid_detach_panel(DvzGrid* grid, DvzPanel* panel);
void _scene_panel_reserve_max(DvzPanelReserve* reserve, const DvzPanelReserve* lower);
void _scene_panel_set_align_reserve(DvzPanel* panel, const DvzPanelReserve* reserve);
bool _scene_panel_apply_plot_aspect(const DvzPanel* panel, DvzPanelReserve* reserve);
bool _scene_panel_aspect_shrinks(const DvzPanel* panel);
bool _scene_grid_is_aligned(const DvzGrid* grid);
bool _scene_grid_reserve_fits(
    const DvzPanel* panel, float title_px, const DvzPanelReserve* minimum);
bool _scene_panel_is_aligned(const DvzPanel* panel);
void _scene_grid_align_begin(DvzGrid* grid);
void _scene_grid_align_release(DvzPanel* panel);
void _scene_grid_align_domain_edited(DvzPanel* panel);
void _scene_grid_align_solve(DvzGrid* grid, bool allow_shrink, bool grow_only);
bool _scene_grid_align_moving(DvzGrid* grid);
bool _scene_grid_align_check(DvzGrid* grid);
bool _scene_grid_apply_aligned(DvzGrid* grid, uint32_t content_width, uint32_t content_height);
void _scene_figure_content_size(
    const DvzFigure* figure, uint32_t* out_width, uint32_t* out_height);
void _scene_controller_destroy(DvzController* controller);
bool _scene_panel_sync_fly_pivot_marker(DvzPanel* panel);
bool _scene_panel_refresh_border(DvzPanel* panel);
void _scene_bars_reset(DvzBars* bars);
void _scene_band_reset(DvzBand* band);

bool _dvz_figure_fly_update(DvzFigure* figure, double dt);



/*************************************************************************************************/
/*  Scale / colormap / colorbar                                                                  */
/*************************************************************************************************/

typedef struct DvzScaleCategoryState
{
    DvzCategoryId category_id;
    uint32_t order;
    bool has_label;
    char label[DVZ_SCENE_LABEL_SIZE];
    DvzColor color;
    uint32_t flags;
} DvzScaleCategoryState;


struct DvzScale
{
    DvzScene* scene;
    DvzId id;
    DvzScaleKind kind;
    char label[DVZ_SCENE_LABEL_SIZE];
    char unit[32];
    DvzSceneFormatState format;
    double domain_min;
    double domain_max;
    double view_min;
    double view_max;
    bool has_domain;
    bool has_view_range;
    DvzColormap* colormap;
    uint32_t category_count;
    uint32_t category_capacity;
    DvzScaleCategoryState* categories;
};


struct DvzColormap
{
    DvzScene* scene;
    DvzId id;
    DvzColormapKind kind;
    DvzBuiltinColormap builtin;
    double center;
    bool has_center;
    char label[DVZ_SCENE_LABEL_SIZE];
    uint32_t stop_count;
    DvzColormapStop stops[DVZ_SCENE_MAX_COLOR_STOPS];
    uint32_t lut_count;
    DvzColor* lut;
};


typedef struct DvzColorbarRow
{
    double edge;
    DvzColor color;
} DvzColorbarRow;


struct DvzColorbar
{
    DvzColorbarRow* rows;
    uint32_t row_count;
    bool plan_stale;
    bool inverted;
    bool rectangular;
    double low_fraction;
    double high_fraction;
    double length_fraction;
    double anchor_fraction;
    double min_length_px;
    DvzRect body_rect_px;
    float minor_tick_length_px;
    float minor_tick_width_px;
    float minor_tick_label_size_px;
    bool tick_is_minor[DVZ_SCENE_MAX_COLORBAR_TICKS];
    DvzColor low_color;
    DvzColor high_color;
    double tick_positions[DVZ_SCENE_MAX_COLORBAR_TICKS];
    uint8_t tick_markup[DVZ_SCENE_MAX_COLORBAR_TICKS];
    uint32_t minor_count;
    double minor_positions[256];
    DvzScene* scene;
    DvzId id;
    DvzPanel* panel;
    DvzScale* scale;
    DvzColorbarPlacementMode placement_mode;
    DvzColorbarOrientation orientation;
    DvzSceneAnchor anchor;
    char title[DVZ_SCENE_LABEL_SIZE];
    uint32_t flags;
    bool has_format;
    DvzSceneFormatState format;
    DvzPanelReserve auto_reserve;
    float reserve_px;
    float ramp_width_px;
    float edge_offset_px;
    float plot_gap_px;
    float tick_length_px;
    float label_gap_px;
    DvzTextRenderer text_renderer;
    DvzPlacement placement;
    bool dirty;
    uint64_t version;
    float realized_panel_width;
    float realized_panel_height;
    DvzVisual* ramp_visual;
    DvzVisual* tick_visual;
    DvzVisual* text_visual;
    uint32_t tick_count;
    bool explicit_ticks_enabled;
    bool explicit_tick_labels_set;
    uint32_t explicit_tick_count;
    double explicit_ticks[DVZ_SCENE_MAX_COLORBAR_TICKS];
    char explicit_tick_labels[DVZ_SCENE_MAX_COLORBAR_TICKS][DVZ_SCENE_LABEL_SIZE];
    double ticks[DVZ_SCENE_MAX_COLORBAR_TICKS];
    uint32_t text_count;
    char text_labels[DVZ_SCENE_MAX_COLORBAR_TEXTS][DVZ_SCENE_LABEL_SIZE];
    float text_positions[DVZ_SCENE_MAX_COLORBAR_TEXTS][3];
    float text_anchors[DVZ_SCENE_MAX_COLORBAR_TEXTS][2];
    float text_sizes[DVZ_SCENE_MAX_COLORBAR_TEXTS];
    uint8_t text_colors[DVZ_SCENE_MAX_COLORBAR_TEXTS][4];
    float text_angles[DVZ_SCENE_MAX_COLORBAR_TEXTS];
    uint8_t text_markup[DVZ_SCENE_MAX_COLORBAR_TEXTS];
    // DvzTextMarkup of the title, independent of plan tick labels.
    uint32_t title_markup;
    DvzGuideLabelPosition title_position;
    DvzColorbarTitleDirection title_direction;
};


struct DvzLegend
{
    DvzScene* scene;
    DvzId id;
    DvzPanel* panel;
    DvzScale* scale;
    DvzLegendPlacementMode placement_mode;
    DvzSceneAnchor anchor;
    char title[DVZ_SCENE_LABEL_SIZE];
    uint32_t flags;
    DvzPanelReserve auto_reserve;
    float reserve_px;
    float edge_offset_px;
    float plot_gap_px;
    float entry_gap_px;
    float mark_size_px;
    float mark_label_gap_px;
    DvzTextRenderer text_renderer;
    DvzPlacement placement;
    bool dirty;
    uint64_t version;
    float realized_panel_width;
    float realized_panel_height;
    DvzVisual* mark_visual;
    DvzVisual* text_visual;
    DvzCategoryId highlighted_ids[DVZ_SCENE_MAX_SCALE_CATEGORIES];
    uint32_t highlight_count;
    uint32_t entry_count;
    uint32_t text_count;
    char text_labels[DVZ_SCENE_MAX_LEGEND_TEXTS][DVZ_SCENE_LABEL_SIZE];
    float text_positions[DVZ_SCENE_MAX_LEGEND_TEXTS][3];
    float text_anchors[DVZ_SCENE_MAX_LEGEND_TEXTS][2];
    float text_sizes[DVZ_SCENE_MAX_LEGEND_TEXTS];
    uint8_t text_colors[DVZ_SCENE_MAX_LEGEND_TEXTS][4];
    float text_angles[DVZ_SCENE_MAX_LEGEND_TEXTS];
    uint8_t text_markup[DVZ_SCENE_MAX_LEGEND_TEXTS];
    // DvzTextMarkup of the title and of the entries set by dvz_legend_set_entry_markup().
    uint32_t title_markup;
    uint32_t entry_markup_count;
    DvzCategoryId entry_markup_ids[DVZ_SCENE_MAX_SCALE_CATEGORIES];
    uint8_t entry_markup[DVZ_SCENE_MAX_SCALE_CATEGORIES];
    // Measured content size when the title or an entry is a formula (0 otherwise): width of the
    // widest formula row (marker, gap, label) and height of all rows. Reserves grow to fit them.
    float formula_content_width_px;
    float formula_content_height_px;
};



/*************************************************************************************************/
/*  Interaction / selection / readout                                                           */
/*************************************************************************************************/

struct DvzLinkChannel
{
    DvzScene* scene;
    uint32_t id;
    char name[DVZ_SCENE_LABEL_SIZE];
};


struct DvzSelection
{
    DvzScene* scene;
    DvzSelectionDesc desc;
    DvzSelectionVisualStyle visual_style;
    DvzPanel* card_panel;
    bool card_enabled;
    DvzQueryResult card_query;
    DvzSceneCard card;
    uint32_t item_count;
    DvzSelectionItem items[DVZ_SCENE_MAX_SELECTION_ITEMS];
};


struct DvzHover
{
    DvzScene* scene;
    DvzHoverDesc desc;
    DvzItemStateVisualStyle visual_style;
    bool has_item;
    DvzSelectionItem item;
};


/* Freshness snapshot of the scene state that one query result depends on. */
typedef struct DvzSceneQueryStamp
{
    uint64_t content;  /* panel query-content fingerprint mixed with the scene content generation */
    uint64_t view;     /* panel view, camera and layout fingerprint */
    uint64_t identity; /* scene identity generation (link keys, channels, visual destruction) */
    bool valid;
} DvzSceneQueryStamp;


struct DvzItemInteraction
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzItemInteractionDesc desc;
    DvzHover* hover;
    DvzSelection* selection;
    bool owns_hover;
    bool owns_selection;
    uint32_t hover_buttons;
    bool hover_dragging;
    bool hover_suspended;
    bool hover_pointer_valid;
    bool hover_needs_refresh;
    double hover_figure_position[2];
    uint64_t hover_query_input_revision;
    bool active;
    double pointer_pos[2];          /* last panel-local pointer position */
    DvzSceneQueryStamp hover_stamp; /* freshness of the last applied hover result */
};


struct DvzInteractionPolicy
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzSelection* selection;
    DvzLinkChannel* link_channel;
    DvzQueryHitPolicy query_hit_policy;
    bool auto_pin_readout;
};


struct DvzPinnedReadout
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzQueryResult query;
    bool has_format;
    DvzSceneFormatState format;
    char text[DVZ_SCENE_LABEL_SIZE];
    DvzSceneCard card;
};


struct DvzOrientationGizmo
{
    DvzScene* scene;
    DvzPanel* source_panel;
    DvzPanel* panel;
    DvzVisual* axes_visual;
    DvzVisual* rings_visual;
    vec3* axes_positions;
    vec3* axes_normals;
    DvzColor* axes_colors;
    vec3* ring_positions;
    DvzColor* ring_colors;
    float* ring_widths;
    DvzOrientationGizmoDesc desc;
    bool active;
    bool visible;
    uint64_t version;
};


struct DvzReferenceGrid
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzVisual* visual;
    DvzReferenceGridDesc desc;
    uint32_t line_count;
    bool active;
    bool visible;
    uint64_t version;
};


struct DvzOverlay
{
    DvzScene* scene;
    DvzPanel* panel;
    uint32_t flags;
    bool active;
};


struct DvzOverlayCard
{
    DvzScene* scene;
    DvzOverlay* overlay;
    DvzPanel* panel;
    DvzSceneCard card;
    DvzTextBlock rich_block;
    DvzTextBlockLayout rich_layout;
    DvzTextBlockRasterDesc rich_raster;
    uint32_t flags;
    bool rich_enabled;
    bool rich_dirty;
    bool active;
};


typedef enum
{
    DVZ_FONT_SOURCE_NONE = 0,
    DVZ_FONT_SOURCE_SOURCE_SANS_3_REGULAR,
    DVZ_FONT_SOURCE_SOURCE_SANS_3_BOLD,
    DVZ_FONT_SOURCE_SOURCE_SANS_3_ITALIC,
    DVZ_FONT_SOURCE_SOURCE_SANS_3_BOLD_ITALIC,
    DVZ_FONT_SOURCE_SOURCE_CODE_PRO_REGULAR,
    DVZ_FONT_SOURCE_NOTO_SANS_MATH_REGULAR,
    DVZ_FONT_SOURCE_CUSTOM_FILE,
} DvzFontSourceId;


typedef struct DvzTextAtlasCacheEntry DvzTextAtlasCacheEntry;

struct DvzTextAtlasCacheEntry
{
    DvzTextAtlasSpec request_spec;
    DvzTextAtlas* atlas;
    bool active;
    uint64_t reported_generation; /* last realization a player reported as a backend adaptation */
};


/* Plain-text line metrics of one font for one atlas backend and em size, in em (see
 * _scene_text_atlas_line_metrics_em). */
#define DVZ_SCENE_FONT_LINE_METRICS_CACHE 8
typedef struct DvzFontLineMetrics DvzFontLineMetrics;
struct DvzFontLineMetrics
{
    DvzTextAtlasBackend backend;
    float em_px;
    float ascent;
    float descent;
};


struct DvzFont
{
    DvzScene* scene;
    char path[512];
    char family[DVZ_SCENE_LABEL_SIZE];
    char style[DVZ_SCENE_LABEL_SIZE];
    uint32_t face_index;
    uint32_t flags;
    DvzFontSourceId source_id;
    uint64_t version;
    void* ttf_bytes;
    uint64_t ttf_size;
    DvzTextAtlasCacheEntry atlas_entries[DVZ_SCENE_MAX_TEXT_ATLASES_PER_FONT];
    uint32_t atlas_count;
    DvzFontLineMetrics line_metrics[DVZ_SCENE_FONT_LINE_METRICS_CACHE];
    uint32_t line_metrics_count;
};


/* Unclipped DATA text cache key: figure pixels of DATA (1, 1) and (10, 10), valid on every
 * axis scale, plus the two 32-bit halves of the panel scale signature. */
#define DVZ_TEXT_DATA_PROBE_COUNT 6

struct DvzText
{
    DvzScene* scene;
    DvzId id;
    DvzPanel* panel;
    const char* legacy_string;
    uint32_t item_count;
    char** strings;
    double (*positions)[3];
    float (*offsets)[2];
    float (*anchors)[2];
    float* sizes_px;
    DvzColor* colors;
    float* angles;
    DvzTextStyle style;
    DvzTextPlacement placement;
    DvzTextLayout layout;
    // Internal line advance as a multiple of the font size for single-string text; 0 keeps the
    // layout-driven advance.
    float line_spacing_em;
    // Panel titles anchor the full font line box, including descent, like mixed math titles.
    bool font_line_box;
    uint32_t flags;
    uint32_t dirty_flags;
    uint64_t version;
    DvzTextLayoutMetrics metrics;
    DvzVisual* visual;
    uint64_t visual_version;
    uint64_t visual_atlas_generation;
    DvzRect visual_panel_rect;
    DvzRect visual_plot_rect;
    double visual_data_probe[DVZ_TEXT_DATA_PROBE_COUNT];
    bool visual_data_probe_set;
    bool visual_panel_rect_set;
    // Screen scale (device x user) the retained glyphs were realized at.
    float visual_screen_scale;
};


typedef struct DvzSymbolSource
{
    bool active;
    DvzSymbolSourceKind kind;
    char name[DVZ_SCENE_LABEL_SIZE];
    uint32_t width;
    uint32_t height;
    uint32_t channels;
    uint32_t row_stride;
    float distance_range_px;
    uint64_t byte_size;
    uint8_t* data;
    uint32_t atlas_x;
    uint32_t atlas_y;
    float atlas_uv[4];
} DvzSymbolSource;


typedef struct DvzSymbolAtlasPage
{
    bool active;
    bool dirty;
    DvzSymbolSourceKind kind;
    uint32_t width;
    uint32_t height;
    uint32_t channels;
    uint32_t row_stride;
    uint64_t byte_size;
    uint8_t* data;
} DvzSymbolAtlasPage;


struct DvzSymbolSet
{
    DvzScene* scene;
    uint32_t flags;
    bool active;
    uint32_t builtin_count;
    bool builtins[DVZ_MARKER_SHAPE_THIN_DIAMOND + 1];
    uint32_t source_count;
    DvzSymbolSource sources[DVZ_SCENE_MAX_SYMBOLS_PER_SET];
    DvzSymbolAtlasPage atlas_pages[DVZ_SYMBOL_SOURCE_MSDF + 1];
};


typedef struct DvzScaleBarRealization DvzScaleBarRealization;

struct DvzScaleBarRealization
{
    bool valid;
    bool horizontal;
    double units_per_px;
    double length_units;
    float length_px;
    float screen_scale;
    vec3 starts[3];
    vec3 ends[3];
    DvzColor line_colors[3];
    float line_width[3];
    char label[DVZ_SCENE_LABEL_SIZE];
    float label_position[3];
    float label_anchor[2];
    float label_size;
    DvzColor label_color;
    float label_angle;
    DvzTextRenderer renderer;
    DvzFont* label_font;
};


struct DvzAnnotation
{
    DvzScene* scene;
    DvzId id;
    DvzPanel* panel;
    DvzAnnotationKind kind;
    char text[DVZ_SCENE_LABEL_SIZE];
    DvzTextStyle style;
    DvzTextPlacement placement;
    uint32_t flags;
    bool has_format;
    DvzSceneFormatState format;
    uint32_t dirty_flags;
    uint64_t version;
    DvzTextLayoutMetrics metrics;
    DvzVisual* visual;
    uint64_t visual_version;
    uint64_t visual_atlas_generation;
    DvzRect visual_panel_rect;
    DvzRect visual_plot_rect;
    double visual_data_probe[DVZ_TEXT_DATA_PROBE_COUNT];
    bool visual_data_probe_set;
    bool visual_panel_rect_set;
    // Screen scale (device x user) the retained glyphs were realized at.
    float visual_screen_scale;
    float title_reserve_px;
    float title_gap_px;
    bool title_visible;
    uint32_t title_slot;
    DvzScaleBarDesc scalebar;
    DvzUnits* scalebar_units_format;
    DvzVisual* scalebar_visual;
    double scalebar_units;
    float scalebar_px;
    DvzScaleBarRealization scalebar_realization;
};


struct DvzGuideLine
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzGuideLineDesc desc;
    float realized_extent[2];
    bool active;
    bool dirty;
    uint64_t version;
    DvzVisual* line_visual;
    DvzAnnotation* label;
};


struct DvzGuideSpan
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzGuideSpanDesc desc;
    float realized_extent[2];
    bool active;
    bool dirty;
    uint64_t version;
    DvzVisual* fill_visual;
    DvzVisual* outline_visual;
    DvzAnnotation* label;
};


struct DvzBars
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzBarsDesc desc;
    bool active;
    bool dirty;
    uint64_t version;
    double* starts;
    double* ends;
    double* values;
    uint32_t count;
    DvzVisual* fill_visual;
    DvzVisual* outline_visual;
};


struct DvzBand
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzBandDesc desc;
    bool active;
    bool dirty;
    uint64_t version;
    double* x;
    double* lower;
    double* upper;
    uint32_t count;
    double* center_x;
    double* center_y;
    uint32_t center_count;
    bool has_center;
    DvzVisual* fill_visual;
    DvzVisual* line_visual;
    DvzVisual* bounds_visual;
};


typedef struct DvzPendingQueryRequest DvzPendingQueryRequest;
typedef struct DvzQueuedQueryResult DvzQueuedQueryResult;
typedef struct DvzRequestFreshnessScope DvzRequestFreshnessScope;
typedef struct DvzSceneQueryScratch DvzSceneQueryScratch;
typedef struct DvzSceneRequestExecutor DvzSceneRequestExecutor;
typedef struct DvzSceneQueryTiming DvzSceneQueryTiming;

struct DvzSceneQueryTiming
{
    uint64_t build_ns;
    uint64_t emit_ns;
    uint64_t semantic_validation_ns;
    uint64_t backend_ns;
    uint64_t semantic_commit_ns;
    uint64_t download_ns;
    uint64_t decode_ns;
    uint64_t readout_ns;
    uint64_t derived_vertex_count;
    uint64_t static_upload_bytes;
    uint64_t retained_resource_bytes;
    uint64_t submitted_count;
    uint64_t completed_count;
    uint64_t failed_count;
    uint64_t superseded_count;
    uint64_t coalesced_count;
    uint64_t static_upload_count;
};

struct DvzPendingQueryRequest
{
    DvzPanel* panel;
    double x;
    double y;
    uint64_t freshness_serial;
    DvzQueryRequest request;
    DvzItemInteraction* item_interaction;
    uint32_t item_interaction_kind;
    bool navigation_depth;
    DvzScene* navigation_scene; /* borrowed parent owning this pending request */
    DvzId navigation_controller_id;
    uint64_t navigation_pan_epoch;
    uint64_t navigation_query_input_revision;
    DvzMVP navigation_mvp;
    vec4 navigation_panel_rect;
};


struct DvzQueuedQueryResult
{
    DvzPanel* panel;
    uint64_t query_input_revision;
    uint64_t freshness_serial;
    DvzSceneQueryStamp stamp;
    DvzQueryResult result;
};


struct DvzRequestFreshnessScope
{
    DvzPanel* panel;
    uint64_t request_id;
    uint64_t freshness_serial;
    uint64_t touched_serial;
    uint32_t hold_count; /* taken requests whose result is still outstanding */
};


// Retain the first few native identity slots. Additional slots always upload.
#define DVZ_QUERY_GEOMETRY_SLOTS 8
typedef struct DvzQueryGeometrySlot
{
    DvzId visual_id;
    uint32_t vertex_count;
    uint32_t index_count;
    DvzSceneTargetKind target;
    uint32_t token_base;
    bool blocker;
    uint64_t token_count;
    uint64_t versions[DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT];
} DvzQueryGeometrySlot;


struct DvzSceneRequestExecutor
{
    DvzQueryGeometrySlot geometry_slots[DVZ_QUERY_GEOMETRY_SLOTS];
    DvzDrp2Runtime* runtime;
    DvzFramePlanEmitter* emitter;
    DvzDrp2RuntimeConfig runtime_cfg;
    DvzSceneVisualFamily query_static_cache_family;
    DvzVisual* query_static_cache_visual;
    uint64_t query_static_cache_keys[DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT];
    uint32_t query_static_cache_key_count;
    bool active_query_composed;
    DvzSceneVisualFamily active_query_family;
    DvzSceneTargetKind active_query_target;
    DvzQueryProfile active_query_profile;
    uint32_t runtime_create_count;
    uint32_t emitter_create_count;
    uint32_t query_static_cache_upload_count;
    bool timing_enabled;
    uint64_t pending_superseded_count;
    DvzSceneQueryTiming last_timing;
};



/*************************************************************************************************/
/*  Sampled fields                                                                               */
/*************************************************************************************************/

struct DvzSampledField
{
    DvzScene* scene;
    DvzId id;
    DvzSampledFieldDesc desc;
    DvzFieldGeometry geometry;
    void* data;
    uint64_t data_size;
    void* upload;
    uint64_t upload_size;
    DvzSceneBuffer* buffer;
    bool dirty;
    bool dirty_full;
    DvzFieldRegion dirty_region;
};


struct DvzItemStateBuffer
{
    DvzScene* scene;
    DvzSceneBuffer* words;
    DvzSceneBuffer* style;
    uint32_t slot_count;
    uint64_t* slot_revisions;
};


struct DvzSceneBuffer
{
    DvzScene* scene;
    DvzId id;
    DvzSceneBufferDesc desc;
    void* data;
    uint64_t capacity;
    uint64_t content_revision;
    uint64_t extent_revision;
    uint64_t lifecycle_revision;
    bool dirty;
    DvzItemStateBuffer* item_state_bank;
};


typedef struct DvzSceneBufferRetirement
{
    DvzId id;
    uint64_t lifecycle_revision;
} DvzSceneBufferRetirement;


typedef struct DvzSceneComputeBinding
{
    bool active;
    uint32_t binding;
    DvzSceneBuffer* buffer;
    DvzSceneComputeAccess access;
    uint64_t byte_offset;
    uint64_t byte_size;
} DvzSceneComputeBinding;


struct DvzSceneCompute
{
    DvzScene* scene;
    DvzSceneComputeDesc desc;
    char label[DVZ_SCENE_LABEL_SIZE];
    uint32_t dispatch[3];
    uint32_t binding_count;
    DvzSceneComputeBinding bindings[DVZ_SCENE_MAX_NODE_RESOURCES];
};


typedef struct DvzSceneMaterialParams DvzSceneMaterialParams;

struct DvzSceneMaterialParams
{
    float params[4];
    // Model, opacity, effective-alpha cutoff, and DvzAlphaMode; shared shader ABI.
    float model[4];
    float base_color_factor[4];
    float standard_params[4];
    float emissive_rim[4];
    float limb_params[4];
    float depth_cue[4];
    float depth_cue_color[4];
    float depth_cue_extra[4];
    // Path dash: count, period, offset, cap; then 16 entries. Period/offset/entries are
    // physical pixels after upload lowering. See stroke/dash.c.
    float path_dash[5][4];
    // Per-visual diameter multiplier; dimensionless, independent of style/MVP.
    float point_size_scale[4];
};


typedef struct DvzSceneItemStateStyleParams DvzSceneItemStateStyleParams;

struct DvzSceneItemStateStyleParams
{
    float selected[4];
    float selected_tint[4];
    float unselected[4];
    float unselected_tint[4];
    float hovered[4];
    float hovered_tint[4];
};


typedef enum
{
    DVZ_MATERIAL_KIND_UNLIT = 0,
    DVZ_MATERIAL_KIND_LIT,
    DVZ_MATERIAL_KIND_SCIENTIFIC,
    DVZ_MATERIAL_KIND_VOLUME,
} DvzMaterialKind;


typedef struct DvzSceneMaterialState DvzSceneMaterialState;

struct DvzSceneMaterialState
{
    DvzMaterialKind kind;
    DvzMaterialModel model;
    DvzAlphaMode alpha_mode;
    float opacity;
    float alpha_cutoff;
    float base_color_factor[4];
    float ambient;
    float diffuse;
    float specular;
    float shininess;
    float roughness;
    float standard_specular;
    float metallic;
    float emissive[3];
    float rim_strength;
    float limb_falloff;
    float limb_sun_bias;
    float limb_terminator_width;
    float limb_night_factor;
    bool depth_cue_enabled;
    DvzDepthCueMode depth_cue_mode;
    DvzDepthCueMetric depth_cue_metric;
    DvzDepthCueFalloff depth_cue_falloff;
    float depth_cue_near;
    float depth_cue_far;
    float depth_cue_strength;
    float depth_cue_density;
    float depth_cue_background[4];
    bool scalar_modulation_enabled;
    char scalar_slot[32];
    float scalar_scale;
    float scalar_bias;
    DvzPointStyleDesc point_style;
    bool point_style_enabled;
    uint64_t version;
};


typedef struct DvzStrokeQuadGpuCache DvzStrokeQuadGpuCache;

/* Payloads of one storage-pulled stroke-quad bundle, in upload order. */
typedef enum
{
    DVZ_STROKE_PULL_PAYLOAD_POSITION_START = 0,
    DVZ_STROKE_PULL_PAYLOAD_POSITION_END,
    DVZ_STROKE_PULL_PAYLOAD_COLOR,
    DVZ_STROKE_PULL_PAYLOAD_LINE_WIDTH,
    DVZ_STROKE_PULL_PAYLOAD_INDEX,
    DVZ_STROKE_PULL_PAYLOAD_COUNT,
} DvzStrokePullPayload;

struct DvzStrokeQuadGpuCache
{
    /* One row per logical item, read by the vertex stage from storage windows. */
    float* position_start;
    float* position_end;
    DvzColor* color;
    float* line_width;
    /* Window-local quad indices shared by every window: 6 * min(items, window_items). */
    uint32_t* indices;
    uint64_t item_count;     /* logical items N */
    uint64_t vertex_count;   /* rows per payload, equal to item_count */
    uint64_t index_count;    /* indices of the window-local index payload */
    uint64_t item_capacity;  /* rows allocated per row array (bucketed) */
    uint64_t index_capacity; /* indices allocated */
    uint64_t window_items;   /* items per storage window the index payload was built for */
    bool dirty;              /* every CPU payload must be rebuilt; keeps the visual pending */
    bool stale_rows;         /* rows missed skipped source changes; rebuild without pending */
    /*
     * The last update found the retained attributes unusable and the visual was skipped. Upload
     * state that only a usable source can resolve (uncommitted payloads, a foreign resource
     * generation) then stops making the visual pending; an attribute edit or a dirty cache
     * retries. Allocation failures never set it.
     */
    bool invalid_skip;
    /*
     * GPU upload of each payload, tracked apart from CPU validity: a rebuild gives the payload a
     * new content serial, an attempt that appended every pending payload stages them, and only a
     * successful emission of that attempt commits them.
     */
    uint64_t next_serial;
    uint64_t content_serial[DVZ_STROKE_PULL_PAYLOAD_COUNT];
    uint64_t staged_serial[DVZ_STROKE_PULL_PAYLOAD_COUNT];
    uint64_t committed_serial[DVZ_STROKE_PULL_PAYLOAD_COUNT];
    uint64_t staged_attempt; /* scene emission attempt that staged them, 0 when none */
    /*
     * Vector resource generation recorded by this bundle's last commit. A different current
     * generation means the curved-vector path bundle, which shares the resource labels, committed
     * since: every row is rebuilt and every payload uploads again.
     */
    uint64_t resident_generation;
};


typedef DvzStrokeQuadGpuCache DvzSegmentGpuCache;


typedef struct DvzSegmentState DvzSegmentState;

struct DvzSegmentState
{
    DvzSegmentCap start_cap;
    DvzSegmentCap end_cap;
    DvzSegmentGpuCache gpu;
};


typedef struct DvzPathStrokeGpuCache DvzPathStrokeGpuCache;

struct DvzPathStrokeGpuCache
{
    float* position_prev;
    float* position_start;
    float* position_end;
    float* position_next;
    DvzColor* color;
    float* line_width;
    uint32_t* path_flags;
    // Per vertex: cumulative distance, start xyz/radius, end xyz/radius.
    float* path_distance;
    uint32_t* indices;
    uint64_t point_count;
    uint64_t segment_count;
    uint64_t vertex_count;
    uint64_t index_count;
    bool dirty; /* CPU bundle must be rebuilt; also set by an allocation failure to retry */
    /*
     * The last rebuild found the retained attributes unusable and the visual was skipped. The
     * bundle is rebuilt at every emission until it succeeds, but uncommitted content and a
     * foreign resource generation stop making the visual pending; an attribute edit or a dirty
     * cache retries. Allocation failures never set it.
     */
    bool invalid_skip;
    /*
     * GPU upload of the bundle, tracked apart from CPU validity like the thin index: a rebuild
     * gives the bundle a new content serial, an attempt that appended every payload stages it,
     * and only a successful emission of that attempt commits it.
     */
    uint64_t content_serial;   /* bumped by every successful rebuild, 0 before the first */
    uint64_t staged_serial;    /* content carried by the attempt below */
    uint64_t staged_attempt;   /* scene emission attempt that staged it, 0 when none */
    uint64_t committed_serial; /* content uploaded by a successful emission, 0 when none */
    /* Curved vectors only: vector resource generation recorded by the last commit. */
    uint64_t resident_generation;
};


typedef DvzPathStrokeGpuCache DvzPathGpuCache;


typedef struct DvzPathThinGpuCache DvzPathThinGpuCache;

/*
 * Derived LINE_LIST index of a thin path: one index pair per finite authored segment.
 *
 * CPU validity and GPU upload are tracked separately. A rebuild gives the indices a new
 * content serial. An emission attempt that appended them to its plan stages that serial; only a
 * successful emission of that same attempt commits it. A failed attempt leaves the upload
 * pending, and an emitter reset drops the committed serial.
 */
struct DvzPathThinGpuCache
{
    uint32_t* indices;
    uint64_t index_count;   /* indices, at least 2 (one inert pair when empty); 0 when invalid */
    uint64_t segment_count; /* finite authored segments drawn */
    uint64_t run_count;     /* finite runs with at least two rows */
    uint64_t point_count;
    uint64_t position_version; /* position attr version the indices were built from */
    uint64_t subpaths_version;
    bool dirty;                /* CPU indices must be rebuilt */
    uint64_t content_serial;   /* bumped by every successful rebuild, 0 before the first */
    uint64_t staged_serial;    /* content carried by the attempt below */
    uint64_t staged_attempt;   /* scene emission attempt that staged it, 0 when none */
    uint64_t committed_serial; /* content uploaded by a successful emission, 0 when none */
};


typedef struct DvzPathLineCounts DvzPathLineCounts;

/* Versioned finite-run counts shared by line-mode status reports. */
struct DvzPathLineCounts
{
    bool valid;
    uint64_t position_version;
    uint64_t subpaths_version;
    uint64_t point_count;
    uint64_t finite_segment_count;
    uint64_t run_count;
};


typedef struct DvzPathLineAttachStatus DvzPathLineAttachStatus;
typedef struct DvzPathEnvelopeQueryFacts DvzPathEnvelopeQueryFacts;

/*
 * Raster layout of one attachment's draw: the two facts a query cannot recompute from current
 * scene state, the physical emission target and the actual attachment the draw rasterizes into
 * (figure grid or owned product, with its floor origin). Everything else a query needs (view,
 * rectangles, source and style) is resolved from current state.
 */
typedef struct DvzPathLineDrawLayout
{
    bool valid;
    bool uniform;           /* every draw of the attachment in that emission had this layout */
    uint64_t max_buffer_size; /* capability of this successful render, not query resources */
    uint32_t target_width;  /* physical emission target */
    uint32_t target_height;
    uint32_t raster_width;  /* actual attachment extent */
    uint32_t raster_height;
    bool panel_local;       /* owned product rather than the figure-sized target */
    int32_t origin_x;       /* global framebuffer pixel of attachment texel zero */
    int32_t origin_y;
    uint32_t global_width;  /* global grid of PANEL and PLOT snapping, zero for the attachment */
    uint32_t global_height;
    DvzPathAutoRenderFacts auto_render; /* current graph draw settings, private calibration facts */
} DvzPathLineDrawLayout;

/*
 * View of a drawn envelope, kept for the query blocker. Screen coordinates are the draw's
 * physical framebuffer pixels: s(x) = alpha x + beta, t(y) = gamma y + delta, each within e_x or
 * e_y of what the GPU produced. `px_per_logical_*` converts query (logical) pixels.
 */
struct DvzPathEnvelopeQueryFacts
{
    bool valid;
    double alpha, beta, gamma, delta;
    double e_x, e_y;
    double width_px; /* physical stroke width */
    double flip_y;   /* framebuffer y = flip_y - t(y): the device flips the clip y */
    double px_per_logical_x, px_per_logical_y;
};

/*
 * Status of one (panel, path visual) attachment.
 *
 * Draw facts are staged while an emission attempt plans the attachment's draw and committed
 * only when that same attempt succeeds.
 */
struct DvzPathLineAttachStatus
{
    DvzId panel_id;
    uint64_t attach_serial;
    bool has_committed;
    DvzPathLineStatus committed;
    uint64_t staged_attempt; /* scene emission attempt that planned the draw, 0 when none */
    uint64_t staged_columns; /* physical columns of the planned viewport and scissor */
    /* Representation decided by the planning of `staged_attempt` (CP3). Decided once per
     * attachment and attempt, before any draw of the attachment is substituted. */
    bool decided;
    DvzPathLineStatus staged; /* effective mode, reason, flags and envelope counts */
    DvzPathLineReason logged_reason; /* last fallback reason logged, one error per reason */
    uint64_t envelope_capacity;        /* slot capacity of the committed envelope buffers */
    uint64_t envelope_staged_capacity; /* slot capacity planned by `staged_attempt` */
    DvzPathEnvelopeQueryFacts query;        /* committed with an effective ENVELOPE status */
    DvzPathEnvelopeQueryFacts staged_query;
    /* Draw layout planned by `staged_attempt`, committed with every planned status. */
    DvzPathLineDrawLayout staged_layout;
    DvzPathLineDrawLayout layout;
    uint64_t envelope_settled_stamp; /* source/reset revision of this committed attachment */
    /* Distinct dash views planned by `staged_attempt` (see scene_emit/path_dash.c): each owns
     * the per-view dash buffers `v<visual>_dash_<role>_p<panel>_w<k>` for k below it. */
    uint32_t dash_staged_views;
};


typedef struct DvzPathLineState DvzPathLineState;

/* Path line-mode request, thin geometry and per-attachment committed status. */
struct DvzPathLineState
{
    DvzPathLineMode mode;
    uint64_t subpaths_version;
    DvzPathThinGpuCache thin;
    DvzPathLineCounts counts;
    DvzPathLineAttachStatus* statuses; /* owned */
    uint32_t status_count;
    uint32_t status_capacity;
    struct DvzPathEnvelopeState* envelope; /* owned, allocated by an ENVELOPE or AUTO request */
    /* Once-per-visual-lifetime STROKED density warning (CP4). `warn_attempt` stages a warning
     * from a planned STROKED draw at or above the measured density; only that attempt's success
     * latches and logs it. Neither a failed emission, an emitter reset nor a detach clears it. */
    bool density_warned;
    uint64_t warn_attempt;
    uint64_t warn_samples;
    uint64_t warn_columns;
    uint64_t warn_span_samples; /* 0 when the span is unknown */
    double warn_t;
};


typedef struct DvzStrokeDashResolved DvzStrokeDashResolved;

/* Normalized dash pattern: even count (0 = solid), logical pixels, offset in [0, period). */
struct DvzStrokeDashResolved
{
    uint32_t count;
    float pattern[DVZ_STROKE_DASH_MAX_ENTRIES];
    float period;
    float offset;
    DvzSegmentCap cap;
};


typedef struct DvzPathState DvzPathState;

struct DvzPathState
{
    bool rectangle_paint;
    uint32_t* subpath_lengths;
    uint32_t subpath_count;
    DvzSegmentCap cap_start;
    DvzSegmentCap cap_end;
    DvzPathJoin join;
    float miter_limit;
    float gap_start_px;
    float gap_end_px;
    DvzStrokeDashResolved dash;
    /* Scene-unique stamp of the stroke bundle content the dash scan read last: renewed when
     * the bundle's content serial changes, so a reused visual slot never matches old arcs. */
    uint64_t dash_content_serial;
    uint64_t dash_content_stamp;
    DvzPathGpuCache gpu;
    DvzPathLineState line;
};


typedef struct DvzTextGlyphSpan DvzTextGlyphSpan;

struct DvzTextGlyphSpan
{
    uint32_t first_glyph;
    uint32_t glyph_count;
};


typedef struct DvzVectorState DvzVectorState;

struct DvzVectorState
{
    float scale;
    DvzVectorAnchor anchor;
    DvzSegmentCap start_cap;
    DvzSegmentCap end_cap;
    DvzPathJoin join;
    float miter_limit;
    uint32_t* subpath_lengths;
    uint32_t subpath_count;
    DvzStrokeQuadGpuCache stroke_gpu;
    DvzPathStrokeGpuCache path_gpu;
    /*
     * Straight (stroke_gpu) and curved (path_gpu) bundles upload under the same resource labels.
     * Each successful commit of either bundle advances this generation and records it in the
     * committing cache; a cache holding an older value no longer owns the resources.
     */
    uint64_t resource_generation;
};


typedef struct DvzTextVisualState DvzTextVisualState;

struct DvzTextVisualState
{
    char** strings;
    uint32_t string_count;
    uint64_t strings_version;
    DvzTextRenderer renderer;
    uint64_t renderer_version;
    DvzFont* font;
    uint64_t font_version;
    DvzTextLayout layout;
    uint64_t layout_version;
    DvzTextGlyphSpan* spans;
    uint32_t span_count;
    DvzVisual* glyph_visual;
    uint64_t realized_version;
    uint64_t realized_layout_version;
    uint64_t atlas_generation;
    DvzControllerMode realized_controller_mode;
    float screen_scale;
    uint32_t reserved_glyph_vertices;
    // Formula markup (DvzTextMarkup) of every string, overridden per string by item_markup when
    // item_markup_count matches string_count.
    uint32_t markup;
    uint8_t* item_markup;
    uint32_t item_markup_count;
    uint64_t markup_version;
    // Glyph visual drawing the formula items from the scene glyph-id atlas (plain items keep
    // glyph_visual and the codepoint atlas).
    DvzVisual* formula_visual;
    DvzTextGlyphSpan* formula_spans;
    uint32_t formula_span_count;
    uint64_t formula_realized_version;
    uint64_t formula_atlas_generation;
    DvzControllerMode formula_controller_mode;
    float formula_screen_scale;
    bool formula_realized;
    // Items refused at the last realization and the DvzMathCode of the last refusal.
    uint32_t formula_refused;
    uint32_t formula_last_code;
    uint32_t formula_recipe;      // realized DvzMathAtlasRecipe (0 SDF, 1 MTSDF)
    bool formula_msdf_adapted;    // MSDF requested, SDF realized (declared adaptation)
};


typedef struct DvzImageGpuCache DvzImageGpuCache;

struct DvzImageGpuCache
{
    float* position;
    float* texcoords;
    uint64_t item_count;
    uint64_t vertex_count;
    bool pixel_space;
    bool dirty;
    uint64_t staged_attempt; // emission attempt whose plan holds the current payloads
};



/*************************************************************************************************/
/*  Visual attribute slot                                                                        */
/*************************************************************************************************/

typedef struct DvzVisualAttr DvzVisualAttr;
typedef struct DvzVisualBinding DvzVisualBinding;
typedef struct DvzVisualFamilyState DvzVisualFamilyState;

typedef enum
{
    DVZ_VISUAL_BINDING_NONE,
    DVZ_VISUAL_BINDING_FIELD,
    DVZ_VISUAL_BINDING_BUFFER,
    DVZ_VISUAL_BINDING_SCALE,
} DvzVisualBindingKind;

struct DvzVisualAttr
{
    char     name[64];
    void*    data;
    DvzSceneBuffer* buffer;
    uint64_t buffer_byte_offset;
    uint64_t item_count;
    uint32_t item_size;         /* bytes per item */
    DvzVisualAttrFormat format;
    DvzVisualAttrSource source;
    DvzVisualAttrMutability mutability;
    uint64_t dirty_first_item;  /* first dirty item index */
    uint64_t dirty_item_count;  /* number of dirty items (0 = not dirty) */
    uint64_t version;           /* increments when dense or bound payload changes */
};


struct DvzVisualBinding
{
    DvzVisualBindingKind kind;
    void* resource;
    char slot[32];
    bool owned;
};


/* Opt-in circular item query region of point and marker batches. */
typedef struct DvzMarkerPickState
{
    bool enabled;         /* false keeps the original query footprint */
    float min_radius_px;  /* logical pixels */
    float diameter_scale; /* stored diameter to query diameter */
} DvzMarkerPickState;


struct DvzVisualFamilyState
{
    DvzPrimitiveTopology topology;
    DvzItemStateBuffer* item_state_bank;
    DvzVisualBinding bindings[DVZ_SCENE_MAX_VISUAL_BINDINGS];
    DvzSampledField* field;
    char             field_slot[32];
    bool             field_owned;
    DvzSceneBuffer*  buffer;
    char             buffer_slot[32];
    DvzVisualTexture texture;
    DvzScale*        scale;
    char             scale_slot[32];
    DvzSceneMaterialParams material_params;
    bool                   material_params_dirty;
    /* Emission attempt that appended the material params upload, 0 when none. */
    uint64_t               material_params_staged_attempt;
    DvzSymbolSet*          symbol_set;
    DvzSymbolSourceKind    symbol_source_kind;
    bool                   marker_framed;
    DvzSceneItemStateStyleParams item_state_style_params;
    bool                         item_state_style_params_dirty;
    DvzSegmentState        segment;
    DvzPathState           path;
    DvzVectorState         vector;
    DvzTextVisualState     text;
    DvzTextAtlasEncoding   glyph_atlas_encoding;
    float                  glyph_distance_range_px;
    DvzImageGpuCache       image_gpu;
    bool                   image_nearest_sampler;
    bool                   image_hanning_sampler;
    char                   field_sampling_slot[32];
    uint64_t               field_sampling_version;
    uint64_t               field_sampling_realized_version;
    DvzSphereMode          sphere_mode;
    bool                   mesh_default_color;
    bool                   volume_occluded;
    DvzLabelsState         labels;
    DvzVolumeState         volume;
    uint64_t               labels_realized_version;
    uint64_t               volume_realized_version;
    uint64_t fragment_clip_validation[6];
    void* stock_marker;
    DvzMarkerPickState marker_pick;
};


/*************************************************************************************************/
/*  DvzVisual                                                                                   */
/*************************************************************************************************/

struct DvzVisual
{
    DvzScene*    scene;
    DvzId        id;
    DvzVisualType type;
    const DvzVisualFamilyOps* ops;
    void*        family_state;
    uint32_t     flags;
    bool         visible;
    bool         paint; /* ordered, depth-free source-over composition */
    bool         paint_required; /* semantic owner fixes the composition policy */
    DvzVisualDrawSpan* draw_spans; /* owned by semantic view */
    uint32_t draw_span_count;
    int32_t      z_layer;
    DvzAlphaMode alpha_mode;
    DvzBlendMode blend_mode;
    bool         depth_test_enabled;
    DvzCompareOp depth_compare_op;
    DvzSceneMaterialState material;

    uint32_t      query_capabilities;
    DvzLinkChannel* link_channel;
    uint64_t*       link_keys;
    uint32_t        link_key_count;
    DvzLinkChannel* face_link_channel;
    uint64_t*       face_link_keys;
    uint32_t        face_link_key_count;
    bool                   scene_occluder;
    bool                   scene_occluded;
    DvzVisualTransformDesc transform_desc;
    DvzVisualShaderDesc    shader_desc;
    mat4                   local_transform;
    bool                   has_local_transform;
    bool                   mixed_geometry; /* sealed source positions for mixed draw and hit */
    uint64_t               local_transform_version;
    /* Scaled geometry variants drawn by attachments on nonlinear axes (owned, may be NULL). */
    struct DvzScaleStage*  scale_stage;
    bool                   has_item_range;
    uint32_t               item_range_first;
    uint32_t               item_range_count;

    /* Attribute slots — indexed by attr index (type-specific) */
    uint32_t      attr_count;
    DvzVisualAttr attrs[DVZ_SCENE_MAX_ITEM_ATTRS];
};


static inline DvzVisualFamilyState* _visual_family_state(const DvzVisual* visual)
{
    return visual != NULL ? (DvzVisualFamilyState*)visual->family_state : NULL;
}



/*************************************************************************************************/
/*  Scene techniques                                                                            */
/*************************************************************************************************/

typedef struct DvzSceneGBufferTechniqueState
{
    bool enabled;
    bool object_id_enabled;
} DvzSceneGBufferTechniqueState;



typedef struct DvzSceneEdlUniform
{
    mat4 inv_proj;
    float viewport[4];
    float params[4];
} DvzSceneEdlUniform;



typedef struct DvzSceneEdlTechniqueState
{
    bool enabled;
    float radius;
    float strength;
    float depth_scale;
    DvzSceneEdlUniform uniform;
} DvzSceneEdlTechniqueState;


typedef struct DvzSceneAoUniform
{
    mat4 proj;
    mat4 inv_proj;
    float viewport[4];
    float extent[4];
    float appearance[4];
    float sampling[4];
    int32_t mode[4];
} DvzSceneAoUniform;



typedef struct DvzSceneAoTechniqueState
{
    bool enabled;
    float radius;
    float intensity;
    float thickness;
    float min_visibility;
    DvzAoQuality quality;
    DvzAoDebugMode debug_mode;
    bool denoise_enabled;
    DvzSceneAoUniform uniform;
} DvzSceneAoTechniqueState;


typedef struct DvzSceneMsaaTechniqueState
{
    bool enabled;
    uint32_t sample_count;
    bool alpha_to_coverage;
} DvzSceneMsaaTechniqueState;



typedef struct DvzSceneTechniqueState
{
    DvzSceneGBufferTechniqueState gbuffer;
    DvzSceneEdlTechniqueState edl;
    DvzSceneAoTechniqueState ao;
    DvzSceneMsaaTechniqueState msaa;
} DvzSceneTechniqueState;



/*************************************************************************************************/
/*  Axis                                                                                         */
/*************************************************************************************************/

struct DvzAxis
{
    DvzPanel* panel;
    DvzDim dim;
    /* ARCH-AXES-2: role 0 is the primary axis (panel->axes[dim]); extra axes live in
     * panel->extra_axes[dim]. domain_index is 0 (primary), 1 (twin) or UINT32_MAX (secondary). */
    DvzAxisRole role;
    uint32_t domain_index;
    DvzAxisSide side; /* resolved side, never DEFAULT once set by the axis owner */
    uint32_t parent_domain;
    uint32_t add_order; /* extra axes: 1-based dvz_panel_add_axis() order on the panel */
    DvzAxisConvertDesc convert;
    bool secondary_invalid; /* the converter was undefined on the last visible parent range */
    bool enabled;
    bool dirty;
    bool domain_set;
    uint64_t version;
    DvzDataDomain domain;
    DvzAxisTickPolicy tick_policy;
    DvzAxisStyle style;
    DvzUnits* units;
    DvzDateTimeFormat* datetime_format;
    /* Owned bounded authority; no allocation or external pointer lifetime. */
    bool calendar_enabled;
    bool calendar_valid;
    DvzResult calendar_status;
    DvzCalendarTickSpec calendar_spec;
    DvzCalendarResolverInput calendar_input;
    DvzCalendarReadings calendar_readings;
    /* MAXN_INTEGER_V1 readings committed at the last regeneration: the only tick array the
     * marks, labels, grid and mirror marks of the axis use in that mode. */
    uint32_t maxn_status; /* DvzAxisMajorStatus */
    uint32_t maxn_reason; /* DvzAxisMajorReason */
    uint64_t maxn_generation;
    uint32_t maxn_count;
    double maxn_values[DVZ_AXIS_MAX_MAJOR_STATE];
    char maxn_labels[DVZ_AXIS_MAX_MAJOR_STATE][DVZ_AXIS_MAJOR_LABEL_SIZE];
    /* DvzAxisMirrorParts drawn on the opposite side of the plot (primary 2D axes only). */
    uint32_t mirror_parts;
    bool datetime_range_set;
    double datetime_data0;
    double datetime_data1;
    DvzTimestamp datetime_t0;
    DvzTimestamp datetime_t1;
    char label[DVZ_SCENE_LABEL_SIZE];
    // DvzTextMarkup of the axis label; tick labels are always plain.
    uint32_t label_markup;
    uint32_t tick_count;
    bool explicit_ticks_enabled;
    bool explicit_tick_labels_set;
    uint32_t explicit_tick_count;
    DvzTimeInterval datetime_tick_interval;
    double tick_lmin;
    double tick_lmax;
    double tick_lstep;
    double tick_covered_min;
    double tick_covered_max;
    bool tick_cache_valid;
    // The cached linear step was raised by the tick-space cap; it is not kept by hysteresis.
    bool tick_step_capped;
    // Step imposed while label widths are fitted to held grid bands, 0 otherwise.
    double tick_step_override;
    double explicit_ticks[DVZ_SCENE_MAX_AXIS_TICKS];
    char explicit_tick_labels[DVZ_SCENE_MAX_AXIS_TICKS][DVZ_SCENE_LABEL_SIZE];
    double ticks[DVZ_SCENE_MAX_AXIS_TICKS];
    /* Visible minor tick values computed with the majors (log and symlog axes, AUTO locator,
     * fixed minors). When minor_ticks_resolved is false, linear axes subdivide major intervals
     * instead (minor_per_interval). */
    bool minor_ticks_resolved;
    uint32_t minor_tick_count;
    double minor_ticks[DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS];
    /* Fixed minor ticks (dvz_axis_set_minor_ticks), in data coordinates. */
    bool explicit_minor_enabled;
    uint32_t explicit_minor_count;
    double explicit_minor_ticks[DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS];
    /* Minor tick status of the last tick computation: distinct visible minors requested by the
     * locator, and whether the overflow warning was logged since the axis last fitted. */
    DvzAxisMinorStatus minor_status;
    uint32_t minor_requested;
    bool minor_overflow_logged;
    /* Guide path visuals: marks (spine and ticks of the first dash group), grid, the mark
     * groups whose dash differs (see _axis_mark_groups()) and the minor grid, the last two
     * created on demand. */
    DvzVisual* visual;
    DvzVisual* grid_visual;
    DvzVisual* mark_extra[2];
    DvzVisual* minor_grid_visual;
    /* Grid placement in the panel paint order (dvz_axis_set_grid_paint()), applied to the grid
     * and minor grid slots by _scene_axis_grid_paint_sync(). */
    DvzGridPaintDesc grid_paint;
    bool grid_paint_warned; /* the "ORDERED placement not effective" warning was logged */
    DvzVisual* text_visual;
    uint32_t text_count;
    char text_labels[DVZ_SCENE_MAX_AXIS_TEXTS][DVZ_SCENE_LABEL_SIZE];
    float text_positions[DVZ_SCENE_MAX_AXIS_TEXTS][3];
    float text_anchors[DVZ_SCENE_MAX_AXIS_TEXTS][2];
    float text_sizes[DVZ_SCENE_MAX_AXIS_TEXTS];
    uint8_t text_colors[DVZ_SCENE_MAX_AXIS_TEXTS][4];
    float text_angles[DVZ_SCENE_MAX_AXIS_TEXTS];
    // Measured rotated tick-label boxes (panel logical pixels, x, y, width, height).
    bool text_box_valid[DVZ_SCENE_MAX_AXIS_TEXTS];
    float text_boxes[DVZ_SCENE_MAX_AXIS_TEXTS][4];
    /* Tick value of each tick-label text item; offset and axis-label items have none. */
    bool text_tick_valid[DVZ_SCENE_MAX_AXIS_TEXTS];
    double text_tick_values[DVZ_SCENE_MAX_AXIS_TEXTS];
    // Rotated tick-label extents measured by the last text layout, used by the axis reserve.
    bool rotated_extent_valid;
    float rotated_label_height_px;
    float rotated_overhang_lo_px;
    float rotated_overhang_hi_px;
    // Guide text extents measured by the last text layout of an axis in an aligned grid, in
    // unscaled logical pixels: the tick-label column (Y width) or row (X height), the axis label
    // or offset text thickness, and end tick labels past the low/high plot ends (X: left/right,
    // Y: bottom/top).
    bool measure_valid;
    float measure_tick_label_px;
    float measure_label_px;
    float measure_overhang_lo_px;
    float measure_overhang_hi_px;
    // Y tick-label column width and axis-label/offset-text thickness measured by the last text
    // layout of an axis outside an aligned grid, in unscaled logical pixels. They keep the axis
    // label clear of wide tick labels and widen the estimated reserve.
    bool column_valid;
    float column_tick_label_px;
    float column_label_px;
    // Visible data range of the last axis layout, used to detect moving views.
    bool measure_visible_valid;
    double measure_visible[2];
    DvzGuideLabelPosition label_position;
};



/*************************************************************************************************/
/*  DvzPanel                                                                                    */
/*************************************************************************************************/

typedef struct DvzScenePanelLights
{
    DvzLight* items[DVZ_SCENE_MAX_PANEL_LIGHTS];
    uint32_t count;
    bool explicit_set;
    bool gpu_dirty;
    bool gpu_realized;
    bool gpu_upload_pending;
    uint64_t revision;
} DvzScenePanelLights;


typedef struct DvzSceneLightGpu
{
    float color_intensity[4];
    float direction_type[4];
    float position_attenuation[4];
} DvzSceneLightGpu;


typedef struct DvzScenePanelLightsGpu
{
    uint32_t active_count;
    uint32_t _padding[3];
    DvzSceneLightGpu lights[DVZ_SCENE_MAX_PANEL_LIGHTS];
} DvzScenePanelLightsGpu;


struct DvzLight
{
    DvzScene* scene;
    DvzId id;
    DvzLightDesc desc;
    uint64_t revision;
    DvzPanel** panels;
    uint32_t panel_count;
    uint32_t panel_capacity;
};

/* Per-visual attachment state on a panel. Stored alongside the visual pointer in the
 * panel's visuals array so the converter can sort by z_layer and choose APPLY vs FIXED MVP. */
struct DvzPanelAttach
{
    DvzVisual*        visual;          /* weak ref — owned by scene */
    int32_t           z_layer;         /* signed; default 0 */
    DvzControllerMode controller_mode; /* default APPLY */
    DvzVisualCoordSpace coord_space;   /* default DATA */
    DvzPlotFractionAxis fraction_axis; /* NONE for ordinary attachments */
    DvzVisualClipRect clip_rect;       /* default AUTO */
    DvzVisualViewportRect viewport_rect; /* default AUTO */
    uint32_t domain_x; /* bound X domain, 0 = primary (the only one before twin domains) */
    uint32_t domain_y; /* bound Y domain, 0 = primary */
    DvzCoordInterpolation interpolation; /* default CHORD; no effect on Cartesian panels */
    bool              has_generated_role;
    DvzGeneratedVisualRole generated_role;
    uint32_t          insertion_index; /* used as stable tie-breaker when z_layer ties */
    uint64_t          attach_serial;   /* scene-unique per dvz_panel_add_visual call, else 0 */
    bool has_parent_order;
    uint32_t parent_insertion_index;
    uint32_t role_order;
    bool source_paint; /* resolved: the panel's SOURCE paint order admits this attachment */
    /* Axis grid slots only: the axis grid placement is effective, so the slot joins the SOURCE
     * ordered pass after the non-grid participants of its z_layer, ranked by grid_rank =
     * 2 x axis order + (1 for the minor grid); see _scene_panel_grid_slot_place(). */
    bool grid_ordered;
    uint32_t grid_rank;
    /* Infinite lines only (dvz_panel_add_visual_infinite_line()): the copied definition and the
     * segment committed for the last computed view. */
    bool infinite_line;
    DvzInfiniteLineDesc line;
    DvzInfiniteLineState line_state;
};



typedef struct DvzPanReserve
{
    DvzPanelReserve floor;
    uint32_t width, height;
    float scale;
    bool aligned;
} DvzPanReserve;


struct DvzPanel
{
    DvzFigure*  figure;
    DvzId       id;
    DvzPanelDesc desc; /* normalized full-figure render position and size */
    DvzPanelDesc content_desc; /* normalized position and size inside figure content rect */
    DvzGrid* grid;     /* optional owner grid for retained layout */
    DvzGridCell grid_cell;
    DvzSceneTechniqueState techniques;
    DvzScenePanelLights lights;
    uint64_t composition_ns;

    uint32_t       visual_count;
    DvzPanelAttach visuals[DVZ_SCENE_MAX_VISUALS];
    DvzPanelReserve base_reserve;
    DvzPanelReserve axis_reserve;
    DvzPanReserve pan_reserve;
    bool navigation_reserve;
    /* X and Y domains when external navigation was enabled: the view that releases held bands. */
    bool navigation_home_valid;
    double navigation_home[4];
    DvzPanelReserve colorbar_reserve;
    DvzPanelReserve legend_reserve;
    DvzPanelReserve title_reserve;
    DvzPanelTitle* titles[DVZ_PANEL_TITLE_SLOT_COUNT];
    DvzPanelReserve reserve;
    DvzPanelReserve padding;
    /* Per-edge lower bound of the resolved reserve (explicit source margins). */
    DvzPanelReserve min_reserve;
    /* Aligned-grid layout: the band applied to each edge replaces the summed contributions. */
    bool align_active;
    DvzPanelReserve align_reserve;
    /* Space the held grid bands give each edge, valid only while navigation holds them. */
    bool align_budget_valid;
    DvzPanelReserve align_budget;
    /* Measured guide bands and end-label overhang of the last aligned resolution. */
    bool natural_valid;
    DvzPanelReserve natural_band;
    DvzPanelReserve natural_overhang;
    uint32_t layout_flags; /* DvzPanelLayoutFlags set by the aligned solver */
    /* Fixed plot-box aspect (width / height, 0 disabled) and its anchor fractions. */
    float plot_aspect;
    float plot_anchor[2];
    bool view2d_enabled;
    DvzPanelView2DDesc view2d;
    DvzId view2d_id;
    uint64_t view2d_revision;
    DvzDataDomain view2d_domain_x;
    DvzDataDomain view2d_domain_y;
    bool view2d_domain_x_set;
    bool view2d_domain_y_set;
    DvzId view3d_id;
    uint64_t view3d_revision;
    DvzPanelViewKind active_view_kind;
    /* Optional DATA box of a 3D panel (dvz_panel_set_data_box3d). */
    bool has_data_box3d;
    DvzPanelDataBox3D data_box3d;
    uint64_t data_box3d_revision;
    DvzAxes3D* axes3d; /* optional panel-owned 3D axes (owned) */

    DvzPanzoom* panzoom; /* optional pan/zoom controller (owned) */
    DvzArcball* arcball; /* optional arcball controller (owned) */
    DvzCamera* camera;   /* optional camera (owned) */
    DvzFly* fly;         /* optional fly camera controller (borrowed from scene-owned handle) */
    DvzController* controllers[3]; /* optional scene-owned spatial controller bindings */
    DvzInputRouter* input_router; /* optional router subscribed through panel-local dispatch */
    DvzCallbackId input_subscription_id;
    DvzVisual* fly_pivot_marker_visual; /* optional navigation overlay marker visual */
    DvzVisual* bounds_visual; /* optional panel-owned visible bounds overlay */
    DvzVisual* bounds_occluded_visual; /* optional panel-owned occluded bounds overlay */
    bool bounds_visible;
    DvzTurntable* turntable; /* optional turntable camera controller (owned) */
    DvzPanelPaintOrder paint_order; /* PHASED (default) or SOURCE painter order */
    DvzAxis axes[2];
    /* Per-axis X/Y scales (zero-initialized = linear); see core/axis_scale.c. */
    DvzAxisScaleDesc axis_scales[2];
    /* ARCH-AXES-2 extra axis per dimension (twin or secondary, owned), and twin domain scales. */
    DvzAxis* extra_axes[2];
    uint32_t extra_axis_adds; /* dvz_panel_add_axis() successes, for DvzAxis.add_order */
    DvzAxisScaleDesc twin_scales[2];
    /* Coordinate projection after the scales (kind NONE when unset); see core/coord_transform.c.
     * coord_axes_saved records which Cartesian axes were enabled when it was set (A-7). */
    DvzCoordTransformDesc coord_transform;
    bool coord_axes_saved[2];
    DvzPolarAxes* polar_axes; /* optional panel-owned polar axes (owned); see polar_axes.c */
    /* Rotation drag of a polar panel: the projected box frozen at the start of the drag. */
    bool polar_fit_frozen;
    double polar_frozen_box[4];
    DvzInteractionPolicy* interaction;
    DvzItemInteraction* item_interaction;
    DvzHoverState hover;
    DvzVisual* volume_occluder_visual;
    DvzVolumeOcclusionDesc volume_occlusion;
    bool volume_occlusion_enabled;
    DvzSceneOcclusionDesc scene_occlusion;
    bool scene_occlusion_enabled;

    /* Optional background visual created by dvz_panel_set_background_*. The visual itself
     * lives in scene->visuals[] (weak ref); this pointer lets repeat calls update the
     * existing visual instead of stacking new ones. */
    DvzVisual* background_visual;
    DvzPanelBackgroundType background_type;
    DvzPanelBackgroundDesc background;
    /* Optional plot-rectangle face created by dvz_panel_set_plot_background_color (weak ref,
     * like background_visual), painted above the background and below guide fills and grids. */
    DvzVisual* plot_face_visual;
    DvzColor plot_face_color;
    DvzVisual* border_visual;
    DvzPanelBorderDesc border;

    uint32_t colorbar_count;
    DvzColorbar* colorbars[DVZ_SCENE_MAX_PANEL_COLORBARS];
    uint32_t legend_count;
    DvzLegend* legends[DVZ_SCENE_MAX_PANEL_LEGENDS];
    uint32_t pinned_readout_count;
    DvzPinnedReadout* pinned_readouts[DVZ_SCENE_MAX_PINNED_READOUTS];
};



/*************************************************************************************************/
/*  DvzGrid                                                                                     */
/*************************************************************************************************/

typedef struct DvzGridTrack
{
    DvzGridSizeMode mode;
    float           value;
} DvzGridTrack;


typedef struct DvzGridPanel
{
    DvzPanel*   panel;
    DvzGridCell cell;
    /* Visible X/Y data ranges at the previous aligned solve, to detect moving views. */
    bool view_valid;
    double view[4];
} DvzGridPanel;


/* Aligned bands of one grid in geometry pixels (logical pixels after user scale), padding
 * included: the distance from a cell edge to the plot edge of panels starting or ending there. */
typedef struct DvzGridBands
{
    bool valid;
    float col_lo[DVZ_SCENE_MAX_GRID_COLS]; /* left band of panels starting at a column */
    float col_hi[DVZ_SCENE_MAX_GRID_COLS]; /* right band of panels ending at a column */
    float row_lo[DVZ_SCENE_MAX_GRID_ROWS]; /* top band of panels starting at a row */
    float row_hi[DVZ_SCENE_MAX_GRID_ROWS]; /* bottom band of panels ending at a row */
} DvzGridBands;



struct DvzGrid
{
    DvzFigure* figure;
    uint32_t rows;
    uint32_t cols;
    DvzPanelReserve margins;
    float gutter_x_px;
    float gutter_y_px;
    DvzGridTrack row_sizes[DVZ_SCENE_MAX_GRID_ROWS];
    DvzGridTrack col_sizes[DVZ_SCENE_MAX_GRID_COLS];
    uint32_t panel_count;
    DvzGridPanel panels[DVZ_SCENE_MAX_PANELS];
    bool dirty;
    DvzGridAlign align;
    DvzGridBands bands;
    /* Navigation keeps the bands (held) until every view is home or the layout inputs hashed in
     * layout_key change (release). */
    bool held;
    bool release;
    uint64_t layout_key;
    /* Band scale per track after small-cell compression (1 when bands fit). */
    float col_band_scale[DVZ_SCENE_MAX_GRID_COLS];
    float row_band_scale[DVZ_SCENE_MAX_GRID_ROWS];
};



/*************************************************************************************************/
/*  DvzFigure                                                                                   */
/*************************************************************************************************/

typedef struct DvzSceneEmitTiming
{
    uint64_t prepare_ns;
    uint64_t plan_ns;
    uint64_t contract_ns;
    uint64_t emit_ns;
    uint64_t cleanup_ns;
} DvzSceneEmitTiming;


typedef struct DvzScenePanelDiagnostic
{
    bool has_previous;
    uint64_t generation;
    uint64_t elapsed_ns;
    uint64_t composition_ns;
    uint64_t planned_node_count;
    uint64_t render_node_count;
    uint64_t draw_count;
    uint64_t upload_count;
    uint64_t uniform_upload_count;
    uint64_t resource_upload_count;
    uint64_t prelude_upload_count;
    uint64_t prelude_uniform_upload_count;
    uint64_t prelude_resource_upload_count;
    uint64_t observed_frame_revision; /* figure-scoped trigger; never a panel invalidation key */
    uint64_t observed_query_revision;
    uint64_t observed_view_revision;
    uint64_t observed_mvp_signature;
    uint64_t observed_layout_signature;
    uint64_t observed_membership_signature;
    uint64_t observed_visual_signature;
    uint64_t observed_adornment_signature;
    uint64_t observed_light_revision;
    uint32_t change_mask; /* unknown-frame bit means no panel-local cause was observed */
    bool panel_planning_succeeded;
    bool stream_emitted;
} DvzScenePanelDiagnostic;


struct DvzFigure
{
    DvzScene*  scene;
    DvzId      id;
    uint32_t   width;
    uint32_t   height;
    uint32_t   flags;
    float      device_scale_x;
    float      device_scale_y;
    float      render_scale;
    float      user_scale;
    DvzColorPipeline color_pipeline;
    DvzPanelReserve reserve;

    uint32_t   panel_count;
    DvzPanel   panels[DVZ_SCENE_MAX_PANELS];
    uint32_t   grid_count;
    DvzGrid    grids[DVZ_SCENE_MAX_GRIDS];
    uint32_t   compute_count;
    DvzSceneCompute* computes[DVZ_SCENE_MAX_COMPUTES];

    uint64_t artifact_resource_version;
    uint64_t artifact_frame_index;
    uint64_t frame_revision;
    uint64_t query_input_revision;
    uint64_t item_state_consumed[DVZ_SCENE_MAX_BUFFERS];
    DvzId item_state_consumed_ids[DVZ_SCENE_MAX_BUFFERS];

    char* last_frame_plan_trace;
    bool has_last_frame_plan_trace;
    bool emit_timing_enabled;
    uint64_t emit_serial; /* successful emissions of this figure */
    DvzSceneEmitTiming last_emit_timing;
    uint64_t typed_attr_consumed[DVZ_SCENE_MAX_VISUALS][2];
    DvzId typed_attr_visual_ids[DVZ_SCENE_MAX_VISUALS];
    bool panel_diagnostics_enabled;
    uint64_t panel_diagnostics_generation;
    DvzScenePanelDiagnostic panel_diagnostics[DVZ_SCENE_MAX_PANELS];

    /* Physical target of the emission attempt in progress. Inactive outside that attempt. */
    bool emit_target_active;
    uint32_t emit_target_width;
    uint32_t emit_target_height;
    /* Buffer limit of that attempt's capability snapshot, 0 outside an attempt. */
    uint64_t emit_max_buffer_size;
    /* Execution scope of the attempt in progress, UNKNOWN unless the owner that executes the
     * frame supplied it through _scene_figure_emit_frame_exec(); `emit_exec_next` hands it to
     * exactly one emission entry. Both are values: no runtime handle is retained (CP4). */
    DvzSceneExecKey emit_exec;
    DvzSceneExecKey emit_exec_next;
    /* Envelope resource sweep left retirements for a later emission: staged by the attempt,
     * committed on success, and pending render work while set. */
    bool envelope_sweep_staged;
    bool envelope_sweep_pending;
    /* Physical target of the last successful emission, committed only on success. */
    uint32_t committed_target_width;
    uint32_t committed_target_height;
    // Scalar render context for current-layout queries; copied only after successful emission.
    bool has_committed_render_context;
    DvzCapabilitySnapshot committed_render_caps;
    DvzFramePlanEmitConfig committed_render_cfg;
    DvzSceneExecKey committed_render_exec;
};



/*************************************************************************************************/
/*  DvzScene                                                                                    */
/*************************************************************************************************/

struct DvzScene
{
    DvzId id;
    DvzId next_id;

    DvzCapabilitySnapshot caps;
    DvzSceneTechniqueState techniques;
    DvzFontDefaults font_defaults;

    uint32_t light_count;
    DvzLight lights[DVZ_SCENE_MAX_LIGHTS];
    DvzLight* default_ambient_light;
    DvzLight* default_directional_light;

    DvzSceneClock clock;

    uint32_t animation_count;
    DvzAnimation animations[DVZ_SCENE_MAX_ANIMATIONS];

    uint32_t controller_count;
    DvzController controllers[DVZ_SCENE_MAX_CONTROLLERS];

    uint32_t controller_link_count;
    DvzControllerLink controller_links[DVZ_SCENE_MAX_CONTROLLER_LINKS];

    DvzFramePlanEmitter* emitter; /* shared across all figures — owns GPU resource key→ID map */

    uint32_t  figure_count;
    DvzFigure figures[DVZ_SCENE_MAX_FIGURES];

    uint32_t  visual_count;
    DvzVisual visuals[DVZ_SCENE_MAX_VISUALS]; /* owner of all visual objects */

    uint32_t polygon_count;
    DvzPolygon polygons[DVZ_SCENE_MAX_POLYGONS];

    uint32_t polygon_set_count;
    DvzPolygons polygon_sets[DVZ_SCENE_MAX_POLYGON_SETS];

    uint32_t graph_count;
    DvzGraph graphs[DVZ_SCENE_MAX_GRAPHS];

    uint32_t composite_count;
    DvzComposite composites[DVZ_SCENE_MAX_COMPOSITES];

    uint32_t field_count;
    DvzSampledField fields[DVZ_SCENE_MAX_FIELDS];

    uint32_t buffer_count;
    DvzSceneBuffer buffers[DVZ_SCENE_MAX_BUFFERS];
    DvzItemStateBuffer item_state_banks[DVZ_SCENE_MAX_BUFFERS];

    uint32_t buffer_retirement_count;
    DvzSceneBufferRetirement buffer_retirements[DVZ_SCENE_MAX_BUFFER_RETIREMENTS];

    uint32_t compute_count;
    DvzSceneCompute computes[DVZ_SCENE_MAX_COMPUTES];

    uint32_t scale_count;
    DvzScale scales[DVZ_SCENE_MAX_SCALES];

    uint32_t unit_ladder_count;
    DvzUnitLadder unit_ladders[DVZ_SCENE_MAX_UNIT_LADDERS];

    uint32_t units_count;
    DvzUnits units[DVZ_SCENE_MAX_UNITS];

    uint32_t datetime_format_count;
    DvzDateTimeFormat datetime_formats[DVZ_SCENE_MAX_DATETIME_FORMATS];

    uint32_t colormap_count;
    DvzColormap colormaps[DVZ_SCENE_MAX_COLORMAPS];

    uint32_t colorbar_count;
    DvzColorbar colorbars[DVZ_SCENE_MAX_COLORBARS];

    uint32_t legend_count;
    DvzLegend legends[DVZ_SCENE_MAX_LEGENDS];

    uint32_t orientation_gizmo_count;
    DvzOrientationGizmo orientation_gizmos[DVZ_SCENE_MAX_ORIENTATION_GIZMOS];

    uint32_t reference_grid_count;
    DvzReferenceGrid reference_grids[DVZ_SCENE_MAX_REFERENCE_GRIDS];

    uint32_t interaction_count;
    DvzInteractionPolicy interactions[DVZ_SCENE_MAX_INTERACTIONS];

    uint32_t selection_count;
    DvzSelection selections[DVZ_SCENE_MAX_SELECTIONS];

    uint32_t hover_count;
    DvzHover hovers[DVZ_SCENE_MAX_HOVERS];

    bool syncing_item_state;
    uint32_t item_interaction_count;
    DvzItemInteraction item_interactions[DVZ_SCENE_MAX_ITEM_INTERACTIONS];

    uint32_t link_channel_count;
    DvzLinkChannel link_channels[DVZ_SCENE_MAX_LINK_CHANNELS];

    uint32_t pinned_readout_count;
    DvzPinnedReadout pinned_readouts[DVZ_SCENE_MAX_PINNED_READOUTS];

    uint32_t overlay_count;
    DvzOverlay overlays[DVZ_SCENE_MAX_OVERLAYS];

    uint32_t overlay_card_count;
    DvzOverlayCard overlay_cards[DVZ_SCENE_MAX_OVERLAY_CARDS];

    uint32_t font_count;
    DvzFont fonts[DVZ_SCENE_MAX_FONTS];
    // Formula engine state (role font sets, glyph-id atlas, run cache), created on first use.
    struct DvzMathScene* math;

    uint32_t text_count;
    DvzText texts[DVZ_SCENE_MAX_TEXTS];

    uint32_t symbol_set_count;
    DvzSymbolSet symbol_sets[DVZ_SCENE_MAX_SYMBOL_SETS];

    uint32_t annotation_count;
    DvzAnnotation annotations[DVZ_SCENE_MAX_ANNOTATIONS];

    uint32_t guide_line_count;
    DvzGuideLine guide_lines[DVZ_SCENE_MAX_GUIDE_LINES];

    uint32_t guide_span_count;
    DvzGuideSpan guide_spans[DVZ_SCENE_MAX_GUIDE_SPANS];

    uint32_t bars_count;
    DvzBars bars[DVZ_SCENE_MAX_BARS];

    uint32_t band_count;
    DvzBand bands[DVZ_SCENE_MAX_BANDS];

    uint32_t pending_query_count;
    DvzPendingQueryRequest pending_queries[DVZ_SCENE_MAX_PENDING_REQUESTS];
    DvzSceneRequestExecutor query_executor;

    uint32_t query_result_count;
    uint32_t query_result_head;
    DvzQueuedQueryResult query_results[DVZ_SCENE_MAX_QUERY_RESULTS];
    uint64_t next_request_serial;
    uint64_t next_attach_serial;
    uint64_t emit_attempt_serial; /* figure emission attempts, successful or not */
    uint32_t query_scope_count;
    DvzRequestFreshnessScope query_scopes[DVZ_SCENE_MAX_REQUEST_SCOPES];
    uint64_t query_content_generation;  /* explicit content invalidations (destroy, capabilities) */
    uint64_t query_identity_generation; /* link-key, channel and visual identity invalidations */
    DvzSampledField* text_bitmap_atlas;
    DvzSceneRequestFrameSubscription
        request_frame_subscriptions[DVZ_SCENE_MAX_REQUEST_FRAME_SUBSCRIPTIONS];

    struct
    {
        bool force_readback_download_failure;
        /* Fail one derived payload append: the (skip + 1)th payload named `name`, once. */
        char fail_payload_name[32];
        uint32_t fail_payload_skip;
        /* Items per storage window of pulled stroke quads; 0 keeps the portable default. */
        uint32_t storage_window_items;
        /* Synthetic AUTO calibration rows replacing the production table (tests only). */
        bool auto_profiles_override;
        const DvzPathAutoProfile* auto_profiles;
        uint32_t auto_profile_count;
        /* Synchronous observer of real planning; the callback must copy and never mutate. */
        void (*auto_observe)(
            DvzId visual_id, uint64_t attach_serial, DvzPathLineMode requested,
            const DvzPathAutoInput* input, void* user_data);
        void* auto_observe_data;
        /* Panel render plans built to resolve current path query layouts (counted, not reset). */
        uint64_t path_query_layout_plans;
        /* Fail the next query layout plan after the panel planner ran, once. */
        bool fail_path_query_layout;
        /* Dash negative controls (DVZ_PATH_DASH_FAULT_* in scene_emit/path_dash.h), tests only. */
        uint32_t path_dash_fault;
    } test;
};


/* Query freshness (src/scene/query/result.c, src/scene/interaction/core.c). */

bool _scene_query_stamp_capture(const DvzPanel* panel, DvzSceneQueryStamp* out);

/* Visual-module helper (src/scene/visuals/families.c); excludes item_state styling. */
uint64_t _scene_visual_query_fingerprint(uint64_t hash, const DvzVisual* visual);

bool _scene_query_stamp_current(const DvzPanel* panel, const DvzSceneQueryStamp* stamp);

bool _scene_query_push_result_stamped(
    DvzScene* scene, DvzPanel* panel, uint64_t freshness_serial, const DvzSceneQueryStamp* stamp,
    const DvzQueryResult* result);

bool _scene_query_take_pending(DvzScene* scene, uint32_t index, DvzPendingQueryRequest* out);

void _scene_query_release_taken(DvzScene* scene, const DvzPendingQueryRequest* taken);

bool _scene_query_result_delivery(
    const DvzScene* scene, const DvzPanel* panel, uint64_t freshness_serial,
    const DvzSceneQueryStamp* stamp, const DvzQueryResult* result, DvzQueryResult* out);

bool _scene_item_interaction_apply_query_result_stamped(
    DvzItemInteraction* interaction, uint32_t query_kind, const DvzQueryResult* query,
    const DvzSceneQueryStamp* stamp);

bool _scene_item_interaction_refresh_hover(DvzItemInteraction* interaction);



void _scene_lights_init(DvzScene* scene);

void _scene_lights_destroy_all(DvzScene* scene);

bool _scene_panel_lights_init(DvzPanel* panel);

void _scene_panel_lights_detach(DvzPanel* panel);



/*************************************************************************************************/
/*  Panel paint order                                                                            */
/*************************************************************************************************/

bool _scene_panel_attach_joins_source_order(const DvzPanel* panel, const DvzPanelAttach* attach);

void _scene_panel_refresh_paint_order(DvzPanel* panel);
bool _scene_axis_grid_paint_effective(const DvzAxis* axis);
bool _scene_panel_grid_slot_place(DvzPanel* panel, DvzPanelAttach* slot, int32_t policy_z);
bool _scene_axis_grid_paint_sync(DvzAxis* axis);
void _scene_panel_check_grid_paint(DvzPanel* panel);
bool _scene_panel_attach_set_role(
    DvzPanel* panel, DvzPanelAttach* attach, bool has_role, DvzGeneratedVisualRole role);
void _scene_panel_remove_attach(DvzPanel* panel, uint32_t index);
void _scene_panel_prepare_infinite_lines(DvzPanel* panel);



/**
 * Return whether one attachment draws in the ordered, depth-free paint pass.
 *
 * @param visual the attached visual
 * @param attach the attachment, or NULL for visual-level facts only
 * @return whether the visual is paint itself or the panel's SOURCE order admits the attachment
 */
static inline bool _scene_attach_paints(const DvzVisual* visual, const DvzPanelAttach* attach)
{
    return (visual != NULL && visual->paint) || (attach != NULL && attach->source_paint);
}
