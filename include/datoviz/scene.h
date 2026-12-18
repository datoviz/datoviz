/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene                                                                                        */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stddef.h>

#include "datoviz/common/macros.h"
#include "datoviz/common/types.h"
#include "datoviz/drp2/packet.h"
#include "datoviz/geom/types.h"
#include "scene/annotation.h"
#include "scene/animation.h"
#include "scene/arcball.h"
#include "scene/camera.h"
#include "scene/calendar.h"
#include "scene/enums.h"
#include "scene/field.h"
#include "scene/fly.h"
#include "scene/frame_plan.h"
#include "scene/frame_packets.h"
#include "scene/interaction.h"
#include "scene/overlay.h"
#include "scene/panzoom.h"
#include "scene/plot.h"
#include "scene/scale.h"
#include "scene/text.h"
#include "scene/turntable.h"
#include "scene/types.h"



EXTERN_C_ON

/*************************************************************************************************/
/*  Scene lifecycle                                                                              */
/*************************************************************************************************/

/**
 * Create a scene.
 *
 * @return the scene
 */
DVZ_EXPORT DvzScene* dvz_scene(void);


/**
 * Return the process-unique identity of a scene.
 *
 * DvzId is a fixed-width opaque identity. It is stable for the Datoviz object lifetime and is
 * independent from DRP2 ids, backend handles, and adapter protocol ids. Scene identities are not
 * reused during the process lifetime, but are not persistent across process restart, serialization,
 * or replay.
 *
 * @param scene the scene
 * @return the process-unique scene identity, or DVZ_ID_NONE when scene is NULL
 */
DVZ_EXPORT DvzId dvz_scene_id(const DvzScene* scene);


/**
 * Return the number of unoccupied visual object slots.
 *
 * The caller must serialize access to the live scene. This read reserves no slots.
 *
 * @param scene the scene
 * @return the available slot count or zero for a null or detached owner
 */
DVZ_EXPORT uint32_t dvz_scene_visual_slots_remaining(const DvzScene* scene);


/**
 * Set the scene font defaults used by text objects without an explicit font.
 *
 * The scene copies the descriptor values, but string pointers remain borrowed and must outlive
 * any later default-font resolution that uses them.
 *
 * @param scene the scene
 * @param defaults font defaults, or NULL for dvz_font_defaults()
 * @return DVZ_OK when the defaults were accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scene_set_font_defaults(DvzScene* scene, const DvzFontDefaults* defaults);


/**
 * Return the scene font defaults.
 *
 * @param scene the scene
 * @return the scene font defaults, or dvz_font_defaults() when scene is NULL
 */
DVZ_EXPORT DvzFontDefaults dvz_scene_font_defaults(const DvzScene* scene);


/**
 * Set the runtime capability snapshot used for frame planning.
 *
 * @param scene the scene
 * @param caps the capability snapshot
 * @return DVZ_OK when the capabilities were accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scene_set_capabilities(DvzScene* scene, const DvzCapabilitySnapshot* caps);


/**
 * Destroy a scene and all objects it owns.
 *
 * @param scene the scene
 */
DVZ_EXPORT void dvz_scene_destroy(DvzScene* scene);


/**
 * Return default options for one scene-owned light type.
 *
 * Ambient lights default to white linear color at intensity `0.15`. Directional lights default to
 * white linear color at intensity `1` with direction `(-0.45, 0.35, 0.82)` normalized.
 *
 * @param type the light type
 * @return default light descriptor
 */
DVZ_EXPORT DvzLightDesc dvz_light_desc(DvzLightType type);


/**
 * Create a reusable scene-owned light.
 *
 * The initial active types are ambient and directional. Directional vectors are normalized during
 * validation. The scene destroys every remaining light automatically.
 *
 * @param scene the owning scene
 * @param desc the light descriptor
 * @return the light, or NULL on validation or capacity failure
 */
DVZ_EXPORT DvzLight* dvz_light(DvzScene* scene, const DvzLightDesc* desc);


/**
 * Replace all semantic fields of a scene-owned light.
 *
 * Every panel referencing the light is invalidated after a successful update.
 *
 * @param light the light
 * @param desc the replacement descriptor
 * @return DVZ_OK on success, DVZ_ERROR on validation failure
 */
DVZ_EXPORT DvzResult dvz_light_set_desc(DvzLight* light, const DvzLightDesc* desc);


/**
 * Set a light's linear RGB color.
 *
 * @param light the light
 * @param color finite nonnegative linear RGB values
 * @return DVZ_OK on success, DVZ_ERROR on validation failure
 */
DVZ_EXPORT DvzResult dvz_light_set_color(DvzLight* light, const float color[3]);


/**
 * Set a light's nonnegative intensity.
 *
 * @param light the light
 * @param intensity finite nonnegative intensity
 * @return DVZ_OK on success, DVZ_ERROR on validation failure
 */
DVZ_EXPORT DvzResult dvz_light_set_intensity(DvzLight* light, float intensity);


/**
 * Set and normalize a directional light vector pointing toward the light source.
 *
 * @param light the directional light
 * @param direction finite nonzero world-space direction
 * @return DVZ_OK on success, DVZ_ERROR on validation or type failure
 */
DVZ_EXPORT DvzResult dvz_light_set_direction(DvzLight* light, const float direction[3]);


/**
 * Destroy a scene-owned light and remove it from every affected panel light set.
 *
 * @param light the light
 */
DVZ_EXPORT void dvz_light_destroy(DvzLight* light);


/**
 * Return the scene's default ambient light, if it remains active.
 *
 * @param scene the scene
 * @return the default ambient light, or NULL
 */
DVZ_EXPORT DvzLight* dvz_scene_default_ambient(DvzScene* scene);


/**
 * Return the scene's default directional light, if it remains active.
 *
 * @param scene the scene
 * @return the default directional light, or NULL
 */
DVZ_EXPORT DvzLight* dvz_scene_default_directional(DvzScene* scene);


/**
 * Serialize the scene to a JSON string.
 *
 * The JSON document contains the full scene graph: figures, panels, visuals, and attribute data
 * (base64-encoded). The caller must free the returned string with dvz_scene_json_destroy().
 *
 * @param scene the scene
 * @return an owned NUL-terminated JSON string, or NULL on failure
 */
DVZ_EXPORT char* dvz_scene_json(const DvzScene* scene);


/**
 * Free a JSON string returned by dvz_scene_json().
 *
 * @param json the JSON string
 */
DVZ_EXPORT void dvz_scene_json_destroy(char* json);



/*************************************************************************************************/
/*  Figure                                                                                       */
/*************************************************************************************************/

/**
 * Create a figure (output layout container) owned by the scene.
 *
 * @param scene the scene
 * @param width width in logical pixels (0 = inherit from window)
 * @param height height in logical pixels (0 = inherit from window)
 * @param flags creation flags
 * @return the figure
 */
DVZ_EXPORT DvzFigure* dvz_figure(DvzScene* scene, uint32_t width, uint32_t height,
                                  uint32_t flags);


/**
 * Return the scene-local identity of a figure.
 *
 * @param figure the figure
 * @return the scene-local identity, or DVZ_ID_NONE when figure is NULL
 */
DVZ_EXPORT DvzId dvz_figure_id(const DvzFigure* figure);


/**
 * Return the scene that owns a figure.
 *
 * @param figure the figure
 * @return the owning scene, or NULL
 */
DVZ_EXPORT DvzScene* dvz_figure_scene(DvzFigure* figure);


/**
 * Update a figure logical size.
 *
 * @param figure the figure
 * @param width width in logical pixels
 * @param height height in logical pixels
 * @return DVZ_OK when the size was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_figure_resize(DvzFigure* figure, uint32_t width, uint32_t height);


/**
 * Return a figure logical size.
 *
 * @param figure the figure
 * @param out_width output width in logical pixels, may be NULL
 * @param out_height output height in logical pixels, may be NULL
 */
DVZ_EXPORT void
dvz_figure_size(const DvzFigure* figure, uint32_t* out_width, uint32_t* out_height);


/**
 * Set a fixed logical-pixel reservation around one figure's content area.
 *
 * Panels and grids resolve inside the remaining content rectangle. Pass NULL to reset every side
 * to zero.
 *
 * @param figure the figure
 * @param reserve pixel reservation descriptor, or NULL for zero reserve
 * @return DVZ_OK if the reservation was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_figure_set_reserve(DvzFigure* figure, const DvzPanelReserve* reserve);


/**
 * Return one figure's current content-area reservation.
 *
 * @param figure the figure
 * @param out output pixel reservation
 * @return whether the reservation was written
 */
DVZ_EXPORT bool dvz_figure_get_reserve(const DvzFigure* figure, DvzPanelReserve* out);


/**
 * Convert a host-window logical pointer position to figure layout coordinates.
 *
 * Raw input events keep backend/window logical coordinates. Scene, panel, and query helpers use
 * figure layout coordinates. When a valid host-window size is supplied, this function maps the
 * position by the figure/window size ratio; otherwise it falls back to the supplied content scale
 * values, or identity scale when no scale is available.
 *
 * @param figure the figure
 * @param window_x pointer x position in host-window logical coordinates
 * @param window_y pointer y position in host-window logical coordinates
 * @param window_width logical host-window width, or zero when unknown
 * @param window_height logical host-window height, or zero when unknown
 * @param content_scale_x horizontal content scale fallback
 * @param content_scale_y vertical content scale fallback
 * @param out_x output x position in figure layout coordinates
 * @param out_y output y position in figure layout coordinates
 * @return whether the output coordinates were written
 */
DVZ_EXPORT bool dvz_figure_window_to_layout(
    const DvzFigure* figure, float window_x, float window_y, float window_width,
    float window_height, float content_scale_x, float content_scale_y, float* out_x,
    float* out_y);


/**
 * Set the figure color pipeline used by app/offscreen rendering.
 *
 * The default is DVZ_COLOR_PIPELINE_LINEAR_SRGB. DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND is an
 * opt-in compatibility mode that blends semantic sRGB colors in display space.
 *
 * @param figure the figure
 * @param pipeline the color pipeline
 * @return DVZ_OK when the pipeline was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_figure_set_color_pipeline(
    DvzFigure* figure, DvzColorPipeline pipeline);


/**
 * Return the figure color pipeline used by app/offscreen rendering.
 *
 * @param figure the figure
 * @return the figure color pipeline
 */
DVZ_EXPORT DvzColorPipeline dvz_figure_color_pipeline(const DvzFigure* figure);


/**
 * Create a retained grid layout object owned by a figure.
 *
 * Rows and columns default to weight-based sizing with weight 1.0. Grid margins and gutters
 * default to zero logical pixels.
 *
 * @param figure the figure
 * @param rows number of rows
 * @param cols number of columns
 * @return the grid, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzGrid* dvz_figure_grid(DvzFigure* figure, uint32_t rows, uint32_t cols);


/**
 * Destroy a retained figure-owned grid layout object.
 *
 * Grid-owned panels are detached from the grid and remain valid as free-placement panels at their
 * last resolved descriptors.
 *
 * @param grid the grid
 */
DVZ_EXPORT void dvz_grid_destroy(DvzGrid* grid);


/**
 * Set fixed logical-pixel margins around one grid.
 *
 * @param grid the grid
 * @param margins grid margins, or NULL for zero margins
 * @return DVZ_OK if the margins were accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_grid_set_margins(DvzGrid* grid, const DvzPanelReserve* margins);


/**
 * Set fixed logical-pixel gutters between grid columns and rows.
 *
 * @param grid the grid
 * @param x_px horizontal gutter in logical pixels
 * @param y_px vertical gutter in logical pixels
 * @return DVZ_OK if the gutters were accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_grid_set_gutter(DvzGrid* grid, float x_px, float y_px);


/**
 * Set one grid column size.
 *
 * @param grid the grid
 * @param col zero-based column index
 * @param mode size mode
 * @param value weight or fixed logical-pixel size
 * @return DVZ_OK if the size was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult
dvz_grid_set_col_size(DvzGrid* grid, uint32_t col, DvzGridSizeMode mode, float value);


/**
 * Set one grid row size.
 *
 * @param grid the grid
 * @param row zero-based row index
 * @param mode size mode
 * @param value weight or fixed logical-pixel size
 * @return DVZ_OK if the size was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult
dvz_grid_set_row_size(DvzGrid* grid, uint32_t row, DvzGridSizeMode mode, float value);


/**
 * Resolve one grid cell into a normalized figure-content panel rectangle.
 *
 * @param grid the grid
 * @param width figure width in logical pixels
 * @param height figure height in logical pixels
 * @param cell zero-based cell and span
 * @param out output normalized panel rectangle
 * @return whether the cell was resolved
 */
DVZ_EXPORT bool dvz_grid_resolve(
    const DvzGrid* grid, uint32_t width, uint32_t height, DvzGridCell cell,
    DvzPanelDesc* out);


/**
 * Set how a grid resolves its cells and the reserves of its panels.
 *
 * With DVZ_GRID_ALIGN_RESERVES the grid is an alignment group. Every emitted frame, the engine
 * measures the axis text of each grid panel with the drawing font, gives every row and column
 * boundary the largest band its panels need, and sizes weighted tracks so their plot extents are
 * proportional to their weights. Plots in one row share their top and bottom edges; plots in one
 * column share their left and right edges. Grid margins are the outer padding, gutters the
 * interior spacing; interior edges get no constant edge reserve. With a zero gutter, plots touch
 * when no spine or guide text sits on their shared edge; a spine there separates them by its
 * width. End tick labels that pass a plot end widen that edge so they are not cut. Bands grow at
 * once and shrink only when the grid's views stop moving. DVZ_GRID_ALIGN_NONE (the default)
 * keeps the per-panel reserves.
 *
 * @param grid the grid
 * @param align grid layout mode
 * @return DVZ_OK if the mode was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_grid_set_align(DvzGrid* grid, DvzGridAlign align);


/**
 * Return how a grid resolves its cells and panel reserves.
 *
 * @param grid the grid
 * @return grid layout mode, or DVZ_GRID_ALIGN_NONE for NULL
 */
DVZ_EXPORT DvzGridAlign dvz_grid_get_align(const DvzGrid* grid);


/**
 * Create a grid-owned panel for one cell.
 *
 * @param grid the grid
 * @param row zero-based row index
 * @param col zero-based column index
 * @return the panel, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzPanel* dvz_grid_panel(DvzGrid* grid, uint32_t row, uint32_t col);


/**
 * Create a grid-owned panel spanning contiguous cells.
 *
 * @param grid the grid
 * @param row zero-based origin row index
 * @param col zero-based origin column index
 * @param row_span number of rows covered by the panel
 * @param col_span number of columns covered by the panel
 * @return the panel, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzPanel* dvz_grid_panel_span(
    DvzGrid* grid, uint32_t row, uint32_t col, uint32_t row_span, uint32_t col_span);


/**
 * Destroy a figure.
 *
 * @param figure the figure
 */
DVZ_EXPORT void dvz_figure_destroy(DvzFigure* figure);


/**
 * Return the type of a scene-owned controller.
 *
 * @param controller the controller
 * @return the controller type, or DVZ_CONTROLLER_TYPE_NONE
 */
DVZ_EXPORT DvzControllerType dvz_controller_type(const DvzController* controller);


/**
 * Destroy a scene-owned controller.
 *
 * Panels borrowing the controller are detached. Controller payload accessors return borrowed
 * handles and must not be destroyed separately.
 *
 * @param controller the controller
 */
DVZ_EXPORT void dvz_controller_destroy(DvzController* controller);


/**
 * Create a scene-owned controller state link.
 *
 * Links propagate selected semantic state components from a source controller to a distinct target
 * controller in the same scene. The first supported link mode is one-way propagation between
 * controllers of the same family.
 *
 * A link group shares one axis scale per linked dimension. Linking two panels whose axis scales
 * differ on a dimension the link shares (pan, zoom, or that dimension's extent) is refused;
 * set the same scale on both panels first.
 *
 * @param scene the scene
 * @param source the source controller
 * @param target the target controller
 * @param components bitmask of DvzControllerLinkComponent values
 * @param mode link propagation mode
 * @return the scene-owned link handle, or NULL on validation error
 */
DVZ_EXPORT DvzControllerLink* dvz_controller_link(
    DvzScene* scene, DvzController* source, DvzController* target, uint32_t components,
    DvzControllerLinkMode mode);


/**
 * Destroy a scene-owned controller state link.
 *
 * @param link the link
 */
DVZ_EXPORT void dvz_controller_link_destroy(DvzControllerLink* link);


/**
 * Return the panzoom payload of a panzoom controller.
 *
 * @param controller the controller
 * @return the borrowed panzoom payload, or NULL for the wrong family
 */
DVZ_EXPORT DvzPanzoom* dvz_controller_panzoom(DvzController* controller);


/**
 * Return the arcball payload of an arcball controller.
 *
 * @param controller the controller
 * @return the borrowed arcball payload, or NULL for the wrong family
 */
DVZ_EXPORT DvzArcball* dvz_controller_arcball(DvzController* controller);


/**
 * Return the fly payload of a fly controller.
 *
 * @param controller the controller
 * @return the borrowed fly payload, or NULL for the wrong family
 */
DVZ_EXPORT DvzFly* dvz_controller_fly(DvzController* controller);


/**
 * Return the turntable payload of a turntable controller.
 *
 * @param controller the controller
 * @return the borrowed turntable payload, or NULL for the wrong family
 */
DVZ_EXPORT DvzTurntable* dvz_controller_turntable(DvzController* controller);


/**
 * Validate retained figure state without emitting a frame.
 *
 * This checks panel layout, panel attachments, visual-local invariants, and retained scene rules
 * that can be evaluated without backend resources. Pass NULL for `caps` to use default
 * capabilities.
 *
 * @param figure the figure
 * @param caps optional capability snapshot
 * @param report output diagnostic report (nullable)
 * @return whether the retained figure state is valid
 */
DVZ_EXPORT bool dvz_figure_validate(
    const DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report);


/**
 * Emit an immutable frame artifact from a retained figure.
 *
 * The artifact owns the DRP2 command stream snapshot, frozen upload payload bytes, and split packet
 * spans for one frame. Retained scene mutation is legal immediately after successful artifact
 * creation and affects only later artifacts.
 *
 * @param figure the figure
 * @param caps the capability snapshot (nullable — defaults applied if NULL)
 * @param report output diagnostic report (nullable)
 * @param cfg the emission configuration (nullable — defaults applied if NULL)
 * @return an owned frame artifact, or NULL on failure
 */
DVZ_EXPORT DvzSceneFrameArtifact* dvz_figure_emit_frame(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg);


/**
 * Destroy a frame artifact.
 *
 * @param artifact the frame artifact
 */
DVZ_EXPORT void dvz_scene_frame_artifact_destroy(DvzSceneFrameArtifact* artifact);


/**
 * Return the artifact status.
 *
 * @param artifact the frame artifact
 * @return the artifact status
 */
DVZ_EXPORT DvzSceneFrameArtifactStatus dvz_scene_frame_artifact_status(
    const DvzSceneFrameArtifact* artifact);


/**
 * Return the artifact-owned DRP2 command stream snapshot.
 *
 * @param artifact the frame artifact
 * @return a borrowed immutable stream snapshot, or NULL
 */
DVZ_EXPORT const DvzDrp2CommandStream*
dvz_scene_frame_artifact_stream(const DvzSceneFrameArtifact* artifact);


/**
 * Serialize the artifact stream snapshot to DRP2 JSON.
 *
 * The returned string is owned by the caller and should be released with
 * dvz_drp2_stream_json_destroy().
 *
 * @param artifact the frame artifact
 * @param name optional stream name
 * @return an owned JSON string, or NULL
 */
DVZ_EXPORT char* dvz_scene_frame_artifact_json(
    const DvzSceneFrameArtifact* artifact, const char* name);


/**
 * Return the retained resource version associated with an artifact.
 *
 * @param artifact the frame artifact
 * @return the retained resource version
 */
DVZ_EXPORT uint64_t dvz_scene_frame_artifact_resource_version(
    const DvzSceneFrameArtifact* artifact);


/**
 * Return the frame index associated with an artifact.
 *
 * @param artifact the frame artifact
 * @return the frame index
 */
DVZ_EXPORT uint64_t dvz_scene_frame_artifact_frame_index(const DvzSceneFrameArtifact* artifact);


/**
 * Return one encoded packet span and companion payload arena from the frame artifact.
 *
 * Empty phases return true with NULL packet and zero sizes. Returned spans are borrowed from the
 * artifact and remain valid only until artifact destruction.
 *
 * @param artifact the frame artifact
 * @param kind setup, update, or frame
 * @param packet output borrowed packet pointer
 * @param packet_size output packet byte size
 * @param arena output borrowed payload arena pointer
 * @param arena_size output arena byte size
 * @return whether `kind` is valid and outputs were populated
 */
DVZ_EXPORT bool dvz_scene_frame_artifact_get_packet(
    const DvzSceneFrameArtifact* artifact, DvzDrp2PacketKind kind, const void** packet,
    uint64_t* packet_size, const void** arena, uint64_t* arena_size);


/**
 * Execute queued query requests for one figure through the DRP2 runtime.
 *
 * @param figure the figure
 * @param runtime the DRP2 runtime
 * @param caps the capability snapshot, or NULL for defaults
 * @return the number of requests that were consumed from the scene queues
 */
DVZ_EXPORT uint32_t dvz_figure_process_queries(
    DvzFigure* figure, DvzDrp2Runtime* runtime, const DvzCapabilitySnapshot* caps);



/*************************************************************************************************/
/*  Panel                                                                                        */
/*************************************************************************************************/

/**
 * Return default panel MSAA options.
 *
 * @return MSAA descriptor with 4x samples and alpha-to-coverage enabled
 */
DVZ_EXPORT DvzMsaaDesc dvz_msaa_desc(void);


/**
 * Return the render scopes that panel MSAA covers in this build.
 *
 * Adapters can test `DVZ_MSAA_SCOPE_SOURCE_PAINT` before they advertise antialiased fills for
 * panels that use `DVZ_PANEL_PAINT_ORDER_SOURCE`. A panel still renders single-sample when it
 * uses WBOIT, depth peeling, EDL or depth-tested blending, or when the runtime supports only one
 * sample; panel emission reports a warning in those cases.
 *
 * @return bit mask of `DvzMsaaScope` flags
 */
DVZ_EXPORT uint32_t dvz_msaa_supported_scopes(void);


/**
 * Return the default panel descriptor.
 *
 * @return full-figure panel descriptor
 */
DVZ_EXPORT DvzPanelDesc dvz_panel_desc(void);


/**
 * Create a panel inside a figure.
 *
 * @param figure the figure
 * @param desc panel position and size in normalized [0, 1] figure coordinates, or NULL for defaults
 * @return the panel
 */
DVZ_EXPORT DvzPanel* dvz_panel(DvzFigure* figure, const DvzPanelDesc* desc);


/**
 * Return the scene-local identity of a panel.
 *
 * @param panel the panel
 * @return the scene-local identity, or DVZ_ID_NONE when panel is NULL
 */
DVZ_EXPORT DvzId dvz_panel_id(const DvzPanel* panel);


/**
 * Return the number of unoccupied visual attachment slots.
 *
 * The caller must serialize access to the live panel. This read reserves no slots.
 *
 * @param panel the panel
 * @return the available slot count or zero for a null or detached owner
 */
DVZ_EXPORT uint32_t dvz_panel_visual_slots_remaining(const DvzPanel* panel);


/**
 * Update a panel rectangle in normalized figure-content coordinates.
 *
 * Changing the descriptor updates panel viewport/scissor state on the next emit and marks
 * layout-dependent adornments dirty.
 *
 * @param panel the panel
 * @param desc panel position and size in normalized [0, 1] figure-content coordinates
 * @return DVZ_OK on success, DVZ_ERROR on validation error
 */
DVZ_EXPORT DvzResult dvz_panel_set_desc(DvzPanel* panel, const DvzPanelDesc* desc);


/**
 * Create a panel that fills the whole figure.
 *
 * @param figure the figure
 * @return the panel
 */
DVZ_EXPORT DvzPanel* dvz_panel_full(DvzFigure* figure);


