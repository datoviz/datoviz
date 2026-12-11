/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Log axis scales combined with the panel SOURCE paint order                                   */
/*************************************************************************************************/

/* These cases test the intersection of two features: Stage A draws a DATA attachment of a log
 * panel from scaled geometry, and a SOURCE panel draws its participants in one ordered
 * source-over pass. Pixels follow explicit source-over equations (paint_capture.h); positions
 * follow the log10 mapping checked against dvz_panel_data_to_position. Every case carries a
 * negative control: the reversed order, the PHASED policy, or the position a linear mapping
 * would give. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "datoviz/scene.h"
#include "domain/field_internal.h"
#include "frame_plan/emit.h"
#include "paint_capture.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/_visual_internal.h"
#include "visuals/registry/registry.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define LP_DECADE_MID 31.622776601683793 /* 10^1.5, the log center of [10, 100] */



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef struct
{
    uint32_t x, y;
} LpPixel;



/*************************************************************************************************/
/*  Scene helpers                                                                                */
/*************************************************************************************************/

/**
 * Create a full-figure panel with the given paint order, axis scales and DATA domains.
 *
 * @param scene owning scene
 * @param out_figure output figure, created on first use
 * @param x normalized left edge
 * @param width normalized width
 * @param order panel paint order
 * @param log_x whether the x axis is log10
 * @param log_y whether the y axis is log10
 * @param domain x min, x max, y min, y max in DATA units
 * @return the panel, or NULL on failure
 */
static DvzPanel* _lp_panel(
    DvzScene* scene, DvzFigure** out_figure, float x, float width, DvzPanelPaintOrder order,
    bool log_x, bool log_y, const double domain[4])
{
    if (*out_figure == NULL)
        *out_figure = dvz_figure(scene, PO_SIZE, PO_SIZE, 0);
    if (*out_figure == NULL)
        return NULL;
    DvzPanel* panel =
        dvz_panel(*out_figure, &(DvzPanelDesc){.x = x, .y = 0, .width = width, .height = 1});
    if (panel == NULL || dvz_panel_set_paint_order(panel, order) != DVZ_OK)
        return NULL;
    DvzAxisScaleDesc log10d = dvz_axis_scale_desc();
    log10d.kind = DVZ_AXIS_SCALE_LOG;
    log10d.base = 10.0;
    if ((log_x && dvz_panel_set_scale(panel, DVZ_DIM_X, &log10d) != DVZ_OK) ||
        (log_y && dvz_panel_set_scale(panel, DVZ_DIM_Y, &log10d) != DVZ_OK))
        return NULL;
    if (dvz_panel_set_domain(panel, DVZ_DIM_X, domain[0], domain[1]) != DVZ_OK ||
        dvz_panel_set_domain(panel, DVZ_DIM_Y, domain[2], domain[3]) != DVZ_OK)
        return NULL;
    return panel;
}



/**
 * Set the six DATA vertices of an axis-aligned rectangle on a triangle-list primitive.
 *
 * @param visual primitive visual
 * @param r x0, y0, x1, y1 in DATA units
 * @param color authored RGBA
 * @return whether the data was set
 */
static bool _lp_rect_data(DvzVisual* visual, const double r[4], DvzColor color)
{
    const float x0 = (float)r[0], y0 = (float)r[1], x1 = (float)r[2], y1 = (float)r[3];
    const vec3 pos[6] = {{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0},
                         {x0, y0, 0}, {x1, y1, 0}, {x0, y1, 0}};
    const DvzColor colors[6] = {color, color, color, color, color, color};
    return dvz_visual_set_data(visual, "position", pos, 6) == DVZ_OK &&
           dvz_visual_set_data(visual, "color", colors, 6) == DVZ_OK;
}



/**
 * Create an unlit triangle-list rectangle in DATA units.
 *
 * @param scene owning scene
 * @param r x0, y0, x1, y1 in DATA units
 * @param color authored RGBA
 * @param alpha_mode alpha mode
 * @return the visual, or NULL on failure
 */
static DvzVisual*
_lp_rect(DvzScene* scene, const double r[4], DvzColor color, DvzAlphaMode alpha_mode)
{
    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.alpha_mode = alpha_mode;
    bool ok = visual != NULL && _lp_rect_data(visual, r, color) &&
              dvz_visual_set_material(visual, &material) == DVZ_OK &&
              dvz_visual_set_alpha_mode(visual, alpha_mode) == DVZ_OK;
    return ok ? visual : NULL;
}



/**
 * Create a one-item image covering a DATA rectangle with RGBA8 texels and nearest sampling.
 *
 * @param scene owning scene
 * @param r x0, y0, x1, y1 in DATA units
 * @param texels RGBA8 texels, row-major
 * @param width texture width
 * @param height texture height
 * @param alpha_mode alpha mode
 * @return the visual, or NULL on failure
 */
static DvzVisual* _lp_image(
    DvzScene* scene, const double r[4], const uint8_t* texels, uint32_t width, uint32_t height,
    DvzAlphaMode alpha_mode)
{
    DvzVisual* image = dvz_image(scene, 0);
    vec3 position[1] = {{(float)r[0], (float)r[1], 0.0f}};
    vec2 extent[1] = {{(float)(r[2] - r[0]), (float)(r[3] - r[1])}};
    vec2 anchor[1] = {{-1.0f, -1.0f}};
    bool ok = image != NULL && dvz_visual_set_data(image, "position", position, 1) == DVZ_OK &&
              dvz_visual_set_data(image, "extent", extent, 1) == DVZ_OK &&
              dvz_visual_set_data(image, "anchor", anchor, 1) == DVZ_OK &&
              _scene_visual_set_texture_rgba8(
                  image, texels, width, height, (DvzSize)width * height * 4) == DVZ_OK &&
              dvz_image_set_sampling(image, DVZ_IMAGE_SAMPLING_NEAREST) == DVZ_OK &&
              dvz_visual_set_alpha_mode(image, alpha_mode) == DVZ_OK;
    return ok ? image : NULL;
}



