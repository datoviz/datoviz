/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM scene bridge 3D view wrappers                                                           */
/*************************************************************************************************/

/*
 * Direct WASM wrappers for stage 3D-4 of the 3D axes plan: the turntable controller, the public
 * 3D view state, the 3D DATA box and the panel-owned 3D axes, including their style, tick policy
 * and explicit ticks. They are generic object-ABI calls like the 2D axis wrappers. They are not
 * scene calls: the frozen scene-call allow-list is unchanged, and recorded traces cannot reach
 * these functions.
 *
 * Arguments are scalars or flat typed arrays with a documented layout and an exact element count.
 * The wrappers build the native records (`DvzAxes3DStyle`, `DvzAxisTickPolicy`, `DvzAxisTicks`)
 * from the native factories, so no native struct layout crosses the browser boundary. Every
 * wrapper validates its handles the same way as the existing wrappers, refuses non-finite numbers
 * before calling the engine, and reports failures through the scene diagnostics without changing
 * retained state. Wrapper records use calloc() like every other WASM wrapper, because
 * dvz_wasm_api_scene_destroy() releases them with free().
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "annotation/axes3d_internal.h"
#include "scene_api_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

/* Floats written by dvz_wasm_api_panel_view3d_state(). */
#define DVZ_WASM_VIEW3D_STATE_FLOATS 62

/* Doubles written by dvz_wasm_api_panel_data_box3d(). */
#define DVZ_WASM_DATA_BOX3D_DOUBLES 9

/* Words written by dvz_wasm_api_axes3d_selection(). */
#define DVZ_WASM_AXES3D_SELECTION_WORDS 13

/* Flat 3D axes style (see dvz_wasm_api_axes3d_style()): color bytes, lengths, then dash words. */
#define DVZ_WASM_AXES3D_STYLE_COLORS  20
#define DVZ_WASM_AXES3D_STYLE_LENGTHS 8
#define DVZ_WASM_AXES3D_STYLE_VALUES  (DVZ_WASM_AXES3D_STYLE_LENGTHS + 1)
#define DVZ_WASM_AXES3D_STYLE_WORDS   2



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether every float of an array is finite.
 *
 * @param values the values
 * @param count number of values
 * @return whether all values are finite
 */
static bool _finite_floats(const float* values, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
    {
        if (!isfinite(values[i]))
            return false;
    }
    return true;
}



/**
 * Return whether every double of an array is finite.
 *
 * @param values the values
 * @param count number of values
 * @return whether all values are finite
 */
static bool _finite_doubles(const double* values, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
    {
        if (!isfinite(values[i]))
            return false;
    }
    return true;
}



/**
 * Return a valid panel wrapper or NULL.
 *
 * @param handle panel handle
 * @return the panel wrapper with a live owner and panel, or NULL
 */
static DvzWasmApiPanel* _valid_panel(uint32_t handle)
{
    DvzWasmApiPanel* panel = _panel(handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL)
        return NULL;
    return panel;
}



/**
 * Return a valid 3D axes wrapper or NULL.
 *
 * @param handle 3D axes handle
 * @return the 3D axes wrapper with a live owner, panel and axes, or NULL
 */
static DvzWasmApiAxes3D* _valid_axes3d(uint32_t handle)
{
    DvzWasmApiAxes3D* axes = _axes3d(handle);
    if (axes == NULL || axes->owner == NULL || axes->panel == NULL || axes->axes == NULL)
        return NULL;
    return axes;
}



/**
 * Return whether a dimension names one of the three 3D axes.
 *
 * @param dim dimension value
 * @return whether dim is DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 */
static bool _dim3(uint32_t dim)
{
    return dim == DVZ_DIM_X || dim == DVZ_DIM_Y || dim == DVZ_DIM_Z;
}



/**
 * Copy a column-major 4x4 matrix into 16 consecutive floats.
 *
 * @param out output floats
 * @param m the matrix
 */
static void _copy_mat(float* out, const float m[4][4])
{
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            out[4 * c + r] = m[c][r];
}



/**
 * Return the IEEE-754 bits of a float.
 *
 * @param value the float
 * @return its bits
 */
static uint32_t _f32_bits(float value)
{
    uint32_t bits = 0;
    dvz_memcpy(&bits, sizeof(bits), &value, sizeof(value));
    return bits;
}