/**
 * Replace a panel's ordered light set.
 *
 * At most `DVZ_SCENE_MAX_PANEL_LIGHTS` active same-scene lights may be supplied. An empty set is
 * explicit and disables lighting contributions. The complete candidate is validated before the
 * current set changes.
 *
 * @param panel the panel
 * @param lights ordered light handles, or NULL when count is zero
 * @param count number of light handles
 * @return DVZ_OK on success, DVZ_ERROR on validation failure
 */
DVZ_EXPORT DvzResult
dvz_panel_set_lights(DvzPanel* panel, DvzLight* const* lights, uint32_t count);


/**
 * Restore a panel's inherited scene-default light set.
 *
 * @param panel the panel
 * @return DVZ_OK on success, DVZ_ERROR when the panel is inactive
 */
DVZ_EXPORT DvzResult dvz_panel_reset_lights(DvzPanel* panel);


/**
 * Set a fixed pixel reservation around one panel's plot area.
 *
 * This is an advanced/manual plot-space override in logical pixels. Bare panels are edge-to-edge by
 * default, while attached axes, colorbars, and legends normally reserve their own bands. Pass NULL
 * to reset the manual reserve to zero.
 *
 * @param panel the panel
 * @param reserve pixel reservation descriptor, or NULL for zero reserve
 * @return DVZ_OK if the reservation was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_reserve(DvzPanel* panel, const DvzPanelReserve* reserve);


/**
 * Return one panel's current resolved pixel reservation.
 *
 * The returned reserve includes the manual base reserve plus automatic attached adornment
 * reserves, raised to the per-edge minimum. In an aligned grid it is the band applied to each
 * edge.
 *
 * @param panel the panel
 * @param out output pixel reservation
 * @return whether the reservation was written
 */
DVZ_EXPORT bool dvz_panel_get_reserve(const DvzPanel* panel, DvzPanelReserve* out);


/**
 * Set a per-edge lower bound for one panel's resolved reserve.
 *
 * Each edge of the resolved reserve is at least the matching minimum, in aligned and non-aligned
 * panels alike. Use it for explicit source margins that must not shrink. Pass NULL to reset every
 * side to zero.
 *
 * @param panel the panel
 * @param min_reserve per-edge minimum reserve in logical pixels, or NULL for zero
 * @return DVZ_OK if the minimum was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult
dvz_panel_set_min_reserve(DvzPanel* panel, const DvzPanelReserve* min_reserve);


/**
 * Reserve room for moving numeric tick labels in an externally navigated aligned grid.
 *
 * Enable before the first interactive frame when the host changes axis domains directly.
 * The measured bands allow signed two-digit labels and either end of the current tick set.
 * Wider labels can still grow the bands. Native panzoom controllers do this automatically.
 *
 * @param panel the panel
 * @param enabled whether the host navigates the panel
 * @return DVZ_OK on success, DVZ_ERROR for a null panel
 */
DVZ_EXPORT DvzResult dvz_panel_set_navigation_reserve(DvzPanel* panel, bool enabled);


/**
 * Return one panel's per-edge minimum reserve.
 *
 * @param panel the panel
 * @param out output minimum reserve
 * @return whether the minimum was written
 */
DVZ_EXPORT bool dvz_panel_get_min_reserve(const DvzPanel* panel, DvzPanelReserve* out);


/**
 * Return the measured guide bands of a panel in an aligned grid.
 *
 * The band is the space each edge's guides need, without minimums, alignment or aspect slack:
 * the spine, outward ticks, measured tick labels, axis label and offset text, the title, attached
 * colorbars and legends, and the manual base reserve. The overhang is how far end tick labels
 * extend along an axis past each plot end. Values come from the last emitted frame, in logical
 * pixels.
 *
 * @param panel the panel
 * @param out_band output band per edge, or NULL
 * @param out_overhang output end-label overhang per edge, or NULL
 * @return whether a measurement exists for this panel
 */
DVZ_EXPORT bool dvz_panel_natural_reserve(
    const DvzPanel* panel, DvzPanelReserve* out_band, DvzPanelReserve* out_overhang);


/**
 * Give one panel's plot rectangle a fixed width/height ratio.
 *
 * After reserves and grid alignment, the plot rectangle shrinks to the largest box with this ratio
 * and is placed by the anchor fractions inside the remaining space. This changes the plot box, not
 * the data limits (compare DVZ_PANEL_VIEW2D_ASPECT_EQUAL). Shrunk edges no longer align with grid
 * neighbours; dvz_panel_layout_flags() reports DVZ_PANEL_LAYOUT_ASPECT_SHRUNK.
 *
 * @param panel the panel
 * @param width_over_height plot width divided by plot height, or 0 to disable
 * @param anchor_x horizontal anchor in [0, 1]: 0 left, 0.5 centre, 1 right
 * @param anchor_y vertical anchor in [0, 1]: 0 top, 0.5 centre, 1 bottom
 * @return DVZ_OK if the aspect was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_plot_aspect(
    DvzPanel* panel, float width_over_height, float anchor_x, float anchor_y);


/**
 * Return the layout status of one panel after the last resolution.
 *
 * @param panel the panel
 * @return a bitmask of DvzPanelLayoutFlags, or 0 for NULL
 */
DVZ_EXPORT uint32_t dvz_panel_layout_flags(const DvzPanel* panel);


/**
 * Set a fixed pixel padding inside one panel's outer rectangle.
 *
 * Padding is applied before reserves are resolved: the padded inner panel rectangle contains both
 * the plot rectangle and reserved adornment bands. Use padding for simple inset spacing; attached
 * adornments normally manage reserve bands themselves. Pass NULL to reset every side to zero.
 *
 * @param panel the panel
 * @param padding pixel padding descriptor, or NULL for zero padding
 * @return DVZ_OK if the padding was accepted, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_padding(DvzPanel* panel, const DvzPanelReserve* padding);


/**
 * Return one panel's fixed pixel padding.
 *
 * @param panel the panel
 * @param out output pixel padding
 * @return whether the padding was written
 */
DVZ_EXPORT bool dvz_panel_get_padding(const DvzPanel* panel, DvzPanelReserve* out);


/**
 * Return one panel's current inner rectangle in figure pixel coordinates.
 *
 * The inner rectangle is the panel outer rectangle after padding and before resolved reserve,
 * expressed in figure logical pixels.
 *
 * @param panel the panel
 * @param out output inner rectangle in logical pixels
 * @return whether the rectangle was written
 */
DVZ_EXPORT bool dvz_panel_inner_rect_px(const DvzPanel* panel, DvzRect* out);


/**
 * Return one panel's current plot rectangle in figure pixel coordinates.
 *
 * The plot rectangle is the panel outer rectangle after padding and resolved reserve, expressed in
 * figure logical pixels. Panel query positions remain panel-local logical pixels with origin at the
 * outer panel rectangle.
 *
 * @param panel the panel
 * @param out output plot rectangle in logical pixels
 * @return whether the rectangle was written
 */
DVZ_EXPORT bool dvz_panel_plot_rect_px(const DvzPanel* panel, DvzRect* out);


/**
 * Resolve an immutable snapshot of one panel's current frame geometry and coarse revisions.
 *
 * The returned object owns a copy of the resolved frame info and remains immutable until released.
 * It is an inspection contract only: resolving a frame does not emit, render, or mutate visual
 * resources. Later panel, figure, view, or guide edits produce different revision values in later
 * snapshots, but do not alter snapshots already returned to the caller.
 *
 * @param panel the panel
 * @return owned panel frame snapshot, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzPanelFrameSnapshot* dvz_panel_resolve_frame(DvzPanel* panel);


/**
 * Return a snapshot identity.
 *
 * @param snapshot the panel frame snapshot
 * @return scene-local snapshot identity, or DVZ_ID_NONE when snapshot is NULL
 */
DVZ_EXPORT DvzId dvz_panel_frame_id(const DvzPanelFrameSnapshot* snapshot);


/**
 * Copy immutable panel frame information out of a snapshot.
 *
 * @param snapshot the panel frame snapshot
 * @param out output frame information
 * @return whether the information was copied
 */
DVZ_EXPORT bool dvz_panel_frame_info(
    const DvzPanelFrameSnapshot* snapshot, DvzPanelFrameInfo* out);


/**
 * Return the number of first-class guide layout records in a frame snapshot.
 *
 * Guide layouts describe retained adornment boxes such as axes, axis text, guide lines, guide
 * spans, colorbars, and legends in figure logical pixels.
 *
 * @param snapshot the panel frame snapshot
 * @return guide layout count, or 0 when snapshot is NULL
 */
DVZ_EXPORT uint32_t dvz_panel_frame_guide_count(const DvzPanelFrameSnapshot* snapshot);


/**
 * Copy one first-class guide layout record by index.
 *
 * `out->struct_size` selects the copied size: 0 or sizeof(DvzGuideLayout) copies every field,
 * DVZ_GUIDE_LAYOUT_SIZE_V0 copies the fields before the appended axis identity; any other value
 * is refused. On success `out->struct_size` holds the copied size.
 *
 * @param snapshot the panel frame snapshot
 * @param index guide layout index
 * @param out output guide layout
 * @return whether the guide layout was copied
 */
DVZ_EXPORT bool dvz_panel_frame_guide_layout(
    const DvzPanelFrameSnapshot* snapshot, uint32_t index, DvzGuideLayout* out);


/**
 * Return the topmost first-class guide layout containing a figure logical-pixel point.
 *
 * `out->struct_size` selects the copied size as in dvz_panel_frame_guide_layout(), with
 * DVZ_GUIDE_HIT_SIZE_V0 as the short size.
 *
 * @param snapshot the panel frame snapshot
 * @param x_px x coordinate in figure logical pixels
 * @param y_px y coordinate in figure logical pixels
 * @param out output hit record
 * @return whether a guide layout contained the point
 */
DVZ_EXPORT bool dvz_panel_frame_guide_hit(
    const DvzPanelFrameSnapshot* snapshot, float x_px, float y_px, DvzGuideHit* out);


/**
 * Return the number of rendered contribution records in a frame snapshot.
 *
 * Contributions tie durable guide identities to generated visual identities.
 *
 * @param snapshot the panel frame snapshot
 * @return contribution count, or 0 when snapshot is NULL
 */
DVZ_EXPORT uint32_t dvz_panel_frame_contribution_count(const DvzPanelFrameSnapshot* snapshot);


/**
 * Copy one rendered contribution record by index.
 *
 * @param snapshot the panel frame snapshot
 * @param index rendered contribution index
 * @param out output contribution
 * @return whether the contribution was copied
 */
DVZ_EXPORT bool dvz_panel_frame_contribution(
    const DvzPanelFrameSnapshot* snapshot, uint32_t index, DvzRenderedContribution* out);


/**
 * Retain one panel frame snapshot.
 *
 * @param snapshot the panel frame snapshot
 */
DVZ_EXPORT void dvz_panel_frame_ref(DvzPanelFrameSnapshot* snapshot);


/**
 * Release one panel frame snapshot.
 *
 * @param snapshot the panel frame snapshot
 */
DVZ_EXPORT void dvz_panel_frame_unref(DvzPanelFrameSnapshot* snapshot);


/**
 * Convert one 2D point between explicit panel coordinate spaces.
 *
 * Figure, panel, inner, and plot pixel spaces use logical pixels. Panel pixels are local to the
 * outer panel rectangle and match `dvz_panel_query_px()` coordinates. DATA coordinates use the
 * current visible data domain. VIEW coordinates are the visual coordinates used by visuals attached
 * with `DVZ_VISUAL_COORD_VIEW`.
 *
 * @param panel the panel
 * @param from source coordinate space
 * @param to destination coordinate space
 * @param in input point
 * @param out output point
 * @return whether the conversion was supported and finite
 */
DVZ_EXPORT bool dvz_panel_transform_point(
    DvzPanel* panel, DvzPanelCoordSpace from, DvzPanelCoordSpace to, const double in[2],
    double out[2]);


/**
 * Convert a position in a pixel or VIEW coordinate space to panel DATA coordinates.
 *
 * On a panel with a coordinate projection the conversion inverts the affine fit, the projection
 * and the scales in float64: POLAR returns (theta, r) with theta in
 * `[theta_min, theta_min + 2 pi)` of the angle domain, and `(theta_min, r_origin)` at the pole.
 *
 * @param panel the panel
 * @param from source coordinate space
 * @param in input point
 * @param out_data output data point
 * @return whether the conversion was supported and finite
 */
DVZ_EXPORT bool dvz_panel_position_to_data(
    DvzPanel* panel, DvzPanelCoordSpace from, const double in[2], double out_data[2]);


/**
 * Convert a panel DATA point to a position in another panel coordinate space.
 *
 * On a panel with a coordinate projection the point goes through the scales, the projection and
 * the affine fit; points outside the projection's domain (POLAR `r < r_origin`) fail.
 *
 * @param panel the panel
 * @param to destination coordinate space
 * @param data input data point
 * @param out output point
 * @return whether the conversion was supported and finite
 */
DVZ_EXPORT bool dvz_panel_data_to_position(
    DvzPanel* panel, DvzPanelCoordSpace to, const double data[2], double out[2]);


/**
 * Queue a query at a DATA-coordinate point.
 *
 * @param panel the panel
 * @param x data x coordinate
 * @param y data y coordinate
 * @param request the request descriptor, or NULL for defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_panel_query_data(
    DvzPanel* panel, double x, double y, const DvzQueryRequest* request);


/**
 * Return the default panel-local placement descriptor.
 *
 * The default anchors a zero-sized widget to the panel top-left corner with no offset. Callers
 * normally override anchors, size, and offsets before resolving.
 *
 * @return default placement descriptor
 */
DVZ_EXPORT DvzPlacement dvz_placement(void);


/**
 * Return a fixed-size panel-corner placement descriptor.
 *
 * @param horizontal horizontal panel anchor
 * @param vertical vertical panel anchor
 * @param width_px widget width in logical pixels
 * @param height_px widget height in logical pixels
 * @param offset_x_px horizontal offset from the anchor in logical pixels
 * @param offset_y_px vertical offset from the anchor in logical pixels
 * @return placement descriptor
 */
DVZ_EXPORT DvzPlacement dvz_placement_panel_corner(
    DvzHorizontalAnchor horizontal, DvzVerticalAnchor vertical, float width_px, float height_px,
    float offset_x_px, float offset_y_px);


/**
 * Resolve a placement to a panel-local rectangle.
 *
 * `panel_rect` and `figure_rect` are expressed in logical figure pixels. Panel-space placements
 * resolve inside the panel; figure-space placements resolve inside the figure and are returned in
 * the panel's local coordinate system.
 *
 * @param placement placement descriptor
 * @param panel_rect panel rectangle in figure pixels
 * @param figure_rect figure rectangle in figure pixels, or NULL to use the panel rectangle
 * @param out output panel-local rectangle
 * @return whether the placement could be resolved
 */
DVZ_EXPORT bool dvz_placement_resolve(
    const DvzPlacement* placement, const DvzRect* panel_rect, const DvzRect* figure_rect,
    DvzRect* out);


/*************************************************************************************************/
/*  Orientation gizmo                                                                            */
/*************************************************************************************************/

/**
 * Return the default orientation-gizmo descriptor.
 *
 * @return default orientation-gizmo descriptor
 */
DVZ_EXPORT DvzOrientationGizmoDesc dvz_orientation_gizmo_desc(void);


/**
 * Create a passive orientation gizmo attached to one source panel.
 *
 * The gizmo observes the source panel's effective rendered orientation and displays it as a
 * fixed-size inset triad with lit mesh arrows, a central hub, and orientation rings.
 *
 * @param panel source panel
 * @param desc descriptor, or NULL for defaults
 * @return the orientation gizmo, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzOrientationGizmo* dvz_orientation_gizmo(
    DvzPanel* panel, const DvzOrientationGizmoDesc* desc);


/**
 * Destroy an orientation gizmo.
 *
 * @param gizmo the orientation gizmo
 */
DVZ_EXPORT void dvz_orientation_gizmo_destroy(DvzOrientationGizmo* gizmo);


/**
 * Set orientation-gizmo visibility.
 *
 * @param gizmo the orientation gizmo
 * @param visible whether the gizmo should be visible
 * @return DVZ_OK when the visibility was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_orientation_gizmo_set_visible(DvzOrientationGizmo* gizmo, bool visible);


/*************************************************************************************************/
/*  Reference grid                                                                               */
/*************************************************************************************************/

/**
 * Return the default reference-grid descriptor.
 *
 * @return default reference-grid descriptor
 */
DVZ_EXPORT DvzReferenceGridDesc dvz_reference_grid_desc(void);


/**
 * Create a retained plane-oriented reference grid attached to one panel.
 *
 * The helper lowers to a retained segment visual and does not introduce a renderer path.
 *
 * @param panel panel receiving the grid
 * @param desc descriptor, or NULL for defaults
 * @return the reference grid, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzReferenceGrid* dvz_reference_grid(
    DvzPanel* panel, const DvzReferenceGridDesc* desc);


/**
 * Destroy a reference grid.
 *
 * @param grid the reference grid
 */
DVZ_EXPORT void dvz_reference_grid_destroy(DvzReferenceGrid* grid);


/**
 * Set reference-grid visibility.
 *
 * @param grid the reference grid
 * @param visible whether the grid should be visible
 * @return DVZ_OK when the visibility was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_reference_grid_set_visible(DvzReferenceGrid* grid, bool visible);


/**
 * Destroy a panel.
 *
 * @param panel the panel
 */
DVZ_EXPORT void dvz_panel_destroy(DvzPanel* panel);


/**
 * Bind a scene-owned controller to one panel.
 *
 * Fly controllers must be bound to DVZ_DIM_MASK_XYZ in v0.4.
 *
 * @param panel the panel
 * @param controller the scene-owned controller
 * @param dims dimension mask
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult
dvz_panel_bind_controller(DvzPanel* panel, DvzController* controller, DvzDimMask dims);


/**
 * Route an input router through one panel's bound controllers.
 *
 * The panel supplies viewport-local context before events reach scene-owned controllers, so shared
 * controllers do not own a single canonical viewport.
 *
 * @param panel the panel
 * @param router input router to subscribe to, or NULL to disconnect
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_panel_connect_input(DvzPanel* panel, DvzInputRouter* router);


/**
 * Return the controller bound to one panel dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the borrowed controller handle, or NULL
 */
DVZ_EXPORT DvzController* dvz_panel_controller(DvzPanel* panel, DvzDim dim);


/**
 * Return the scene-local identity of a controller.
 *
 * @param controller the controller
 * @return the scene-local identity, or DVZ_ID_NONE when controller is NULL or destroyed
 */
DVZ_EXPORT DvzId dvz_controller_id(const DvzController* controller);


/**
 * Return the default visual attachment descriptor.
 *
 * The descriptor is returned by value at its current size, so callers must be built against
 * matching headers and bindings.
 *
 * @return default visual attachment descriptor
 */
DVZ_EXPORT DvzVisualAttachDesc dvz_visual_attach_desc(void);


/**
 * Return the default future visual transform descriptor.
 *
 * v0.4 accepts only `DVZ_VISUAL_TRANSFORM_NONE` through the descriptor path. Use
 * dvz_visual_set_transform() for the supported affine visual-local transform.
 *
 * @return default visual transform descriptor
 */
DVZ_EXPORT DvzVisualTransformDesc dvz_visual_transform_desc(void);


/**
 * Return the default visual shader descriptor.
 *
 * v0.4 accepts only `DVZ_VISUAL_SHADER_NONE`; custom visual families and built-in shader
 * replacement are reserved for future releases.
 *
 * @return default visual shader descriptor
 */
DVZ_EXPORT DvzVisualShaderDesc dvz_visual_shader_desc(void);


/**
 * Add a visual to a panel.
 *
 * @param panel the panel
 * @param visual the visual
 * @param desc per-visual attachment options (z_layer, controller_mode, coord_space, clip_rect,
 *             viewport_rect); pass NULL for defaults (z_layer=0,
 *             controller_mode=DVZ_CONTROLLER_APPLY, coord_space=DVZ_VISUAL_COORD_DATA,
 *             clip_rect=DVZ_VISUAL_CLIP_AUTO, viewport_rect=DVZ_VISUAL_VIEWPORT_AUTO)
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_panel_add_visual(
    DvzPanel* panel, DvzVisual* visual, const DvzVisualAttachDesc* desc);


/**
 * Attach a planar path or rectangular span with one plot-relative coordinate.
 *
 * The fraction dimension runs from zero at the left or bottom edge of the final plot
 * to one at its right or top edge, independently of navigation and domain inversion.
 * The other dimension follows its primary data domain. Positions must be supplied
 * before attachment. Replace the visual to change its source geometry or binding.
 *
 * @param panel a Cartesian View2D panel
 * @param visual the path or triangle-list rectangle
 * @param desc DATA attachment with plot viewport and clipping, or NULL for defaults
 * @param fraction_axis X for a horizontal reference or Y for a vertical reference
 * @return DVZ_OK on success, DVZ_ERROR on invalid or incompatible input
 */
DVZ_EXPORT DvzResult dvz_panel_add_visual_mixed(
    DvzPanel* panel, DvzVisual* visual, const DvzVisualAttachDesc* desc,
    DvzPlotFractionAxis fraction_axis);



/**
 * Attach a path visual as an infinite straight line (Matplotlib's AxLine).
 *
 * The line is recomputed for the panel's current view in every prepared frame, by Matplotlib's
 * AxLine rule in scaled space: horizontal and vertical lines span the view; otherwise the
 * middle two of the four intersections with the view lines, sorted as (x, y) pairs, are the
 * start and stop. The caller styles the path (color, width, dash, caps); its positions are
 * replaced by the two endpoints. The descriptor is copied. Linear 2D Cartesian panels only; a
 * refused view draws nothing. The line never contributes to bounds, fit-to-data, queries or
 * layout.
 *
 * @param panel a linear Cartesian 2D panel
 * @param visual a path visual not attached to this panel
 * @param desc attachment options (z_layer, clip and viewport), or NULL for defaults
 * @param line the line definition
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_panel_add_visual_infinite_line(
    DvzPanel* panel, DvzVisual* visual, const DvzVisualAttachDesc* desc,
    const DvzInfiniteLineDesc* line);


/**
 * Detach an infinite line from its panel. The visual stays owned by the caller.
 *
 * @param panel the panel
 * @param visual the attached infinite-line visual
 * @return DVZ_OK, or DVZ_ERROR when the visual is not an infinite line on this panel
 */
DVZ_EXPORT DvzResult dvz_panel_remove_infinite_line(DvzPanel* panel, DvzVisual* visual);


/**
 * Compute an infinite line's segment for the panel's current view, as the next frame draws it.
 *
 * @param panel the panel
 * @param visual the attached infinite-line visual
 * @param out state, with `struct_size` set to sizeof(DvzInfiniteLineState)
 * @return DVZ_OK if the state was filled, DVZ_ERROR when the visual is not an infinite line here
 */
DVZ_EXPORT DvzResult dvz_panel_infinite_line_state(
    DvzPanel* panel, const DvzVisual* visual, DvzInfiniteLineState* out);


/**
 * Return whether an attached visual draws through the panel's coordinate chain.
 *
 * GPU-free. Every attachment on a linear panel, and every non-DATA attachment, draws. On a log or
 * symlog panel a DATA attachment draws only when its family maps its current source through the
 * scales: points, markers, paths, segments, meshes, glyphs, splats, generated-quad images, text
 * and vectors (anchor points mapped, pixel sizes, offsets and rotations kept). Spheres, volumes,
 * categorical labels images, explicit-vertex or pixel-space images are neither drawn nor
 * queryable there, and a warning is logged once per visual. Each attachment uses the scales of
 * the domains it binds. A visual attached more than once to the panel is checked on every
 * attachment.
 *
 * On a projected panel DATA attachments of points, markers, paths, glyphs, text and
 * generated-quad images draw; paths and triangle primitives with DATA interpolation are
 * tessellated, and segments, vectors, meshes, line or point primitives and primitives with item
 * state are not drawn with DATA interpolation. After a frame that found
 * a tessellation above its budget, the attachment reports false until a frame draws it again;
 * `dvz_panel_visual_coord_state()` gives the reason and the per-build diagnostics.
 *
 * @param panel the panel
 * @param visual a visual attached to the panel
 * @return whether every attachment of the visual on the panel is drawn; false when the visual is
 *     not attached to the panel
 */
DVZ_EXPORT bool dvz_panel_visual_coord_supported(const DvzPanel* panel, const DvzVisual* visual);