/**
 * Create one square marker at a DATA position.
 *
 * @param scene owning scene
 * @param x DATA x
 * @param y DATA y
 * @param diameter_px marker diameter in pixels
 * @param color authored RGBA
 * @param alpha_mode alpha mode
 * @return the visual, or NULL on failure
 */
static DvzVisual* _lp_marker(
    DvzScene* scene, double x, double y, float diameter_px, DvzColor color,
    DvzAlphaMode alpha_mode)
{
    DvzVisual* visual = dvz_marker(scene, 0);
    const vec3 pos[1] = {{(float)x, (float)y, 0}};
    const float diameter[1] = {diameter_px};
    const float angle[1] = {0};
    const uint32_t symbol[1] = {DVZ_SYMBOL_SQUARE};
    bool ok = visual != NULL && dvz_visual_set_data(visual, "position", pos, 1) == DVZ_OK &&
              dvz_visual_set_data(visual, "color", &color, 1) == DVZ_OK &&
              dvz_visual_set_data(visual, "diameter_px", diameter, 1) == DVZ_OK &&
              dvz_visual_set_data(visual, "angle", angle, 1) == DVZ_OK &&
              dvz_visual_set_data(visual, "symbol", symbol, 1) == DVZ_OK &&
              dvz_visual_set_alpha_mode(visual, alpha_mode) == DVZ_OK;
    return ok ? visual : NULL;
}



/**
 * Create a horizontal butt-capped path in DATA units with an optional on/off GPU dash.
 *
 * @param scene owning scene
 * @param x0 DATA start x
 * @param x1 DATA end x
 * @param y DATA y
 * @param width_px stroke width in pixels
 * @param dash_px dash and gap length in pixels, or 0 for a solid stroke
 * @param color authored RGBA
 * @param alpha_mode alpha mode
 * @return the visual, or NULL on failure
 */
static DvzVisual* _lp_path(
    DvzScene* scene, double x0, double x1, double y, float width_px, float dash_px,
    DvzColor color, DvzAlphaMode alpha_mode)
{
    DvzVisual* visual = dvz_path(scene, 0);
    const vec3 pos[2] = {{(float)x0, (float)y, 0}, {(float)x1, (float)y, 0}};
    const DvzColor colors[2] = {color, color};
    const float width[2] = {width_px, width_px};
    bool ok = visual != NULL && dvz_visual_set_data(visual, "position", pos, 2) == DVZ_OK &&
              dvz_visual_set_data(visual, "color", colors, 2) == DVZ_OK &&
              dvz_visual_set_data(visual, "line_width", width, 2) == DVZ_OK &&
              dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK &&
              dvz_visual_set_alpha_mode(visual, alpha_mode) == DVZ_OK;
    if (ok && dash_px > 0)
    {
        DvzStrokeDash dash = dvz_stroke_dash();
        dash.count = 2;
        dash.pattern_px[0] = dash_px;
        dash.pattern_px[1] = dash_px;
        ok = dvz_path_set_dash(visual, &dash) == DVZ_OK;
    }
    return ok ? visual : NULL;
}



/**
 * Attach a visual to a panel in DATA coordinates.
 *
 * @param panel receiving panel
 * @param visual visual
 * @return whether the attachment succeeded
 */
static bool _lp_add(DvzPanel* panel, DvzVisual* visual)
{
    return visual != NULL && dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK;
}



/**
 * Return the figure pixel holding a DATA point of a panel.
 *
 * @param panel panel
 * @param x DATA x
 * @param y DATA y
 * @param out output pixel
 * @return whether the point maps inside the figure
 */
static bool _lp_pixel(DvzPanel* panel, double x, double y, LpPixel* out)
{
    double data[2] = {x, y};
    double px[2] = {0};
    if (!dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, data, px))
        return false;
    if (!(px[0] >= 0 && px[1] >= 0 && px[0] < PO_SIZE && px[1] < PO_SIZE))
        return false;
    out->x = (uint32_t)floor(px[0]);
    out->y = (uint32_t)floor(px[1]);
    return true;
}



/**
 * Return a pointer to one RGBA8 capture pixel.
 *
 * @param pixels capture
 * @param p pixel
 * @return pixel pointer
 */
static const uint8_t* _lp_at(const uint8_t* pixels, LpPixel p)
{
    return &pixels[4 * (p.y * PO_SIZE + p.x)];
}



/**
 * Count the emitter resources holding scaled-variant payloads (`_s<signature>` keys).
 *
 * @param scene scene
 * @return number of resident scaled-variant resources
 */
static uint32_t _lp_scaled_keys(const DvzScene* scene)
{
    const DvzFramePlanEmitter* emitter = scene->emitter;
    if (emitter == NULL)
        return 0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < emitter->resources.count; i++)
    {
        const char* key = emitter->resources.resources[i].key;
        size_t len = strlen(key);
        if (len > 18 && key[len - 18] == '_' && key[len - 17] == 's')
            count++;
    }
    return count;
}



#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
/*************************************************************************************************/
/*  Scenes                                                                                       */
/*************************************************************************************************/

/**
 * Check one probe natively, or record it for browser replay in WGSL mode.
 *
 * @param capture capture state
 * @param pixels native capture, or NULL in WGSL mode
 * @param legacy legacy pipeline selection
 * @param p probed pixel
 * @param expected expected working value
 * @param reject optional working value the pixel must not match
 * @param label probe label
 * @return whether the native pixel matches and differs from the rejected value
 */