/*************************************************************************************************/
/*  Turntable                                                                                    */
/*************************************************************************************************/

/**
 * Create a scene-owned turntable controller with an initial camera view.
 *
 * This is `dvz_turntable()` with a descriptor whose `initial_view` is set and whose other fields
 * keep their defaults. `dvz_wasm_api_controller(scene, DVZ_CONTROLLER_TYPE_TURNTABLE)` creates the
 * default turntable. Bind the controller with `dvz_wasm_api_panel_bind_controller()` and
 * `DVZ_DIM_MASK_XYZ`; binding applies the turntable pose to the panel camera.
 *
 * @param scene_handle scene handle
 * @param eye_x initial eye x
 * @param eye_y initial eye y
 * @param eye_z initial eye z
 * @param target_x initial target (orbit pivot) x
 * @param target_y initial target y
 * @param target_z initial target z
 * @param up_x world up x
 * @param up_y world up y
 * @param up_z world up z
 * @return the controller handle, or zero on invalid input
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_turntable(
    uint32_t scene_handle, float eye_x, float eye_y, float eye_z, float target_x, float target_y,
    float target_z, float up_x, float up_y, float up_z)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return 0;
    const float values[9] = {eye_x, eye_y, eye_z, target_x, target_y, target_z, up_x, up_y, up_z};
    if (!_finite_floats(values, 9))
        return _fail_handle(scene, "invalid WASM turntable view");
    _clear_payload(scene);

    DvzTurntableDesc desc = dvz_turntable_desc();
    desc.initial_view.eye[0] = eye_x;
    desc.initial_view.eye[1] = eye_y;
    desc.initial_view.eye[2] = eye_z;
    desc.initial_view.target[0] = target_x;
    desc.initial_view.target[1] = target_y;
    desc.initial_view.target[2] = target_z;
    desc.initial_view.up[0] = up_x;
    desc.initial_view.up[1] = up_y;
    desc.initial_view.up[2] = up_z;

    DvzWasmApiController* controller =
        (DvzWasmApiController*)calloc(1, sizeof(DvzWasmApiController));
    if (controller == NULL)
        return _fail_handle(scene, "WASM controller wrapper allocation failed");
    controller->owner = scene;
    controller->controller = dvz_turntable(scene->scene, &desc);
    if (controller->controller == NULL || !_remember(scene, controller))
    {
        if (controller->controller != NULL)
            dvz_controller_destroy(controller->controller);
        free(controller);
        return _fail_handle(scene, "WASM turntable creation failed");
    }
    return _handle(controller);
}



/*************************************************************************************************/
/*  3D view state                                                                                */
/*************************************************************************************************/

/**
 * Copy the public 3D view state of a panel to caller-owned WASM memory.
 *
 * This reads `dvz_panel_view3d_state()` and writes 62 floats: eye (0-2), target (3-5), up
 * (6-8), projection type (9), fov_y (10), near (11), far (12), orthographic height (13), then
 * the column-major model (14-29), view (30-45) and projection (46-61) matrices. The model matrix
 * includes the arcball rotation the panel draws with. When `out_revision` is not NULL it receives
 * the 64-bit view revision as two words, low then high. A panel without a 3D view (no camera)
 * still gets a record, as natively: zero pose, identity matrices, and a 0 return value.
 *
 * @param panel_handle panel handle
 * @param out_values output floats
 * @param value_count number of floats that fit in the output (at least 62)
 * @param out_revision two output words, or NULL
 * @return 1 for a panel with a 3D view, 0 for a panel without one, negative on invalid input
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_view3d_state(
    uint32_t panel_handle, float* out_values, uint32_t value_count, uint32_t* out_revision)
{
    DvzWasmApiPanel* panel = _valid_panel(panel_handle);
    if (panel == NULL)
    {
        DvzWasmApiPanel* raw = _panel(panel_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM panel handle");
    }
    if (out_values == NULL || value_count < DVZ_WASM_VIEW3D_STATE_FLOATS)
        return _fail(panel->owner, "invalid WASM 3D view state output");

    DvzPanelView3DState state = {0};
    state.struct_size = sizeof(state);
    if (!dvz_panel_view3d_state(panel->panel, &state))
        return _fail(panel->owner, "WASM panel 3D view state failed");

    for (uint32_t i = 0; i < 3; i++)
    {
        out_values[0 + i] = state.view.eye[i];
        out_values[3 + i] = state.view.target[i];
        out_values[6 + i] = state.view.up[i];
    }
    out_values[9] = (float)state.projection.type;
    out_values[10] = state.projection.fov_y;
    out_values[11] = state.projection.near_clip;
    out_values[12] = state.projection.far_clip;
    out_values[13] = state.projection.ortho_height;
    _copy_mat(&out_values[14], state.model_matrix);
    _copy_mat(&out_values[30], state.view_matrix);
    _copy_mat(&out_values[46], state.projection_matrix);
    if (out_revision != NULL)
    {
        out_revision[0] = (uint32_t)(state.revision & 0xFFFFFFFFu);
        out_revision[1] = (uint32_t)(state.revision >> 32);
    }
    return state.enabled ? 1 : 0;
}



/*************************************************************************************************/
/*  3D DATA box                                                                                  */
/*************************************************************************************************/