/**
 * Return the draw state of an attached visual through the panel's coordinate chain.
 *
 * GPU-free. The state describes the last frame that built the attachment's geometry for the
 * current view: DVZ_COORD_ATTACH_PENDING until then. On a projected panel it reports whether a
 * DATA-interpolated attachment was not drawn because its tessellation exceeds the derived-vertex
 * budget (4,000,000 vertices) or the capability buffer size (BUDGET_EXCEEDED), whether some
 * tessellated edges stay above the pixel tolerance (DVZ_COORD_ATTACH_DEPTH_LIMITED with
 * `worst_error_px`), and how many image items are not drawn (DVZ_COORD_ATTACH_ITEMS_HIDDEN with
 * `hidden_items`). Unsupported families report UNSUPPORTED, as `dvz_panel_visual_coord_supported()`.
 *
 * @param panel the panel
 * @param visual a visual attached to the panel
 * @param out the state; `struct_size` must be at least `sizeof(DvzCoordAttachState)`
 * @return false when an argument is NULL, the struct is too small or the visual is not attached
 */
DVZ_EXPORT bool dvz_panel_visual_coord_state(
    const DvzPanel* panel, const DvzVisual* visual, DvzCoordAttachState* out);


/**
 * Add all generated visual roles of a composite to a panel.
 *
 * The composite is realized before attachment. Generated visuals are then attached to the panel
 * with the same semantics as dvz_panel_add_visual().
 *
 * @param panel the panel
 * @param composite the composite
 * @param desc attachment options applied to the composite roles
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_panel_add_composite(
    DvzPanel* panel, DvzComposite* composite, const DvzVisualAttachDesc* desc);


/**
 * Return the default panel background descriptor.
 *
 * @return default panel background descriptor
 */
DVZ_EXPORT DvzPanelBackgroundDesc dvz_panel_background_desc(void);


/**
 * Set or update a panel background.
 *
 * Backgrounds are rendered as a fixed full-panel visual behind regular visuals. Passing NULL or
 * a descriptor with type DVZ_PANEL_BACKGROUND_NONE clears the current background. Linear gradients
 * use panel-local start and end points in [0, 1]. Background color and gradient float components
 * are display/sRGB-authored semantic colors; RGB is linearized before rendering arithmetic and
 * alpha remains linear. Image backgrounds accept tightly packed RGBA8 sRGB color pixels and stretch
 * them to the panel rectangle.
 *
 * @param panel the panel
 * @param background the background descriptor, or NULL to clear
 * @return DVZ_OK if the background was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult
dvz_panel_set_background(DvzPanel* panel, const DvzPanelBackgroundDesc* background);


/**
 * Copy the current panel background descriptor.
 *
 * Image background pixels are copied into scene-owned visual state when set; the returned image
 * descriptor reports type and dimensions but has `image.rgba == NULL`.
 *
 * @param panel the panel
 * @param out output background descriptor
 * @return true when a descriptor was written
 */
DVZ_EXPORT bool dvz_panel_background(
    const DvzPanel* panel, DvzPanelBackgroundDesc* out);


/**
 * Clear a panel background.
 *
 * @param panel the panel
 * @return DVZ_OK if the background was cleared, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_clear_background(DvzPanel* panel);


/**
 * Set or update a uniform-color background for a panel.
 *
 * Internally creates a fullscreen-quad visual attached behind regular visuals with
 * controller_mode=FIXED so the background fills the panel rect and is unaffected by
 * panzoom/arcball navigation. Repeat calls update the existing background's color
 * instead of stacking new visuals.
 *
 * @param panel the panel
 * @param color RGBA8 background color
 * @return DVZ_OK if the background was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_background_color(DvzPanel* panel, DvzColor color);


/**
 * Set or update the plot-rectangle face of a panel.
 *
 * The face fills the panel's plot rectangle only, never the axis reserve bands. The panel paints,
 * bottom to top: background, plot face, guide fills, grids, data, then axis marks and labels, in
 * both paint orders and with 3D axes. Setting a face lowers an existing or later panel background
 * below it. The face is fixed: pan and zoom do not move it, and it is never picked or queried.
 * Repeat calls update the color. Only opaque colors are accepted: a color with alpha below 255
 * is refused.
 *
 * @param panel the panel
 * @param color opaque RGBA8 face color (sRGB)
 * @return DVZ_OK if the face was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_plot_background_color(DvzPanel* panel, DvzColor color);


/**
 * Return the plot-rectangle face color of a panel.
 *
 * @param panel the panel
 * @param out output face color
 * @return true when the panel has a plot face and the color was written
 */
DVZ_EXPORT bool dvz_panel_plot_background_color(const DvzPanel* panel, DvzColor* out);


/**
 * Clear the plot-rectangle face of a panel.
 *
 * @param panel the panel
 * @return DVZ_OK if the face was cleared or there was none, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_clear_plot_background(DvzPanel* panel);


/**
 * Return the default panel border descriptor.
 *
 * The default is a visible one-pixel border inset by half a pixel so it is fully inside the panel.
 *
 * @return default panel border descriptor
 */
DVZ_EXPORT DvzPanelBorderDesc dvz_panel_border_desc(void);


/**
 * Set, update, or clear a fixed panel border.
 *
 * Borders are panel chrome: they are rendered as a fixed screen-space overlay, do not affect plot
 * layout, and do not reserve space. Passing NULL, visible=false, or width_px=0 clears the border.
 *
 * @param panel the panel
 * @param border border descriptor, or NULL to clear
 * @return DVZ_OK if the border was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_border(DvzPanel* panel, const DvzPanelBorderDesc* border);


/**
 * Copy the current panel border descriptor.
 *
 * @param panel the panel
 * @param out output border descriptor
 * @return true when a descriptor was written
 */
DVZ_EXPORT bool dvz_panel_border(const DvzPanel* panel, DvzPanelBorderDesc* out);


/**
 * Clear a panel border.
 *
 * @param panel the panel
 * @return DVZ_OK if the border was cleared, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_clear_border(DvzPanel* panel);


/**
 * Return default Eye-Dome Lighting options.
 *
 * @return EDL descriptor
 */
DVZ_EXPORT DvzEdlDesc dvz_edl_desc(void);


/**
 * Configure Eye-Dome Lighting for one panel.
 *
 * EDL is a depth-based post-process intended to improve local depth perception for dense point,
 * pixel, and opaque geometry views. Pass NULL to disable EDL on the panel. The descriptor values
 * are clamped to implementation-supported ranges.
 *
 * @param panel the panel
 * @param desc EDL descriptor, or NULL to disable
 * @return DVZ_OK if the panel EDL state was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_edl(DvzPanel* panel, const DvzEdlDesc* desc);


/**
 * Configure internal multisample antialiasing for one panel.
 *
 * The panel renders opaque scene color/depth into transient multisample attachments and resolves
 * into the figure target. With `DVZ_PANEL_PAINT_ORDER_SOURCE`, the ordered paint pass draws into
 * the same multisample color target without alpha-to-coverage, and the color resolves before
 * overlays such as axis text and legends. Pass NULL or a descriptor with enabled=false to disable
 * MSAA.
 *
 * @param panel the panel
 * @param desc MSAA descriptor, or NULL to disable
 * @return DVZ_OK if the panel MSAA state was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_msaa(DvzPanel* panel, const DvzMsaaDesc* desc);


/**
 * Select how a panel orders the visuals it draws.
 *
 * `DVZ_PANEL_PAINT_ORDER_PHASED` (default) keeps the alpha-mode phases: opaque visuals with depth
 * test and write, then blended and order-independent transparency. `DVZ_PANEL_PAINT_ORDER_SOURCE`
 * is 2D painter order: every attached data visual and annotation guide, opaque or blended, draws
 * in one ordered source-over pass by attachment z_layer, then attachment order, without depth
 * test or write. Panel background and grid stay below that pass; axis marks, labels, legends,
 * colorbars and overlays stay above it. Participants must use opaque or blended source-over
 * alpha, no item-state bank, no depth cue and no lit material; emission reports other
 * combinations. The policy belongs to the panel: a visual attached to several panels follows
 * each panel's policy there. SOURCE is 2D only: it is refused on a panel with 3D axes.
 *
 * @param panel the panel
 * @param order the panel paint order
 * @return DVZ_OK on success, DVZ_ERROR on an invalid order or mutation
 */
DVZ_EXPORT DvzResult dvz_panel_set_paint_order(DvzPanel* panel, DvzPanelPaintOrder order);


/**
 * Return how a panel orders the visuals it draws.
 *
 * @param panel the panel
 * @return the panel paint order, `DVZ_PANEL_PAINT_ORDER_PHASED` when panel is NULL
 */
DVZ_EXPORT DvzPanelPaintOrder dvz_panel_paint_order(const DvzPanel* panel);


/**
 * Return default ambient-occlusion options.
 *
 * @return ambient-occlusion descriptor
 */
DVZ_EXPORT DvzAoDesc dvz_ao_desc(void);


/**
 * Configure ambient occlusion for one panel.
 *
 * AO evaluates deterministic view-space visibility from the coherent opaque surface record and
 * applies it only to eligible ambient or indirect diffuse lighting. Pass NULL to disable AO on the
 * panel. Descriptor values are clamped to implementation-supported ranges.
 *
 * @param panel the panel
 * @param desc AO descriptor, or NULL to disable
 * @return DVZ_OK if the panel AO state was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_ao(DvzPanel* panel, const DvzAoDesc* desc);


/**
 * Return default volume-occlusion options.
 *
 * @return volume-occlusion descriptor
 */
DVZ_EXPORT DvzVolumeOcclusionDesc dvz_volume_occlusion_desc(void);


/**
 * Configure a panel volume visual as the screen-space occluder for embedded visuals.
 *
 * @param panel the panel
 * @param volume the volume visual attached to the same panel, or NULL to disable
 * @param desc volume occlusion descriptor, or NULL to disable
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_panel_set_volume_occluder(
    DvzPanel* panel, DvzVisual* volume, const DvzVolumeOcclusionDesc* desc);


/**
 * Return default scene-occlusion options.
 *
 * @return scene-occlusion descriptor
 */
DVZ_EXPORT DvzSceneOcclusionDesc dvz_scene_occlusion_desc(void);


/**
 * Configure generic screen-space scene occlusion for one panel.
 *
 * Scene occlusion is active only when the panel contains at least one visible visual marked as a
 * scene occluder and at least one visible visual marked as scene-occluded. Pass NULL or a disabled
 * descriptor to disable the panel path.
 *
 * @param panel the panel
 * @param desc scene occlusion descriptor, or NULL to disable
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult
dvz_panel_set_scene_occlusion(DvzPanel* panel, const DvzSceneOcclusionDesc* desc);


/**
 * Show or hide the panel-owned visual bounds overlay.
 *
 * The overlay is a generated wireframe segment visual in visual space. It follows the panel
 * controller and is rebuilt from visible, controller-applied visuals before frame emission.
 *
 * @param panel the panel
 * @param visible whether bounds boxes should be shown
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_panel_set_bounds_visible(DvzPanel* panel, bool visible);


/**
 * Return whether the panel-owned visual bounds overlay is enabled.
 *
 * @param panel the panel
 * @return whether bounds boxes should be shown
 */
DVZ_EXPORT bool dvz_panel_bounds_visible(const DvzPanel* panel);


/**
 * Set a panel data domain for one axis dimension.
 *
 * Axis support currently covers finite linear X/Y domains. Domain endpoints are ordered, not
 * sorted: reversed domains such as `min=10, max=0` are legal and reverse the data-to-visual
 * mapping. Axis geometry is derived from this domain and the panel panzoom extent during frame
 * emission.
 *
 * @param panel the panel
 * @param dim axis dimension
 * @param min data minimum
 * @param max data maximum
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_panel_set_domain(DvzPanel* panel, DvzDim dim, double min, double max);


/**
 * Return the default revisioned panel 2D view descriptor.
 *
 * The descriptor owns both fitting policy and optional ordered DATA-domain endpoints. Reversed
 * domains are legal and preserved.
 *
 * @return panel 2D view descriptor
 */
DVZ_EXPORT DvzPanelView2DDesc dvz_panel_view2d_desc(void);


/**
 * Set a panel 2D view descriptor.
 *
 * Passing NULL clears the active 2D view. Explicit descriptor domains are copied into the retained
 * view and synchronized to panel axes for compatibility.
 * With DVZ_PANEL_VIEW2D_ASPECT_EQUAL, VIEW and DATA coordinates preserve equal X/Y screen scale
 * under the current plot rectangle.
 *
 * @param panel the panel
 * @param desc panel 2D view descriptor, or NULL to clear
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_panel_set_view2d(DvzPanel* panel, const DvzPanelView2DDesc* desc);


/**
 * Clear a panel 2D view policy without changing the current axis domains.
 *
 * @param panel the panel
 * @return DVZ_OK if the 2D view policy was cleared, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_clear_view2d(DvzPanel* panel);

/**
 * Return the current resolved panel VIEW extent before panzoom.
 *
 * @param panel the panel
 * @param out output extent as xmin, xmax, ymin, ymax
 * @return whether the extent was written
 */
DVZ_EXPORT bool dvz_panel_view2d_extent(DvzPanel* panel, float out[4]);


/**
 * Copy the current canonical 2D panel view state.
 *
 * @param panel the panel
 * @param out output 2D view state
 * @return whether the state was copied
 */
DVZ_EXPORT bool dvz_panel_view2d_state(const DvzPanel* panel, DvzPanelView2DState* out);


/**
 * Return the default revisioned panel 3D view descriptor.
 *
 * @return panel 3D view descriptor
 */
DVZ_EXPORT DvzPanelView3DDesc dvz_panel_view3d_desc(void);


/**
 * Set a revisioned panel 3D view descriptor.
 *
 * Passing NULL clears the panel-owned camera.
 *
 * @param panel the panel
 * @param desc panel 3D view descriptor, or NULL to clear
 * @return 0 on success, -1 on validation/allocation error
 */
DVZ_EXPORT DvzResult dvz_panel_set_view3d_desc(DvzPanel* panel, const DvzPanelView3DDesc* desc);


/**
 * Copy the current canonical 3D panel view state.
 *
 * The matrices are the ones the panel draws with: the model matrix includes the arcball
 * rotation when the panel has an arcball controller.
 *
 * @param panel the panel
 * @param out output 3D view state
 * @return whether the state was copied
 */
DVZ_EXPORT bool dvz_panel_view3d_state(DvzPanel* panel, DvzPanelView3DState* out);


/**
 * Return the default 3D panel DATA box descriptor.
 *
 * Limits are [0, 1] on every axis and the box aspect is (1, 1, 1).
 *
 * @return default 3D DATA box descriptor
 */
DVZ_EXPORT DvzPanelDataBox3D dvz_panel_data_box3d_desc(void);


/**
 * Set or clear the DATA box of a 3D panel.
 *
 * DATA attachments of the panel then map into the box, `world_i = (x_i - lo_i) / (hi_i - lo_i) *
 * box_aspect_i`, before the camera; the retained data is not modified. Only panels with a 3D
 * camera accept a box. Non-finite or reversed limits (`lo >= hi`), a non-positive or non-finite
 * box aspect, a scale or offset that float32 cannot represent, an unknown flag or a wrong
 * `struct_size` are refused and leave the panel unchanged. DATA visuals keep float32 positions
 * and draw through a float32 box matrix, so a range that is small relative to its offset (for
 * example 1e6 to 1e6 + 1) loses precision: producers should subtract an offset on the CPU before
 * uploading such data and set the box limits in the same shifted coordinates.
 * Passing NULL clears the box: DATA is world again, as without a box, and the panel's 3D axes
 * stop drawing.
 *
 * @param panel the 3D panel
 * @param box the DATA box, or NULL to clear it
 * @return DVZ_OK on success, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_data_box3d(DvzPanel* panel, const DvzPanelDataBox3D* box);


/**
 * Copy the DATA box of a 3D panel.
 *
 * @param panel the panel
 * @param out output DATA box
 * @return whether the panel has a DATA box (out is written only then)
 */
DVZ_EXPORT bool dvz_panel_data_box3d(const DvzPanel* panel, DvzPanelDataBox3D* out);



/**
 * Return the 3D axes of a panel, creating them on first use.
 *
 * The panel needs a 3D view (a camera) and a DATA box; a panel has 2D or 3D axes, never both, and
 * 3D axes need the PHASED paint order. Each frame, the axes choose the far panes and the tick
 * edges from the live camera (`axes3d_far_panes_v1`), draw the panes and grids below the data
 * with depth test off, and draw axis lines, ticks and labels in the overlay phase after the
 * data. With a perspective camera outside the slab of an axis (for example a panned target), the
 * far pane of that axis is the box face on the other side from the eye. Panes and grids are mapped
 * from DATA in float64, so they stay on their ticks for offset ranges. A box corner at or behind
 * the camera eye plane, in either projection, draws no axes for that frame.
 *
 * @param panel the panel
 * @return the panel-owned 3D axes, or NULL when refused (the panel is unchanged)
 */
DVZ_EXPORT DvzAxes3D* dvz_panel_axes3d(DvzPanel* panel);


/**
 * Show or hide all 3D axes parts.
 *
 * @param axes the 3D axes
 * @param visible whether the axes draw
 * @return DVZ_OK on success, DVZ_ERROR on NULL input
 */
DVZ_EXPORT DvzResult dvz_axes3d_set_visible(DvzAxes3D* axes, bool visible);


/**
 * Select the drawn parts of one 3D axis.
 *
 * @param axes the 3D axes
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param parts a mask of `DvzAxes3DPart` values (all parts by default)
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_axes3d_set_parts(DvzAxes3D* axes, DvzDim dim, uint32_t parts);


/**
 * Set the label of one 3D axis. Labels longer than 127 UTF-8 bytes are rejected.
 *
 * @param axes the 3D axes
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param label UTF-8 label, or NULL or "" for none
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_axes3d_set_label(DvzAxes3D* axes, DvzDim dim, const char* label);


/**
 * Set the markup of one 3D axis label.
 *
 * The default is DVZ_TEXT_MARKUP_PLAIN. With DVZ_TEXT_MARKUP_MATHTEXT, the label's
 * `$...$` segments use the formula engine. Tick labels and numeric offsets stay plain.
 *
 * @param axes the 3D axes
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param markup the label markup
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_axes3d_set_label_markup(
    DvzAxes3D* axes, DvzDim dim, DvzTextMarkup markup);


/**
 * Set the automatic tick policy of one 3D axis.
 *
 * The tick count follows the projected tick-edge length: `floor(length / min_pixel_spacing)`
 * clamped to [2, target_count]. The default (6 ticks, 45 px) is the `axes3d_far_panes_v1` rule.
 * Ticks use the 2D linear generator and labels the 2D formatter. Other fields are ignored.
 *
 * @param axes the 3D axes
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param policy the tick policy, or NULL for the default
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult
dvz_axes3d_set_tick_policy(DvzAxes3D* axes, DvzDim dim, const DvzAxisTickPolicy* policy);


/**
 * Set explicit ticks for one 3D axis.
 *
 * Values outside the DATA box limits are not drawn. `labels` may be NULL to format the values.
 * Explicit tick labels retain up to 127 bytes, ending at a UTF-8 character boundary.
 * The tick-edge length still hides labels on a foreshortened axis.
 *
 * @param axes the 3D axes
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param ticks explicit ticks, or NULL to return to automatic ticks
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_axes3d_set_ticks(DvzAxes3D* axes, DvzDim dim, const DvzAxisTicks* ticks);


/**
 * Return the default 3D axes style.
 *
 * @return the default style
 */
DVZ_EXPORT DvzAxes3DStyle dvz_axes3d_style(void);


/**
 * Set the style of the 3D axes.
 *
 * @param axes the 3D axes
 * @param style the style, or NULL for the default
 * @return DVZ_OK on success, DVZ_ERROR on invalid input (the style is unchanged)
 */
DVZ_EXPORT DvzResult dvz_axes3d_set_style(DvzAxes3D* axes, const DvzAxes3DStyle* style);


/**
 * Copy the selection of one 3D axis for the last prepared frame.
 *
 * @param axes the 3D axes
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param out output selection (`struct_size` must be set)
 * @return whether a selection was prepared and written
 */
DVZ_EXPORT bool
dvz_axes3d_selection(const DvzAxes3D* axes, DvzDim dim, DvzAxes3DSelection* out);



/**
 * Return the polar axes of a panel, creating them on first use.
 *
 * The panel needs a POLAR coordinate projection (`dvz_panel_set_coord_transform`). The polar axes
 * replace the Cartesian axes of the panel and draw:
 *
 * - the spine: the outer circle at the radius drawn at the spine, the two radial edges and the
 *   arc of a sector, and an inner circle when `r_origin` is below the radius-domain minimum. It
 *   is a DATA path with DATA interpolation, drawn above the data;
 * - the grid: rings at the radius ticks and rays at the angle ticks, DATA paths with DATA
 *   interpolation drawn below the data, with the style's GPU grid dash;
 * - the angle labels outside the spine, upright and anchored on the outward normal, formatted in
 *   degrees; angle tick marks when the angle style shows major ticks;
 * - the radius labels along the ray at the radius-label angle (22.5 degrees by default), anchored
 *   at their DATA position like DATA text.
 *
 * Angle ticks: every 45 degrees from the angle-domain minimum on a full circle, the 2D nice-step
 * generator in degrees on a sector, thinned until the labels fit along the arc. Radius ticks: the
 * 2D generators (linear, log decades or symlog) over the radius drawn, regenerated after a zoom.
 * Label sizes are measured with the drawing font and reserve bands on the four sides of the plot,
 * which keeps an equal aspect and the bounding box of the projected sector. The bands also cover
 * the spine stroke and add 2 logical pixels on each side where labels, tick marks or the spine
 * extend past the plot, so their antialiased edges do not touch the panel edge.
 *
 * Clearing the projection hides the polar axes and keeps their settings. The polar axes are owned
 * by the panel and destroyed with it.
 *
 * @param panel the panel
 * @return the panel-owned polar axes, or NULL when refused (the panel is unchanged)
 */
DVZ_EXPORT DvzPolarAxes* dvz_panel_polar_axes(DvzPanel* panel);


/**
 * Show or hide the polar axes.
 *
 * @param axes the polar axes
 * @param visible whether the polar axes draw
 * @return DVZ_OK on success, DVZ_ERROR on NULL input
 */
DVZ_EXPORT DvzResult dvz_polar_axes_set_visible(DvzPolarAxes* axes, bool visible);


/**
 * Set the automatic tick policy of the angle or radius ticks.
 *
 * The tick target is the larger of `target_count` and the pixel length divided by
 * `min_pixel_spacing` plus one, at most 64. Angle (DVZ_DIM_X): the length is the outer arc; on
 * a sector the target drives the nice-step generator in degrees, and a full circle always uses
 * 45 degrees. Radius (DVZ_DIM_Y): the length is the drawn radius; `log_numticks` applies to log
 * radius scales. Labels that overlap are thinned on both. Other fields are ignored. Refused:
 * `target_count` outside [2, 64] or a negative `min_pixel_spacing`.
 *
 * @param axes the polar axes
 * @param dim DVZ_DIM_X (angle) or DVZ_DIM_Y (radius)
 * @param policy the tick policy, or NULL for the default
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult
dvz_polar_axes_set_tick_policy(DvzPolarAxes* axes, DvzDim dim, const DvzAxisTickPolicy* policy);


/**
 * Set explicit angle or radius ticks.
 *
 * Angle values are in radians of the angle domain. Values outside the drawn range are not drawn.
 * `labels` may be NULL to format the values (degrees for the angle).
 *
 * @param axes the polar axes
 * @param dim DVZ_DIM_X (angle) or DVZ_DIM_Y (radius)
 * @param ticks explicit ticks, or NULL to return to automatic ticks
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult
dvz_polar_axes_set_ticks(DvzPolarAxes* axes, DvzDim dim, const DvzAxisTicks* ticks);


/**
 * Show or hide the angle rays (DVZ_DIM_X) or the radius rings (DVZ_DIM_Y) of the grid.
 *
 * @param axes the polar axes
 * @param dim DVZ_DIM_X (rays) or DVZ_DIM_Y (rings)
 * @param visible whether the grid draws
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_polar_axes_set_grid(DvzPolarAxes* axes, DvzDim dim, bool visible);


/**
 * Set the style of the angle (DVZ_DIM_X) or radius (DVZ_DIM_Y) guides.
 *
 * Used fields: `grid_width`, `grid_color` and `grid_dash` for the rays or rings;
 * `tick_size_px`, `tick_gap_px` and `major_tick_color` for the labels;
 * `show_tick_labels`; `show_major_ticks`, `major_tick_length` and `major_tick_width` for the
 * angle tick marks. The angle style also carries the spine: `show_spine`, `spine_width` and
 * `spine_color`. Plot margins, `reserve_px`, minor ticks and the radius tick marks are ignored.
 * The default is `dvz_axis_style()` with the major tick marks hidden, as in Matplotlib.
 *
 * @param axes the polar axes
 * @param dim DVZ_DIM_X (angle) or DVZ_DIM_Y (radius)
 * @param style the style, or NULL for the default
 * @return DVZ_OK on success, DVZ_ERROR on invalid input (the style is unchanged)
 */