static bool _lp_probe(
    PoCapture* capture, const uint8_t* pixels, bool legacy, LpPixel p, const PoWork* expected,
    const PoWork* reject, const char* label)
{
    _po_expect(capture, legacy, p.x, p.y, expected, reject, label);
    if (pixels == NULL)
        return true;
    char text[128];
    dvz_snprintf(text, sizeof(text), "%s @%u,%u", label, p.x, p.y);
    bool ok = _po_match(_lp_at(pixels, p), legacy, expected, text);
    if (reject != NULL)
    {
        ok = ok && _po_distinct(legacy, expected, legacy, reject);
        int r[3] = {_po_byte(legacy, reject, 0), _po_byte(legacy, reject, 1),
                    _po_byte(legacy, reject, 2)};
        const uint8_t* q = _lp_at(pixels, p);
        bool rejected = abs(q[0] - r[0]) <= PO_TOL && abs(q[1] - r[1]) <= PO_TOL &&
                        abs(q[2] - r[2]) <= PO_TOL;
        ok = ok && !rejected;
    }
    return ok;
}



/**
 * Log-log SOURCE panel: log image, translucent triangles, translucent marker and dashed path.
 *
 * Order A attaches image, triangles, marker, path; order B attaches image, path, marker,
 * triangles. The PHASED control uses order A. Probes sit on a dash, in a dash gap, inside the
 * log-mapped triangle rectangle away from the marker, and where a linear mapping would put the
 * rectangle.
 *
 * @param capture capture state
 * @param order_b whether to use order B
 * @param policy panel paint order
 * @param pixels native output, or NULL in WGSL mode
 * @return whether the scene rendered and every probe matched
 */
static bool _lp_mixed_scene(
    PoCapture* capture, bool order_b, DvzPanelPaintOrder policy, uint8_t* pixels)
{
    const DvzColor blue = {0, 0, 255, 255}, red = {255, 0, 0, 128}, green = {0, 255, 0, 153},
                   white = {255, 255, 255, 255};
    const uint8_t blue_texel[4] = {0, 0, 255, 255};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    const double domain[4] = {1, 1000, 1, 1000};
    DvzPanel* panel = _lp_panel(scene, &figure, 0, 1, policy, true, true, domain);
    DvzVisual* image =
        _lp_image(scene, (const double[4]){1, 1, 1000, 1000}, blue_texel, 1, 1, DVZ_ALPHA_OPAQUE);
    DvzVisual* tri = _lp_rect(scene, (const double[4]){10, 10, 100, 100}, red, DVZ_ALPHA_BLENDED);
    DvzVisual* marker =
        _lp_marker(scene, LP_DECADE_MID, LP_DECADE_MID, 16.0f, green, DVZ_ALPHA_BLENDED);
    DvzVisual* path =
        _lp_path(scene, 1, 1000, LP_DECADE_MID, 6.0f, 8.0f, white, DVZ_ALPHA_OPAQUE);
    DvzVisual* order[4] = {image, tri, marker, path};
    if (order_b)
    {
        order[1] = path;
        order[3] = tri;
    }
    bool ok = panel != NULL;
    for (uint32_t i = 0; ok && i < 4; i++)
        ok = _lp_add(panel, order[i]);
    ok = ok && _po_capture(capture, figure, false, pixels);

    // Math control: log10 placement of the panel corners and the decade midpoint.
    LpPixel start = {0}, center = {0}, inside = {0};
    ok = ok && _lp_pixel(panel, 1, LP_DECADE_MID, &start) &&
         _lp_pixel(panel, LP_DECADE_MID, LP_DECADE_MID, &center) &&
         _lp_pixel(panel, 12, 80, &inside);
    ok = ok && start.x == 0 && abs((int)center.x - PO_SIZE / 2) <= 1 &&
         abs((int)center.y - PO_SIZE / 2) <= 1;
    // A linear map of [10, 100] on [1, 1000] lands in the first 7 columns and last 7 rows; the
    // probe there must show the image only.
    double lin[2] = {(10.0 - 1.0) / 999.0 * PO_SIZE, (100.0 - 1.0) / 999.0 * PO_SIZE};
    LpPixel lin_rect = {(uint32_t)(0.5 * (lin[0] + lin[1])),
                        (uint32_t)(PO_SIZE - 0.5 * (lin[0] + lin[1]))};
    // Dash on/off columns near the marker center: 8 px on, 8 px off from the path start.
    LpPixel on = center, gap = center;
    for (uint32_t c = center.x - 6; ok && c <= center.x + 6; c++)
    {
        double arc = fmod((double)c + 0.5 - (double)start.x, 16.0);
        if (arc >= 3.0 && arc <= 5.0)
            on.x = c;
        if (arc >= 11.0 && arc <= 13.0)
            gap.x = c;
    }
    ok = ok && on.x != center.x && gap.x != center.x;

    PoWork a_on = {0}, a_gap = {0}, b_on = {0}, b_gap = {0}, rect = {0}, base = {0};
    _po_over(false, &base, blue);
    _po_over(false, &a_gap, blue);
    _po_over(false, &a_gap, red);
    _po_over(false, &a_gap, green);
    a_on = a_gap;
    _po_over(false, &a_on, white);
    _po_over(false, &b_on, blue);
    _po_over(false, &b_on, white);
    _po_over(false, &b_on, green);
    _po_over(false, &b_on, red);
    _po_over(false, &b_gap, blue);
    _po_over(false, &b_gap, green);
    _po_over(false, &b_gap, red);
    _po_over(false, &rect, blue);
    _po_over(false, &rect, red);

    if (ok && policy == DVZ_PANEL_PAINT_ORDER_SOURCE)
    {
        const char* tag = order_b ? "B" : "A";
        char label[96];
        dvz_snprintf(label, sizeof(label), "log SOURCE %s on dash", tag);
        ok = _lp_probe(capture, pixels, false, on, order_b ? &b_on : &a_on,
                       order_b ? &a_on : &b_on, label) && ok;
        dvz_snprintf(label, sizeof(label), "log SOURCE %s dash gap", tag);
        ok = _lp_probe(capture, pixels, false, gap, order_b ? &b_gap : &a_gap,
                       order_b ? &a_gap : &b_gap, label) && ok;
        dvz_snprintf(label, sizeof(label), "log SOURCE %s log rectangle", tag);
        ok = _lp_probe(capture, pixels, false, inside, &rect, &base, label) && ok;
        dvz_snprintf(label, sizeof(label), "log SOURCE %s linear-map spot", tag);
        ok = _lp_probe(capture, pixels, false, lin_rect, &base, &rect, label) && ok;
    }
    else if (ok && pixels != NULL)
    {
        // PHASED control: the opaque path draws before the translucent triangles and marker.
        const uint8_t* p = _lp_at(pixels, on);
        log_info("log PHASED control on dash: RGB=%u,%u,%u", p[0], p[1], p[2]);
        ok = !_po_match(p, false, &a_on, "log PHASED control (must differ from SOURCE A)");
    }
    dvz_scene_destroy(scene);
    return ok;
}