/**
 * Set the DATA box of a 3D panel.
 *
 * This is `dvz_panel_set_data_box3d()` with the limits and box aspect passed as doubles. The
 * engine refuses reversed limits, a non-positive aspect and panels without a 3D camera, and the
 * panel is then unchanged.
 *
 * @param panel_handle panel handle
 * @param x_lo lower x limit
 * @param x_hi upper x limit
 * @param y_lo lower y limit
 * @param y_hi upper y limit
 * @param z_lo lower z limit
 * @param z_hi upper z limit
 * @param aspect_x world size of the box along x
 * @param aspect_y world size of the box along y
 * @param aspect_z world size of the box along z
 * @return zero on success, negative on invalid input or engine refusal
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_set_data_box3d(
    uint32_t panel_handle, double x_lo, double x_hi, double y_lo, double y_hi, double z_lo,
    double z_hi, double aspect_x, double aspect_y, double aspect_z)
{
    DvzWasmApiPanel* panel = _valid_panel(panel_handle);
    if (panel == NULL)
    {
        DvzWasmApiPanel* raw = _panel(panel_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM panel handle");
    }
    const double values[DVZ_WASM_DATA_BOX3D_DOUBLES] = {x_lo, x_hi,     y_lo,     y_hi,    z_lo,
                                                        z_hi, aspect_x, aspect_y, aspect_z};
    if (!_finite_doubles(values, DVZ_WASM_DATA_BOX3D_DOUBLES))
        return _fail(panel->owner, "invalid WASM 3D DATA box");

    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    for (uint32_t i = 0; i < 3; i++)
    {
        box.limits[i][0] = values[2 * i + 0];
        box.limits[i][1] = values[2 * i + 1];
        box.box_aspect[i] = values[6 + i];
    }
    _clear_payload(panel->owner);
    if (dvz_panel_set_data_box3d(panel->panel, &box) != DVZ_OK)
        return _fail(panel->owner, "WASM 3D DATA box refused");
    return 0;
}



/**
 * Clear the DATA box of a 3D panel.
 *
 * DATA is world again and the panel's 3D axes stop drawing.
 *
 * @param panel_handle panel handle
 * @return zero on success, negative on invalid input or engine refusal
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_clear_data_box3d(uint32_t panel_handle)
{
    DvzWasmApiPanel* panel = _valid_panel(panel_handle);
    if (panel == NULL)
    {
        DvzWasmApiPanel* raw = _panel(panel_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM panel handle");
    }
    _clear_payload(panel->owner);
    if (dvz_panel_set_data_box3d(panel->panel, NULL) != DVZ_OK)
        return _fail(panel->owner, "WASM 3D DATA box clear refused");
    return 0;
}



/**
 * Copy the DATA box of a 3D panel to caller-owned WASM memory.
 *
 * Writes nine doubles: x lo, x hi, y lo, y hi, z lo, z hi, then the x, y and z box aspect.
 *
 * @param panel_handle panel handle
 * @param out_values output doubles
 * @param value_count number of doubles that fit in the output (at least 9)
 * @return 1 when the panel has a box (written), 0 when it has none, negative on invalid input
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_data_box3d(uint32_t panel_handle, double* out_values, uint32_t value_count)
{
    DvzWasmApiPanel* panel = _valid_panel(panel_handle);
    if (panel == NULL)
    {
        DvzWasmApiPanel* raw = _panel(panel_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM panel handle");
    }
    if (out_values == NULL || value_count < DVZ_WASM_DATA_BOX3D_DOUBLES)
        return _fail(panel->owner, "invalid WASM 3D DATA box output");
    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    if (!dvz_panel_data_box3d(panel->panel, &box))
        return 0;
    for (uint32_t i = 0; i < 3; i++)
    {
        out_values[2 * i + 0] = box.limits[i][0];
        out_values[2 * i + 1] = box.limits[i][1];
        out_values[6 + i] = box.box_aspect[i];
    }
    return 1;
}



/*************************************************************************************************/
/*  3D axes                                                                                      */
/*************************************************************************************************/