DVZ_EXPORT DvzResult
dvz_polar_axes_set_style(DvzPolarAxes* axes, DvzDim dim, const DvzAxisStyle* style);


/**
 * Set the angle of the ray that carries the radius labels.
 *
 * @param axes the polar axes
 * @param theta the angle, in radians of the angle domain (Matplotlib default: 22.5 degrees)
 * @return DVZ_OK on success, DVZ_ERROR on a non-finite angle
 */
DVZ_EXPORT DvzResult dvz_polar_axes_set_rlabel_angle(DvzPolarAxes* axes, double theta);


/**
 * Select the polar navigation gestures.
 *
 * Gestures act on panels connected to an input router (`dvz_panel_connect_input`). Zoom needs a
 * panzoom controller bound to the panel: right-drag and wheel zoom about the pole, isotropically,
 * and plain pan is disabled. A left-drag that starts within 4 degrees of the radius-label angle
 * moves the radius labels; any other left-drag rotates the plot by changing `theta_offset` in the
 * affine fit (the plot box keeps its size during the drag and is refitted at its end). Double
 * click resets the zoom. No gesture re-projects data.
 *
 * @param axes the polar axes
 * @param gestures a mask of `DvzPolarNavigation` values (all by default)
 * @return DVZ_OK on success, DVZ_ERROR on unknown bits
 */
DVZ_EXPORT DvzResult dvz_polar_axes_set_navigation(DvzPolarAxes* axes, uint32_t gestures);


/**
 * Copy the state of the polar axes after the last prepared frame.
 *
 * @param axes the polar axes
 * @param out output state (`struct_size` must be set)
 * @return whether the state was written
 */
DVZ_EXPORT bool dvz_polar_axes_state(const DvzPolarAxes* axes, DvzPolarAxesState* out);


/**
 * Return the current visible data domain for one panel dimension.
 *
 * The panel's data-to-view policy is combined with the current panzoom extent. The returned
 * endpoints preserve the active domain orientation, so reversed domains return reversed visible
 * endpoints. When no explicit domain has been configured, the default visual domain [-1, +1] is
 * used. Use this for data/pixel conversion; `dvz_panel_transform_point()` wraps the common point
 * conversions. A panel with a coordinate projection has no per-axis visible interval and returns
 * false.
 *
 * @param panel the panel
 * @param dim axis dimension
 * @param out_min output visible data minimum
 * @param out_max output visible data maximum
 * @return whether the visible domain was written
 */
DVZ_EXPORT bool
dvz_panel_visible_domain(DvzPanel* panel, DvzDim dim, double* out_min, double* out_max);



/**
 * Return the default axis scale descriptor.
 *
 * Linear, base 10, symlog linthresh 2 and linscale 1, log nonpositive values clipped.
 *
 * @return axis scale descriptor
 */
DVZ_EXPORT DvzAxisScaleDesc dvz_axis_scale_desc(void);


/**
 * Set the scale of one 2D panel dimension.
 *
 * The scale `f` maps DATA values to scaled values before the affine panel view: DATA -> f ->
 * affine view -> pan/zoom -> clip. Domains, visible domains, tick values and retained positions
 * stay in DATA units; pan and zoom act on scaled values, so zooming a log axis is
 * multiplicative. A log axis uses `f(x) = log10(x)` for every base; `nonpositive` decides
 * whether `x <= 0` becomes `-1000 * log10(base)` (clip) or NaN (mask). Symlog follows
 * Matplotlib's `SymmetricalLogTransform`. Positions of DATA attachments are transformed on the
 * CPU in float64, per attachment, and the retained source stays unchanged.
 *
 * The scale applies to the panel and to every panel whose controller is linked to it with a
 * pan, zoom or matching extent component. A stored log domain with a non-positive endpoint
 * resolves to [1, 10] until a positive domain is set. Invalid input returns DVZ_ERROR and leaves
 * every panel unchanged.
 *
 * @param panel the panel
 * @param dim DVZ_DIM_X or DVZ_DIM_Y
 * @param desc scale descriptor, or NULL for linear
 * @return DVZ_OK on success, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_scale(DvzPanel* panel, DvzDim dim, const DvzAxisScaleDesc* desc);


/**
 * Return the scale of one 2D panel dimension.
 *
 * @param panel the panel
 * @param dim DVZ_DIM_X or DVZ_DIM_Y
 * @param out output scale descriptor
 * @return whether the descriptor was written
 */
DVZ_EXPORT bool dvz_panel_scale(const DvzPanel* panel, DvzDim dim, DvzAxisScaleDesc* out);


/**
 * Map DATA values to scaled values with one axis scale, in float64.
 *
 * This is the function the panel applies to positions, domains, ticks and queries. Log scales
 * return log10 values. `values` and `out` may alias.
 *
 * @param desc axis scale descriptor
 * @param count number of values
 * @param values input DATA values
 * @param out output scaled values
 * @return DVZ_OK on success, DVZ_ERROR on an invalid descriptor or NULL arrays
 */
DVZ_EXPORT DvzResult dvz_axis_scale_forward(
    const DvzAxisScaleDesc* desc, uint64_t count, const double* values, double* out);


/**
 * Map scaled values back to DATA values with one axis scale, in float64.
 *
 * `values` and `out` may alias.
 *
 * @param desc axis scale descriptor
 * @param count number of values
 * @param values input scaled values
 * @param out output DATA values
 * @return DVZ_OK on success, DVZ_ERROR on an invalid descriptor or NULL arrays
 */
DVZ_EXPORT DvzResult dvz_axis_scale_inverse(
    const DvzAxisScaleDesc* desc, uint64_t count, const double* values, double* out);


/**
 * Return the default coordinate projection descriptor.
 *
 * Kind NONE, every parameter 0 except POLAR's r_origin slot (params[2]), which is NaN so a
 * POLAR descriptor built from it uses the radius-domain minimum.
 *
 * @return coordinate projection descriptor
 */
DVZ_EXPORT DvzCoordTransformDesc dvz_coord_transform_desc(void);


/**
 * Set or clear the coordinate projection of a 2D panel.
 *
 * The projection runs after the per-axis scales, on the CPU in float64, for every DATA
 * attachment: DATA -> local transform -> scales -> projection -> float32 rows -> affine fit ->
 * pan/zoom -> clip. POLAR reads X as the angle in radians and Y as the radius:
 * `rho = f_r(r) - f_r(r_origin)`, `(u, v) = (rho cos theta, rho sin theta)`; points with
 * `rho < 0` are hidden and break runs. theta_offset and theta_direction rotate and mirror the
 * projected plane inside the affine fit, so they never rebuild geometry; r_origin and scale
 * changes do. Panel domains stay in DATA units (angle and radius); the plot fits the bounding box
 * of the projected sector, with the panel's padding; a POLAR plot rectangle takes the aspect of
 * that box, so the plot stays round in any panel shape. DATA attachments of a POLAR panel are
 * clipped per fragment to the drawn region (the angle domain, the radii between the inner hole
 * and the radius drawn at the spine), and item queries outside it miss; generated guides and
 * non-DATA attachments are not clipped. CHORD attachments join projected vertices
 * with straight segments. Paths attached with DATA interpolation follow the projection between
 * vertices: they are tessellated on the CPU to 0.25 device pixel per zoom bucket (a bucket change
 * rebuilds them once; pan does not), keep their authored query edge ids, and are not drawn above
 * the vertex budget. Triangle primitives (list, strip or fan) attached with DATA interpolation
 * are fills: each triangle is split in scaled space until its projected edges are within 0.25
 * device pixel, edges shared by two triangles stay shared (no crack), colors and normals are
 * interpolated, item queries return the source triangle, and a triangle with a corner outside the
 * projection domain is not drawn (DVZ_COORD_ATTACH_ITEMS_HIDDEN). Segments, vectors, meshes, line
 * or point primitives and primitives with item state have no tessellated form: with DATA
 * interpolation they are not drawn on a projected panel. Images with generated quads are sampled
 * on the GPU through the inverse projection and radius scale, linearly in DATA; items above one
 * turn or entirely below r_origin are not drawn, item queries hit the drawn sector, and texture
 * PIXEL/SAMPLE queries are declined.
 *
 * While a projection is set the panel's Cartesian axes are not drawn and reserve no band; their
 * state is kept and restored when the projection is cleared. `dvz_panel_axis()` returns the kept
 * axis, which accepts settings but stays undrawn until then; `dvz_panel_polar_axes()` draws the
 * polar guides. Refused, with the panel unchanged: an invalid descriptor (unknown kind, flags,
 * non-zero unused or reserved parameters, infinite parameters, theta_direction other than -1, 0
 * or +1), a 3D panel (camera, DATA box or 3D axes), a panel linked to other panels by a
 * controller, a nonlinear X (angle) scale, a reversed domain, an r_origin outside a log radius
 * scale, or an explicit r_origin at or above the radius-domain maximum. Later domain or scale
 * changes that would produce one of these states are refused too.
 *
 * @param panel the panel
 * @param desc projection descriptor, or NULL (or kind NONE) to clear
 * @return DVZ_OK on success, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult
dvz_panel_set_coord_transform(DvzPanel* panel, const DvzCoordTransformDesc* desc);


/**
 * Return the coordinate projection of a panel.
 *
 * @param panel the panel
 * @param out output descriptor; kind NONE when the panel has no projection
 * @return whether the panel has a projection (false also on NULL arguments)
 */
DVZ_EXPORT bool dvz_panel_coord_transform(const DvzPanel* panel, DvzCoordTransformDesc* out);


/**
 * Apply the projection of a descriptor to points, in float64.
 *
 * This is Stage A of the panel chain, on scaled values and before the affine fit: POLAR maps
 * (theta, r) to `(rho cos theta, rho sin theta)` with `rho = r - r_origin` (a NaN r_origin is
 * read as 0 here) and does not apply theta_offset or theta_direction. Points with `rho < 0`,
 * `|theta| > 1e6` or non-finite input map to NaN. NONE copies. `in_xy` and `out_xy` may alias.
 *
 * @param desc projection descriptor
 * @param count number of points
 * @param in_xy input points, 2 doubles each
 * @param out_xy output points, 2 doubles each
 * @return DVZ_OK on success, DVZ_ERROR on an invalid descriptor or NULL arrays
 */
DVZ_EXPORT DvzResult dvz_coord_transform_forward(
    const DvzCoordTransformDesc* desc, uint64_t count, const double* in_xy, double* out_xy);


/**
 * Invert the projection of a descriptor, in float64.
 *
 * POLAR returns `theta = atan2(v, u)` in (-pi, pi] and `r = hypot(u, v) + r_origin` (a NaN
 * r_origin is read as 0); the pole returns theta 0. Panel read-out instead reports theta in
 * `[theta_min, theta_min + 2 pi)` of the angle domain. `in_xy` and `out_xy` may alias.
 *
 * @param desc projection descriptor
 * @param count number of points
 * @param in_xy input projected points, 2 doubles each
 * @param out_xy output (theta, r) points, 2 doubles each
 * @return DVZ_OK on success, DVZ_ERROR on an invalid descriptor or NULL arrays
 */
DVZ_EXPORT DvzResult dvz_coord_transform_inverse(
    const DvzCoordTransformDesc* desc, uint64_t count, const double* in_xy, double* out_xy);


/**
 * Return a panel-owned axis, creating its geometry visual on first use.
 *
 * Refused (NULL) on a panel with a coordinate projection.
 *
 * @param panel the panel
 * @param dim axis dimension
 * @return the panel-owned axis, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzAxis* dvz_panel_axis(DvzPanel* panel, DvzDim dim);


/**
 * Return the default extra-axis descriptor (role TWIN on X, default side, no converter steps).
 *
 * @return extra-axis descriptor
 */
DVZ_EXPORT DvzAxisDesc dvz_axis_desc(void);


/**
 * Return the default secondary-axis converter descriptor (zero steps).
 *
 * @return converter descriptor
 */
DVZ_EXPORT DvzAxisConvertDesc dvz_axis_convert_desc(void);


/**
 * Add a twin or secondary axis to a 2D panel.
 *
 * A panel has at most one extra axis per dimension in v1, on the side its primary axis leaves
 * free. Refused, with the panel unchanged: a second extra axis on a dimension, a side already
 * used, a twin on a dimension under equal aspect, a missing parent domain, an invalid converter,
 * and any extra axis on a 3D or projected panel.
 *
 * @param panel the panel
 * @param desc extra-axis descriptor
 * @return the panel-owned axis, or NULL on error
 */
DVZ_EXPORT DvzAxis* dvz_panel_add_axis(DvzPanel* panel, const DvzAxisDesc* desc);


/**
 * Return the domain index of an axis.
 *
 * @param axis the axis
 * @return 0 for a primary axis, 1 for a twin axis, UINT32_MAX for a secondary axis or NULL
 */
DVZ_EXPORT uint32_t dvz_axis_domain_index(const DvzAxis* axis);


/**
 * Move an axis guide to a side of the plot (Matplotlib `tick_top()` / `tick_right()`).
 *
 * X axes go to the bottom or the top, Y axes to the left or the right. The ticks, tick labels,
 * axis label and spine follow the side, and the panel reserve grows on that side. DEFAULT puts a
 * primary axis back at the bottom or left, and an extra axis on the side opposite the primary
 * axis. A side carries one axis: moving an axis onto the side of the other axis of its dimension
 * is refused (`axis.side_duplicate`), as is a side of the other dimension (`axis.side_invalid`)
 * and any side on a 3D or projected panel (`axis.projected_unsupported`). On error the axis is
 * unchanged.
 *
 * @param axis a primary, twin or secondary axis
 * @param side the side
 * @return DVZ_OK, or DVZ_ERROR when refused
 */
DVZ_EXPORT DvzResult dvz_axis_set_side(DvzAxis* axis, DvzAxisSide side);


/**
 * Apply an axis converter chain to values.
 *
 * Steps run in order: AFFINE `y = p0 * x + p1`, RECIPROCAL `y = p0 / x`, LOG10 `y = log10(x)`,
 * EXP10 `y = 10^x`. A value outside a step's domain (x = 0 for RECIPROCAL, x <= 0 for LOG10)
 * gives NaN. The descriptor must have 1 to 4 known steps, nonzero finite factors for AFFINE and
 * RECIPROCAL, and zero flags and reserved fields.
 *
 * @param desc the converter
 * @param count number of values
 * @param in input values
 * @param out output values (may alias `in`)
 * @return DVZ_OK, or DVZ_ERROR for an invalid converter or missing buffers
 */
DVZ_EXPORT DvzResult dvz_axis_convert_forward(
    const DvzAxisConvertDesc* desc, uint64_t count, const double* in, double* out);


/**
 * Apply the inverse of an axis converter chain: the inverse steps in reverse order.
 *
 * @param desc the converter
 * @param count number of values
 * @param in input values
 * @param out output values (may alias `in`)
 * @return DVZ_OK, or DVZ_ERROR for an invalid converter or missing buffers
 */
DVZ_EXPORT DvzResult dvz_axis_convert_inverse(
    const DvzAxisConvertDesc* desc, uint64_t count, const double* in, double* out);


/**
 * Set the DATA endpoints of one domain of a panel dimension.
 *
 * Index 0 forwards to dvz_panel_set_domain(); index 1 addresses the dimension's twin domain.
 *
 * @param panel the panel
 * @param dim DVZ_DIM_X or DVZ_DIM_Y
 * @param index domain index
 * @param min first endpoint
 * @param max second endpoint
 * @return DVZ_OK, or DVZ_ERROR when the domain does not exist or the endpoints are invalid
 */
DVZ_EXPORT DvzResult
dvz_panel_set_domain_at(DvzPanel* panel, DvzDim dim, uint32_t index, double min, double max);


/**
 * Set the scale of one domain of a panel dimension.
 *
 * Index 0 forwards to dvz_panel_set_scale(); a twin scale is not shared through controller links.
 *
 * @param panel the panel
 * @param dim DVZ_DIM_X or DVZ_DIM_Y
 * @param index domain index
 * @param desc scale descriptor, or NULL for linear
 * @return DVZ_OK, or DVZ_ERROR when the domain does not exist or the scale is invalid
 */
DVZ_EXPORT DvzResult dvz_panel_set_scale_at(
    DvzPanel* panel, DvzDim dim, uint32_t index, const DvzAxisScaleDesc* desc);


/**
 * Return the visible DATA range of one domain of a panel dimension.
 *
 * @param panel the panel
 * @param dim DVZ_DIM_X or DVZ_DIM_Y
 * @param index domain index
 * @param out_min output first visible value
 * @param out_max output second visible value
 * @return whether the range was written
 */
DVZ_EXPORT bool dvz_panel_visible_domain_at(
    DvzPanel* panel, DvzDim dim, uint32_t index, double* out_min, double* out_max);


/**
 * Convert a panel position to DATA values in chosen X and Y domains.
 *
 * With both indices 0 this equals dvz_panel_position_to_data(). A DATA input is read in the
 * primary domains.
 *
 * @param panel the panel
 * @param from source coordinate space
 * @param in input point
 * @param x_index X domain index
 * @param y_index Y domain index
 * @param out output DATA point
 * @return whether the conversion was supported and finite
 */
DVZ_EXPORT bool dvz_panel_position_to_domains(
    DvzPanel* panel, DvzPanelCoordSpace from, const double in[2], uint32_t x_index,
    uint32_t y_index, double out[2]);


/**
 * Return the X and Y domains bound by the attachments of a visual in a panel.
 *
 * All attachments of one visual on one panel share one binding.
 *
 * @param panel the panel
 * @param visual a visual attached to the panel
 * @param out output X then Y domain index
 * @return whether the visual is attached to the panel
 */
DVZ_EXPORT bool
dvz_panel_visual_domains(const DvzPanel* panel, const DvzVisual* visual, uint32_t out[2]);


/**
 * Return the default 2D panel axes descriptor.
 *
 * The descriptor leaves labels empty. `dvz_panel_set_axes_2d()` applies default tick policy and
 * grid-enabled default styles when it creates the panel axes.
 *
 * @return default 2D axes descriptor
 */
DVZ_EXPORT DvzPanelAxes2DDesc dvz_panel_axes_2d_desc(void);


/**
 * Apply common 2D axes defaults to a panel-owned X/Y axis pair.
 *
 * This helper fetches the panel-owned X/Y axes, applies the default tick policy and grid-enabled
 * default style to both axes, sets labels, and makes both axes visible. Passing NULL uses
 * dvz_panel_axes_2d_desc(). Use `dvz_axis_set_tick_policy()` and `dvz_axis_set_style()` for custom
 * per-axis tick policy or style.
 *
 * @param panel the panel
 * @param desc axes descriptor, or NULL for defaults
 * @return DVZ_OK if the axes were updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_set_axes_2d(DvzPanel* panel, const DvzPanelAxes2DDesc* desc);


/**
 * Return the default axis tick policy.
 *
 * @return default axis tick policy
 */
DVZ_EXPORT DvzAxisTickPolicy dvz_axis_tick_policy(void);


/**
 * Return the default axis line and text style.
 *
 * @return default axis style
 */
DVZ_EXPORT DvzAxisStyle dvz_axis_style(void);


/**
 * Show or hide one panel-owned axis.
 *
 * @param axis the axis
 * @param visible whether the axis is visible
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_visible(DvzAxis* axis, bool visible);


/**
 * Enable or disable grid lines for one panel-owned axis.
 *
 * @param axis the axis
 * @param visible whether grid lines are visible
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_grid(DvzAxis* axis, bool visible);


/**
 * Return the default grid placement: below every data visual.
 *
 * @return the default descriptor, with struct_size set
 */
DVZ_EXPORT DvzGridPaintDesc dvz_grid_paint_desc(void);


/**
 * Place the major and minor grid lines of one axis in its panel's paint order.
 *
 * With DVZ_GRID_PAINT_ORDERED, the grid joins the panel's SOURCE ordered paint pass: it draws
 * after every data attachment at the same or a lower z_layer and before every higher one. Only
 * the grid lines move; ticks, labels and spines stay above the data. The placement is effective
 * only on a panel with DVZ_PANEL_PAINT_ORDER_SOURCE; otherwise it is stored and the grid draws
 * below the data as by default. Visibility (dvz_axis_set_grid()) and placement are independent.
 *
 * @param axis the axis
 * @param desc the placement, or NULL to restore the default
 * @return DVZ_OK on success, DVZ_ERROR on invalid input (the previous placement is kept)
 */
DVZ_EXPORT DvzResult dvz_axis_set_grid_paint(DvzAxis* axis, const DvzGridPaintDesc* desc);


/**
 * Return the requested grid placement of one axis and whether the panel honours it.
 *
 * @param axis the axis
 * @param[out] out the requested descriptor and the effective flag
 * @return whether out was written
 */
DVZ_EXPORT bool dvz_axis_grid_paint_state(const DvzAxis* axis, DvzGridPaintState* out);


/**
 * Set the label stored on one panel-owned axis.
 *
 * The active 2D axis path renders this label through the scene text visual pipeline.
 *
 * @param axis the axis
 * @param label label string, or NULL to clear
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_label(DvzAxis* axis, const char* label);


/**
 * Set the markup of one panel-owned axis label.
 *
 * With `DVZ_TEXT_MARKUP_MATHTEXT`, `$...$` segments of the label are drawn as formulas and the
 * axis reserve uses the measured formula box. Tick labels always stay plain text.
 *
 * @param axis the axis
 * @param markup the label markup
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_label_markup(DvzAxis* axis, DvzTextMarkup markup);


/**
 * Place a 2D axis label at the physical start, centre or end of its plot span.
 *
 * Start is left for X and bottom for Y, independently of numeric scale direction.
 *
 * @param axis the axis
 * @param position the label position; centre is the default
 * @return DVZ_OK on success, DVZ_ERROR for a null axis or invalid position
 */
DVZ_EXPORT DvzResult dvz_axis_set_label_position(DvzAxis* axis, DvzGuideLabelPosition position);


/**
 * Read a 2D axis label position without changing the guide.
 *
 * @param axis the axis
 * @param out_position output position
 * @return DVZ_OK on success, DVZ_ERROR for a null argument
 */
DVZ_EXPORT DvzResult
dvz_axis_get_label_position(const DvzAxis* axis, DvzGuideLabelPosition* out_position);