/**
 * Log-x image (red | green texels, nearest) with a translucent blue overlay in either order.
 *
 * The texel boundary at DATA x = 500.5 sits at log10(500.5) / 3 of the width; a linearly
 * stretched quad would put it at the middle. Probes: left quarter, 70% of the width (red only
 * when the image samples in DATA, green for a stretched quad), right of the boundary.
 *
 * @param capture capture state
 * @param image_first whether the image is attached before the overlay
 * @param image_alpha texel alpha (255 for an OPAQUE image, otherwise BLENDED)
 * @param policy panel paint order
 * @param legacy legacy pipeline selection
 * @param pixels native output, or NULL in WGSL mode
 * @return whether the scene rendered and every probe matched
 */
static bool _lp_image_scene(
    PoCapture* capture, bool image_first, uint8_t image_alpha, DvzPanelPaintOrder policy,
    bool legacy, uint8_t* pixels)
{
    const DvzColor overlay_color = {0, 64, 255, 102};
    const DvzColor red = {255, 0, 0, image_alpha}, green = {0, 255, 0, image_alpha};
    const uint8_t texels[8] = {255, 0, 0, image_alpha, 0, 255, 0, image_alpha};
    const DvzAlphaMode image_mode = image_alpha == 255 ? DVZ_ALPHA_OPAQUE : DVZ_ALPHA_BLENDED;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    const double domain[4] = {1, 1000, 0, 1};
    DvzPanel* panel = _lp_panel(scene, &figure, 0, 1, policy, true, false, domain);
    const double r[4] = {1, 0, 1000, 1};
    DvzVisual* image = _lp_image(scene, r, texels, 2, 1, image_mode);
    DvzVisual* overlay = _lp_rect(scene, r, overlay_color, DVZ_ALPHA_BLENDED);
    bool ok = panel != NULL && _lp_add(panel, image_first ? image : overlay) &&
              _lp_add(panel, image_first ? overlay : image) &&
              _po_capture(capture, figure, legacy, pixels);

    LpPixel x0 = {0};
    double px0[2] = {0}, px1[2] = {0}, pedge[2] = {0};
    ok = ok && _lp_pixel(panel, 1.0, 0.5, &x0) &&
         dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, (double[2]){1, .5}, px0) &&
         dvz_panel_data_to_position(
             panel, DVZ_PANEL_COORD_FIGURE_PX, (double[2]){999.999, .5}, px1) &&
         dvz_panel_data_to_position(
             panel, DVZ_PANEL_COORD_FIGURE_PX, (double[2]){500.5, .5}, pedge);
    const double width = px1[0] - px0[0];
    const double frac = width > 0 ? (pedge[0] - px0[0]) / width : 0;
    // Math control: inverse sampling puts the boundary at log10(500.5) / 3, far from 0.5.
    ok = ok && fabs(frac - log10(500.5) / 3.0) < 1e-3 && frac - 0.7 > 0.15;
    const uint32_t row = x0.y;
    const LpPixel left = {(uint32_t)(px0[0] + 0.25 * width), row};
    // Right of where a linearly stretched quad splits (0.5), left of the log boundary (~0.9).
    const LpPixel mid = {(uint32_t)(px0[0] + 0.7 * width), row};
    const LpPixel right = {(uint32_t)(px0[0] + (frac + 0.06) * width), row};

    PoWork expect_red = {0}, expect_green = {0}, reject_red = {0}, reject_green = {0};
    // Expected: the later of image and overlay composites over the earlier one, unless PHASED
    // draws an OPAQUE image first whatever the attachment order.
    const bool image_below = image_first || (policy == DVZ_PANEL_PAINT_ORDER_PHASED &&
                                             image_mode == DVZ_ALPHA_OPAQUE);
    PoWork* targets[2] = {&expect_red, &expect_green};
    PoWork* rejects[2] = {&reject_red, &reject_green};
    const DvzColor texel_colors[2] = {red, green};
    for (uint32_t i = 0; i < 2; i++)
    {
        _po_over(legacy, targets[i], image_below ? texel_colors[i] : overlay_color);
        _po_over(legacy, targets[i], image_below ? overlay_color : texel_colors[i]);
        _po_over(legacy, rejects[i], image_below ? overlay_color : texel_colors[i]);
        _po_over(legacy, rejects[i], image_below ? texel_colors[i] : overlay_color);
    }
    char label[96];
    const char* tag = policy == DVZ_PANEL_PAINT_ORDER_PHASED ? "PHASED" : "SOURCE";
    const char* what = image_first ? "image then overlay" : "overlay then image";
    dvz_snprintf(label, sizeof(label), "log image %s %s a%u left", tag, what, image_alpha);
    ok = ok && _lp_probe(capture, pixels, legacy, left, &expect_red, &reject_red, label);
    dvz_snprintf(label, sizeof(label), "log image %s %s a%u past linear split", tag, what,
                 image_alpha);
    // A linearly stretched quad would show green here.
    ok = ok && _lp_probe(capture, pixels, legacy, mid, &expect_red, &expect_green, label);
    dvz_snprintf(label, sizeof(label), "log image %s %s a%u right", tag, what, image_alpha);
    ok = ok && _lp_probe(capture, pixels, legacy, right, &expect_green, &reject_green, label);
    dvz_scene_destroy(scene);
    return ok;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Verify mixed kinds on a log-log SOURCE panel follow source order, dashes and log placement.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_log_paint_mixed_source(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    uint8_t* pixels = (uint8_t*)dvz_calloc(1, PO_BYTES);
    ANN(pixels);
    bool ok = _lp_mixed_scene(&capture, false, DVZ_PANEL_PAINT_ORDER_SOURCE, pixels);
    ok = _lp_mixed_scene(&capture, true, DVZ_PANEL_PAINT_ORDER_SOURCE, pixels) && ok;
    ok = _lp_mixed_scene(&capture, false, DVZ_PANEL_PAINT_ORDER_PHASED, pixels) && ok;
    dvz_free(pixels);
    _po_capture_destroy(&capture);
    AT(ok);
    return 0;
}