/**
 * Return a handle to the panel-owned 3D axes, creating them on first use.
 *
 * This is `dvz_panel_axes3d()`. The panel needs a 3D camera and a DATA box and must not have 2D
 * axes; a refusal leaves the panel unchanged. The handle borrows the native axes, which the panel
 * destroys with the scene. The axes request MSDF text; `dvz_wasm_api_text_atlases()` reports
 * which atlas backend this module realized for it.
 *
 * @param panel_handle panel handle
 * @return the 3D axes handle, or zero when refused
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_panel_axes3d(uint32_t panel_handle)
{
    DvzWasmApiPanel* panel = _valid_panel(panel_handle);
    if (panel == NULL)
    {
        DvzWasmApiPanel* raw = _panel(panel_handle);
        return _fail_handle(raw != NULL ? raw->owner : NULL, "invalid WASM panel handle");
    }
    _clear_payload(panel->owner);
    DvzWasmApiAxes3D* axes = (DvzWasmApiAxes3D*)calloc(1, sizeof(DvzWasmApiAxes3D));
    if (axes == NULL)
        return _fail_handle(panel->owner, "WASM 3D axes wrapper allocation failed");
    axes->owner = panel->owner;
    axes->panel = panel->panel;
    axes->axes = dvz_panel_axes3d(panel->panel);
    if (axes->axes == NULL)
    {
        free(axes);
        return _fail_handle(panel->owner, "WASM 3D axes refused");
    }
    if (!_remember(panel->owner, axes))
    {
        free(axes);
        return _fail_handle(panel->owner, "WASM 3D axes wrapper registration failed");
    }
    return _handle(axes);
}



/**
 * Show or hide all 3D axes parts.
 *
 * @param axes_handle 3D axes handle
 * @param visible nonzero to draw the axes
 * @return zero on success, negative on invalid input
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_set_visible(uint32_t axes_handle, uint32_t visible)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_visible(axes->axes, visible != 0) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes visibility update failed");
    return 0;
}



/**
 * Select the drawn parts of one 3D axis.
 *
 * @param axes_handle 3D axes handle
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param parts a mask of `DvzAxes3DPart` values
 * @return zero on success, negative on invalid input
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_set_parts(uint32_t axes_handle, uint32_t dim, uint32_t parts)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    const uint32_t all =
        (uint32_t)(DVZ_AXES3D_PART_AXIS | DVZ_AXES3D_PART_GRID | DVZ_AXES3D_PART_PANE);
    if (!_dim3(dim) || (parts & ~all) != 0)
        return _fail(axes->owner, "invalid WASM 3D axes parts");
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_parts(axes->axes, (DvzDim)dim, parts) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes parts update failed");
    return 0;
}



/**
 * Set the label of one 3D axis.
 *
 * @param axes_handle 3D axes handle
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param label UTF-8 label, or NULL or "" for none
 * @return zero on success, negative on invalid input
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_set_label(uint32_t axes_handle, uint32_t dim, const char* label)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    if (!_dim3(dim))
        return _fail(axes->owner, "invalid WASM 3D axes label dimension");
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_label(axes->axes, (DvzDim)dim, label) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes label update failed");
    return 0;
}



/**
 * Copy the selection of one 3D axis for the last prepared frame.
 *
 * Writes 13 words: status (0), far side (1), tick edge (2), outward x and y as float32 bits (3,
 * 4), edge length in px as float32 bits (5), label angle in degrees as float32 bits (6), tick
 * target (7), labels hidden (8), culled labels (9), flags (10), then the 64-bit camera revision
 * as two words, low (11) and high (12). Field meanings follow `DvzAxes3DSelection`.
 *
 * @param axes_handle 3D axes handle
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param out_words output words
 * @param word_count number of words that fit in the output (at least 13)
 * @return 1 when a selection was written, 0 before the first prepared frame, negative on error
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_selection(
    uint32_t axes_handle, uint32_t dim, uint32_t* out_words, uint32_t word_count)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    if (!_dim3(dim) || out_words == NULL || word_count < DVZ_WASM_AXES3D_SELECTION_WORDS)
        return _fail(axes->owner, "invalid WASM 3D axes selection request");
    DvzAxes3DSelection selection = {0};
    selection.struct_size = sizeof(selection);
    if (!dvz_axes3d_selection(axes->axes, (DvzDim)dim, &selection))
        return 0;
    out_words[0] = selection.status;
    out_words[1] = selection.far_side;
    out_words[2] = selection.tick_edge;
    out_words[3] = _f32_bits(selection.outward_px[0]);
    out_words[4] = _f32_bits(selection.outward_px[1]);
    out_words[5] = _f32_bits(selection.edge_length_px);
    out_words[6] = _f32_bits(selection.label_angle_deg);
    out_words[7] = selection.tick_target;
    out_words[8] = selection.labels_hidden ? 1u : 0u;
    out_words[9] = selection.culled_labels;
    out_words[10] = selection.flags;
    out_words[11] = (uint32_t)(selection.camera_revision & 0xFFFFFFFFu);
    out_words[12] = (uint32_t)(selection.camera_revision >> 32);
    return 1;
}



/*************************************************************************************************/
/*  3D axes style                                                                                */
/*************************************************************************************************/