/**
 * Set the tick policy for one panel-owned axis.
 *
 * Automatic linear and datetime major ticks aim for `target_count` ticks, or for the panel
 * length divided by `min_pixel_spacing` plus one when that is larger. They never use more
 * intervals than the plot has room for: the plot length divided by three rendered tick-label
 * sizes on X and two on Y, Matplotlib's tick space. A linear step limited this way comes from
 * Matplotlib's 1, 2, 2.5, 5, 10 ladder and keeps at least two ticks in view. Explicit ticks and
 * `log_numticks` are kept as set.
 *
 * `minor_locator` chooses the minor ticks (see DvzAxisMinorLocator). With
 * `DVZ_AXIS_MINOR_LOCATOR_AUTO`, linear axes place `minor_ndivs` divisions per major step (0 picks
 * 5 when the step mantissa is 1, 2.5, 5 or 10 and 4 otherwise) from the first major across the
 * whole view, and symlog axes place `minor_subs` multiples of their decades. Minors that coincide
 * with a major tick are dropped and datetime axes ignore the locator. When the view needs more
 * than DVZ_AXIS_MAX_MINOR_TICKS (128) minors, none are drawn on the axis for that view and
 * dvz_axis_minor_tick_state() reports DVZ_AXIS_MINOR_STATUS_OVERFLOW.
 *
 * @param axis the axis
 * @param policy tick policy, or NULL for defaults
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_tick_policy(DvzAxis* axis, const DvzAxisTickPolicy* policy);


/**
 * Set explicit tick positions and optional labels for one panel-owned axis.
 *
 * Explicit tick values are in panel data coordinates and are rendered in the supplied order. When
 * labels are supplied, Datoviz copies them before this function returns. Passing an empty tick
 * record is valid and renders no ticks, tick labels, or grid lines until explicit ticks are cleared.
 *
 * @param axis the axis
 * @param ticks explicit tick descriptor
 * @return DVZ_OK if the explicit ticks were stored, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_ticks(DvzAxis* axis, const DvzAxisTicks* ticks);

/**
 * Install owned UTC calendar tick authority on a linear primary axis, or clear with NULL.
 * Source epoch-day coordinates equal primary data coordinates plus coordinate_origin.
 * Input revision identifies the explicit install and is preserved during view regeneration.
 * Revisions are monotone during one active authority lifetime. Clearing resets the descriptor
 * and revision; a later install starts a new lifetime. Transports retaining source identity
 * across clear/replacement must guard stale updates across that boundary themselves.
 * Invalid installs leave all previous guide state unchanged. Calendar minors are disabled.
 *
 * @param axis linear primary axis to update
 * @param spec calendar settings to copy, or NULL to clear calendar ticks
 * @param input resolver input to copy, ignored when spec is NULL
 * @return DVZ_OK on success or a calendar error code
 */
DVZ_EXPORT DvzResult dvz_axis_set_calendar(
    DvzAxis* axis, const DvzCalendarTickSpec* spec, const DvzCalendarResolverInput* input);

/**
 * Resolve the visible calendar ticks in the original epoch-day coordinates.
 *
 * @param axis axis with calendar ticks enabled
 * @param readings destination for the visible ticks, unchanged on failure
 * @return DVZ_OK on success or a calendar error code
 */
DVZ_EXPORT DvzResult dvz_axis_calendar_readings(
    const DvzAxis* axis, DvzCalendarReadings* readings);



/**
 * Clear explicit tick positions and labels for one panel-owned axis.
 *
 * The axis returns to its automatic tick policy after this call.
 *
 * @param axis the axis
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_clear_ticks(DvzAxis* axis);


/**
 * Set fixed minor tick positions for one panel-owned axis, like Matplotlib's `FixedLocator`.
 *
 * Values are panel data coordinates and stay fixed under pan and zoom. They replace the tick
 * policy's minor locator on every scale until cleared. Minors that coincide with a major tick and
 * minors outside the visible range are not drawn. Labels must be NULL: minor ticks are unlabeled.
 * At most 128 values are accepted. Passing NULL or an empty record clears the fixed minors.
 *
 * @param axis the axis
 * @param ticks fixed minor tick descriptor, or NULL to clear
 * @return DVZ_OK if the minor ticks were stored, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_minor_ticks(DvzAxis* axis, const DvzAxisTicks* ticks);


/**
 * Resolve the minor ticks of one panel-owned axis for its current visible domain.
 *
 * The ticks are computed exactly as the next frame draws them, from the panel domain, scale and
 * pan/zoom state; no frame is needed. `DVZ_AXIS_MINOR_STATUS_OVERFLOW` means the view needs more
 * than `capacity` minor ticks, so none are drawn on the axis for that view.
 *
 * @param axis the axis
 * @param out minor tick state, with `struct_size` set to sizeof(DvzAxisMinorTickState)
 * @return DVZ_OK if the state was filled, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_minor_tick_state(DvzAxis* axis, DvzAxisMinorTickState* out);


/**
 * Copy the major ticks one axis committed at its last regeneration.
 *
 * For `DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1` the state holds the status, refusal reason,
 * generation and the committed locations and labels drawn by the last prepared frame; it is
 * `PENDING` until a frame has been prepared since the policy was set. Other locators report
 * `NOT_APPLICABLE` with no values. The call never regenerates ticks.
 *
 * @param axis the axis
 * @param out major tick state, with `struct_size` set to sizeof(DvzAxisMajorTickState)
 * @return DVZ_OK if the state was filled, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_major_tick_state(const DvzAxis* axis, DvzAxisMajorTickState* out);


/**
 * Return a mirror descriptor that draws nothing on the opposite side.
 *
 * @return the descriptor
 */
DVZ_EXPORT DvzAxisMirrorDesc dvz_axis_mirror_desc(void);


/**
 * Draw parts of a primary 2D axis on the opposite side of its plot.
 *
 * `DVZ_AXIS_MIRROR_MAJOR_MARKS` draws the axis's major tick marks at the same committed tick
 * locations, with its major tick style and direction; `DVZ_AXIS_MIRROR_SPINE` draws its spine
 * there with its spine style. The opposite side never gets tick labels, grid lines, an axis
 * label or its own ticks, and its reserve grows by the outward mark extent only. Refused, with
 * the axis unchanged, on 3D, polar and projected panels (`axis.projected_unsupported`), on
 * twin and secondary axes, when another axis of the dimension holds the opposite side
 * (`axis.mirror_side_occupied`), and for unknown flags or parts.
 *
 * @param axis a primary axis
 * @param desc the descriptor, or NULL to draw nothing on the opposite side
 * @return DVZ_OK, or DVZ_ERROR when refused
 */
DVZ_EXPORT DvzResult dvz_axis_set_mirror(DvzAxis* axis, const DvzAxisMirrorDesc* desc);


/**
 * Set the line and text style for one panel-owned axis.
 *
 * `tick_label_angle` (radians, counter-clockwise positive) rotates X-axis tick labels the way
 * Matplotlib does: the rotated label's axis-aligned box has its top edge on the tick-label line
 * and its `tick_label_anchor` edge (left, centre or right) on the tick position. The bottom
 * reserve grows to the tallest rotated box and the side reserves cover rotated end labels.
 * The Y axis does not support rotated tick labels: a nonzero angle or a non-centre anchor on a
 * Y axis is refused. Styles built for the previous ABI (struct_size without the rotation fields)
 * are accepted and get the default unrotated, centred labels.
 *
 * `major_tick_direction` and `minor_tick_direction` choose outward (default), inward or
 * in-and-out tick marks. The outward part starts on the spine centre, or on the plot edge when
 * the spine is hidden, so it keeps its whole length outside the plot; the inward part starts on
 * the plot edge. Tick labels, an axis label without tick labels, and the axis band start past
 * the spine and the outward part of the shown ticks. Styles built before these fields get
 * outward ticks; an unknown direction is refused.
 *
 * Tick labels use `major_tick_color` and the axis label uses `spine_color` unless
 * `has_tick_label_color` or `has_axis_label_color` selects `tick_label_color` or
 * `axis_label_color`. The offset text (for example "1e6") follows the tick-label color.
 *
 * `show_minor_grid` draws a grid line at every minor tick the axis draws, whether or not the
 * minor tick marks are shown, with `minor_grid_color`, `minor_grid_width` and `minor_grid_dash`.
 * Minor grid lines draw below the data, like the major grid, and none are drawn while the minor
 * ticks overflow (see dvz_axis_minor_tick_state()).
 *
 * Styles built before these fields keep their label colors and draw no minor grid. A caller can
 * detect the fields with `dvz_axis_style().struct_size`.
 *
 * @param axis the axis
 * @param style axis style, or NULL for defaults
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_style(DvzAxis* axis, const DvzAxisStyle* style);


/**
 * Set plot-area margins for one panel-owned axis.
 *
 * Margins are in visual-space units relative to the panel bounds. Defaults are zero to preserve
 * edge-to-edge Datoviz behavior. Nonzero values can reserve space for future tick labels, legends,
 * or other panel adornments.
 *
 * @param axis the axis
 * @param left left margin
 * @param right right margin
 * @param bottom bottom margin
 * @param top top margin
 * @return DVZ_OK if the margins were updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_plot_margins(
    DvzAxis* axis, float left, float right, float bottom, float top);


/**
 * Attach numeric units to one panel-owned axis.
 *
 * Tick positions remain in panel data coordinates; labels are formatted through the units object.
 *
 * @param axis the axis
 * @param units units object, or NULL to restore plain numeric formatting
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_units(DvzAxis* axis, DvzUnits* units);


/**
 * Attach an absolute datetime formatter to one panel-owned axis.
 *
 * @param axis the axis
 * @param format datetime format, or NULL to restore numeric/unit formatting
 * @return DVZ_OK if the axis was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_datetime(DvzAxis* axis, DvzDateTimeFormat* format);


/**
 * Map compact data coordinates to an absolute datetime interval.
 *
 * @param axis the axis
 * @param data0 first data coordinate
 * @param data1 second data coordinate
 * @param t0 timestamp corresponding to data0, in microseconds since Unix epoch UTC
 * @param t1 timestamp corresponding to data1, in microseconds since Unix epoch UTC
 * @return DVZ_OK if the mapping was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_axis_set_datetime_range(
    DvzAxis* axis, double data0, double data1, DvzTimestamp t0, DvzTimestamp t1);


/*************************************************************************************************/
/*  Visuals                                                                                      */
/*************************************************************************************************/

/**
 * Destroy a visual.
 *
 * @param visual the visual
 */
DVZ_EXPORT void dvz_visual_destroy(DvzVisual* visual);


/**
 * Return the scene-local identity of a visual.
 *
 * @param visual the visual
 * @return the scene-local identity, or DVZ_ID_NONE when visual is NULL
 */
DVZ_EXPORT DvzId dvz_visual_id(const DvzVisual* visual);


/**
 * Return the family of a visual.
 *
 * @param visual the visual
 * @return the visual family, or DVZ_SCENE_VISUAL_FAMILY_NONE when visual is NULL
 */
DVZ_EXPORT DvzSceneVisualFamily dvz_visual_family(const DvzVisual* visual);


/**
 * Return the stable public name of a visual family.
 *
 * @param family the visual family
 * @return the family name, or "none" for unknown/none
 */
DVZ_EXPORT const char* dvz_visual_family_name(DvzSceneVisualFamily family);


/**
 * Return the number of public attributes accepted by a visual family.
 *
 * @param visual the visual
 * @return the number of supported public attributes, or 0 when visual is NULL
 */
DVZ_EXPORT uint32_t dvz_visual_attr_count(const DvzVisual* visual);


/**
 * Copy public metadata for one visual attribute.
 *
 * The returned `name` pointer is owned by Datoviz and remains valid for the process lifetime.
 * `source_mask` uses `(1u << DvzVisualAttrSource)` bits.
 *
 * @param visual the visual
 * @param index attribute index in [0, `dvz_visual_attr_count()`)
 * @param out output attribute metadata
 * @return DVZ_OK on success, DVZ_ERROR on invalid arguments
 */
DVZ_EXPORT DvzResult
dvz_visual_attr_info(const DvzVisual* visual, uint32_t index, DvzVisualAttrInfo* out);


/**
 * Return whether a visual accepts one public attribute name.
 *
 * @param visual the visual
 * @param attr_name public attribute name
 * @return whether the attribute is accepted by the visual family
 */
DVZ_EXPORT bool dvz_visual_attr_supported(const DvzVisual* visual, const char* attr_name);


/**
 * Validate retained visual-local state.
 *
 * This checks that stored attributes are supported by the visual family and that retained attribute
 * metadata is internally consistent.
 *
 * @param visual the visual
 * @param report output diagnostic report (nullable)
 * @return whether the retained visual state is valid
 */
DVZ_EXPORT bool dvz_visual_validate(const DvzVisual* visual, DvzDiagnosticReport* report);


/**
 * Set visual visibility.
 *
 * @param visual the visual
 * @param visible true to show, false to hide
 * @return DVZ_OK if visibility was updated, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_visual_set_visible(DvzVisual* visual, bool visible);


/**
 * Enable or disable depth testing for the visual.
 *
 * Depth-tested opaque visuals write and test against scene depth. Transparent visuals use depth
 * testing to decide whether transparent fragments are occluded by previously rendered opaque
 * geometry. Disabling it is primarily useful for diagnostics and overlays.
 *
 * @param visual the visual
 * @param enabled true to depth-test, false to ignore scene depth
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_depth_test(DvzVisual* visual, bool enabled);


/**
 * Return whether depth testing is enabled for the visual.
 *
 * @param visual the visual
 * @return whether depth testing is enabled
 */
DVZ_EXPORT bool dvz_visual_depth_test(const DvzVisual* visual);


/**
 * Set the visual alpha handling mode.
 *
 * This controls which transparency path the scene planner should use for the visual. Use
 * DVZ_ALPHA_BLENDED for ordinary source-over alpha blending, DVZ_ALPHA_WBOIT for weighted
 * blended order-independent transparency, and DVZ_ALPHA_DEPTH_PEEL for the depth-peeling
 * order-independent transparency path. DVZ_ALPHA_MASK uses the retained alpha cutoff on
 * supported textured meshes; discarded fragments do not write color or depth.
 *
 * @param visual the visual
 * @param mode the alpha handling mode
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_alpha_mode(DvzVisual* visual, DvzAlphaMode mode);


/**
 * Set the effective-alpha cutoff used by DVZ_ALPHA_MASK.
 *
 * The cutoff defaults to 0.5 and must be finite and in [0, 1]. Masked fragments with effective
 * alpha below the cutoff are discarded; equality survives. Effective zero alpha is always
 * discarded. Setting a material preserves this independently retained cutoff. Mask support
 * currently requires a textured mesh; unsupported families and products fail validation.
 *
 * @param visual the visual
 * @param cutoff effective-alpha cutoff
 * @return 0 on success, -1 on invalid input or forbidden mutation
 */
DVZ_EXPORT DvzResult dvz_visual_set_alpha_cutoff(DvzVisual* visual, float cutoff);


/**
 * Return the retained effective-alpha cutoff.
 *
 * @param visual the visual
 * @return effective-alpha cutoff
 */
DVZ_EXPORT float dvz_visual_alpha_cutoff(const DvzVisual* visual);


/**
 * Set how an ordinarily blended visual is composited with the current color target.
 *
 * Blend mode is independent from alpha mode. `DVZ_BLEND_SOURCE_OVER` is the default and uses
 * ordinary source-over composition. `DVZ_BLEND_ADDITIVE` accumulates source RGB using source alpha
 * while preserving source-over alpha coverage. Additive composition requires
 * `DVZ_ALPHA_BLENDED`; it is invalid with WBOIT or depth peeling.
 *
 * @param visual the visual
 * @param mode the visual blend mode
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_blend_mode(DvzVisual* visual, DvzBlendMode mode);


/**
 * Select ordered source-over paint after world composition and before UI overlays.
 *
 * Paint ignores scene depth and occlusion. OPAQUE and BLENDED source-over modes are supported;
 * other alpha/blend combinations are rejected during planning. Material-capable paint must use
 * an unlit material. Semantic polygon roles require this policy and cannot opt out.
 * Queries on panels containing visible drawable paint currently report unsupported composition.
 *
 * @param visual the visual
 * @param enabled whether to participate in paint composition
 * @return zero on success, negative on invalid mutation
 */
DVZ_EXPORT DvzResult dvz_visual_set_paint(DvzVisual* visual, bool enabled);


/**
 * Return the visual blend mode.
 *
 * @param visual the visual
 * @return the visual blend mode
 */
DVZ_EXPORT DvzBlendMode dvz_visual_blend_mode(const DvzVisual* visual);


/**
 * Mark a visual as embedded in the panel volume occluder.
 *
 * @param visual the visual
 * @param enabled whether the visual should sample panel volume occlusion
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_visual_set_volume_occluded(DvzVisual* visual, bool enabled);


/**
 * Mark a visual as contributing front depth to panel scene occlusion.
 *
 * @param visual the visual
 * @param enabled whether the visual should act as a scene occluder
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_visual_set_scene_occluder(DvzVisual* visual, bool enabled);


/**
 * Mark a visual as sampling panel scene occlusion.
 *
 * @param visual the visual
 * @param enabled whether the visual should be attenuated by scene occlusion
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_visual_set_scene_occluded(DvzVisual* visual, bool enabled);


/**
 * Return the visual alpha handling mode.
 *
 * @param visual the visual
 * @return the alpha handling mode
 */
DVZ_EXPORT DvzAlphaMode dvz_visual_alpha_mode(const DvzVisual* visual);


/**
 * Set the future scene-managed visual transform descriptor.
 *
 * v0.4 accepts only NULL or `DVZ_VISUAL_TRANSFORM_NONE`. Scene-managed nonlinear/custom transforms
 * are reserved for future releases and return -1.
 *
 * @param visual the visual
 * @param desc transform descriptor, or NULL to clear the future transform slot
 * @return 0 on success, -1 on validation error or unsupported transform kind
 */
DVZ_EXPORT DvzResult
dvz_visual_set_transform_desc(DvzVisual* visual, const DvzVisualTransformDesc* desc);


/**
 * Set the visual shader descriptor.
 *
 * v0.4 accepts only NULL or `DVZ_VISUAL_SHADER_NONE`. Custom visual families and built-in shader
 * replacement are reserved for future releases and return -1.
 *
 * @param visual the visual
 * @param desc shader descriptor, or NULL to clear the future shader slot
 * @return 0 on success, -1 on validation error or unsupported shader kind
 */
DVZ_EXPORT DvzResult dvz_visual_set_shader_desc(DvzVisual* visual, const DvzVisualShaderDesc* desc);


/**
 * Set the retained visual-local transform.
 *
 * The transform is stored on the visual and applies to every panel attachment before panel
 * controller/view transforms.
 *
 * @param visual the visual
 * @param transform local model transform
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_transform(DvzVisual* visual, mat4 transform);


/**
 * Return whether a visual has a retained local transform.
 *
 * @param visual the visual
 * @return whether a non-default local transform is retained
 */
DVZ_EXPORT bool dvz_visual_has_transform(const DvzVisual* visual);


/**
 * Copy the retained visual-local transform.
 *
 * When no transform is retained, this writes identity to `out`.
 *
 * @param visual the visual
 * @param out output local model transform
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_get_transform(const DvzVisual* visual, mat4 out);


/**
 * Clear the retained visual-local transform back to identity.
 *
 * @param visual the visual
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_clear_transform(DvzVisual* visual);


/**
 * Declare the semantic source for a visual attribute.
 *
 * This metadata is used by scene planning and future external-buffer lowering. The active dense
 * data path remains `DVZ_VISUAL_ATTR_SOURCE_PER_ITEM`; non-per-item sources may be declared only
 * before dense data is attached to the attribute.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @param source the semantic attribute source
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_attr_source(
    DvzVisual* visual, const char* attr_name, DvzVisualAttrSource source);


/**
 * Return the semantic source for a visual attribute.
 *
 * Missing attributes default to `DVZ_VISUAL_ATTR_SOURCE_PER_ITEM`.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @return the semantic attribute source
 */
DVZ_EXPORT DvzVisualAttrSource
dvz_visual_attr_source(const DvzVisual* visual, const char* attr_name);


/**
 * Declare the expected update frequency for a visual attribute.
 *
 * The hint is advisory and does not change ownership. It should be set before attaching data when
 * callers know that an attribute is static or updated every frame.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @param mutability the expected update frequency
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_attr_mutability(
    DvzVisual* visual, const char* attr_name, DvzVisualAttrMutability mutability);


/**
 * Return the expected update frequency for a visual attribute.
 *
 * Missing attributes default to `DVZ_VISUAL_ATTR_MUTABILITY_DYNAMIC`.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @return the mutability hint
 */
DVZ_EXPORT DvzVisualAttrMutability
dvz_visual_attr_mutability(const DvzVisual* visual, const char* attr_name);


/**
 * Declare the storage format for a visual attribute.
 *
 * The format changes the payload type accepted by `dvz_visual_set_data()` for that attribute.
 * It must be set before dense data or an external buffer is attached. Missing attributes use the
 * family default format; point and pixel `"color"` default to `DVZ_VISUAL_ATTR_FORMAT_RGBA_U8`.
 *
 * `DVZ_VISUAL_ATTR_FORMAT_SCALAR_F32` is currently defined for point and pixel `"color"` and
 * requires a continuous scale bound to the semantic `"color"` slot.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @param format requested attribute storage format
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_attr_format(
    DvzVisual* visual, const char* attr_name, DvzVisualAttrFormat format);


/**
 * Return the effective storage format for a visual attribute.
 *
 * Missing attributes return the family default format.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @return the effective attribute storage format
 */
DVZ_EXPORT DvzVisualAttrFormat
dvz_visual_attr_format(const DvzVisual* visual, const char* attr_name);


/**
 * Write attribute data to a visual.
 *
 * v0.4 visual families currently accept:
 *
 * | Visual family | Attributes |
 * | --- | --- |
 * | point | `"position"` (vec3f), `"color"` (RGBA8 or scalar float with a color scale), `"diameter_px"` (float pixels), optional `"item_state"` (uint32_t DvzItemStateKind bitfield) |
 * | splat | `"position"` (vec3f), `"color"` (RGBA8), `"sigma"` (vec2f pixels), `"angle"` (float radians) |
 * | pixel | `"position"` (vec3f), `"color"` (RGBA8 or scalar float with a color scale), `"pixel_size_px"` (float pixels), optional `"item_state"` (uint32_t DvzItemStateKind bitfield) |
 * | marker | `"position"` (vec3f), `"color"` (RGBA8), `"diameter_px"` (float pixels), `"angle"` (float radians), `"shape"` (uint32_t DvzMarkerShape), optional `"item_state"` (uint32_t DvzItemStateKind bitfield) |
 * | sphere | `"position"` (vec3f), `"color"` (RGBA8), `"radius"` (float scene units) |
 * | segment | `"position_start"` (vec3f), `"position_end"` (vec3f), `"color"` (RGBA8), `"stroke_width_px"` (float pixels) |
 * | primitive | `"position"` (vec3f), `"color"` (RGBA8), primitive-only `"normal"` (vec3f) |
 * | path | `"position"` (vec3f), `"color"` (RGBA8), optional `"stroke_width_px"` (float pixels) |
 * | mesh | `"position"` (vec3f), optional `"color"` (RGBA8), optional `"normal"` (vec3f), optional `"texcoords"` (vec2f), optional `"instance_transform"` (mat4f, one per instance) |
 * | image | corner-vertex `"position"` (vec3f) + `"texcoords"` (vec2f), or per-item `"position"` (vec3f) + `"extent"` (vec2f) with optional `"tex_rect"` (vec4f) and `"anchor"` (vec2f) |
 * | text | string attribute `"text"` plus per-string `"position"` (vec3f pixels), optional `"anchor"` (vec2f), `"size"` (float pixels), `"color"` (RGBA8), `"angle"` (float radians, positive counter-clockwise in rendered y-up coordinates) |
 * | glyph | `"position"` (vec3f anchor), `"bounds"` (vec4f local pixel bounds), `"texcoords"` (vec4f atlas UV bounds), `"color"` (RGBA8), `"angle"` (float radians, positive counter-clockwise in rendered y-up coordinates) |
 *
 * All configured attributes on one visual must use the same item_count. Retained mutation is legal
 * after frame artifact creation; changes are reflected only in later artifacts.
 *
 * @param visual the visual
 * @param attr_name attribute name (family-specific, e.g. "position", "color")
 * The payload is copied before this function returns. The caller keeps ownership of `data` and may
 * release or reuse it immediately after a successful or failed call.
 *
 * @param data packed data array borrowed for the duration of the call
 * @param item_count number of items
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_data(DvzVisual* visual, const char* attr_name, const void* data,
                                    uint32_t item_count);


/**
 * Return a read-only view of retained dense visual attribute data.
 *
 * Attribute aliases are resolved with the same storage-name rules as dvz_visual_set_data().
 * Buffer-backed, field-backed, metadata-only, and missing attributes do not expose dense data
 * through this dense-data view.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @param out output data view
 * @return 0 when dense data is available, -1 otherwise
 */
DVZ_EXPORT DvzResult dvz_visual_data(
    const DvzVisual* visual, const char* attr_name, DvzVisualDataView* out);


