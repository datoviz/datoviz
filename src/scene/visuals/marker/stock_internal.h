/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */
#pragma once
#include "registry/registry.h"
#include "scene_emit/visual_lowering.h"

typedef struct DvzStockMarkerOwned
{
    DvzStockMarkerDescV1 desc;
    double origin[2];
    void* snapshot;
} DvzStockMarkerOwned;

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