/**
 * Copy the default 3D axes style to caller-owned WASM memory in its flat form.
 *
 * This is `dvz_axes3d_style()`. The flat style has three parts:
 *
 * - 20 RGBA8 color bytes: the pane normal to x (0-3), y (4-7) and z (8-11), the grid (12-15) and
 *   the axis lines, ticks and labels (16-19).
 * - 9 + dash count floats: grid width (0), axis width (1), tick length (2), tick width (3), tick
 *   label size (4), tick label gap (5), axis label size (6) and axis label gap (7) in logical
 *   pixels, the grid dash offset (8), then the grid dash pattern entries (9 onwards).
 * - 2 words: grid dash entry count (0) and grid dash cap, a `DvzSegmentCap` (1).
 *
 * `dvz_wasm_api_axes3d_set_style()` takes the same parts. The default dash is solid (count 0).
 *
 * @param out_colors output color bytes
 * @param color_count number of bytes that fit in the output (at least 20)
 * @param out_values output floats
 * @param value_count number of floats that fit in the output (at least 9 + dash count)
 * @param out_words output words
 * @param word_count number of words that fit in the output (at least 2)
 * @return the number of floats written, or -1 on invalid output
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_style(
    uint8_t* out_colors, uint32_t color_count, float* out_values, uint32_t value_count,
    uint32_t* out_words, uint32_t word_count)
{
    const DvzAxes3DStyle style = dvz_axes3d_style();
    const uint32_t values = DVZ_WASM_AXES3D_STYLE_VALUES + style.grid_dash.count;
    if (out_colors == NULL || color_count < DVZ_WASM_AXES3D_STYLE_COLORS || out_values == NULL ||
        value_count < values || out_words == NULL || word_count < DVZ_WASM_AXES3D_STYLE_WORDS)
        return -1;
    for (uint32_t i = 0; i < 3; i++)
        dvz_memcpy(&out_colors[4 * i], 4, style.pane_color[i], 4);
    dvz_memcpy(&out_colors[12], 4, style.grid_color, 4);
    dvz_memcpy(&out_colors[16], 4, style.axis_color, 4);
    const float lengths[DVZ_WASM_AXES3D_STYLE_LENGTHS] = {
        style.grid_width_px,      style.axis_width_px,      style.tick_length_px,
        style.tick_width_px,      style.tick_label_size_px, style.tick_label_gap_px,
        style.axis_label_size_px, style.axis_label_gap_px,
    };
    for (uint32_t i = 0; i < DVZ_WASM_AXES3D_STYLE_LENGTHS; i++)
        out_values[i] = lengths[i];
    out_values[DVZ_WASM_AXES3D_STYLE_LENGTHS] = style.grid_dash.offset_px;
    for (uint32_t i = 0; i < style.grid_dash.count; i++)
        out_values[DVZ_WASM_AXES3D_STYLE_VALUES + i] = style.grid_dash.pattern_px[i];
    out_words[0] = style.grid_dash.count;
    out_words[1] = (uint32_t)style.grid_dash.cap;
    return (int)values;
}



/**
 * Set the style of the 3D axes from its flat form.
 *
 * This is `dvz_axes3d_set_style()` with a style built inside the wrapper from
 * `dvz_axes3d_style()` and the flat parts documented at `dvz_wasm_api_axes3d_style()`. The color
 * input has exactly 20 bytes and the float input exactly 9 + `dash_count` floats, so a payload of
 * another layout is refused rather than misread. The wrapper refuses non-finite floats, more than
 * `DVZ_STROKE_DASH_MAX_ENTRIES` dash entries and unknown caps; the engine refuses negative
 * lengths, zero label sizes and invalid dash patterns. A refused style leaves the axes unchanged.
 *
 * @param axes_handle 3D axes handle
 * @param colors 20 color bytes
 * @param color_count number of color bytes (20)
 * @param values the floats
 * @param value_count number of floats (9 + dash_count)
 * @param dash_count number of grid dash entries, 0 for a solid grid
 * @param dash_cap grid dash cap, a `DvzSegmentCap`
 * @return zero on success, negative on invalid input or engine refusal
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_set_style(
    uint32_t axes_handle, const uint8_t* colors, uint32_t color_count, const float* values,
    uint32_t value_count, uint32_t dash_count, uint32_t dash_cap)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    if (colors == NULL || color_count != DVZ_WASM_AXES3D_STYLE_COLORS ||
        dash_count > DVZ_STROKE_DASH_MAX_ENTRIES || values == NULL ||
        value_count != DVZ_WASM_AXES3D_STYLE_VALUES + dash_count ||
        !_finite_floats(values, value_count) || dash_cap > (uint32_t)DVZ_SEGMENT_CAP_BUTT)
        return _fail(axes->owner, "invalid WASM 3D axes style");

    DvzAxes3DStyle style = dvz_axes3d_style();
    for (uint32_t i = 0; i < 3; i++)
        dvz_memcpy(style.pane_color[i], 4, &colors[4 * i], 4);
    dvz_memcpy(style.grid_color, 4, &colors[12], 4);
    dvz_memcpy(style.axis_color, 4, &colors[16], 4);
    style.grid_width_px = values[0];
    style.axis_width_px = values[1];
    style.tick_length_px = values[2];
    style.tick_width_px = values[3];
    style.tick_label_size_px = values[4];
    style.tick_label_gap_px = values[5];
    style.axis_label_size_px = values[6];
    style.axis_label_gap_px = values[7];
    style.grid_dash.offset_px = values[DVZ_WASM_AXES3D_STYLE_LENGTHS];
    style.grid_dash.count = dash_count;
    for (uint32_t i = 0; i < dash_count; i++)
        style.grid_dash.pattern_px[i] = values[DVZ_WASM_AXES3D_STYLE_VALUES + i];
    style.grid_dash.cap = (DvzSegmentCap)dash_cap;

    _clear_payload(axes->owner);
    if (dvz_axes3d_set_style(axes->axes, &style) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes style refused");
    return 0;
}



/**
 * Restore the default 3D axes style.
 *
 * This is `dvz_axes3d_set_style(axes, NULL)`.
 *
 * @param axes_handle 3D axes handle
 * @return zero on success, negative on invalid input or engine refusal
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_reset_style(uint32_t axes_handle)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_style(axes->axes, NULL) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes style reset refused");
    return 0;
}



/*************************************************************************************************/
/*  3D axes ticks                                                                                */
/*************************************************************************************************/