/**
 * Set the active logical item range for a retained visual.
 *
 * The active range is expressed in logical item units:
 * [first_item, first_item + item_count). Changing it affects draw/query/export contribution
 * planning only; it does not upload or rewrite attribute buffers. The point visual is the first
 * supported family for this v0.4 slice.
 *
 * @param visual the visual
 * @param first_item first logical item in the active range
 * @param item_count number of logical items in the active range; zero is valid
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_visual_set_item_range(DvzVisual* visual, uint32_t first_item, uint32_t item_count);


/**
 * Clear the active logical item range and restore full visual participation.
 *
 * @param visual the visual
 * @return DVZ_OK if the item range was cleared, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_visual_clear_item_range(DvzVisual* visual);


/**
 * Return the effective logical item range for a retained visual.
 *
 * When no explicit range is active, this returns the full effective range. This first API does not
 * distinguish an explicitly full active range from a cleared range.
 *
 * @param visual the visual
 * @param out output item range
 * @return true on success, false on invalid input or unsupported visual state
 */
DVZ_EXPORT bool dvz_visual_get_item_range(const DvzVisual* visual, DvzItemRange* out);


/**
 * Return the retained visual-space bounding box of one visual.
 *
 * The box is computed from CPU-retained dense visual attributes and family-specific geometry state.
 * It does not require an emitted frame or a live graphics backend. Buffer-backed attributes do not
 * expose CPU-side bounds in the current v0.4 path.
 *
 * @param visual the visual
 * @param out output bounding box
 * @return 0 when bounds are available, -1 otherwise
 */
DVZ_EXPORT DvzResult dvz_visual_bounds(const DvzVisual* visual, DvzBounds* out);


/**
 * Return one visual's bounds in the coordinate space of one panel attachment.
 *
 * `DVZ_BOUNDS_SPACE_VISUAL` returns the retained visual-space AABB. `DVZ_BOUNDS_SPACE_SCREEN`
 * projects the visual-space box through the panel attachment MVP and returns pixel bounds relative
 * to the figure.
 *
 * @param panel the panel
 * @param visual visual attached to the panel
 * @param space target bounds space
 * @param out output bounding box
 * @return 0 when bounds are available, -1 otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_visual_bounds(
    const DvzPanel* panel, const DvzVisual* visual, DvzBoundsSpace space, DvzBounds* out);


/**
 * Return the union of all visible visual bounds attached to one panel.
 *
 * In DVZ_BOUNDS_SPACE_VISUAL the union covers only attachments bound to the primary domains
 * (domain_x = domain_y = 0), so it stays in primary data units on a panel with a twin domain;
 * use dvz_panel_visual_bounds() with dvz_panel_visual_domains() for twin-bound visuals. Screen
 * space covers every attachment.
 *
 * @param panel the panel
 * @param space target bounds space
 * @param out output bounding box
 * @return 0 when at least one visible visual has bounds, -1 otherwise
 */
DVZ_EXPORT DvzResult dvz_panel_bounds(const DvzPanel* panel, DvzBoundsSpace space, DvzBounds* out);


/**
 * Write variable-length string data to a visual.
 *
 * Text visuals accept the `"text"` string attribute. The item count must match any configured
 * per-item dense attributes.
 *
 * @param visual the visual
 * @param attr_name string attribute name
 * @param strings string array
 * @param item_count number of strings
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_strings(
    DvzVisual* visual, const char* attr_name, const char* const* strings, uint32_t item_count);


/**
 * Atomically replace several dense visual attribute payloads.
 *
 * This is the preferred API when changing the item count of a visual with several per-item
 * attributes, such as point position/color/size. All updates are validated before any existing
 * attribute payload is replaced. Every update in the batch must use the same item_count, and any
 * existing dense per-item attribute with a different item_count must also be included in the batch.
 * Zero item counts clear the payload; data may be NULL for these updates. Include every populated
 * per-item attribute when clearing a visual. Later nonempty batches restore the same visual.
 * Retained mutation is legal after frame artifact creation; changes are reflected only in later
 * artifacts.
 *
 * @param visual the visual
 * Every payload referenced by `updates` is copied before this function returns. The caller keeps
 * ownership of update descriptors and payload pointers and may release or reuse them immediately
 * after a successful or failed call.
 *
 * @param updates attribute update descriptors borrowed for the duration of the call
 * @param update_count number of update descriptors
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_data_many(
    DvzVisual* visual, const DvzVisualDataUpdate* updates, uint32_t update_count);


/**
 * Write a contiguous sub-range of attribute data to a visual.
 *
 * The attribute must already be fully allocated by a prior
 * dvz_visual_set_data() call. Only the items in
 * [first_item, first_item + item_count) are uploaded on the next emit. Retained mutation is legal
 * after frame artifact creation; changes are reflected only in later artifacts.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * The payload is copied before this function returns. The caller keeps ownership of `data` and may
 * release or reuse it immediately after a successful or failed call.
 *
 * @param first_item index of the first item to update
 * @param data packed array of item_count items borrowed for the duration of the call
 * @param item_count number of items to update
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_data_range(
    DvzVisual* visual, const char* attr_name, uint32_t first_item, const void* data,
    uint32_t item_count);


/**
 * Create a reusable scene-owned buffer resource.
 *
 * v0.4 visuals bind these buffers through `dvz_visual_set_buffer()`.
 * The initial supported slot is primitive `"index"` buffers. `stride` is the byte stride
 * of one item in the uploaded payload (for example `sizeof(DvzIndex)` for 32-bit index buffers,
 * or `sizeof(uint16_t)` for 16-bit).
 *
 * @param scene the scene
 * @param desc the buffer descriptor
 * @return the buffer, or NULL on error
 */
DVZ_EXPORT DvzSceneBuffer* dvz_scene_buffer(DvzScene* scene, const DvzSceneBufferDesc* desc);


/**
 * Return the default scene buffer descriptor.
 *
 * @return default scene buffer descriptor
 */
DVZ_EXPORT DvzSceneBufferDesc dvz_scene_buffer_desc(void);


/**
 * Destroy a scene-owned buffer resource.
 *
 * @param buffer the buffer
 */
DVZ_EXPORT void dvz_scene_buffer_destroy(DvzSceneBuffer* buffer);


/**
 * Replace the full payload of a scene-owned buffer resource.
 *
 * @param buffer the buffer
 * The payload is copied before this function returns. The caller keeps ownership of `data` and may
 * release or reuse it immediately after a successful or failed call.
 *
 * @param data the packed byte payload borrowed for the duration of the call
 * @param byte_size the payload size in bytes
 * @return DVZ_OK on success, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult
dvz_scene_buffer_set_data(DvzSceneBuffer* buffer, const void* data, uint64_t byte_size);


/**
 * Copy immutable buffer descriptor information.
 * @param buffer the buffer
 * @param out output buffer descriptor
 * @return whether the descriptor was copied
 */
DVZ_EXPORT bool dvz_scene_buffer_info(const DvzSceneBuffer* buffer, DvzSceneBufferDesc* out);


/**
 * Return the retained scene resource key for a scene buffer.
 *
 * The key is stable for the buffer lifetime and is attached as a DRP2 stream label when a figure is
 * emitted. Advanced runtimes can combine this with `dvz_drp2_stream_label_id()` to register a live
 * external buffer without scanning draw commands.
 *
 * @param buffer the scene buffer
 * @param out output string buffer
 * @param out_size output string capacity
 * @return whether the resource key was written
 */
DVZ_EXPORT bool
dvz_scene_buffer_resource_key(const DvzSceneBuffer* buffer, char* out, size_t out_size);


/**
 * Create an experimental scene-owned compute pass.
 *
 * The compute pass owns no backend handles. It stores shader source, dispatch dimensions, and
 * buffer bindings that are lowered into DRP2 before figure render passes.
 *
 * @param scene the scene
 * @param desc the compute descriptor
 * @return the compute pass, or NULL on error
 */
DVZ_EXPORT DvzSceneCompute*
dvz_scene_compute(DvzScene* scene, const DvzSceneComputeDesc* desc);


/**
 * Return the default scene compute descriptor.
 *
 * @return default scene compute descriptor
 */
DVZ_EXPORT DvzSceneComputeDesc dvz_scene_compute_desc(void);


/**
 * Destroy a scene-owned compute pass and detach it from all figures.
 *
 * @param compute the compute pass
 */
DVZ_EXPORT void dvz_scene_compute_destroy(DvzSceneCompute* compute);


/**
 * Set the dispatch size for a scene compute pass.
 *
 * @param compute the compute pass
 * @param x workgroup count in X
 * @param y workgroup count in Y
 * @param z workgroup count in Z
 * @return DVZ_OK on success, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult
dvz_scene_compute_set_dispatch(DvzSceneCompute* compute, uint32_t x, uint32_t y, uint32_t z);


/**
 * Bind a scene buffer to one compute shader binding.
 *
 * The buffer must advertise `DVZ_SCENE_BUFFER_USAGE_STORAGE`. v0.4 currently supports storage
 * buffers only. Ranges are passed through to the DRP2 bind group.
 *
 * @param compute the compute pass
 * @param binding shader binding index
 * @param buffer scene buffer, or NULL to clear the binding
 * @param access read or read-write access
 * @param byte_offset byte offset into the buffer
 * @param byte_size bound byte range, or 0 for the remaining buffer range
 * @return DVZ_OK on success, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scene_compute_set_buffer(
    DvzSceneCompute* compute, uint32_t binding, DvzSceneBuffer* buffer,
    DvzSceneComputeAccess access, uint64_t byte_offset, uint64_t byte_size);


/**
 * Attach a scene compute pass to a figure.
 *
 * Attached compute passes are emitted before the figure render passes.
 *
 * @param figure the figure
 * @param compute the compute pass
 * @return DVZ_OK on success, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_figure_add_compute(DvzFigure* figure, DvzSceneCompute* compute);


/**
 * Detach a scene compute pass from a figure.
 *
 * @param figure the figure
 * @param compute the compute pass
 * @return DVZ_OK on success, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_figure_remove_compute(DvzFigure* figure, DvzSceneCompute* compute);


/**
 * Bind a scene-owned buffer to a named visual slot.
 *
 * v0.4 primitive and mesh visuals accept the `"index"` slot. The bound scene buffer must advertise
 * `DVZ_SCENE_BUFFER_USAGE_INDEX`.
 *
 * @param visual the visual
 * @param slot_name the semantic slot name
 * @param buffer the buffer, or NULL to clear the binding
 * @return DVZ_OK on success, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult
dvz_visual_set_buffer(DvzVisual* visual, const char* slot_name, DvzSceneBuffer* buffer);


/**
 * Replace a visual's index buffer with copied 32-bit index data.
 *
 * This convenience path creates a scene-owned index buffer, copies the index payload into it, and
 * binds it to the visual's `"index"` slot. Use `dvz_scene_buffer()` plus
 * `dvz_visual_set_buffer()` instead when the index buffer must be shared across several visuals.
 *
 * @param visual the primitive or mesh visual
 * @param indices index array
 * @param index_count number of indices
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_visual_set_index_data(DvzVisual* visual, const DvzIndex* indices, uint32_t index_count);


/**
 * Bind a scene-owned buffer to a per-item visual attribute.
 *
 * This is the C-level groundwork for externally produced GPU attributes. v0.4 currently supports
 * planar vertex attributes only: the scene buffer stride must match the attribute item size, and
 * the attribute source must remain `DVZ_VISUAL_ATTR_SOURCE_PER_ITEM`.
 *
 * If the bound scene buffer has CPU data, the scene emits normal buffer upload commands. If it has
 * no CPU data, the scene registers the resource label for a live runtime to satisfy separately and
 * emits no CPU upload for that attribute.
 *
 * @param visual the visual
 * @param attr_name attribute name
 * @param buffer the scene buffer, or NULL to clear the binding
 * @param byte_offset byte offset into the buffer
 * @param item_count number of attribute items
 * @return DVZ_OK on success, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_attr_buffer(
    DvzVisual* visual, const char* attr_name, DvzSceneBuffer* buffer,
    uint64_t byte_offset, uint32_t item_count);


/**
 * Return default visual material options.
 *
 * The default material is the fast Phong model with opaque alpha, full opacity, a white base-color
 * factor, ambient `0.24`, diffuse `0.82`, specular `0.24`, and shininess `26`. Light direction
 * and energy come from the scene/panel light set, not from this material descriptor.
 *
 * @return default material descriptor
 */
DVZ_EXPORT DvzMaterialDesc dvz_material_desc(void);


/**
 * Return default Phong visual material options.
 *
 * The descriptor uses `DVZ_MATERIAL_MODEL_PHONG` with the same defaults as
 * `dvz_material_desc()`.
 *
 * @return default Phong material descriptor
 */
DVZ_EXPORT DvzMaterialDesc dvz_phong_material_desc(void);


/**
 * Return default standard visual material options.
 *
 * The descriptor uses `DVZ_MATERIAL_MODEL_STANDARD` with opaque alpha, full opacity, a white
 * base-color factor, roughness `0.62`, specular `0.34`, metallic `0`, no emissive contribution,
 * and rim contribution `0.10`. Standard is a compact, non-energy-conserving approximation rather
 * than a physically based BRDF: roughness maps to a Blinn-Phong exponent, specular is an unbounded
 * white highlight strength, metallic suppresses diffuse only, emissive is independent of lights,
 * and rim is an artistic view-dependent additive term. Values are interpreted in linear-light
 * material evaluation; color factors and emissive inputs use the scene sRGB-to-linear policy.
 *
 * @return default standard material descriptor
 */
DVZ_EXPORT DvzMaterialDesc dvz_standard_material_desc(void);


/**
 * Return default view-dependent limb material options.
 *
 * The descriptor uses `DVZ_MATERIAL_MODEL_LIMB` with blended alpha, opacity `0.12`, a pale-blue
 * base color, falloff `4`, sun bias `0.05`, terminator width `0.18`, and night factor `0.08`.
 *
 * @return default limb material descriptor
 */
DVZ_EXPORT DvzMaterialDesc dvz_limb_material_desc(void);


/**
 * Set the shared material parameters for a primitive, mesh, or sphere visual.
 *
 * Phong, standard, and view-dependent limb models map to the shared material shader payload. For
 * standard materials, `roughness` is clamped to [0, 1] and controls highlight width, `specular` is
 * a nonnegative highlight multiplier, `metallic` is clamped to [0, 1] and scales diffuse response,
 * `emissive` is an unlit RGB contribution, and `rim_strength` is a nonnegative artistic edge term.
 * These controls describe the current approximation and are not a promise of PBR energy
 * conservation. Pass NULL to restore default material parameters.
 *
 * @param visual the visual
 * @param desc the material descriptor, or NULL to restore defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_material(DvzVisual* visual, const DvzMaterialDesc* desc);


/**
 * Return default depth-cue options.
 *
 * @return depth-cue descriptor
 */
DVZ_EXPORT DvzDepthCueDesc dvz_depth_cue_desc(void);


/**
 * Configure depth cueing for a point, pixel, primitive, mesh, or sphere visual.
 *
 * Primitive/mesh/sphere visuals use depth cueing through the material shader path. Point/pixel
 * visuals use the same cue parameters without lighting. The `near_depth` and `far_depth` values
 * are interpreted in the descriptor metric, where lower values are closer. The default metric is
 * normalized clip depth after the visual's scene transform. Pass NULL to disable depth cueing.
 *
 * @param visual the visual
 * @param desc the depth-cue descriptor, or NULL to disable depth cueing
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_visual_set_depth_cue(DvzVisual* visual, const DvzDepthCueDesc* desc);


/**
 * Return default point styling.
 *
 * The default point style renders filled circular points with no stroke. The `color` visual
 * attribute remains the fill color; `edge_color` and `stroke_width_px` apply when the aspect is
 * `DVZ_SHAPE_ASPECT_STROKE` or `DVZ_SHAPE_ASPECT_OUTLINE`.
 *
 * @return default point style descriptor
 */
DVZ_EXPORT DvzPointStyleDesc dvz_point_style_desc(void);


/**
 * Configure circular point fill/stroke styling.
 *
 * Pass NULL to restore the default filled/no-stroke style. The aspect is exclusive:
 * `DVZ_SHAPE_ASPECT_FILLED` draws only the fill, `DVZ_SHAPE_ASPECT_STROKE` draws only the edge,
 * and `DVZ_SHAPE_ASPECT_OUTLINE` draws the fill with an edge.
 *
 * @param visual the point visual
 * @param desc the point style descriptor, or NULL to restore defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_point_set_style(DvzVisual* visual, const DvzPointStyleDesc* desc);

/**
 * Scale point diameters without rewriting the size array.
 *
 * @param visual the point visual
 * @param scale finite nonnegative diameter multiplier, 1 restores the original sizes
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_point_set_size_scale(DvzVisual* visual, float scale);

/**
 * Scale built-in marker diameters without changing stroke widths or authored sizes.
 *
 * @param visual the marker visual
 * @param scale finite nonnegative diameter multiplier, 1 restores the original sizes
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_marker_set_size_scale(DvzVisual* visual, float scale);


/**
 * Create a scene-owned reusable symbol set.
 *
 * A set stores built-in shapes or atlas-backed bitmap, SDF and MSDF sources. Adding a source
 * refreshes texture coordinates for visuals already using the set. Failed registration leaves
 * the previously registered sources and their mappings unchanged.
 *
 * @param scene the scene
 * @param flags reserved flags
 * @return the symbol set, or NULL on error
 */
DVZ_EXPORT DvzSymbolSet* dvz_symbol_set(DvzScene* scene, uint32_t flags);


/**
 * Check whether this library supports a built-in marker symbol without allocating a symbol set.
 *
 * @param builtin the built-in symbol
 * @return true if the code-SDF marker path supports the symbol
 */
DVZ_EXPORT bool dvz_symbol_builtin_supported(DvzSymbolBuiltin builtin);


/**
 * Return whether an opaque marker outline preserves full interior coverage for this shape.
 *
 * The stroke lies inside the marker diameter. Positive widths may be subpixel. An opaque
 * edge reaching the inradius covers the entire opaque fill. Older libraries lack this query.
 *
 * @param shape the built-in marker shape
 * @return true for a supported shape
 */
DVZ_EXPORT bool dvz_marker_opaque_inset_supported(DvzMarkerShape shape);


/**
 * Register or return a built-in symbol id in one symbol set.
 *
 * Built-in symbol ids are stable within the set and currently match the corresponding
 * `DvzMarkerShape` values so marker `shape` and `symbol` data can share one retained path.
 *
 * @param symbols the symbol set
 * @param builtin the built-in symbol
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 */
DVZ_EXPORT DvzSymbolId dvz_symbol_builtin(DvzSymbolSet* symbols, DvzSymbolBuiltin builtin);


/**
 * Return default image-backed symbol source options.
 *
 * The default row stride is tightly packed. `distance_range_px` is used by SDF/MSDF sources and is
 * ignored for bitmap sources.
 *
 * @return default symbol image descriptor
 */
DVZ_EXPORT DvzSymbolImageDesc dvz_symbol_image_desc(void);


/**
 * Register an RGBA bitmap symbol source in one symbol set.
 *
 * The payload is copied into scene-owned storage. Homogeneous bitmap marker symbol arrays render
 * through a scene-owned atlas texture.
 *
 * @param symbols the symbol set
 * @param name optional diagnostic name
 * @param rgba RGBA8 payload
 * @param width source width in pixels
 * @param height source height in pixels
 * @param desc optional image source options
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 */
DVZ_EXPORT DvzSymbolId dvz_symbol_bitmap(
    DvzSymbolSet* symbols, const char* name, const void* rgba, uint32_t width, uint32_t height,
    const DvzSymbolImageDesc* desc);


/**
 * Register a single-channel SDF symbol source in one symbol set.
 *
 * The payload is copied into scene-owned storage. `desc->distance_range_px` describes the encoded
 * distance-field range in source pixels when nonzero.
 *
 * @param symbols the symbol set
 * @param name optional diagnostic name
 * @param sdf R8 SDF payload
 * @param width source width in pixels
 * @param height source height in pixels
 * @param desc optional image source options
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 */
DVZ_EXPORT DvzSymbolId dvz_symbol_sdf(
    DvzSymbolSet* symbols, const char* name, const void* sdf, uint32_t width, uint32_t height,
    const DvzSymbolImageDesc* desc);


/**
 * Register an RGB MSDF symbol source in one symbol set.
 *
 * The payload is copied into scene-owned storage. `desc->distance_range_px` describes the encoded
 * distance-field range in source pixels when nonzero.
 *
 * @param symbols the symbol set
 * @param name optional diagnostic name
 * @param msdf RGB8 MSDF payload
 * @param width source width in pixels
 * @param height source height in pixels
 * @param desc optional image source options
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 */
DVZ_EXPORT DvzSymbolId dvz_symbol_msdf(
    DvzSymbolSet* symbols, const char* name, const void* msdf, uint32_t width, uint32_t height,
    const DvzSymbolImageDesc* desc);


/**
 * Generate and register an MSDF symbol source from an SVG path string.
 *
 * The generated payload is copied into scene-owned storage through `dvz_symbol_msdf()`.
 * The pixel range must be finite and defaults to 4 when nonpositive. Generated images
 * ignore row_stride. Width times height must not exceed INT_MAX / 3. Without msdfgen SVG
 * support, this function returns `DVZ_SYMBOL_ID_INVALID`.
 *
 * @param symbols the symbol set
 * @param name optional diagnostic name
 * @param svg_path SVG path data string
 * @param width generated atlas source width in pixels
 * @param height generated atlas source height in pixels
 * @param desc optional image source options
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 */
DVZ_EXPORT DvzSymbolId dvz_symbol_svg_path(
    DvzSymbolSet* symbols, const char* name, const char* svg_path, uint32_t width, uint32_t height,
    const DvzSymbolImageDesc* desc);


/**
 * Generate and register an MSDF symbol source from an SVG path string and an explicit frame.
 *
 * The frame is the part of the SVG plane that the marker square covers, so its center is the
 * marker anchor and the path keeps its position and scale. The frame and the dimensions must have
 * the same aspect ratio. The path is filled with the nonzero winding rule.
 *
 * For visuals containing only framed paths, an outline style paints a centered stroke with
 * round joins. The edge uses the style color unless DVZ_MARKER_STYLE_FLAGS_EDGE_FROM_FACE
 * selects the item color. The item size covers the frame. Leave room inside the frame and
 * the distance range for the stroke and antialiasing. The pixel range must be finite and
 * defaults to 4 when nonpositive. The generated image ignores row_stride.
 *
 * @param symbols the symbol set
 * @param name optional diagnostic name
 * @param svg_path SVG path data string, with y pointing down
 * @param frame left, top, right and bottom of the frame in SVG coordinates
 * @param width generated atlas source width in pixels
 * @param height generated atlas source height in pixels
 * @param desc optional image source options
 * @return the symbol id, or DVZ_SYMBOL_ID_INVALID on error
 */
DVZ_EXPORT DvzSymbolId dvz_symbol_svg_path_frame(
    DvzSymbolSet* symbols, const char* name, const char* svg_path, const double frame[4],
    uint32_t width, uint32_t height, const DvzSymbolImageDesc* desc);


/**
 * Bind a reusable symbol set to a marker visual.
 *
 * Marker visuals accept built-in code-SDF ids and homogeneous bitmap/SDF/MSDF symbol arrays. Mixed
 * built-in/texture-backed or mixed-encoding arrays are rejected for now.
 *
 * @param visual the marker visual
 * @param symbols the symbol set, or NULL to clear the binding
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_marker_set_symbols(DvzVisual* visual, const DvzSymbolSet* symbols);


/**
 * Set every existing marker item to one built-in symbol.
 *
 * This convenience writes the marker's dense `"shape"`/`"symbol"` attribute and requires an
 * existing dense item count, usually from `"position"`.
 *
 * @param visual the marker visual
 * @param builtin the built-in symbol
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_marker_set_symbol(DvzVisual* visual, DvzSymbolBuiltin builtin);


/**
 * Return default marker styling.
 *
 * The default marker style renders filled markers with no stroke. The `color` visual attribute
 * remains the fill color; `edge_color` and `stroke_width_px` apply when the aspect is
 * `DVZ_SHAPE_ASPECT_STROKE` or `DVZ_SHAPE_ASPECT_OUTLINE`.
 *
 * @return default marker style descriptor
 */
DVZ_EXPORT DvzMarkerStyle dvz_marker_style(void);


