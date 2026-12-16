/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */
#pragma once
#include "registry/registry.h"
#include "scene_emit/visual_lowering.h"

#define DVZ_STOCK_MARKER_MAX_ITEMS 65536
#define DVZ_STOCK_SYMBOL_MAX_ITEMS 1048576

typedef struct DvzStockMarkerOwned
{
    DvzStockMarkerDescV1 desc;
    double origin[2];
    void* snapshot;
    // A vector symbol batch; desc then holds only its count, positions and stroke width.
    bool symbol;
    double max_size_px;
} DvzStockMarkerOwned;

// Vertex-rate "shape" rows of a symbol: style bits, alternate color, then 16 outline vertices.
#define DVZ_STOCK_SYMBOL_VERTICES  16
#define DVZ_STOCK_SYMBOL_ROW_WORDS (2 + 2 * DVZ_STOCK_SYMBOL_VERTICES)
#define DVZ_STOCK_SYMBOL_STRIDE    (4 * DVZ_STOCK_SYMBOL_ROW_WORDS)

typedef struct DvzStockMarkerAttr
{
    const char* name;
    void* data;
    uint32_t item_size;
    uint32_t item_count;
} DvzStockMarkerAttr;

bool _stock_range(const void* p, uint64_t bytes, size_t alignment);
bool _stock_span(const void* p, uint64_t bytes, uint64_t expected, size_t alignment);
bool _stock_output_header(
    DvzVisual** out, const DvzScene* scene, const void* desc, uint32_t desc_size,
    size_t alignment);
bool _stock_output_clear(
    DvzVisual** out, const void* const* inputs, const uint64_t* lengths, uint32_t count);
DvzVisual* _stock_marker_publish(
    DvzScene* scene, DvzStockMarkerOwned* owned, const DvzStockMarkerAttr* attrs, uint32_t count);

void _stock_marker_reset(DvzVisual* visual);
bool _stock_marker_sealed(const DvzVisual* visual);
const char* _stock_marker_error(const DvzVisual* visual);
bool _stock_marker_lowering(const DvzVisual* visual, DvzVisualLowering* out);
bool _stock_marker_bounds(const DvzVisual* visual, DvzBounds* out, bool* force_3d);
bool _stock_marker_desc(
    DvzFramePlanEmitter*, const DvzFramePlanVisualMeta*, DvzSceneVisualDesc*, const char**);
bool _stock_marker_pipeline(
    const DvzSceneVisualDesc*, bool, bool, bool, DvzAlphaMode, DvzControllerMode,
    DvzSceneShaderFormat, DvzSceneVisualPipelineDesc*);
bool _stock_marker_shader(
    const DvzSceneVisualDesc*, bool, bool, const char*, DvzSceneVisualShaderDesc*);
bool _stock_marker_draw(const DvzSceneVisualDesc*, DvzSceneShaderFormat, DvzSceneVisualDrawDesc*);
bool _stock_marker_bind(const DvzSceneVisualDesc*, DvzControllerMode, DvzSceneVisualBindDesc*);
bool _stock_marker_attach(const DvzPanel*, const DvzPanelAttach*);
const double* _stock_marker_origin(const DvzVisual*);
bool _stock_marker_stage(
    const DvzFigure*, const DvzPanel*, const DvzPanelAttach*, const DvzVisualAttachDrawFacts*);