/**
 * Set the automatic tick policy of one 3D axis.
 *
 * This is `dvz_axes3d_set_tick_policy()` with a policy built inside the wrapper from
 * `dvz_axis_tick_policy()`, the two fields the 3D axes read set from the arguments. The tick count
 * follows the projected tick-edge length: `floor(length / min_pixel_spacing)` clamped to
 * [2, target_count]. The engine refuses `target_count` outside [2, 64] and a non-positive spacing;
 * the axis keeps its previous policy.
 *
 * @param axes_handle 3D axes handle
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param target_count maximum number of ticks
 * @param min_pixel_spacing minimum spacing between ticks along the tick edge, in pixels
 * @return zero on success, negative on invalid input or engine refusal
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_set_tick_policy(
    uint32_t axes_handle, uint32_t dim, uint32_t target_count, float min_pixel_spacing)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    if (!_dim3(dim) || !isfinite(min_pixel_spacing))
        return _fail(axes->owner, "invalid WASM 3D axes tick policy");
    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    policy.target_count = target_count;
    policy.min_pixel_spacing = min_pixel_spacing;
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_tick_policy(axes->axes, (DvzDim)dim, &policy) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes tick policy refused");
    return 0;
}



/**
 * Restore the default tick policy of one 3D axis (6 ticks, 45 px).
 *
 * This is `dvz_axes3d_set_tick_policy(axes, dim, NULL)`.
 *
 * @param axes_handle 3D axes handle
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @return zero on success, negative on invalid input
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_reset_tick_policy(uint32_t axes_handle, uint32_t dim)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    if (!_dim3(dim))
        return _fail(axes->owner, "invalid WASM 3D axes tick policy");
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_tick_policy(axes->axes, (DvzDim)dim, NULL) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes tick policy reset refused");
    return 0;
}



/**
 * Set explicit ticks for one 3D axis.
 *
 * This is `dvz_axes3d_set_ticks()` with a `DvzAxisTicks` built inside the wrapper, so no pointer
 * layout crosses the browser boundary. `values` holds `count` doubles in DATA units; values
 * outside the DATA box limits are not drawn. `labels` is NULL to format the values, or an array of
 * `count` UTF-8 string pointers in WASM memory; a NULL entry is an empty label, as natively, and
 * labels are truncated to the native label size. The wrapper refuses an invalid dimension, more
 * than 64 ticks, a NULL `values` with a nonzero count and non-finite values before reading any
 * label. A refusal leaves the axis ticks unchanged. `count` 0 with explicit ticks draws no ticks
 * on that axis.
 *
 * @param axes_handle 3D axes handle
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @param values tick values
 * @param count number of ticks (at most 64)
 * @param labels `count` label pointers, or NULL
 * @return zero on success, negative on invalid input or engine refusal
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_set_ticks(
    uint32_t axes_handle, uint32_t dim, const double* values, uint32_t count,
    const char* const* labels)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    if (!_dim3(dim) || count > DVZ_AXES3D_MAX_TICKS || (count > 0 && values == NULL) ||
        (count > 0 && !_finite_doubles(values, count)))
        return _fail(axes->owner, "invalid WASM 3D axes ticks");
    const DvzAxisTicks ticks = {
        DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks),
        .count = count,
        .values = values,
        .labels = labels,
    };
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_ticks(axes->axes, (DvzDim)dim, &ticks) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes ticks refused");
    return 0;
}



/**
 * Return one 3D axis to automatic ticks.
 *
 * This is `dvz_axes3d_set_ticks(axes, dim, NULL)`.
 *
 * @param axes_handle 3D axes handle
 * @param dim DVZ_DIM_X, DVZ_DIM_Y or DVZ_DIM_Z
 * @return zero on success, negative on invalid input
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axes3d_clear_ticks(uint32_t axes_handle, uint32_t dim)
{
    DvzWasmApiAxes3D* axes = _valid_axes3d(axes_handle);
    if (axes == NULL)
    {
        DvzWasmApiAxes3D* raw = _axes3d(axes_handle);
        return _fail(raw != NULL ? raw->owner : NULL, "invalid WASM 3D axes handle");
    }
    if (!_dim3(dim))
        return _fail(axes->owner, "invalid WASM 3D axes ticks");
    _clear_payload(axes->owner);
    if (dvz_axes3d_set_ticks(axes->axes, (DvzDim)dim, NULL) != DVZ_OK)
        return _fail(axes->owner, "WASM 3D axes ticks clear refused");
    return 0;
}