/**
 * Configure marker fill/stroke styling.
 *
 * Pass NULL to restore the default filled/no-stroke style. The aspect is exclusive:
 * `DVZ_SHAPE_ASPECT_FILLED` draws only the fill, `DVZ_SHAPE_ASPECT_STROKE` draws only the edge,
 * and `DVZ_SHAPE_ASPECT_OUTLINE` draws the fill with an edge.
 *
 * @param visual the marker visual
 * @param style the marker style descriptor, or NULL to restore defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_marker_set_style(DvzVisual* visual, const DvzMarkerStyle* style);


/**
 * Configure the circular item query region of a point, marker or stock symbol batch.
 *
 * The radius is at least min_radius_px for each positive visible diameter. Texture padding can
 * be excluded with diameter_scale. Rotation and holes do not alter this approximate hit region.
 * Enable item queries with dvz_visual_set_query_capabilities() after configuring the radius.
 *
 * @param visual point, marker or stock marker visual
 * @param min_radius_px nonnegative minimum radius in logical pixels
 * @param diameter_scale positive scale from stored diameter to pick diameter, normally 1
 * @return DVZ_OK on success or DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_marker_set_pick_radius(
    DvzVisual* visual, float min_radius_px, float diameter_scale);



/*************************************************************************************************/
/*  Visual family constructors                                                                   */
/*************************************************************************************************/

/**
 * Create a point visual.
 *
 * Renders screen-space antialiased circular sprites with `position` (vec3), `color` (RGBA8),
 * `diameter_px` (float, in pixels), and optional `item_state` (uint32_t DvzItemStateKind bitfield).
 * `dvz_point_set_style()` controls optional edge styling with `edge_color`,
 * `stroke_width_px`, and a filled/stroke/outline aspect.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_point(DvzScene* scene, uint32_t flags);


/**
 * Create a Gaussian splat visual.
 *
 * Renders one screen-facing Gaussian footprint per item with `position` (vec3), `color` (RGBA8),
 * `sigma` (vec2, screen pixels), and `angle` (float radians). The first implementation uses
 * center depth, depth test on, depth writes off through alpha blending, and no sorting or
 * projected 3D covariance.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_splat(DvzScene* scene, uint32_t flags);


/**
 * Create a pixel visual.
 *
 * Renders screen-space square sprites with `position` (vec3), `color` (RGBA8),
 * `pixel_size_px` (float, in pixels), and optional `item_state` (uint32_t DvzItemStateKind
 * bitfield). WGSL/WebGPU emission lowers each item to an instanced quad.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_pixel(DvzScene* scene, uint32_t flags);


/**
 * Create a marker visual.
 *
 * Renders screen-space code-SDF marker sprites with dense `position` (vec3), `color` (RGBA8),
 * `diameter_px` (float in pixels), `angle` (float radians), and `shape`/`symbol` (uint32_t built-in
 * symbol id) attributes. Optional `item_state` (uint32_t DvzItemStateKind bitfield) supports
 * retained hover and selection styling.
 * `position` is the center of the screen-space marker bounding box, `diameter_px` is its width and
 * height, and positive `angle` rotates counter-clockwise in rendered y-up coordinates. Built-in
 * code-SDF shapes include the standard Datoviz marker vocabulary plus target.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_marker(DvzScene* scene, uint32_t flags);


/**
 * Create a sphere impostor visual.
 *
 * Sphere visuals render one analytic 3D sphere per item from `position` (vec3 center), `color`
 * (RGBA8), and `radius` (float). The GLSL backend reconstructs the sphere surface in the
 * fragment shader, writes sphere-surface depth, and uses analytic antialiasing at the silhouette.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_sphere(DvzScene* scene, uint32_t flags);


/**
 * Set the sphere impostor rendering mode.
 *
 * `DVZ_SPHERE_MODE_FAST_IMPOSTOR` uses the cheap point-coordinate sphere reconstruction.
 * `DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR` intersects the camera ray with the sphere in the fragment
 * shader for more accurate surface position, normal, and depth.
 *
 * @param visual the sphere visual
 * @param mode the rendering mode
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_sphere_set_mode(DvzVisual* visual, DvzSphereMode mode);


/**
 * Create a segment visual.
 *
 * v0.4 segment visuals render independent endpoint pairs as analytic screen-space
 * stroked line segments. Dense attributes are `position_start` (vec3), `position_end` (vec3),
 * `color` (RGBA8), and `stroke_width_px` (float width in pixels). Segment caps default to butt at
 * both ends.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_segment(DvzScene* scene, uint32_t flags);


/**
 * Configure segment endpoint caps.
 *
 * Arrow caps, dashes, scalar color, and per-item cap attributes are deferred. Supported first
 * slice caps are none, round, triangle-in, triangle-out, square, and butt.
 *
 * @param visual the segment visual
 * @param start_cap cap applied to `position_start`
 * @param end_cap cap applied to `position_end`
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_segment_set_caps(DvzVisual* visual, DvzSegmentCap start_cap, DvzSegmentCap end_cap);


/**
 * Return default vector styling.
 *
 * The default style renders a tail-anchored vector with a triangular end cap. `scale` multiplies
 * each dense `vector` attribute before endpoint derivation.
 *
 * @return default vector style descriptor
 */
DVZ_EXPORT DvzVectorStyle dvz_vector_style(void);


/**
 * Create a vector visual.
 *
 * Straight vector items accept dense `position` (vec3 tail/anchor), `vector` (vec3 displacement),
 * `color` (RGBA8), and `stroke_width_px` (float pixels). The first native lowering renders each item
 * through the scene segment stroke pipeline with source item identity preserved.
 *
 * Curved mode omits `vector`; `position`, `color`, and `stroke_width_px` are then interpreted as
 * path points, optionally grouped by dvz_vector_set_subpaths().
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_vector(DvzScene* scene, uint32_t flags);


/**
 * Configure vector styling.
 *
 * v0.4 supports visual-wide scale, anchor, endpoint caps, and path join settings.
 * Passing NULL restores the defaults.
 *
 * @param visual the vector visual
 * @param style style descriptor, or NULL for defaults
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_vector_set_style(DvzVisual* visual, const DvzVectorStyle* style);


/**
 * Set explicit curved-vector subpath lengths for a vector visual.
 *
 * When unset in curved mode, all points belong to one open vector path. Lengths are consumed in
 * order and must sum to the vector visual's path-point count at emission time.
 *
 * @param visual the vector visual
 * @param subpath_count number of subpaths
 * @param lengths point count for each subpath
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_vector_set_subpaths(
    DvzVisual* visual, uint32_t subpath_count, const uint32_t* lengths);


/**
 * Create a primitive visual.
 *
 * Renders raw GPU primitives (point lists, line lists/strips, triangle lists/strips) with
 * built-in shaders. Accepts `position` (vec3) and `color` (RGBA8), plus optional `normal`
 * (vec3) and optional `"index"` buffer bindings for indexed draws.
 *
 * @param scene the scene
 * @param topology primitive topology, fixed at construction time
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_primitive(
    DvzScene* scene, DvzPrimitiveTopology topology, uint32_t flags);


/**
 * Create a mesh visual.
 *
 * v0.4 meshes use a triangle-list topology with `position` (vec3), optional
 * `color` (RGBA8, defaulting to opaque white when omitted), optional `normal` (vec3), optional
 * `texcoords` (vec2), optional `instance_transform` (mat4, one per instance), and optional
 * `"index"` buffer bindings for indexed draws. Binding an RGBA8 2D sampled field to the
 * `"texture"` slot enables the first retained textured-mesh shader path.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_mesh(DvzScene* scene, uint32_t flags);


/**
 * Create a two-sided opaque surface of convex planar quads with solid closed strokes.
 *
 * Each quad paints its fill and centered ring together. Interior samples use the face depth.
 * Exterior stroke samples use the nearest edge depth. Both test and write scene depth without
 * bias. The four authored edges do not include either diagonal. Width zero or edge alpha zero
 * disables a ring. Colors are unlit, with binary sample coverage.
 *
 * Supply DATA coordinates rebased to a common float32 frame before conversion. The visual
 * copies the arrays. Keep geometry and style immutable and replace the visual as a unit.
 * Camera changes preserve pixel widths. Nonlinear scales and selection queries are unsupported.
 *
 * @param scene owning scene
 * @param positions four distinct cyclic float32 xyz positions per face, shape [count,4,3]
 * @param fills one opaque RGBA8 fill per face
 * @param edges one opaque or disabled RGBA8 stroke per face
 * @param widths full widths in framebuffer pixels, each from 0 to 4096
 * @param join miter, round or bevel
 * @param miter_limit maximum miter length in half-widths, from 1 to 64, then bevel
 * @param count number of faces, from 1 to 65536
 * @return the new visual or NULL on invalid input or allocation failure
 */
DVZ_EXPORT DvzVisual* dvz_surface_quads(
    DvzScene* scene, const vec3* positions, const DvzColor* fills, const DvzColor* edges,
    const float* widths, DvzPathJoin join, float miter_limit, uint32_t count);


/**
 * Copy authored per-vertex fragment coverage for an ordinary triangle mesh.
 *
 * Each vec2 stores signed distance and an exact 0/1 zero-inclusion flag. The distance is
 * perspective-interpolated; positive fragments survive, negative fragments are discarded,
 * and zero survives only when the triangle's flag is one. Flags must agree at all vertices
 * of each triangle. NULL with vertex_count zero clears coverage. No epsilon is applied.
 *
 * Supported: untextured, noninstanced OPAQUE/BLENDED/WBOIT meshes, optionally with an indexed
 * state bank. Dense item_state, MASK, depth peeling and scene-depth production/consumption
 * conflict. Index data must be CPU-backed and must not advertise storage usage.
 * These authored coverage inputs affect both rendering and FACE/ITEM identity queries.
 *
 * @param mesh the mesh
 * @param clip copied float32 [vertex_count,2] values, or NULL to clear
 * @param vertex_count exact position count, or zero when clearing
 * @return DVZ_OK on success, DVZ_ERROR without mutation on invalid input
 */
DVZ_EXPORT DvzResult
dvz_mesh_set_fragment_clip(DvzVisual* mesh, const vec2* clip, uint32_t vertex_count);


/**
 * Upload a CPU geometry object into a mesh visual.
 *
 * Geometry positions, colors, normals, texture coordinates, and optional triangle indices are
 * copied into the visual's retained attribute and index buffers.
 *
 * @param visual the mesh visual
 * @param geometry the CPU geometry object
 * @return 0 on success, -1 on invalid input or upload failure
 */
DVZ_EXPORT DvzResult dvz_mesh_set_geometry(DvzVisual* visual, const DvzGeometry* geometry);


/**
 * Create a scene-owned semantic graph object.
 *
 * A graph stores user-provided node positions and indexed edges. Layout algorithms are intentionally
 * external to the first public API slice and can update node positions through
 * `dvz_graph_set_node_positions()`.
 *
 * @param scene the scene
 * @param flags reserved graph flags
 * @return the graph, or NULL on allocation failure
 */
DVZ_EXPORT DvzGraph* dvz_graph(DvzScene* scene, uint32_t flags);


/**
 * Destroy a scene-owned graph object.
 *
 * @param graph the graph
 */
DVZ_EXPORT void dvz_graph_destroy(DvzGraph* graph);


/**
 * Return the default graph edge style descriptor.
 *
 * @return default graph edge style
 */
DVZ_EXPORT DvzGraphEdgeStyle dvz_graph_edge_style(void);


/**
 * Replace the graph node array and reset node style defaults.
 *
 * Existing edges are discarded because their endpoints may no longer be valid. Call
 * `dvz_graph_set_node_positions()` after this function to set or update semantic node positions.
 *
 * @param graph the graph
 * @param node_count number of nodes
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_graph_set_node_count(DvzGraph* graph, uint32_t node_count);


/**
 * Update graph node positions without changing node styles or edges.
 *
 * @param graph the graph
 * @param first_node first node index
 * @param node_count number of node positions to update
 * @param positions borrowed node positions
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_graph_set_node_positions(
    DvzGraph* graph, uint32_t first_node, uint32_t node_count, const dvec3* positions);


/**
 * Replace the graph edge array and reset edge style defaults.
 *
 * Edge endpoints are left at their default values until `dvz_graph_set_edge_endpoints()` is called.
 *
 * @param graph the graph
 * @param edge_count number of edges
 * @return 0 on success, -1 on invalid endpoints or allocation failure
 */
DVZ_EXPORT DvzResult dvz_graph_set_edge_count(DvzGraph* graph, uint32_t edge_count);


/**
 * Update graph edge endpoints.
 *
 * Edge endpoints reference node indices in the current graph node array.
 *
 * @param graph the graph
 * @param first_edge first edge index
 * @param edge_count number of edges
 * @param endpoints borrowed packed endpoint array: source0, target0, source1, target1, ...
 * @return 0 on success, -1 on invalid endpoints or allocation failure
 */
DVZ_EXPORT DvzResult
dvz_graph_set_edge_endpoints(DvzGraph* graph, uint32_t first_edge, uint32_t edge_count,
                const uint32_t* endpoints);


/**
 * Set stable graph node user ids.
 *
 * @param graph the graph
 * @param first_node first node index
 * @param node_count number of nodes
 * @param ids borrowed user-id array
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_graph_set_node_ids(
    DvzGraph* graph, uint32_t first_node, uint32_t node_count, const uint64_t* ids);


/**
 * Set stable graph edge user ids.
 *
 * @param graph the graph
 * @param first_edge first edge index
 * @param edge_count number of edges
 * @param ids borrowed user-id array
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_graph_set_edge_ids(DvzGraph* graph, uint32_t first_edge, uint32_t edge_count,
                   const uint64_t* ids);


/**
 * Configure graph edge rendering.
 *
 * `DVZ_GRAPH_EDGE_MODE_SEGMENT` lowers edges to fast independent segment visuals.
 * `DVZ_GRAPH_EDGE_MODE_PATH` lowers straight edges to high-quality path strokes.
 * `DVZ_GRAPH_EDGE_MODE_BEZIER` lowers edges to tessellated cubic Bezier path strokes.
 *
 * @param graph the graph
 * @param style edge style descriptor
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_graph_set_edge_style(DvzGraph* graph, const DvzGraphEdgeStyle* style);


/**
 * Configure explicit cubic Bezier control points for graph edges.
 *
 * If omitted, Bezier mode derives gentle XY control points from each edge's endpoints.
 *
 * @param graph the graph
 * @param first_edge first edge index
 * @param edge_count number of edge controls to update
 * @param control0 borrowed first control point array
 * @param control1 borrowed second control point array
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_graph_set_edge_controls(
    DvzGraph* graph, uint32_t first_edge, uint32_t edge_count, const dvec3* control0,
    const dvec3* control1);


/**
 * Set a range of graph node colors.
 *
 * @param graph the graph
 * @param first_node first node index
 * @param node_count number of nodes
 * @param colors borrowed RGBA colors
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_graph_set_node_colors(DvzGraph* graph, uint32_t first_node, uint32_t node_count,
                      const DvzColor* colors);


/**
 * Set a range of graph node sizes in pixels.
 *
 * @param graph the graph
 * @param first_node first node index
 * @param node_count number of nodes
 * @param sizes borrowed node sizes
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_graph_set_node_sizes(DvzGraph* graph, uint32_t first_node, uint32_t node_count,
                     const float* sizes);


/**
 * Set a range of graph edge colors.
 *
 * @param graph the graph
 * @param first_edge first edge index
 * @param edge_count number of edges
 * @param colors borrowed RGBA colors
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_graph_set_edge_colors(DvzGraph* graph, uint32_t first_edge, uint32_t edge_count,
                      const DvzColor* colors);


/**
 * Set a range of graph edge stroke widths in pixels.
 *
 * @param graph the graph
 * @param first_edge first edge index
 * @param edge_count number of edges
 * @param widths borrowed edge widths
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_graph_set_edge_widths(DvzGraph* graph, uint32_t first_edge, uint32_t edge_count,
                      const float* widths);


/**
 * Create a scene-owned composite render view for a graph.
 *
 * Graph composites expose `"edges"` and `"nodes"` roles.
 *
 * @param graph the source graph
 * @param flags reserved composite flags
 * @return the composite, or NULL on allocation failure
 */
DVZ_EXPORT DvzComposite* dvz_graph_composite(DvzGraph* graph, uint32_t flags);


/**
 * Create a scene-owned semantic polygon object.
 *
 * A polygon represents one filled region with one outer ring and optional hole rings.
 *
 * @param scene the scene
 * @param flags reserved polygon flags
 * @return the polygon, or NULL on allocation failure
 */
DVZ_EXPORT DvzPolygon* dvz_polygon(DvzScene* scene, uint32_t flags);


/**
 * Destroy a scene-owned polygon object and release its copied ring data.
 *
 * @param polygon the polygon
 */
DVZ_EXPORT void dvz_polygon_destroy(DvzPolygon* polygon);


/**
 * Return the default polygon style descriptor.
 *
 * @return default polygon style
 */
DVZ_EXPORT DvzPolygonStyle dvz_polygon_style(void);


/**
 * Replace all polygon rings from a borrowed descriptor.
 *
 * @param polygon the polygon
 * @param desc borrowed polygon descriptor
 * @return 0 on success, -1 on invalid input or allocation failure
 */
DVZ_EXPORT DvzResult dvz_polygon_set_geometry(DvzPolygon* polygon, const DvzPolygonDesc* desc);


/**
 * Replace the polygon outer ring while preserving existing holes.
 *
 * @param polygon the polygon
 * @param xy borrowed XY vertex array
 * @param count number of outer ring vertices
 * @return 0 on success, -1 on invalid input or allocation failure
 */
DVZ_EXPORT DvzResult dvz_polygon_set_outer(DvzPolygon* polygon, const dvec2* xy, uint32_t count);


/**
 * Append or replace one polygon hole ring.
 *
 * Passing hole_index equal to the current hole count appends a new hole. Passing a smaller index
 * replaces that hole.
 *
 * @param polygon the polygon
 * @param hole_index hole index to replace, or current hole count to append
 * @param xy borrowed XY vertex array
 * @param count number of hole ring vertices
 * @return 0 on success, -1 on invalid input or allocation failure
 */
DVZ_EXPORT DvzResult
dvz_polygon_set_hole(DvzPolygon* polygon, uint32_t hole_index, const dvec2* xy, uint32_t count);


/**
 * Set the stable user id associated with a polygon.
 *
 * @param polygon the polygon
 * @param id stable user id
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygon_set_id(DvzPolygon* polygon, uint64_t id);


/**
 * Set polygon visibility.
 *
 * @param polygon the polygon
 * @param visible whether the polygon should render
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygon_set_visible(DvzPolygon* polygon, bool visible);


/**
 * Apply polygon render style.
 *
 * Flat style setters remain the primary API for common updates. This descriptor is a convenience
 * for applying defaults or several style fields atomically.
 *
 * @param polygon the polygon
 * @param style polygon style descriptor
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygon_set_style(DvzPolygon* polygon, const DvzPolygonStyle* style);


/**
 * Set the polygon fill color.
 *
 * @param polygon the polygon
 * @param color RGBA fill color
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygon_set_fill_color(DvzPolygon* polygon, const DvzColor color);


/**
 * Set the polygon stroke color.
 *
 * @param polygon the polygon
 * @param color RGBA stroke color
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygon_set_stroke_color(DvzPolygon* polygon, const DvzColor color);


/**
 * Set the polygon stroke width in pixels.
 *
 * @param polygon the polygon
 * @param width stroke width in pixels
 * @return 0 on success, -1 on invalid input
 */
DVZ_EXPORT DvzResult dvz_polygon_set_stroke_width_px(DvzPolygon* polygon, float width);


/**
 * Configure polygon stroke endpoint caps.
 *
 * @param polygon the polygon
 * @param start_cap cap applied to each ring start
 * @param end_cap cap applied to each ring end
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_polygon_set_stroke_caps(DvzPolygon* polygon, DvzSegmentCap start_cap, DvzSegmentCap end_cap);


/**
 * Configure polygon stroke joins.
 *
 * @param polygon the polygon
 * @param join join style
 * @param miter_limit positive finite miter limit
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_polygon_set_stroke_join(DvzPolygon* polygon, DvzPathJoin join, float miter_limit);


/**
 * Create a scene-owned composite render view for a polygon.
 *
 * @param polygon the source polygon
 * @param flags reserved composite flags
 * @return the composite, or NULL on allocation failure
 */
DVZ_EXPORT DvzComposite* dvz_polygon_composite(DvzPolygon* polygon, uint32_t flags);


/**
 * Create a scene-owned semantic polygon set object.
 *
 * A polygon set stores several independent polygon regions. Each region has its own rings and
 * style.
 *
 * @param scene the scene
 * @param flags reserved polygon-set flags
 * @return the polygon set, or NULL on allocation failure
 */
DVZ_EXPORT DvzPolygons* dvz_polygons(DvzScene* scene, uint32_t flags);


/**
 * Destroy a scene-owned polygon set object.
 *
 * @param set the polygon set
 */
DVZ_EXPORT void dvz_polygons_destroy(DvzPolygons* set);


/**
 * Append one polygon region to a polygon set.
 *
 * @param set the polygon set
 * @param desc borrowed polygon descriptor
 * @return the polygon index, or UINT32_MAX on error
 */
DVZ_EXPORT uint32_t dvz_polygons_add_region(DvzPolygons* set, const DvzPolygonDesc* desc);


/**
 * Replace one polygon region's rings.
 *
 * @param set the polygon set
 * @param polygon_index polygon index
 * @param desc borrowed polygon descriptor
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_geometry(
    DvzPolygons* set, uint32_t polygon_index, const DvzPolygonDesc* desc);


/**
 * Set one polygon region's stable user id.
 *
 * @param set the polygon set
 * @param polygon_index polygon index
 * @param id stable user id
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_polygons_set_region_id(DvzPolygons* set, uint32_t polygon_index, uint64_t id);


/**
 * Set a contiguous range of polygon region stable user ids.
 *
 * @param set the polygon set
 * @param first_polygon first polygon index
 * @param polygon_count number of regions to update
 * @param ids borrowed stable user id array
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_ids(
    DvzPolygons* set, uint32_t first_polygon, uint32_t polygon_count, const uint64_t* ids);


/**
 * Set one polygon region's visibility.
 *
 * @param set the polygon set
 * @param polygon_index polygon index
 * @param visible whether the region should render
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_polygons_set_region_visible(DvzPolygons* set, uint32_t polygon_index, bool visible);


/**
 * Set a contiguous range of polygon region visibilities.
 *
 * @param set the polygon set
 * @param first_polygon first polygon index
 * @param polygon_count number of regions to update
 * @param visible borrowed visibility array
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_visibilities(
    DvzPolygons* set, uint32_t first_polygon, uint32_t polygon_count, const bool* visible);


/**
 * Set one polygon region's fill color.
 *
 * @param set the polygon set
 * @param polygon_index polygon index
 * @param color RGBA fill color
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_fill_color(
    DvzPolygons* set, uint32_t polygon_index, const DvzColor color);


/**
 * Set a contiguous range of polygon region fill colors.
 *
 * @param set the polygon set
 * @param first_polygon first polygon index
 * @param polygon_count number of regions to update
 * @param colors RGBA fill colors
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_fill_colors(
    DvzPolygons* set, uint32_t first_polygon, uint32_t polygon_count, const DvzColor* colors);


/**
 * Set one polygon region's stroke color.
 *
 * @param set the polygon set
 * @param polygon_index polygon index
 * @param color RGBA stroke color
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_stroke_color(
    DvzPolygons* set, uint32_t polygon_index, const DvzColor color);


/**
 * Set a contiguous range of polygon region stroke colors.
 *
 * @param set the polygon set
 * @param first_polygon first polygon index
 * @param polygon_count number of regions to update
 * @param colors RGBA stroke colors
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_stroke_colors(
    DvzPolygons* set, uint32_t first_polygon, uint32_t polygon_count, const DvzColor* colors);


/**
 * Set one polygon region's stroke width in pixels.
 *
 * @param set the polygon set
 * @param polygon_index polygon index
 * @param width stroke width in pixels
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_polygons_set_region_stroke_width_px(DvzPolygons* set, uint32_t polygon_index, float width);


/**
 * Set a contiguous range of polygon region stroke widths.
 *
 * @param set the polygon set
 * @param first_polygon first polygon index
 * @param polygon_count number of regions to update
 * @param widths stroke widths in pixels
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_polygons_set_region_stroke_widths_px(
    DvzPolygons* set, uint32_t first_polygon, uint32_t polygon_count, const float* widths);


/**
 * Configure polygon-set stroke endpoint caps.
 *
 * @param set the polygon set
 * @param start_cap cap applied to each ring start
 * @param end_cap cap applied to each ring end
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_polygons_set_stroke_caps(DvzPolygons* set, DvzSegmentCap start_cap, DvzSegmentCap end_cap);


/**
 * Configure polygon-set stroke joins.
 *
 * @param set the polygon set
 * @param join join style
 * @param miter_limit positive finite miter limit
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_polygons_set_stroke_join(DvzPolygons* set, DvzPathJoin join, float miter_limit);


/**
 * Create a scene-owned composite render view for a polygon set.
 *
 * @param set the polygon set
 * @param flags reserved composite flags
 * @return the composite, or NULL on allocation failure
 */