/**
 * Verify log image inverse sampling composes with translucent overlays in both orders.
 *
 * Covers an OPAQUE image (linear and legacy pipelines), a BLENDED image, and the PHASED control
 * in which an OPAQUE image always draws first.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_log_paint_image_overlays(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    uint8_t* pixels = (uint8_t*)dvz_calloc(1, PO_BYTES);
    ANN(pixels);
    bool ok = true;
    for (uint32_t legacy = 0; legacy < 2; legacy++)
        for (uint32_t first = 0; first < 2; first++)
            ok = _lp_image_scene(
                     &capture, first == 1, 255, DVZ_PANEL_PAINT_ORDER_SOURCE, legacy == 1,
                     pixels) &&
                 ok;
    for (uint32_t first = 0; first < 2; first++)
        ok = _lp_image_scene(
                 &capture, first == 1, 153, DVZ_PANEL_PAINT_ORDER_SOURCE, false, pixels) &&
             ok;
    // PHASED negative control: overlay attached first still lands over the OPAQUE image.
    ok = _lp_image_scene(&capture, false, 255, DVZ_PANEL_PAINT_ORDER_PHASED, false, pixels) && ok;
    dvz_free(pixels);
    _po_capture_destroy(&capture);
    AT(ok);
    return 0;
}



/**
 * Verify one visual pair on a linear PHASED panel and a log SOURCE panel, across data, scale
 * and policy changes on one runtime.
 *
 * A translucent red rectangle is attached before an opaque blue one in both panels. PHASED
 * draws the opaque blue first, so red tints it; SOURCE draws blue last, so it covers red. Each
 * panel must follow its own scale and policy at every step, and scaled variants must not
 * outlive the nonlinear attachment that used them.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_log_paint_shared_attachments(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite), .keep_runtime = true};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    uint8_t* pixels = (uint8_t*)dvz_calloc(1, PO_BYTES);
    ANN(pixels);
    const DvzColor red = {255, 0, 0, 128}, blue = {0, 0, 255, 255};
    PoWork red_only = {0}, tinted = {0}, covered = {0};
    _po_over(false, &red_only, red);
    _po_over(false, &tinted, blue);
    _po_over(false, &tinted, red);
    _po_over(false, &covered, blue);
    AT(_po_distinct(false, &tinted, false, &covered));

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* lin = _lp_panel(
        scene, &figure, 0, .5f, DVZ_PANEL_PAINT_ORDER_PHASED, false, false,
        (const double[4]){0, 200, 0, 1});
    DvzPanel* log = _lp_panel(
        scene, &figure, .5f, .5f, DVZ_PANEL_PAINT_ORDER_SOURCE, true, false,
        (const double[4]){1, 1000, 0, 1});
    AT(lin != NULL && log != NULL);
    DvzVisual* fill = _lp_rect(scene, (const double[4]){0.5, 0, 1000, 1}, red, DVZ_ALPHA_BLENDED);
    DvzVisual* box = _lp_rect(scene, (const double[4]){10, 0, 100, 1}, blue, DVZ_ALPHA_OPAQUE);
    AT(_lp_add(lin, fill) && _lp_add(lin, box) && _lp_add(log, fill) && _lp_add(log, box));

    LpPixel p = {0};
    bool ok = true;
    // Step 0: box at DATA x in [10, 100].
    AT(_po_capture(&capture, figure, false, pixels));
    AT(_lp_scaled_keys(scene) > 0);
    AT(_lp_pixel(lin, 55, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &tinted, "step0 linear PHASED box") && ok;
    AT(_lp_pixel(lin, 150, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &red_only, "step0 linear PHASED fill") && ok;
    AT(_lp_pixel(log, LP_DECADE_MID, 0.5, &p));
    AT(abs((int)p.x - (PO_SIZE / 2 + PO_SIZE / 4)) <= 1);
    ok = _po_match(_lp_at(pixels, p), false, &covered, "step0 log SOURCE box") && ok;
    AT(_lp_pixel(log, 300, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &red_only, "step0 log SOURCE fill") && ok;

    // Step 1: data change, box at DATA x in [100, 1000].
    AT(_lp_rect_data(box, (const double[4]){100, 0, 1000, 1}, blue));
    AT(_po_capture(&capture, figure, false, pixels));
    AT(_lp_pixel(lin, 150, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &tinted, "step1 linear PHASED moved box") && ok;
    AT(_lp_pixel(lin, 55, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &red_only, "step1 linear PHASED old spot") && ok;
    AT(_lp_pixel(log, 300, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &covered, "step1 log SOURCE moved box") && ok;
    AT(_lp_pixel(log, LP_DECADE_MID, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &red_only, "step1 log SOURCE old spot") && ok;

    // Step 2: scale change, the SOURCE panel goes linear on [1, 1000]: no scaled variant left.
    DvzAxisScaleDesc linear = dvz_axis_scale_desc();
    AT(dvz_panel_set_scale(log, DVZ_DIM_X, &linear) == DVZ_OK);
    AT(_po_capture(&capture, figure, false, pixels));
    AT(_lp_scaled_keys(scene) == 0);
    AT(_lp_pixel(log, 50, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &red_only, "step2 linear SOURCE before box") && ok;
    AT(_lp_pixel(log, 700, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &covered, "step2 linear SOURCE box") && ok;

    // Step 3: swap policies and restore the log scale.
    DvzAxisScaleDesc log10d = dvz_axis_scale_desc();
    log10d.kind = DVZ_AXIS_SCALE_LOG;
    AT(dvz_panel_set_scale(log, DVZ_DIM_X, &log10d) == DVZ_OK);
    AT(dvz_panel_set_paint_order(log, DVZ_PANEL_PAINT_ORDER_PHASED) == DVZ_OK);
    AT(dvz_panel_set_paint_order(lin, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    AT(_po_capture(&capture, figure, false, pixels));
    AT(_lp_scaled_keys(scene) > 0);
    AT(_lp_pixel(lin, 150, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &covered, "step3 linear SOURCE box") && ok;
    AT(_lp_pixel(log, 300, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &tinted, "step3 log PHASED box") && ok;
    AT(_lp_pixel(log, LP_DECADE_MID, 0.5, &p));
    ok = _po_match(_lp_at(pixels, p), false, &red_only, "step3 log PHASED fill") && ok;

    dvz_scene_destroy(scene);
    dvz_free(pixels);
    _po_capture_destroy(&capture);
    AT(ok);
    return 0;
}



/**
 * Verify overlay card text stays above its card and the data on a log SOURCE panel.
 *
 * An opaque dark data rectangle covers the plot; the card and its text draw in the overlay
 * phase after the paint pass, so the brightest pixel is the opaque text color. The rejected
 * value is the text drawn under the card background.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_log_paint_overlay_text(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    uint8_t* pixels = (uint8_t*)dvz_calloc(1, PO_BYTES);
    ANN(pixels);
    const DvzColor data_color = {60, 0, 0, 255};
    const DvzColor card_bg = {16, 22, 32, 225}, text = {245, 248, 255, 255};
    PoWork text_on_top = {0}, card_on_top = {0};
    _po_over(false, &text_on_top, data_color);
    _po_over(false, &text_on_top, card_bg);
    _po_over(false, &text_on_top, text);
    _po_over(false, &card_on_top, data_color);
    _po_over(false, &card_on_top, text);
    _po_over(false, &card_on_top, card_bg);
    bool ok = true;
    for (uint32_t before = 0; before < 2; before++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = NULL;
        DvzPanel* panel = _lp_panel(
            scene, &figure, 0, 1,
            before ? DVZ_PANEL_PAINT_ORDER_SOURCE : DVZ_PANEL_PAINT_ORDER_PHASED, true, true,
            (const double[4]){1, 1000, 1, 1000});
        AT(panel != NULL);
        DvzVisual* data =
            _lp_rect(scene, (const double[4]){1, 1, 1000, 1000}, data_color, DVZ_ALPHA_OPAQUE);
        AT(_lp_add(panel, data));
        DvzOverlayCardDesc desc = dvz_overlay_card_desc();
        desc.text = "MW";
        DvzOverlayCard* card = dvz_overlay_card(dvz_overlay(panel, 0), &desc);
        AT(card != NULL);
        DvzOverlayCardStyle style = dvz_overlay_card_style();
        style.text_size_px = 20.0f;
        style.height_px = 30.0f;
        style.glyph_advance_px = 16.0f;
        AT(dvz_overlay_card_set_style(card, &style) == DVZ_OK);
        capture.keep_runtime = before == 0;
        AT(_po_capture(&capture, figure, false, pixels));
        if (before == 0)
        {
            // The other call order: glyphs exist before the log panel switches to SOURCE.
            AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
            AT(_po_capture(&capture, figure, false, pixels));
        }
        capture.keep_runtime = false;
        const uint8_t* best = _po_brightest(pixels);
        ok = _po_match(
                 best, false, &text_on_top,
                 before ? "log SOURCE-first card text" : "log SOURCE-after card text") &&
             ok;
        ok = ok && !_po_match(best, false, &card_on_top, "card over text (must differ)");
        dvz_scene_destroy(scene);
        if (capture.runtime != NULL)
        {
            dvz_drp2_runtime_destroy(capture.runtime);
            capture.runtime = NULL;
        }
    }
    dvz_free(pixels);
    _po_capture_destroy(&capture);
    AT(ok);
    return 0;
}



/**
 * Run one runtime ITEM query at a DATA point.
 *
 * @param runtime GPU runtime
 * @param figure figure
 * @param panel panel
 * @param x DATA x
 * @param y DATA y
 * @param out result
 * @return whether the query was processed and polled
 */