DVZ_EXPORT DvzComposite* dvz_polygons_composite(DvzPolygons* set, uint32_t flags);


/**
 * Choose persistent overlap order for a polygon or polygon-set composite view.
 *
 * The default ITEMS order paints each region's fill then stroke in append order.
 * COLLECTION paints all fills before all strokes, keeping map boundaries on top.
 * This policy persists across geometry and style changes and can change after attachment.
 *
 * @param composite polygon or polygon-set view
 * @param order overlap composition order
 * @return success or an error for an invalid view or order
 */
DVZ_EXPORT DvzResult dvz_polygon_composite_set_order(
    DvzComposite* composite, DvzPolygonOrder order);


/**
 * Destroy a scene-owned composite render view.
 *
 * @param composite the composite
 */
DVZ_EXPORT void dvz_composite_destroy(DvzComposite* composite);


/**
 * Return the number of generated visuals owned by a composite.
 *
 * @param composite the composite
 * @return generated visual count
 */
DVZ_EXPORT uint32_t dvz_composite_visual_count(const DvzComposite* composite);


/**
 * Return a generated visual by role index.
 *
 * @param composite the composite
 * @param index role index
 * @return the generated visual, or NULL when out of range
 */
DVZ_EXPORT DvzVisual* dvz_composite_visual_at(DvzComposite* composite, uint32_t index);


/**
 * Return a generated visual by role name.
 *
 * Polygon composites expose "fill" and "stroke" roles. Semantic geometry, color,
 * visibility, and stroke style are regenerated from the polygon object. Presentation
 * settings belong to the view and persist across these updates; paint composition
 * remains unlit, depth-free source-over. Use a mesh for a physical lit surface.
 *
 * @param composite the composite
 * @param role role name
 * @return the generated visual, or NULL when absent
 */
DVZ_EXPORT DvzVisual* dvz_composite_visual(DvzComposite* composite, const char* role);


/**
 * Create a path visual.
 *
 * A path accepts `position` (vec3), `color` (RGBA8), and optional per-point `stroke_width_px`
 * (float, pixels). Without `stroke_width_px`, paths use the primitive line-strip pipeline. With
 * `stroke_width_px`, paths use the scene.path screen-space stroke pipeline.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_path(DvzScene* scene, uint32_t flags);


/**
 * Create one closed, solid miter rectangle stroke for an affine 2D DATA panel.
 *
 * The visual copies four cyclic corners and closes the last edge automatically. It applies
 * the stroke color once over the union of all four sides, even when the inner hole collapses.
 * Segment queries retain the input edge order. The first edge wins equal-distance ties.
 * Replace the entire visual when changing geometry or style. For separate paint operations
 * create separate visuals and attach them in source order after any face paint.
 *
 * @param scene owning scene
 * @param corners four distinct axis-aligned float32 xy positions in cyclic order
 * @param color straight RGBA8 stroke color
 * @param width_px full stroke width in logical pixels, greater than zero and at most 4096
 * @param corner_count exactly four
 * @return the new visual or NULL on invalid input or allocation failure
 */
DVZ_EXPORT DvzVisual* dvz_path_rectangle(
    DvzScene* scene, const vec2* corners, DvzColor color, float width_px, uint32_t corner_count);



/**
 * Configure caps applied to each open subpath endpoint.
 *
 * Arrow caps, dashes, per-item cap attributes, and closed subpaths are deferred. Supported first
 * slice caps are none, round, triangle-in, triangle-out, square, and butt.
 *
 * @param visual the path visual
 * @param start_cap cap applied to each open subpath start
 * @param end_cap cap applied to each open subpath end
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_path_set_caps(DvzVisual* visual, DvzSegmentCap start_cap, DvzSegmentCap end_cap);

/**
 * Exclude disks around each open stroked subpath's authored endpoints.
 *
 * All segments exclude the union of the endpoint disks, including later returns into a disk.
 * Radii use logical screen pixels, default to zero, and must be finite and nonnegative.
 * Coverage is zero through the radius and feathers over one physical pixel outside it.
 * Closed subpaths and primitive line-strip paths ignore these gaps. An endpoint outside the
 * camera's near/far depth interval contributes no disk. Positions and depth testing are unchanged.
 *
 * @param visual path visual
 * @param start_px start disk radius in logical pixels
 * @param end_px end disk radius in logical pixels
 * @return DVZ_OK on success, or an error on invalid input or forbidden mutation
 */
DVZ_EXPORT DvzResult dvz_path_set_endpoint_gaps(DvzVisual* visual, float start_px, float end_px);



/**
 * Configure the join style and miter limit for stroked path corners.
 *
 * `DVZ_PATH_JOIN_MITER` falls back to bevel when the miter length exceeds `miter_limit` times
 * the local stroke width. Round and bevel joins ignore the limit.
 *
 * @param visual the path visual
 * @param join the path join style
 * @param miter_limit positive finite miter limit
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_path_set_join(DvzVisual* visual, DvzPathJoin join, float miter_limit);


/**
 * Return a solid stroke dash descriptor (`count == 0`, butt dash caps).
 *
 * @return the solid dash descriptor
 */
DVZ_EXPORT DvzStrokeDash dvz_stroke_dash(void);


/**
 * Dash a stroked path on the GPU in screen space.
 *
 * The pattern alternates on and off lengths in logical pixels, starting with on; an odd count is
 * repeated once and at most 16 entries remain. `offset_px` shifts the pattern start and wraps
 * modulo the period. The pattern restarts at every subpath start and after every non-finite row,
 * and stays continuous across vertices, joins, clipping and panning. Lengths are measured on the
 * projected path in each view, so zooming never changes dash lengths on screen. `dash->cap` is
 * drawn at both ends of every dash; the path caps apply at subpath ends lying inside a dash.
 * Picking and queries keep the solid stroke footprint.
 *
 * Dashing needs the stroked lane (`stroke_width_px`). THIN and ENVELOPE paths refuse it; an AUTO
 * path draws STROKED.
 *
 * @param visual the path visual
 * @param dash the dash pattern, or NULL or `count == 0` for a solid stroke
 * @return DVZ_OK on success, or an error on invalid input, unsupported line mode or forbidden
 *         mutation; the previous dash is kept on error
 */
DVZ_EXPORT DvzResult dvz_path_set_dash(DvzVisual* visual, const DvzStrokeDash* dash);


/**
 * Set explicit subpath lengths for a path visual.
 *
 * When unset, all points belong to one open subpath. Lengths are consumed in order and must sum to
 * the path position count at emission time.
 *
 * @param visual the path visual
 * @param subpath_count number of subpaths
 * @param lengths point count for each subpath
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_path_set_subpaths(
    DvzVisual* visual, uint32_t subpath_count, const uint32_t* lengths);


/**
 * Request the line representation of a path visual.
 *
 * `DVZ_PATH_LINE_STROKED` is the default and keeps today's rendering. `DVZ_PATH_LINE_THIN` draws
 * every finite authored segment as a one-physical-pixel line list, rasterized by the backend
 * without anti-aliasing. It never connects across non-finite rows or subpaths. It ignores
 * `line_width`, caps, joins and endpoint gaps. Queries on a thin path return the same authored
 * segment IDs as the stroked path.
 *
 * `DVZ_PATH_LINE_ENVELOPE` requests a GPU series envelope for eligible uniform opaque planar
 * paths with monotone x and a supported transform. Unsupported attachment views or limits use
 * STROKED and report the reason in `dvz_panel_path_line_status()`. Envelope queries block item
 * selection with UNSUPPORTED_REPRESENTATION and do not invent authored segment identities.
 * `DVZ_PATH_LINE_AUTO` chooses only STROKED or ENVELOPE using a measured execution profile;
 * without an applicable profile it draws STROKED and reports UNCALIBRATED.
 *
 * @param visual the path visual
 * @param mode the requested line mode
 * @return DVZ_OK on success, or an error on invalid or unsupported input or forbidden mutation;
 *         the mode is unchanged on error
 */
DVZ_EXPORT DvzResult dvz_path_set_line_mode(DvzVisual* visual, DvzPathLineMode mode);


/**
 * Return the line representation requested for a path visual.
 *
 * @param visual the path visual
 * @return the requested mode, or `DVZ_PATH_LINE_STROKED` for an invalid visual
 */
DVZ_EXPORT DvzPathLineMode dvz_path_line_mode(const DvzVisual* visual);


/**
 * Copy the committed line-mode status of a path visual in one panel.
 *
 * Before the first successful emission that draws the attachment, the status reports
 * `DVZ_PATH_LINE_REASON_NOT_EMITTED`, the requested mode, and zero counts. A failed emission
 * leaves the status unchanged.
 *
 * @param panel the panel holding the attachment
 * @param visual the path visual attached once to `panel`
 * @param out output status, fully written on success
 * @return DVZ_OK on success, or an error for a non-path visual, a visual not attached to the
 *         panel, or a visual attached to it more than once
 */
DVZ_EXPORT DvzResult dvz_panel_path_line_status(
    const DvzPanel* panel, const DvzVisual* visual, DvzPathLineStatus* out);


/**
 * Create an image visual.
 *
 * The current image path supports one sampled 2D texture per visual. The quad-corner form accepts
 * `position` (vec3, 4 corner vertices in triangle-strip order) and `texcoords` (vec2, matching
 * UVs). The retained per-item form accepts one anchor `position` and `extent` per image item, with
 * optional `tex_rect` atlas rectangles and per-item `anchor`. Bind texture data with a scene-owned
 * sampled field via `dvz_visual_set_field()`.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_image(DvzScene* scene, uint32_t flags);


/**
 * Set the sampler filter mode for an image visual.
 *
 * `DVZ_IMAGE_SAMPLING_LINEAR` is the default. `DVZ_IMAGE_SAMPLING_NEAREST` emits a nearest
 * minification and magnification sampler for pixel-exact image rendering.
 * `DVZ_IMAGE_SAMPLING_HANNING` resamples the texture like Matplotlib's Agg `hanning` filter:
 * cosine interpolation between texel centres when upsampling, and a Hanning kernel whose radius is
 * the screen footprint of one pixel in texels when downsampling. Colours are averaged with
 * premultiplied alpha, like Matplotlib's RGBA interpolation stage. This image-specific
 * compatibility convenience delegates to `dvz_visual_set_field_sampling(image, "field", ...)`;
 * new slot-oriented code should prefer the general field-sampling API.
 *
 * @param visual the image visual
 * @param sampling the image sampler filter mode
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_image_set_sampling(DvzVisual* visual, DvzImageSampling sampling);


/**
 * Create a labels visual.
 *
 * Labels visuals render integer sampled fields with categorical scale metadata. They use the same
 * image placement attributes as image visuals: `position`, `extent`, `anchor`, and `tex_rect`.
 * Bind the integer sampled field with `dvz_visual_set_field(labels, "field", field)` and the
 * categorical scale with `dvz_visual_set_scale(labels, "labels", scale)`.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_labels(DvzScene* scene, uint32_t flags);


/**
 * Set the global opacity multiplier on a labels visual.
 *
 * @param visual the labels visual
 * @param opacity opacity multiplier in [0, 1]
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_labels_set_opacity(DvzVisual* visual, float opacity);


/**
 * Set the transparent background label ID on a labels visual.
 *
 * @param visual the labels visual
 * @param label_id background label ID
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_labels_set_background(DvzVisual* visual, DvzCategoryId label_id);


/**
 * Set the selected label ID on a labels visual.
 *
 * @param visual the labels visual
 * @param label_id selected label ID
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_labels_set_selected(DvzVisual* visual, DvzCategoryId label_id);


/**
 * Clear the selected label ID on a labels visual.
 *
 * @param visual the labels visual
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_labels_clear_selected(DvzVisual* visual);


/**
 * Set the hidden label IDs on a labels visual.
 *
 * @param visual the labels visual
 * @param ids hidden label IDs, or NULL when count is 0
 * @param count hidden label ID count
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_labels_set_hidden(DvzVisual* visual, const DvzCategoryId* ids, uint32_t count);


/**
 * Configure boundary rendering on a labels visual.
 *
 * @param visual the labels visual
 * @param enabled whether boundary rendering is enabled
 * @param width_px boundary width in pixels
 * @param color boundary color
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_labels_set_boundary(DvzVisual* visual, bool enabled, float width_px, DvzColor color);


/**
 * Set the deterministic fallback-color seed on a labels visual.
 *
 * @param visual the labels visual
 * @param seed fallback-color seed
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_labels_set_fallback_seed(DvzVisual* visual, uint32_t seed);


/**
 * Set the slice axis for a 3D labels visual.
 *
 * @param visual the labels visual
 * @param axis slice axis
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_labels_set_slice_axis(DvzVisual* visual, DvzVolumeAxis axis);


/**
 * Set the slice position for a 3D labels visual.
 *
 * @param visual the labels visual
 * @param position normalized slice position in [0, 1]
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_labels_set_slice_position(DvzVisual* visual, double position);


/**
 * Return the retained labels state for inspection.
 *
 * @param visual the labels visual
 * @return the labels state, or NULL on error
 */
DVZ_EXPORT const DvzLabelsState* dvz_labels_state(const DvzVisual* visual);


/**
 * Create a glyph visual.
 *
 * Renders atlas-backed glyph quads with `position` (vec3 anchor), `bounds` (vec4 local pixel
 * bounds), `texcoords` (vec4 atlas UV bounds), `color` (RGBA8), `angle` (float radians), and a
 * bound 2D sampled field. Positive `angle` rotates counter-clockwise in rendered y-up coordinates.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_glyph(DvzScene* scene, uint32_t flags);


/**
 * Bind a font atlas to a glyph visual.
 *
 * This configures the atlas sampled field, distance-field encoding, and distance range used by
 * the glyph shader. The atlas remains owned by the font's scene and must outlive the glyph visual.
 *
 * @param visual the glyph visual
 * @param atlas the text atlas
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_glyph_set_atlas(DvzVisual* visual, const DvzTextAtlas* atlas);


/**
 * Create a volume visual.
 *
 * Volume visuals retain a 3D sampled field bound through
 * `dvz_visual_set_field(volume, "field", field)`. The native runtime renders a box proxy and
 * supports full-volume composite rendering by default, plus slice and MIP modes.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual
 */
DVZ_EXPORT DvzVisual* dvz_volume(DvzScene* scene, uint32_t flags);


/**
 * Set the global opacity multiplier on a volume visual.
 *
 * @param visual the volume visual
 * @param opacity opacity multiplier in [0, 1]
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_opacity(DvzVisual* visual, float opacity);


/**
 * Set the texture sampling mode on a volume visual.
 *
 * @param visual the volume visual
 * @param sampling the sampling mode
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_volume_set_sampling(DvzVisual* visual, DvzVolumeSamplingMode sampling);


/**
 * Set the volume render mode.
 *
 * @param visual the volume visual
 * @param mode the render mode
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_render_mode(DvzVisual* visual, DvzVolumeRenderMode mode);


/**
 * Set the volume slice axis.
 *
 * @param visual the volume visual
 * @param axis axis normal for slicing planes (X/Y/Z)
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_slice_axis(DvzVisual* visual, DvzVolumeAxis axis);


/**
 * Set the normalized volume slice position.
 *
 * @param visual the volume visual
 * @param position slice position in [0, 1], where 0 is the minimum axis coordinate
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_slice_position(DvzVisual* visual, double position);


/**
 * Set the volume raymarch step count used by MIP and composite rendering.
 *
 * @param visual the volume visual
 * @param step_count number of raymarch samples
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_step_count(DvzVisual* visual, uint32_t step_count);


/**
 * Set the object-space volume proxy bounds.
 *
 * The bounds control the rendered box geometry while preserving normalized UVW texture sampling.
 * They are useful for displaying anisotropic volumes in their physical aspect ratio.
 *
 * @param visual the volume visual
 * @param bounds_min minimum object-space coordinate
 * @param bounds_max maximum object-space coordinate
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_volume_set_bounds(DvzVisual* visual, const double bounds_min[3], const double bounds_max[3]);


/**
 * Set the mapping from normalized volume coordinates to texture UVW coordinates.
 *
 * `axis_order[i]` selects the normalized volume coordinate used for texture axis `i`.
 * `axis_flip[i]` flips texture axis `i` after reordering. Pass NULL for `axis_flip` to disable
 * all flips.
 *
 * @param visual the volume visual
 * @param axis_order texture-axis source order, a permutation of 0, 1, 2
 * @param axis_flip optional per-texture-axis flips
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_axis_mapping(
    DvzVisual* visual, const uint32_t axis_order[3], const bool axis_flip[3]);


/**
 * Set the scalar value range used before transfer texture lookup.
 *
 * @param visual the volume visual
 * @param min minimum scalar value mapped to 0
 * @param max maximum scalar value mapped to 1
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_value_range(DvzVisual* visual, double min, double max);


/**
 * Set piecewise-linear opacity stops for scalar volume transfer.
 *
 * @param visual the volume visual
 * @param stops alpha stops sorted or unsorted by position
 * @param count number of stops, at most 8
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_alpha_stops(
    DvzVisual* visual, const DvzVolumeAlphaStop* stops, uint32_t count);


/**
 * Enable axis-aligned clipping on a volume visual.
 *
 * @param visual the volume visual
 * @param clip_min minimum normalized clip coordinate
 * @param clip_max maximum normalized clip coordinate
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_volume_set_clipping_box(DvzVisual* visual, const double clip_min[3], const double clip_max[3]);


/**
 * Enable arbitrary plane clipping on a volume visual.
 *
 * The plane is defined in normalized volume coordinates. Voxels for which
 * `dot(normal, uvw - point)` has the selected sign are kept.
 *
 * @param visual the volume visual
 * @param point point on the clipping plane, in normalized volume coordinates
 * @param normal non-zero clipping plane normal
 * @param keep_positive whether to keep the positive side of the plane
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_set_clipping_plane(
    DvzVisual* visual, const double point[3], const double normal[3], bool keep_positive);


/**
 * Disable arbitrary plane clipping on a volume visual.
 *
 * @param visual the volume visual
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_clear_clipping_plane(DvzVisual* visual);


/**
 * Disable all clipping on a volume visual.
 *
 * @param visual the volume visual
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult dvz_volume_clear_clipping(DvzVisual* visual);


/**
 * Return the retained volume state for inspection.
 *
 * @param visual the volume visual
 * @return the volume state, or NULL on error
 */
DVZ_EXPORT const DvzVolumeState* dvz_volume_state(const DvzVisual* visual);




/**
 * Create the default V1 stock marker style.
 *
 * @return a DISC style with antialiasing enabled
 */
DVZ_EXPORT DvzStockMarkerStyleV1 dvz_stock_marker_style_v1(void);
/**
 * Create a V1 stock marker descriptor. Each call borrows its inputs for the duration of the call.
 *
 * @return an empty descriptor
 */
DVZ_EXPORT DvzStockMarkerDescV1 dvz_stock_marker_desc_v1(void);
/**
 * Check input bounds and alignment without allocating memory or creating a native context.
 *
 * @param desc V1 stock marker descriptor to validate
 * @return DVZ_OK for valid inputs or DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_stock_marker_validate_v1(const DvzStockMarkerDescV1* desc);
/**
 * Copy a complete immutable stock batch into one scene visual; no attachment is made.
 *
 * The caller supplies live scene storage, a readable descriptor prefix, and writable aligned
 * output storage. A nonnull descriptor whose struct_size matches this version must provide the
 * complete readable descriptor and readable stable payloads for all declared nonempty spans.
 * These are C accessibility preconditions; pointer arithmetic checks cannot prove accessibility.
 * The output must be disjoint from the descriptor, every declared input span, and all storage
 * owned by the scene. Accepted input bytes are copied; the returned visual belongs to the scene.
 *
 * A valid disjoint output is set to NULL on failure after bounded input ranges are established;
 * this includes a NULL descriptor, semantic validation errors, and allocation/resource failure.
 * An invalid/misaligned output, a detected output alias, an incomplete or misaligned descriptor
 * prefix, or an unbounded/wrapped declared range is rejected without writing the output because
 * disjointness cannot be established. No pointer is returned on these precondition failures.
 *
 * @param scene live scene owner
 * @param desc stable readable V1 descriptor, or NULL to fail with a cleared valid output
 * @param out_visual writable aligned disjoint output; scene-owned visual on success
 * @return DVZ_OK with a nonnull output, otherwise DVZ_ERROR
 */
DVZ_EXPORT DvzResult dvz_stock_marker_v1(
    DvzScene* scene, const DvzStockMarkerDescV1* desc, DvzVisual** out_visual);
/**
 * Create the default V1 stock symbol style.
 *
 * @return an undivided disc without stroke
 */
DVZ_EXPORT DvzStockSymbolStyleV1 dvz_stock_symbol_style_v1(void);
/**
 * Create a V1 stock symbol descriptor. Each call borrows its inputs for the duration of the call.
 *
 * @return an empty descriptor
 */
DVZ_EXPORT DvzStockSymbolDescV1 dvz_stock_symbol_desc_v1(void);
/**
 * Check a stock symbol batch without allocating memory or creating a native context.
 *
 * @param desc V1 stock symbol descriptor to validate
 * @return DVZ_OK for valid inputs or DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_stock_symbol_validate_v1(const DvzStockSymbolDescV1* desc);
/**
 * Copy one batch of vector symbols into an unattached scene visual.
 *
 * Items share a disc or an outline of at most 16 vertices. Vertices are x, y pairs
 * in nominal diameters from the item position, y up, each coordinate within [-1, 1]. A CLOSED
 * outline joins its last vertex to the first and paints its interior. OPEN_POLYGON closes
 * only the fill, leaving two caps on the stroke. An OPEN chain and the
 * independent vertex pairs of SEGMENTS paint only their stroke. The stroke is centered on the
 * outline, so it extends past the nominal size. Miter joins longer than four half widths become
 * bevels. A split disc also strokes its dividing diameter.
 *
 * Items have their own position, nominal diameter, counterclockwise rotation in radians, face
 * color, and edge color. Diameters and the shared stroke width are logical pixels. Positions are
 * attached as linear 2D DATA. A zero diameter hides the item. The face span is required; the edge
 * span is required exactly when the stroke width is positive. A batch has at most 1048576 items.
 *
 * The accessibility, disjointness and output clearing rules of dvz_stock_marker_v1() apply: an
 * output that is invalid or overlaps the scene, the descriptor or a declared span is not written.
 *
 * @param scene live scene owner
 * @param desc readable V1 descriptor with readable spans, or NULL to fail with a cleared output
 * @param out_visual writable aligned disjoint output; scene-owned visual on success
 * @return DVZ_OK with a nonnull output, otherwise DVZ_ERROR
 */
DVZ_EXPORT DvzResult dvz_stock_symbol_v1(
    DvzScene* scene, const DvzStockSymbolDescV1* desc, DvzVisual** out_visual);


/**
 * Replace a vector symbol batch in place while preserving its attachment and identity.
 *
 * The item count must match the existing batch. A rejected update leaves the visual unchanged.
 *
 * @param visual live visual created by dvz_stock_symbol_v1()
 * @param desc stable readable inputs disjoint from the visual's storage
 * @return DVZ_OK on success or DVZ_ERROR on invalid input
 */
DVZ_EXPORT DvzResult dvz_stock_symbol_update_v1(
    DvzVisual* visual, const DvzStockSymbolDescV1* desc);

EXTERN_C_OFF