static bool _lp_query(
    DvzDrp2Runtime* runtime, DvzFigure* figure, DvzPanel* panel, double x, double y,
    DvzQueryResult* out)
{
    static uint64_t request_id = 8100;
    DvzQueryRequest request = dvz_query_request();
    request.request_id = ++request_id;
    request.target = DVZ_SCENE_TARGET_ITEM;
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    *out = (DvzQueryResult){0};
    return dvz_panel_query_data(panel, x, y, &request) == DVZ_OK &&
           dvz_figure_process_queries(figure, runtime, &caps) == 1 &&
           dvz_scene_poll_query(dvz_figure_scene(figure), out) &&
           out->request_id == request_id;
}



/**
 * Verify runtime item queries on a log-log SOURCE panel with masked rows and hidden images.
 *
 * Points include a masked row (x <= 0, MASK), so log-panel item ids must not shift. An opaque
 * marker attached later over one point at equal depth is the hit there (the tested SOURCE
 * scope). An image item whose extent touches x = 0 is neither drawn nor hit. A query where a
 * linear mapping would put a point misses it.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_log_paint_queries(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzGpuCtx* ctx = _po_gpu(suite);
    if (ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    DvzDrp2RuntimeConfig config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&config);
    ANN(runtime);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _lp_panel(
        scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE, false, false,
        (const double[4]){1, 1000, 1, 1000});
    AT(panel != NULL);
    DvzAxisScaleDesc mask = dvz_axis_scale_desc();
    mask.kind = DVZ_AXIS_SCALE_LOG;
    mask.nonpositive = DVZ_AXIS_SCALE_NONPOSITIVE_MASK;
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &mask) == DVZ_OK);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &mask) == DVZ_OK);

    // Image items: [0, 10] (touches x = 0, hidden) and [100, 1000], both at y in [1, 2].
    const uint8_t white[4] = {255, 255, 255, 255};
    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    vec3 ipos[2] = {{0.0f, 1.0f, 0.0f}, {100.0f, 1.0f, 0.0f}};
    vec2 iext[2] = {{10.0f, 1.0f}, {900.0f, 1.0f}};
    vec2 ianc[2] = {{-1.0f, -1.0f}, {-1.0f, -1.0f}};
    AT(dvz_visual_set_data(image, "position", ipos, 2) == DVZ_OK);
    AT(dvz_visual_set_data(image, "extent", iext, 2) == DVZ_OK);
    AT(dvz_visual_set_data(image, "anchor", ianc, 2) == DVZ_OK);
    AT(_scene_visual_set_texture_rgba8(image, white, 1, 1, sizeof(white)) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);

    // Points: item 0 is masked on the log panel.
    DvzVisual* points = dvz_point(scene, 0);
    AT(points != NULL);
    const double xs[4] = {-5.0, 3.0, 30.0, 300.0}, ys[4] = {500.0, 3.0, 30.0, 300.0};
    vec3 pos[4];
    DvzColor color[4];
    float size[4];
    for (uint32_t i = 0; i < 4; i++)
    {
        pos[i][0] = (float)xs[i];
        pos[i][1] = (float)ys[i];
        pos[i][2] = 0;
        color[i] = (DvzColor){0, 255, 0, 255};
        size[i] = 7.0f;
    }
    AT(dvz_visual_set_data(points, "position", pos, 4) == DVZ_OK);
    AT(dvz_visual_set_data(points, "color", color, 4) == DVZ_OK);
    AT(dvz_visual_set_data(points, "size", size, 4) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);

    // An opaque marker painted after the point at (30, 30).
    DvzVisual* marker = _lp_marker(scene, 30, 30, 12.0f, (DvzColor){255, 0, 0, 255},
                                   DVZ_ALPHA_OPAQUE);
    AT(marker != NULL);
    AT(dvz_visual_set_query_capabilities(marker, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(_lp_add(panel, image) && _lp_add(panel, points) && _lp_add(panel, marker));
    const DvzId image_id = _scene_visual_public_id(scene, image);
    const DvzId points_id = _scene_visual_public_id(scene, points);
    const DvzId marker_id = _scene_visual_public_id(scene, marker);

    DvzQueryResult r = {0};
    AT(_lp_query(runtime, figure, panel, 3.0, 3.0, &r));
    log_info("log SOURCE query (3,3): hit=%d visual=%llu item=%llu", r.hit,
             (unsigned long long)r.visual_id, (unsigned long long)r.item_id);
    AT(r.hit && r.visual_id == points_id && r.item_id == 1);
    AT(_lp_query(runtime, figure, panel, 300.0, 300.0, &r));
    AT(r.hit && r.visual_id == points_id && r.item_id == 3);
    double data[2] = {0};
    AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_PANEL_PX, r.panel_position, data));
    AT(fabs(log10(data[0]) - log10(300.0)) < 0.03 && fabs(log10(data[1]) - log10(300.0)) < 0.03);
    // Last painted at equal depth.
    AT(_lp_query(runtime, figure, panel, 30.0, 30.0, &r));
    log_info("log SOURCE query (30,30): hit=%d visual=%s", r.hit,
             r.visual_id == marker_id ? "marker (last painted)"
             : r.visual_id == points_id ? "points" : "other");
    AT(r.hit && r.visual_id == marker_id);
    // Image: drawn item 1 is hit with its original id; hidden item 0 is not.
    AT(_lp_query(runtime, figure, panel, 300.0, 1.4, &r));
    AT(r.hit && r.visual_id == image_id && r.item_id == 1);
    AT(_lp_query(runtime, figure, panel, 3.0, 1.4, &r));
    if (r.hit)
        log_error("hidden log image item answered: visual %llu item %llu",
                  (unsigned long long)r.visual_id, (unsigned long long)r.item_id);
    AT(!r.hit);
    // Where a linear map of [1, 1000] would draw the point (300, 300): about 30% of each axis,
    // that is DATA 10^(3 * 0.3) on the log panel. Nothing is drawn there.
    const double lin = pow(10.0, 3.0 * (300.0 - 1.0) / 999.0);
    AT(_lp_query(runtime, figure, panel, lin, lin, &r));
    AT(!r.hit || r.visual_id != points_id || r.item_id != 3);

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}
#endif



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Verify log-panel generated roles and participation in every call order.
 *
 * The scale and the SOURCE policy are set before or after the first emission. Data attachments
 * (scaled on the log axes) participate; axis, legend and card text and marks keep the overlay
 * phase; the cached participation always equals a fresh resolution.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_log_paint_generated_roles(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t variant = 0; variant < 4; variant++)
    {
        const bool source_after = (variant & 1) != 0;
        const bool scale_after = (variant & 2) != 0;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        AT(panel != NULL);
        if (!source_after)
            AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
        DvzAxisScaleDesc log10d = dvz_axis_scale_desc();
        log10d.kind = DVZ_AXIS_SCALE_LOG;
        AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1, 1000) == DVZ_OK);
        AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 1, 1000) == DVZ_OK);
        if (!scale_after)
        {
            AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &log10d) == DVZ_OK);
            AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &log10d) == DVZ_OK);
        }
        AT(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK);
        DvzOverlayCardDesc desc = dvz_overlay_card_desc();
        desc.text = "card";
        AT(dvz_overlay_card(dvz_overlay(panel, 0), &desc) != NULL);
        DvzVisual* data = _lp_rect(
            scene, (const double[4]){10, 10, 100, 100}, (DvzColor){0, 0, 255, 128},
            DVZ_ALPHA_BLENDED);
        DvzVisual* path = _lp_path(
            scene, 1, 1000, LP_DECADE_MID, 3.0f, 6.0f, (DvzColor){255, 255, 255, 255},
            DVZ_ALPHA_OPAQUE);
        AT(_lp_add(panel, data) && _lp_add(panel, path));

        DvzDiagnosticReport report = {0};
        dvz_diagnostic_report_init(&report);
        AT(_po_emits(figure, &report));
        if (scale_after)
        {
            AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &log10d) == DVZ_OK);
            AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &log10d) == DVZ_OK);
        }
        if (source_after)
            AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
        if (scale_after || source_after)
        {
            dvz_diagnostic_report_init(&report);
            AT(_po_emits(figure, &report));
        }
        AT(_lp_scaled_keys(scene) > 0);

        uint32_t data_count = 0, text_roles = 0;
        for (uint32_t i = 0; i < panel->visual_count; i++)
        {
            const DvzPanelAttach* attach = &panel->visuals[i];
            if (attach->visual == NULL)
                continue;
            AT(attach->source_paint == _scene_panel_attach_joins_source_order(panel, attach));
            if (!attach->has_generated_role)
            {
                AT(attach->source_paint);
                data_count++;
                continue;
            }
            const DvzGeneratedVisualRole role = attach->generated_role;
            if (role == DVZ_GENERATED_VISUAL_AXIS_TEXT ||
                role == DVZ_GENERATED_VISUAL_OVERLAY_TEXT)
            {
                text_roles++;
                AT(!attach->source_paint);
            }
            if (role == DVZ_GENERATED_VISUAL_AXIS_GRID ||
                role == DVZ_GENERATED_VISUAL_PANEL_BACKGROUND)
                AT(!attach->source_paint);
        }
        log_info(
            "log paint roles (SOURCE %s, scale %s first frame): %u data, %u text attachments",
            source_after ? "after" : "before", scale_after ? "after" : "before", data_count,
            text_roles);
        AT(data_count == 2);
        AT(text_roles >= 4);
        dvz_scene_destroy(scene);
    }
    return 0;
}



#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
/**
 * Emit log + SOURCE scenes as WebGPU streams with browser pixel expectations.
 *
 * The CPU case checks that WGSL emission accepts the log image (image_scaled) and the other
 * scaled families in a SOURCE panel. When DVZ_LOG_PAINT_WGSL_DIR names a directory inside the
 * repository, it writes each stream and an expectations.jsonl file there for
 * tools/webgpu_paint_order_check.mjs to replay in a browser.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_log_paint_wgsl_streams(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    PoCapture capture = {.wgsl = true, .export_dir = getenv("DVZ_LOG_PAINT_WGSL_DIR")};
    if (capture.export_dir != NULL && capture.export_dir[0] == '\0')
        capture.export_dir = NULL;
    if (capture.export_dir != NULL)
    {
        char path[512];
        dvz_snprintf(path, sizeof(path), "%s/expectations.jsonl", capture.export_dir);
        capture.manifest = fopen(path, "wb");
        AT(capture.manifest != NULL);
    }
    const char* modes[2] = {"linear", "legacy"};
    for (uint32_t legacy = 0; legacy < 2; legacy++)
        for (uint32_t first = 0; first < 2; first++)
        {
            dvz_snprintf(
                capture.name, sizeof(capture.name), "lp_image_%s_%s",
                first ? "image_first" : "overlay_first", modes[legacy]);
            AT(_lp_image_scene(
                &capture, first == 1, 255, DVZ_PANEL_PAINT_ORDER_SOURCE, legacy == 1, NULL));
        }
    for (uint32_t first = 0; first < 2; first++)
    {
        dvz_snprintf(
            capture.name, sizeof(capture.name), "lp_image_a153_%s",
            first ? "image_first" : "overlay_first");
        AT(_lp_image_scene(&capture, first == 1, 153, DVZ_PANEL_PAINT_ORDER_SOURCE, false, NULL));
    }
    dvz_snprintf(capture.name, sizeof(capture.name), "lp_image_phased_overlay_first");
    AT(_lp_image_scene(&capture, false, 255, DVZ_PANEL_PAINT_ORDER_PHASED, false, NULL));
    for (uint32_t order_b = 0; order_b < 2; order_b++)
    {
        dvz_snprintf(capture.name, sizeof(capture.name), "lp_mixed_%s", order_b ? "b" : "a");
        AT(_lp_mixed_scene(&capture, order_b == 1, DVZ_PANEL_PAINT_ORDER_SOURCE, NULL));
    }
    if (capture.manifest != NULL)
        fclose(capture.manifest);
    return 0;
}
#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Register the log-scale and paint-order intersection tests.
 *
 * @param suite suite receiving the tests
 * @return zero on success
 */
int test_scene_log_paint(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("log-paint");
    const char* tags = "scene";
    TST_CASE(test_log_paint_generated_roles);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    TST_CASE(test_log_paint_wgsl_streams);
    TstFunction tests[] = {
        test_log_paint_mixed_source,       test_log_paint_image_overlays,
        test_log_paint_shared_attachments, test_log_paint_overlay_text,
        test_log_paint_queries,
    };
    const char* names[] = {
        "test_log_paint_mixed_source",       "test_log_paint_image_overlays",
        "test_log_paint_shared_attachments", "test_log_paint_overlay_text",
        "test_log_paint_queries",
    };
    for (uint32_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
    {
        TstCaseDesc desc = tst_case_desc(names[i], names[i], tests[i]);
        desc.tags = "scene";
        desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
        desc.isolation = TST_ISOLATION_PROCESS;
        desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
        tst_suite_add_case(suite, desc);
    }
#endif
    return 0;
}
