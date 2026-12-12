/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene text glyph realization                                                                       */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"
#include "_scale_ticks.h"
#include "_scene.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "core/scene_notify_internal.h"
#include "core/panel_layout_internal.h"
#include "datoviz/scene.h"
#include "text/math/math_scene.h"
#include "text_internal.h"
#include "_visual_internal.h"
#include "text_visual_bridge.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Resolve the current panel rectangle in figure logical pixels.
 *
 * @param panel panel to resolve
 * @return resolved panel rectangle
 */
static DvzRect _text_panel_rect(const DvzPanel* panel)
{
    DvzRect rect = {0};
    if (panel != NULL)
        _scene_panel_pixel_rect(panel, &rect.x, &rect.y, &rect.width, &rect.height);
    return rect;
}



/**
 * Resolve the current plot rectangle in figure logical pixels.
 *
 * @param panel panel to resolve
 * @return resolved plot rectangle
 */
static DvzRect _text_plot_rect(const DvzPanel* panel)
{
    DvzRect rect = {0};
    if (panel != NULL)
        _scene_panel_plot_pixel_rect(panel, &rect.x, &rect.y, &rect.width, &rect.height);
    return rect;
}



/**
 * Return whether two rectangles match within the screen-placement cache tolerance.
 *
 * @param a first rectangle
 * @param b second rectangle
 * @return whether both rectangles match
 */
static bool _text_rect_matches(const DvzRect* a, const DvzRect* b)
{
    ANN(a);
    ANN(b);
    return fabsf(a->x - b->x) <= 1e-4f && fabsf(a->y - b->y) <= 1e-4f &&
           fabsf(a->width - b->width) <= 1e-4f && fabsf(a->height - b->height) <= 1e-4f;
}



/**
 * Return whether DATA-placed text asks to be clipped to the panel instead of the plot.
 *
 * @param text text object
 * @return whether the text uses the unclipped DATA route
 */
static bool _text_data_no_plot_clip(const DvzText* text)
{
    ANN(text);
    return text->placement.mode == DVZ_TEXT_PLACEMENT_DATA &&
           (text->placement.flags & DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP) != 0;
}



/**
 * Project one DATA point in the text's placement domains to panel-local logical pixels.
 *
 * Uses the same DATA -> VIEW -> plot pixel mapping as the panel coordinate API in the bound X and
 * Y domains, so it follows those domains, their scales, panzoom state and the plot rectangle.
 *
 * @param text text object (panel and placement domains)
 * @param panel_rect current panel rectangle in figure pixels
 * @param x DATA x coordinate
 * @param y DATA y coordinate
 * @param out_x output panel-local x coordinate
 * @param out_y output panel-local y coordinate
 * @return whether the projection is finite
 */
static bool _text_data_panel_pixels(
    const DvzText* text, const DvzRect* panel_rect, double x, double y, float* out_x,
    float* out_y)
{
    ANN(text);
    ANN(text->panel);
    ANN(panel_rect);
    ANN(out_x);
    ANN(out_y);
    const double data[2] = {x, y};
    double figure_px[2] = {0};
    if (!_scene_panel_domains_to_position(
            text->panel, text->placement.domain_x, text->placement.domain_y, data,
            DVZ_PANEL_COORD_FIGURE_PX, figure_px))
        return false;
    *out_x = (float)(figure_px[0] - (double)panel_rect->x);
    *out_y = (float)(figure_px[1] - (double)panel_rect->y);
    return isfinite(*out_x) && isfinite(*out_y);
}



/**
 * Probe the current DATA -> figure pixel mapping of the text's placement domains.
 *
 * The mapping is a per-axis scale f (and any projection) followed by an affine map. The
 * coordinate signature of the bound domains identifies them, and the figure pixels of DATA points
 * (1, 1) and (10, 10), which are valid on linear, log and symlog axes and distinct after f,
 * identify the affine map; any change to the bound domains, their scales, panzoom or layout alters
 * the probe. (Probing DATA 0 is undefined on a log axis.) Projected panels probe the outer radius
 * at two angles of the domain instead, distinct modulo 2 pi.
 *
 * @param text text object (panel and placement domains)
 * @param out output: figure pixels of (1, 1) then (10, 10), then the signature halves
 * @return whether the panel has a resolvable DATA mapping in the bound domains
 */
static bool _text_data_probe(const DvzText* text, double out[DVZ_TEXT_DATA_PROBE_COUNT])
{
    ANN(text);
    ANN(out);
    DvzPanel* panel = text->panel;
    if (panel == NULL)
        return false;
    // Projected panels refuse twin domains (AXES-2/polar mutual guard), so their text binds the
    // primary domains.
    const uint32_t bx = text->placement.domain_x;
    const uint32_t by = text->placement.domain_y;
    double one[2] = {1.0, 1.0};
    double ten[2] = {10.0, 10.0};
    DvzDataDomain dx = {0}, dy = {0};
    if (bx == 0 && by == 0 && _panel_projected(panel) &&
        _scene_panel_source_domains(panel, &dx, &dy))
    {
        // XA5: on a projected panel (1, 1) and (10, 10) can be hidden (below r_origin, outside a
        // log radius). The outer radius at two angles of the domain always projects: r_max lies
        // above r_origin, and distinct angles give distinct pixels; the signature covers the
        // scales and r_origin.
        // Spans of 2 pi or more probe a quarter and a half turn from the start, so the two
        // angles stay distinct modulo 2 pi (a span of 4 pi would put 0.25 and 0.75 of it on
        // the same ray, PA10).
        const double span = dx.max - dx.min;
        const double two_pi = 6.283185307179586476925286766559;
        const bool wraps = span >= two_pi;
        one[0] = dx.min + (wraps ? 0.25 * two_pi : 0.25 * span);
        one[1] = dy.max;
        ten[0] = dx.min + (wraps ? 0.5 * two_pi : 0.75 * span);
        ten[1] = dy.max;
    }
    const uint64_t signature =
        bx == 0 && by == 0
            ? _panel_coord_signature(panel)
            : _axis_scale_pair_signature(
                  _panel_axis_scale_at(panel, DVZ_DIM_X, bx),
                  _panel_axis_scale_at(panel, DVZ_DIM_Y, by));
    out[4] = (double)(uint32_t)(signature >> 32);
    out[5] = (double)(uint32_t)(signature & UINT32_MAX);
    return _scene_panel_domains_to_position(
               panel, bx, by, one, DVZ_PANEL_COORD_FIGURE_PX, &out[0]) &&
           _scene_panel_domains_to_position(
               panel, bx, by, ten, DVZ_PANEL_COORD_FIGURE_PX, &out[2]);
}



/**
 * Return whether cached screen-placement geometry matches the current panel rectangle.
 *
 * Plot-anchored text also compares the plot rectangle, which moves when panel reserves change
 * without a panel resize. Unclipped DATA text compares the DATA -> pixel mapping probe.
 *
 * @param text text object carrying the cache
 * @param rect current panel rectangle
 * @return whether the cached rectangles match
 */
static bool _text_panel_rect_matches(const DvzText* text, const DvzRect* rect)
{
    ANN(text);
    ANN(rect);
    if (!text->visual_panel_rect_set || !_text_rect_matches(&text->visual_panel_rect, rect))
        return false;
    if (_text_data_no_plot_clip(text))
    {
        double probe[DVZ_TEXT_DATA_PROBE_COUNT] = {0};
        bool probe_set = _text_data_probe(text, probe);
        if (probe_set != text->visual_data_probe_set)
            return false;
        return !probe_set || memcmp(probe, text->visual_data_probe, sizeof(probe)) == 0;
    }
    if (text->placement.anchor != DVZ_SCENE_ANCHOR_PLOT)
        return true;
    const DvzRect plot = _text_plot_rect(text->panel);
    return _text_rect_matches(&text->visual_plot_rect, &plot);
}



/**
 * Store the panel and plot rectangles used to realize one text object.
 *
 * @param text text object receiving the cache
 * @param rect realized panel rectangle
 */
static void _text_store_panel_rect(DvzText* text, const DvzRect* rect)
{
    ANN(text);
    ANN(rect);
    text->visual_panel_rect = *rect;
    text->visual_plot_rect = _text_plot_rect(text->panel);
    text->visual_data_probe_set =
        _text_data_no_plot_clip(text) && _text_data_probe(text, text->visual_data_probe);
    text->visual_panel_rect_set = true;
}



/**
 * Map a plot-rectangle fraction to figure pixels.
 *
 * The fraction origin is the plot bottom-left corner with y pointing up, as in Matplotlib axes
 * coordinates; figure pixels have y pointing down.
 *
 * @param panel owning panel
 * @param fx horizontal plot fraction
 * @param fy vertical plot fraction
 * @param out_x output figure x coordinate
 * @param out_y output figure y coordinate
 */
static void _text_plot_fraction_pixels(
    const DvzPanel* panel, double fx, double fy, float* out_x, float* out_y)
{
    ANN(panel);
    ANN(out_x);
    ANN(out_y);
    const DvzRect plot = _text_plot_rect(panel);
    *out_x = plot.x + (float)fx * plot.width;
    *out_y = plot.y + (float)(1.0 - fy) * plot.height;
}



/**
 * Resolve a text anchor in figure pixels.
 *
 * @param text the text object
 * @param out_x output anchor x coordinate
 * @param out_y output anchor y coordinate
 */
static void _text_anchor_pixels(const DvzText* text, float* out_x, float* out_y)
{
    ANN(text);
    ANN(text->panel);
    ANN(out_x);
    ANN(out_y);
    float px = 0;
    float py = 0;
    float pw = 0;
    float ph = 0;
    _scene_panel_pixel_rect(text->panel, &px, &py, &pw, &ph);

    switch (text->placement.anchor)
    {
    case DVZ_SCENE_ANCHOR_PANEL_TOP:
        *out_x = px + .5f * pw;
        *out_y = py;
        break;
    case DVZ_SCENE_ANCHOR_PANEL_TOP_RIGHT:
        *out_x = px + pw;
        *out_y = py;
        break;
    case DVZ_SCENE_ANCHOR_PANEL_LEFT:
        *out_x = px;
        *out_y = py + .5f * ph;
        break;
    case DVZ_SCENE_ANCHOR_PANEL_CENTER:
        *out_x = px + .5f * pw;
        *out_y = py + .5f * ph;
        break;
    case DVZ_SCENE_ANCHOR_PANEL_RIGHT:
        *out_x = px + pw;
        *out_y = py + .5f * ph;
        break;
    case DVZ_SCENE_ANCHOR_PANEL_BOTTOM_LEFT:
        *out_x = px;
        *out_y = py + ph;
        break;
    case DVZ_SCENE_ANCHOR_PANEL_BOTTOM:
        *out_x = px + .5f * pw;
        *out_y = py + ph;
        break;
    case DVZ_SCENE_ANCHOR_PANEL_BOTTOM_RIGHT:
        *out_x = px + pw;
        *out_y = py + ph;
        break;
    case DVZ_SCENE_ANCHOR_SCREEN:
        *out_x = (float)text->placement.position[0];
        *out_y = (float)text->placement.position[1];
        return;
    case DVZ_SCENE_ANCHOR_PLOT:
        _text_plot_fraction_pixels(
            text->panel, text->placement.position[0], text->placement.position[1], out_x, out_y);
        return;
    case DVZ_SCENE_ANCHOR_NONE:
    case DVZ_SCENE_ANCHOR_PANEL_TOP_LEFT:
    default:
        *out_x = px;
        *out_y = py;
        break;
    }
    *out_x += (float)text->placement.position[0];
    *out_y += (float)text->placement.position[1];
}



/**
 * Attach or update the generated glyph visual with the text visual attachment metadata.
 *
 * @param panel the owning panel
 * @param glyph_visual the generated glyph visual
 * @param desc the desired attachment descriptor
 * @return whether the glyph visual is attached with the desired metadata
 */
bool _text_sync_glyph_visual_attach(
    DvzPanel* panel, DvzVisual* glyph_visual, const DvzVisualAttachDesc* desc,
    const DvzPanelAttach* source_attach)
{
    ANN(panel);
    ANN(glyph_visual);
    ANN(desc);
    bool source_has_role = source_attach != NULL && source_attach->has_generated_role;
    DvzGeneratedVisualRole source_role =
        source_has_role ? source_attach->generated_role : DVZ_GENERATED_VISUAL_DATA_DEFAULT;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        DvzPanelAttach* attach = &panel->visuals[i];
        if (attach->visual != glyph_visual)
            continue;
        bool changed =
            attach->z_layer != desc->z_layer || attach->controller_mode != desc->controller_mode ||
            attach->coord_space != desc->coord_space ||
            attach->clip_rect != desc->clip_rect || attach->viewport_rect != desc->viewport_rect ||
            attach->domain_x != desc->domain_x || attach->domain_y != desc->domain_y ||
            attach->interpolation != desc->interpolation;
        attach->z_layer = desc->z_layer;
        attach->controller_mode = desc->controller_mode;
        attach->coord_space = desc->coord_space;
        attach->clip_rect = desc->clip_rect;
        attach->viewport_rect = desc->viewport_rect;
        // The generated glyphs bind the same coordinate domains as the text they realise.
        attach->domain_x = desc->domain_x;
        attach->domain_y = desc->domain_y;
        attach->interpolation = desc->interpolation;
        // The glyphs inherit the text role; SOURCE participation follows the role.
        changed = _scene_panel_attach_set_role(panel, attach, source_has_role, source_role) ||
                  changed;
        if (changed)
            _scene_notify_request_frame(panel->figure);
        return true;
    }
    if (dvz_panel_add_visual(panel, glyph_visual, desc) != 0)
        return false;
    _scene_panel_attach_set_role(
        panel, &panel->visuals[panel->visual_count - 1], source_has_role, source_role);
    return true;
}


static bool _text_find_panel_attach(
    DvzPanel* panel, DvzVisual* visual, const DvzPanelAttach** out_attach)
{
    ANN(panel);
    ANN(visual);
    ANN(out_attach);
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].visual == visual)
        {
            *out_attach = &panel->visuals[i];
            return true;
        }
    }
    return false;
}


static bool _text_prepare_batched_visual(DvzFigure* figure, DvzText* text)
{
    ANN(figure);
    ANN(text);
    if (text->scene == NULL || text->panel == NULL || text->panel->figure != figure)
        return true;
    const bool screen_placement = text->placement.mode == DVZ_TEXT_PLACEMENT_SCREEN;
    const bool data_unclipped = _text_data_no_plot_clip(text);
    const DvzRect panel_rect = _text_panel_rect(text->panel);
    if (text->dirty_flags == DVZ_TEXT_DIRTY_NONE &&
        (!(screen_placement || data_unclipped) || _text_panel_rect_matches(text, &panel_rect)))
        return true;
    if (text->item_count == 0 || text->strings == NULL || text->positions == NULL)
    {
        if (text->visual != NULL)
            dvz_visual_set_visible(text->visual, false);
        text->dirty_flags = DVZ_TEXT_DIRTY_NONE;
        return true;
    }

    // Unclipped DATA text projects its anchors to panel pixels on the CPU and renders like screen
    // text, so the glyphs use the panel viewport and scissor instead of the plot ones.
    double data_probe[DVZ_TEXT_DATA_PROBE_COUNT] = {0};
    const bool data_pixels = data_unclipped && _text_data_probe(text, data_probe);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = INT32_MAX / 4;
    attach.controller_mode =
        screen_placement || data_pixels ? DVZ_CONTROLLER_FIXED : DVZ_CONTROLLER_APPLY;
    if (screen_placement || data_pixels)
        attach.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    else if (text->placement.mode == DVZ_TEXT_PLACEMENT_DATA)
        attach.coord_space = DVZ_VISUAL_COORD_DATA;
    else
        attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    // DATA text binds its placement domains (twin text follows the twin range).
    if (text->placement.mode == DVZ_TEXT_PLACEMENT_DATA)
    {
        attach.domain_x = text->placement.domain_x;
        attach.domain_y = text->placement.domain_y;
    }

    if (text->visual != NULL && text->visual->type != DVZ_VISUAL_TYPE_TEXT)
    {
        dvz_visual_set_visible(text->visual, false);
        text->visual = NULL;
    }
    if (text->visual == NULL)
    {
        text->visual = _scene_text_visual(text->scene, 0);
        if (text->visual == NULL)
            return false;
    }
    if (_scene_text_visual_set_renderer(text->visual, text->style.renderer) != 0)
        return false;
    if (_scene_text_visual_set_font(text->visual, text->style.font) != 0)
        return false;
    if (_scene_text_visual_set_markup(
            text->visual,
            text->style.struct_size == DVZ_STRUCT_SIZE(DvzTextStyle) ? text->style.markup
                                                                      : DVZ_TEXT_MARKUP_PLAIN,
            NULL, 0) != 0)
        return false;
    if (!_text_sync_glyph_visual_attach(text->panel, text->visual, &attach, NULL))
        return false;

    uint32_t count = text->item_count;
    float(*positions)[3] = (float(*)[3])dvz_calloc(count, sizeof(float[3]));
    if (positions == NULL)
        return false;
    float anchor_x = 0.0f;
    float anchor_y = 0.0f;
    const bool plot_anchor = screen_placement && text->placement.anchor == DVZ_SCENE_ANCHOR_PLOT;
    if (screen_placement && !plot_anchor)
    {
        float panel_x = 0.0f;
        float panel_y = 0.0f;
        float panel_w = 0.0f;
        float panel_h = 0.0f;
        _scene_panel_pixel_rect(text->panel, &panel_x, &panel_y, &panel_w, &panel_h);
        (void)panel_w;
        (void)panel_h;
        _text_anchor_pixels(text, &anchor_x, &anchor_y);
        anchor_x -= (float)text->placement.position[0];
        anchor_y -= (float)text->placement.position[1];
        anchor_x -= panel_x;
        anchor_y -= panel_y;
    }
    for (uint32_t i = 0; i < count; i++)
    {
        if (data_pixels)
        {
            // Anchors without a finite projection go far outside the panel and are clipped.
            if (!_text_data_panel_pixels(
                    text, &panel_rect, text->positions[i][0], text->positions[i][1],
                    &positions[i][0], &positions[i][1]))
            {
                positions[i][0] = -1e9f;
                positions[i][1] = -1e9f;
            }
        }
        else if (plot_anchor)
        {
            // Each item position is a plot fraction; resolve it against the current plot rect.
            _text_plot_fraction_pixels(
                text->panel, text->positions[i][0], text->positions[i][1], &positions[i][0],
                &positions[i][1]);
            positions[i][0] -= panel_rect.x;
            positions[i][1] -= panel_rect.y;
        }
        else
        {
            positions[i][0] =
                (float)text->positions[i][0] + (screen_placement ? anchor_x : 0.0f);
            positions[i][1] =
                (float)text->positions[i][1] + (screen_placement ? anchor_y : 0.0f);
        }
        positions[i][2] = (float)text->positions[i][2];
    }

    _visual_family_state(text->visual)->text.layout = text->layout;
    _visual_family_state(text->visual)->text.layout_version++;
    DvzVisualDataUpdate updates[6] = {
        {.attr_name = "position", .data = positions, .item_count = count},
        {.attr_name = "offset", .data = text->offsets, .item_count = count},
        {.attr_name = "anchor", .data = text->anchors, .item_count = count},
        {.attr_name = "size", .data = text->sizes_px, .item_count = count},
        {.attr_name = "color", .data = text->colors, .item_count = count},
        {.attr_name = "angle", .data = text->angles, .item_count = count},
    };
    bool ok = dvz_visual_set_strings(text->visual, "text", (const char* const*)text->strings, count) == 0 &&
              dvz_visual_set_data_many(text->visual, updates, 6) == 0;
    dvz_free(positions);
    if (!ok)
        return false;

    const DvzPanelAttach* panel_attach = NULL;
    if (!_text_find_panel_attach(text->panel, text->visual, &panel_attach))
        return false;
    ok = _text_visual_prepare(figure, text->panel, panel_attach, text->visual);
    if (ok)
    {
        DvzVisual* glyph = _visual_family_state(text->visual)->text.glyph_visual;
        if (glyph != NULL)
            dvz_visual_set_depth_test(glyph, text->placement.depth_test);
        text->dirty_flags = DVZ_TEXT_DIRTY_NONE;
        text->visual_version = text->version;
        _text_store_panel_rect(text, &panel_rect);
    }
    return ok;
}



/**
 * Write one glyph vertex record consumed by the shader-side quad generator.
 *
 * @param anchor_position the glyph anchor in the generated visual coordinate space
 * @param bounds_rect the local glyph pixel bounds as x0, y0, x1, y1
 * @param uv_rect the atlas UV rectangle as u0, v0, u1, v1
 * @param color the glyph color
 * @param angle the glyph rotation angle in radians
 * @param vertex_index the destination vertex index
 * @param positions the destination anchor positions
 * @param bounds the destination local bounds
 * @param texcoords the destination atlas UV bounds
 * @param colors the destination colors
 * @param angles the destination angles
 */
void _text_write_glyph_vertex(
    const float anchor_position[3], const float bounds_rect[4], const float uv_rect[4],
    const uint8_t color[4], float angle, uint32_t vertex_index, float* positions, float* bounds,
    float* texcoords, uint8_t* colors, float* angles)
{
    ANN(anchor_position);
    ANN(bounds_rect);
    ANN(uv_rect);
    ANN(color);
    ANN(positions);
    ANN(bounds);
    ANN(texcoords);
    ANN(colors);
    ANN(angles);

    positions[3 * vertex_index + 0] = anchor_position[0];
    positions[3 * vertex_index + 1] = anchor_position[1];
    positions[3 * vertex_index + 2] = anchor_position[2];
    bounds[4 * vertex_index + 0] = bounds_rect[0];
    bounds[4 * vertex_index + 1] = bounds_rect[1];
    bounds[4 * vertex_index + 2] = bounds_rect[2];
    bounds[4 * vertex_index + 3] = bounds_rect[3];
    texcoords[4 * vertex_index + 0] = uv_rect[0];
    texcoords[4 * vertex_index + 1] = uv_rect[1];
    texcoords[4 * vertex_index + 2] = uv_rect[2];
    texcoords[4 * vertex_index + 3] = uv_rect[3];
    colors[4 * vertex_index + 0] = color[0];
    colors[4 * vertex_index + 1] = color[1];
    colors[4 * vertex_index + 2] = color[2];
    colors[4 * vertex_index + 3] = color[3];
    angles[vertex_index] = angle;
}



/**
 * Measure the advance width of one line of a single-string text, as realized below.
 *
 * @param string the string
 * @param byte_index byte offset of the first character of the line
 * @param font_atlas SDF atlas, or NULL for the built-in bitmap font
 * @param scale layout scale
 * @param glyph_w bitmap glyph width in pixels
 * @return line width in pixels
 */
static float _text_line_width(
    const char* string, uint32_t byte_index, DvzTextAtlas* font_atlas, float scale, float glyph_w)
{
    float width = 0.0f;
    uint32_t cp = 0;
    while (_text_utf8_next(string, &byte_index, &cp) && cp != '\n')
    {
        if (font_atlas == NULL)
        {
            width += (cp == '\t' ? 4.0f : 1.0f) * glyph_w;
            continue;
        }
        if (cp == '\t')
        {
            DvzTextAtlasGlyph* space = _scene_text_atlas_glyph(font_atlas, ' ');
            width +=
                space != NULL ? 4.0f * space->advance * scale : 2.0f * font_atlas->em_px * scale;
            continue;
        }
        DvzTextAtlasGlyph* glyph = _scene_text_atlas_glyph(font_atlas, cp);
        if (glyph != NULL)
            width += glyph->advance * scale;
    }
    return width;
}



/**
 * Return the horizontal offset of one line inside a multi-line text box.
 *
 * @param align line alignment
 * @param box_width text box width
 * @param line_width line width
 * @return offset from the box's left edge
 */
static float _text_line_align_offset(DvzTextAlign align, float box_width, float line_width)
{
    float factor = align == DVZ_TEXT_ALIGN_CENTER  ? 0.5f
                   : align == DVZ_TEXT_ALIGN_RIGHT ? 1.0f
                                                   : 0.0f;
    return factor * fmaxf(0.0f, box_width - line_width);
}



static float _text_layout_line_advance(const DvzTextLayout* layout, float natural_line_height)
{
    float line_height = layout != NULL ? layout->line_height : 0.0f;
    if (line_height <= 0.0f)
        line_height = 1.0f;
    float line_gap_px = layout != NULL ? layout->line_gap_px : 0.0f;
    if (line_gap_px < 0.0f)
        line_gap_px = 0.0f;
    return natural_line_height * line_height + line_gap_px;
}



/**
 * Update or create the internal glyph visual for one retained text object.
 *
 * @param figure the figure being emitted
 * @param text the text object
 * @return whether preparation succeeded
 */
/**
 * Realize a single-string text (annotation label, panel title) whose markup is mathtext.
 *
 * The formula is one line: its layout box has the run width and spans max(font ascent, run
 * ascent) above the baseline to max(font descent, run descent) below. A refused formula draws
 * nothing; the refusal is logged once per text version.
 */
static bool _text_prepare_legacy_formula(
    DvzFigure* figure, DvzText* text, const char* string, const DvzVisualAttachDesc* attach,
    float screen_scale, float user_scale, const DvzRect* panel_rect, bool screen_placement,
    bool data_unclipped, bool data_pixels, float size_px, bool want_msdf)
{
    ANN(figure);
    ANN(text);
    DvzScene* scene = text->scene;
    uint64_t generation = _math_scene_atlas_generation(scene);
    if (text->visual != NULL && text->visual_version == text->version &&
        text->visual_atlas_generation == generation &&
        fabsf(text->visual_screen_scale - screen_scale) <= 1e-6f &&
        (!(screen_placement || data_unclipped) || _text_panel_rect_matches(text, panel_rect)))
        return true;

    // Raster recipe: MTSDF when the style renderer resolves to MSDF and the build can rasterize
    // glyph ids with msdfgen; STB SDF otherwise (an MSDF request is then a declared adaptation).
    bool adapted = false;
    DvzMathAtlasRecipe recipe = _math_scene_atlas_recipe(want_msdf, &adapted);
    if (adapted)
    {
        _math_scene_note_adaptation(scene);
        log_warn(
            "text.renderer.msdf_adapted_sdf: formula text requested MSDF and realizes as STB SDF "
            "(no glyph-id MSDF rasterizer in this build)");
    }
    const DvzMathFontSet* fonts = _math_scene_fontset(scene, text->style.font);
    DvzMathError err = {0};
    const DvzGlyphRun* run =
        fonts != NULL ? _math_scene_run(scene, fonts, string, size_px, &err, NULL) : NULL;
    if (run != NULL && !_math_scene_atlas_reserve(scene, fonts, run, recipe, &err))
        run = NULL;
    if (run == NULL)
    {
        log_warn(
            "formula text refused: %s (%s at byte %u)", _math_code_name(err.code), err.construct,
            err.byte_offset);
        if (text->visual != NULL)
            dvz_visual_set_visible(text->visual, false);
        text->dirty_flags = DVZ_TEXT_DIRTY_NONE;
        text->visual_version = text->version;
        text->visual_atlas_generation = _math_scene_atlas_generation(scene);
        text->visual_screen_scale = screen_scale;
        _text_store_panel_rect(text, panel_rect);
        return true;
    }
    float line_ascent = 0.0f;
    float line_descent = 0.0f;
    _text_formula_line_em(
        scene, text->style.font, text->style.renderer, size_px, fonts, &line_ascent,
        &line_descent);
    float box_ascent = fmaxf(line_ascent, run->ascent_em);
    float box_descent = fmaxf(line_descent, run->descent_em);
    float width = run->width_em * size_px;
    float height = (box_ascent + box_descent) * size_px;

    uint64_t vertex_count64 = 6u * ((uint64_t)run->glyph_count + run->rule_count);
    uint32_t n = vertex_count64 > 0 ? (uint32_t)vertex_count64 : 1u;
    float* positions = (float*)dvz_calloc(n, 3u * sizeof(float));
    float* bounds = (float*)dvz_calloc(n, 4u * sizeof(float));
    float* texcoords = (float*)dvz_calloc(n, 4u * sizeof(float));
    uint8_t* colors = (uint8_t*)dvz_calloc(n, 4u);
    float* angles = (float*)dvz_calloc(n, sizeof(float));
    bool ok = positions != NULL && bounds != NULL && texcoords != NULL && colors != NULL &&
              angles != NULL;

    float anchor_position[3] = {0};
    if (screen_placement)
    {
        float anchor_x = 0;
        float anchor_y = 0;
        _text_anchor_pixels(text, &anchor_x, &anchor_y);
        anchor_position[0] = anchor_x - panel_rect->x;
        anchor_position[1] = anchor_y - panel_rect->y;
    }
    else if (data_pixels)
    {
        if (!_text_data_panel_pixels(
                text, panel_rect, text->placement.position[0], text->placement.position[1],
                &anchor_position[0], &anchor_position[1]))
        {
            anchor_position[0] = -1e9f;
            anchor_position[1] = -1e9f;
        }
    }
    else
    {
        anchor_position[0] = (float)text->placement.position[0];
        anchor_position[1] = (float)text->placement.position[1];
    }
    anchor_position[2] = (float)text->placement.position[2];
    float align_x = 0;
    float align_y = 0;
    _text_placement_alignment(&text->placement, width, height, &align_x, &align_y);
    align_x += text->placement.offset[0] * screen_scale;
    align_y += text->placement.offset[1] * screen_scale;
    uint8_t color[4] = {0};
    _text_style_color(&text->style, color);

    uint32_t vertex_count = 0;
    if (ok)
    {
        vertex_count = _text_formula_emit(
            scene, fonts, run, (uint32_t)recipe, anchor_position, align_x, align_y + box_ascent * size_px, size_px,
            color, text->placement.angle, 0, positions, bounds, texcoords, colors, angles);
        ok = vertex_count != UINT32_MAX;
    }
    if (ok && text->visual != NULL && text->visual->type != DVZ_VISUAL_TYPE_GLYPH)
    {
        dvz_visual_set_visible(text->visual, false);
        text->visual = NULL;
    }
    if (ok && text->visual == NULL)
    {
        text->visual = dvz_glyph(scene, 0);
        ok = text->visual != NULL;
    }
    DvzSampledField* field = _math_scene_atlas_field(scene, recipe);
    ok = ok && field != NULL &&
         _text_sync_glyph_visual_attach(text->panel, text->visual, attach, NULL) &&
         dvz_visual_set_alpha_mode(text->visual, DVZ_ALPHA_BLENDED) == 0 &&
         dvz_visual_set_depth_test(text->visual, text->placement.depth_test) == 0;
    if (ok && vertex_count > 0)
    {
        _visual_family_state(text->visual)->glyph_atlas_encoding =
            (DvzTextAtlasEncoding)_math_scene_atlas_encoding(recipe);
        _visual_family_state(text->visual)->glyph_distance_range_px =
            _math_scene_atlas_range_px(recipe);
        DvzVisualDataUpdate updates[5] = {
            {.attr_name = "position", .data = positions, .item_count = vertex_count},
            {.attr_name = "bounds", .data = bounds, .item_count = vertex_count},
            {.attr_name = "texcoords", .data = texcoords, .item_count = vertex_count},
            {.attr_name = "color", .data = colors, .item_count = vertex_count},
            {.attr_name = "angle", .data = angles, .item_count = vertex_count},
        };
        ok = dvz_visual_set_data_many(text->visual, updates, 5) == 0 &&
             dvz_visual_set_field(text->visual, "field", field) == DVZ_OK;
    }
    dvz_free(positions);
    dvz_free(bounds);
    dvz_free(texcoords);
    dvz_free(colors);
    dvz_free(angles);
    if (!ok)
    {
        if (text->visual != NULL)
            dvz_visual_set_visible(text->visual, false);
        return false;
    }
    dvz_visual_set_visible(text->visual, vertex_count > 0);
    float to_logical = user_scale / screen_scale;
    float w = width * to_logical;
    float h = height * to_logical;
    text->metrics.advance[0] = w;
    text->metrics.advance[1] = 0;
    text->metrics.ink_bounds[0] = 0;
    text->metrics.ink_bounds[1] = (box_ascent - run->ascent_em) * size_px * to_logical;
    text->metrics.ink_bounds[2] = w;
    text->metrics.ink_bounds[3] = (box_ascent + run->descent_em) * size_px * to_logical;
    text->metrics.layout_bounds[0] = 0;
    text->metrics.layout_bounds[1] = 0;
    text->metrics.layout_bounds[2] = w;
    text->metrics.layout_bounds[3] = h;
    text->metrics.baseline = box_ascent * size_px * to_logical;
    text->metrics.ascender = box_ascent * size_px * to_logical;
    text->metrics.descender = -box_descent * size_px * to_logical;
    text->metrics.line_height = h;
    text->visual_screen_scale = screen_scale;
    text->dirty_flags = DVZ_TEXT_DIRTY_NONE;
    text->visual_version = text->version;
    text->visual_atlas_generation = _math_scene_atlas_generation(scene);
    _text_store_panel_rect(text, panel_rect);
    return true;
}



bool _text_prepare_visual(DvzFigure* figure, DvzText* text)
{
    ANN(figure);
    ANN(text);
    if (text->id != DVZ_ID_NONE)
        return _text_prepare_batched_visual(figure, text);
    if (text->scene == NULL || text->panel == NULL || text->panel->figure != figure)
        return true;
    const char* string = text->legacy_string != NULL ? text->legacy_string : "";
    float default_size_px = text->scene->font_defaults.text_size_px;
    // Glyphs are laid out in physical pixels: the logical size and pixel offsets are scaled once
    // by the screen scale (device x user), like axis text and batched text. Anchors stay logical.
    float screen_scale = _scene_screen_scale(figure);
    if (!(screen_scale > 0.0f) || !isfinite(screen_scale))
        screen_scale = 1.0f;
    float user_scale = _scene_scale_or_one(figure->user_scale);
    DvzTextStyle style = text->style;
    style.size_px = _text_style_size_px(&text->style, default_size_px) * screen_scale;
    DvzTextAtlasBackend backend = _text_renderer_backend(style.renderer, &style, default_size_px);
    bool use_builtin = backend == DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP;
    bool screen_placement = text->placement.mode == DVZ_TEXT_PLACEMENT_SCREEN;
    const bool data_unclipped = _text_data_no_plot_clip(text);
    const DvzRect panel_rect = _text_panel_rect(text->panel);
    // Unclipped DATA text renders like screen text from a CPU-projected anchor (see the batched
    // path above).
    double data_probe[DVZ_TEXT_DATA_PROBE_COUNT] = {0};
    const bool data_pixels = data_unclipped && _text_data_probe(text, data_probe);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = INT32_MAX / 4;
    attach.controller_mode =
        screen_placement || data_pixels ? DVZ_CONTROLLER_FIXED : DVZ_CONTROLLER_APPLY;
    if (screen_placement || data_pixels)
        attach.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    else if (text->placement.mode == DVZ_TEXT_PLACEMENT_DATA)
        attach.coord_space = DVZ_VISUAL_COORD_DATA;
    else
        attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    // DATA text binds its placement domains (twin text follows the twin range).
    if (text->placement.mode == DVZ_TEXT_PLACEMENT_DATA)
    {
        attach.domain_x = text->placement.domain_x;
        attach.domain_y = text->placement.domain_y;
    }
    if (text->style.struct_size == DVZ_STRUCT_SIZE(DvzTextStyle) &&
        _text_markup_is_formula(string, text->style.markup))
    {
        return _text_prepare_legacy_formula(
            figure, text, string, &attach, screen_scale, user_scale, &panel_rect,
            screen_placement, data_unclipped, data_pixels, style.size_px,
            backend == DVZ_TEXT_ATLAS_BACKEND_MSDF);
    }
    uint32_t visible = 0;
    DvzSampledField* atlas = NULL;
    DvzTextAtlas* font_atlas = NULL;
    uint64_t atlas_generation = 0;
    float scale = 1.0f;
    float glyph_w = 0.0f;
    float glyph_h = 0.0f;
    float line_h = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    if (!use_builtin)
    {
        DvzFont* font = _text_sdf_font(text->scene, &style);
        DvzTextAtlasSpec spec = _scene_text_atlas_spec(backend, style.size_px);
        if (font == NULL || !_scene_text_atlas_ensure_string(font, &spec, string))
            return false;
        font_atlas = _text_font_atlas(font, &spec);
        ANN(font_atlas);
        atlas = font_atlas->field;
        atlas_generation = font_atlas->generation;
        scale = _text_sdf_layout_scale(&style, font_atlas);
        _text_sdf_measure(string, font_atlas, scale, &width, &height, &visible);
        // Ordinary text retains its one-em final line; titles include the font descent so
        // bottom-anchored plain and mixed-math titles have the same baseline.
        if (text->font_line_box)
            height += (font_atlas->ascent - font_atlas->descent - font_atlas->em_px) * scale;
        line_h = font_atlas->line_height * scale;
    }
    else
    {
        uint32_t columns = 0;
        uint32_t lines = 0;
        _text_measure_cells(string, &columns, &lines, &visible);
        atlas = _text_bitmap_atlas_field(text->scene);
        scale = _text_bitmap_layout_scale(&style);
        glyph_w = (float)DVZ_TEXT_BITMAP_GLYPH_WIDTH * scale;
        glyph_h = (float)DVZ_TEXT_BITMAP_GLYPH_HEIGHT * scale;
        line_h = (float)DVZ_TEXT_BITMAP_LINE_HEIGHT * scale;
        width = (float)columns * glyph_w;
        height = (float)(lines - 1u) * line_h + glyph_h;
    }
    // Resolve the line advance: an explicit multiple of the font size when requested (panel
    // titles), otherwise the layout-scaled natural advance.
    {
        uint32_t lines = 1;
        for (const char* c = string; *c != '\0'; c++)
            lines += *c == '\n' ? 1u : 0u;
        float font_px = use_builtin ? glyph_h : font_atlas->em_px * scale;
        float advance = text->line_spacing_em > 0.0f
                            ? text->line_spacing_em * font_px
                            : _text_layout_line_advance(&text->layout, line_h);
        if (lines > 1u)
            height += (float)(lines - 1u) * (advance - line_h);
        line_h = advance;
    }
    if (text->visual != NULL && _visual_family_state(text->visual)->field != NULL &&
        text->visual_version == text->version &&
        text->visual_atlas_generation == atlas_generation &&
        fabsf(text->visual_screen_scale - screen_scale) <= 1e-6f &&
        (!(screen_placement || data_unclipped) || _text_panel_rect_matches(text, &panel_rect)))
    {
        return true;
    }
    if (visible == 0 || width <= 0.0f || height <= 0.0f)
    {
        if (text->visual != NULL)
            dvz_visual_set_visible(text->visual, false);
        return true;
    }
    if (atlas == NULL)
        return false;
    if (!isfinite(width) || !isfinite(height) || width <= 0.0f || height <= 0.0f ||
        width > (float)UINT32_MAX || height > (float)UINT32_MAX)
    {
        log_error("text glyph dimensions overflow");
        return false;
    }

    uint64_t max_vertices = 0;
    uint64_t position_bytes = 0;
    uint64_t bounds_bytes = 0;
    uint64_t texcoord_bytes = 0;
    uint64_t color_bytes = 0;
    uint64_t angle_bytes = 0;
    if (_dvz_mul_u64_overflows(visible, 6u, &max_vertices) ||
        _dvz_mul_u64_overflows(max_vertices, 3u * sizeof(float), &position_bytes) ||
        _dvz_mul_u64_overflows(max_vertices, 4u * sizeof(float), &bounds_bytes) ||
        _dvz_mul_u64_overflows(max_vertices, 4u * sizeof(float), &texcoord_bytes) ||
        _dvz_mul_u64_overflows(max_vertices, 4u * sizeof(uint8_t), &color_bytes) ||
        _dvz_mul_u64_overflows(max_vertices, sizeof(float), &angle_bytes) ||
        max_vertices > UINT32_MAX || position_bytes > SIZE_MAX || bounds_bytes > SIZE_MAX ||
        texcoord_bytes > SIZE_MAX || color_bytes > SIZE_MAX || angle_bytes > SIZE_MAX)
    {
        log_error("text glyph vertex buffer size overflow");
        return false;
    }

    float* positions = (float*)dvz_calloc((DvzSize)position_bytes, 1);
    float* bounds = (float*)dvz_calloc((DvzSize)bounds_bytes, 1);
    float* texcoords = (float*)dvz_calloc((DvzSize)texcoord_bytes, 1);
    uint8_t* colors = (uint8_t*)dvz_calloc((DvzSize)color_bytes, 1);
    float* angles = (float*)dvz_calloc((DvzSize)angle_bytes, 1);
    if (positions == NULL || bounds == NULL || texcoords == NULL || colors == NULL ||
        angles == NULL)
    {
        dvz_free(positions);
        dvz_free(bounds);
        dvz_free(texcoords);
        dvz_free(colors);
        dvz_free(angles);
        log_error("text glyph vertex allocation failed");
        return false;
    }

    uint8_t color[4] = {0};
    _text_style_color(&text->style, color);
    float anchor_position[3] = {0};
    if (screen_placement)
    {
        float anchor_x = 0;
        float anchor_y = 0;
        _text_anchor_pixels(text, &anchor_x, &anchor_y);
        anchor_position[0] = anchor_x - panel_rect.x;
        anchor_position[1] = anchor_y - panel_rect.y;
        anchor_position[2] = (float)text->placement.position[2];
    }
    else if (data_pixels)
    {
        if (!_text_data_panel_pixels(
                text, &panel_rect, text->placement.position[0], text->placement.position[1],
                &anchor_position[0], &anchor_position[1]))
        {
            anchor_position[0] = -1e9f;
            anchor_position[1] = -1e9f;
        }
        anchor_position[2] = (float)text->placement.position[2];
    }
    else
    {
        anchor_position[0] = (float)text->placement.position[0];
        anchor_position[1] = (float)text->placement.position[1];
        anchor_position[2] = (float)text->placement.position[2];
    }
    float align_x = 0;
    float align_y = 0;
    _text_placement_alignment(&text->placement, (float)width, (float)height, &align_x, &align_y);
    align_x += text->placement.offset[0] * screen_scale;
    align_y += text->placement.offset[1] * screen_scale;

    uint32_t column = 0;
    uint32_t row = 0;
    uint32_t byte_index = 0;
    uint32_t cp = 0;
    uint32_t vertex_count = 0;
    float cursor_x = 0.0f;
    // Per-line alignment inside the text box; left alignment keeps the historical layout.
    const bool align_lines = text->layout.align != DVZ_TEXT_ALIGN_LEFT;
    const float line_x0 = align_x;
    if (align_lines)
        align_x = line_x0 + _text_line_align_offset(
                                text->layout.align, width,
                                _text_line_width(string, 0, font_atlas, scale, glyph_w));
    while (_text_utf8_next(string, &byte_index, &cp))
    {
        if (cp == '\n')
        {
            column = 0;
            cursor_x = 0.0f;
            row++;
            if (align_lines)
                align_x = line_x0 +
                          _text_line_align_offset(
                              text->layout.align, width,
                              _text_line_width(string, byte_index, font_atlas, scale, glyph_w));
            continue;
        }
        if (cp == '\t')
        {
            if (!use_builtin)
            {
                DvzTextAtlasGlyph* space = _scene_text_atlas_glyph(font_atlas, ' ');
                cursor_x += space != NULL ? 4.0f * space->advance * scale :
                                             2.0f * font_atlas->em_px * scale;
            }
            else
            {
                column += 4u;
            }
            continue;
        }

        float uv[4] = {0};
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        if (!use_builtin)
        {
            DvzTextAtlasGlyph* glyph = _scene_text_atlas_glyph(font_atlas, cp);
            if (glyph == NULL)
                continue;
            float advance = glyph->advance * scale;
            if (glyph->width <= 0.0f || glyph->height <= 0.0f)
            {
                cursor_x += advance;
                continue;
            }
            x0 = align_x + cursor_x + glyph->xoff * scale;
            y0 = align_y + (float)row * line_h + font_atlas->ascent * scale +
                 glyph->yoff * scale;
            x1 = x0 + glyph->width * scale;
            y1 = y0 + glyph->height * scale;
            uv[0] = glyph->uv[0];
            uv[1] = glyph->uv[1];
            uv[2] = glyph->uv[2];
            uv[3] = glyph->uv[3];
            cursor_x += advance;
        }
        else
        {
            x0 = align_x + (float)column * glyph_w;
            y0 = align_y + (float)row * line_h;
            x1 = x0 + glyph_w;
            y1 = y0 + glyph_h;
            _text_bitmap_atlas_uv(cp, uv);
            column++;
        }
        float bounds_rect[4] = {x0, y0, x1, y1};
        for (uint32_t j = 0; j < 6; j++)
        {
            _text_write_glyph_vertex(
                anchor_position, bounds_rect, uv, color, text->placement.angle, vertex_count,
                positions, bounds, texcoords, colors, angles);
            vertex_count++;
        }
    }
    if (vertex_count == 0)
    {
        dvz_free(positions);
        dvz_free(bounds);
        dvz_free(texcoords);
        dvz_free(colors);
        dvz_free(angles);
        if (text->visual != NULL)
            dvz_visual_set_visible(text->visual, false);
        return true;
    }

    bool ok = true;
    if (text->visual != NULL && text->visual->type != DVZ_VISUAL_TYPE_GLYPH)
    {
        dvz_visual_set_visible(text->visual, false);
        text->visual = NULL;
    }
    if (text->visual == NULL)
    {
        text->visual = dvz_glyph(text->scene, 0);
        if (text->visual == NULL)
            ok = false;
    }
    if (ok && !_text_sync_glyph_visual_attach(text->panel, text->visual, &attach, NULL))
        ok = false;
    if (ok && dvz_visual_set_alpha_mode(text->visual, DVZ_ALPHA_BLENDED) != 0)
        ok = false;
    if (ok && dvz_visual_set_depth_test(text->visual, text->placement.depth_test) != 0)
        ok = false;

    if (ok)
    {
        _visual_family_state(text->visual)->glyph_atlas_encoding =
            font_atlas != NULL ? font_atlas->encoding : DVZ_TEXT_ATLAS_ENCODING_BITMAP_ALPHA;
        _visual_family_state(text->visual)->glyph_distance_range_px =
            font_atlas != NULL ? font_atlas->distance_range_px : 1.0f;
        DvzVisualDataUpdate updates[5] = {
            {.attr_name = "position", .data = positions, .item_count = vertex_count},
            {.attr_name = "bounds", .data = bounds, .item_count = vertex_count},
            {.attr_name = "texcoords", .data = texcoords, .item_count = vertex_count},
            {.attr_name = "color", .data = colors, .item_count = vertex_count},
            {.attr_name = "angle", .data = angles, .item_count = vertex_count},
        };
        if (dvz_visual_set_data_many(text->visual, updates, 5) != 0 ||
            dvz_visual_set_field(text->visual, "field", atlas) != DVZ_OK)
        {
            ok = false;
        }
    }

    if (ok)
    {
        dvz_visual_set_visible(text->visual, true);
        // Metrics are figure logical pixels: physical layout over the device scale.
        float to_logical = user_scale / screen_scale;
        float w = (float)width * to_logical;
        float h = (float)height * to_logical;
        text->metrics.advance[0] = w;
        text->metrics.advance[1] = 0;
        text->metrics.ink_bounds[0] = 0;
        text->metrics.ink_bounds[1] = 0;
        text->metrics.ink_bounds[2] = w;
        text->metrics.ink_bounds[3] = h;
        text->metrics.layout_bounds[0] = 0;
        text->metrics.layout_bounds[1] = 0;
        text->metrics.layout_bounds[2] = w;
        text->metrics.layout_bounds[3] = h;
        text->metrics.baseline =
            (font_atlas != NULL ? font_atlas->ascent * scale : 7.0f * scale) * to_logical;
        text->metrics.ascender =
            font_atlas != NULL ? font_atlas->ascent * scale * to_logical : text->metrics.baseline;
        text->metrics.descender =
            (font_atlas != NULL ? -font_atlas->descent * scale : 1.0f * scale) * to_logical;
        text->metrics.line_height = line_h * to_logical;
        text->visual_screen_scale = screen_scale;
        text->dirty_flags = DVZ_TEXT_DIRTY_NONE;
        text->visual_version = text->version;
        text->visual_atlas_generation = atlas_generation;
        _text_store_panel_rect(text, &panel_rect);
    }
    else if (text->visual != NULL)
    {
        dvz_visual_set_visible(text->visual, false);
    }

    dvz_free(positions);
    dvz_free(bounds);
    dvz_free(texcoords);
    dvz_free(colors);
    dvz_free(angles);
    return ok;
}



/**
 * Return a dense per-item attribute from a visual.
 *
 * @param visual the visual
 * @param name the attribute name
 * @return the attribute, or NULL when absent
 */
const DvzVisualAttr* _text_visual_attr(const DvzVisual* visual, const char* name)
{
    ANN(visual);
    ANN(name);
    int idx = _attr_index(visual, name);
    if (idx < 0)
        return NULL;
    const DvzVisualAttr* attr = &visual->attrs[idx];
    return attr->data != NULL && attr->item_count > 0 ? attr : NULL;
}



/**
 * Resolve a text-visual realization version from strings and per-item attributes.
 *
 * @param visual the text visual
 * @return the realization version
 */
uint64_t _text_visual_version(const DvzVisual* visual)
{
    ANN(visual);
    uint64_t version = _visual_family_state(visual)->text.strings_version +
                       _visual_family_state(visual)->text.renderer_version +
                       _visual_family_state(visual)->text.font_version +
                       _visual_family_state(visual)->text.layout_version +
                       _visual_family_state(visual)->text.markup_version;
    for (uint32_t i = 0; i < visual->attr_count; i++)
        version += visual->attrs[i].version;
    return version;
}



/**
 * Resolve a text-visual realization version excluding anchor positions.
 *
 * @param visual the text visual
 * @return the layout realization version
 */
uint64_t _text_visual_layout_version(const DvzVisual* visual)
{
    ANN(visual);
    uint64_t version = _visual_family_state(visual)->text.strings_version +
                       _visual_family_state(visual)->text.renderer_version +
                       _visual_family_state(visual)->text.font_version +
                       _visual_family_state(visual)->text.layout_version +
                       _visual_family_state(visual)->text.markup_version;
    for (uint32_t i = 0; i < visual->attr_count; i++)
    {
        if (strcmp(visual->attrs[i].name, "position") == 0)
            continue;
        version += visual->attrs[i].version;
    }
    return version;
}



/**
 * Replace only the derived glyph anchor-position attribute for one text visual.
 *
 * @param figure the figure being emitted
 * @param panel the panel carrying the text visual
 * @param attach the panel attachment for the text visual
 * @param visual the batched text visual
 * @param position_attr the source per-string position attribute
 * @param version the full realized text version after the update
 * @param layout_version the layout-only realized text version after the update
 * @return whether the derived glyph positions were updated
 */
static bool _text_visual_update_glyph_positions(
    DvzFigure* figure, DvzPanel* panel, const DvzPanelAttach* attach, DvzVisual* visual,
    const DvzVisualAttr* position_attr, uint64_t version, uint64_t layout_version)
{
    ANN(figure);
    ANN(panel);
    ANN(attach);
    ANN(visual);
    ANN(position_attr);
    DvzVisual* glyph_visual = _visual_family_state(visual)->text.glyph_visual;
    if (glyph_visual == NULL || _visual_family_state(visual)->text.spans == NULL)
        return false;

    int glyph_pos_idx = _attr_index(glyph_visual, "position");
    if (glyph_pos_idx < 0 || glyph_visual->attrs[glyph_pos_idx].item_count == 0)
        return false;
    uint32_t vertex_capacity = glyph_visual->attrs[glyph_pos_idx].item_count;

    uint64_t position_bytes = 0;
    if (_dvz_mul_u64_overflows(vertex_capacity, 3u * sizeof(float), &position_bytes) ||
        position_bytes > SIZE_MAX)
    {
        log_error("text visual glyph position buffer size overflow");
        return false;
    }
    float* positions = (float*)dvz_calloc((DvzSize)position_bytes, 1);
    if (positions == NULL)
    {
        log_error("text visual glyph position allocation failed");
        return false;
    }

    const float(*target)[3] = (const float(*)[3])position_attr->data;
    for (uint32_t i = 0; i < _visual_family_state(visual)->text.span_count; i++)
    {
        if (i >= position_attr->item_count)
            break;
        DvzTextGlyphSpan* span = &_visual_family_state(visual)->text.spans[i];
        uint64_t first_vertex64 = (uint64_t)span->first_glyph * 6u;
        uint64_t vertex_count64 = (uint64_t)span->glyph_count * 6u;
        if (
            first_vertex64 > UINT32_MAX || vertex_count64 > UINT32_MAX ||
            first_vertex64 + vertex_count64 > vertex_capacity)
        {
            dvz_free(positions);
            log_error("text visual glyph span exceeds reserved position capacity");
            return false;
        }

        float anchor_position[3] = {target[i][0], target[i][1], target[i][2]};
        uint32_t first_vertex = (uint32_t)first_vertex64;
        uint32_t vertex_count = (uint32_t)vertex_count64;
        for (uint32_t j = 0; j < vertex_count; j++)
        {
            uint32_t vertex_index = first_vertex + j;
            positions[3 * vertex_index + 0] = anchor_position[0];
            positions[3 * vertex_index + 1] = anchor_position[1];
            positions[3 * vertex_index + 2] = anchor_position[2];
        }
    }

    bool ok = dvz_visual_set_data(glyph_visual, "position", positions, vertex_capacity) == 0;
    dvz_free(positions);
    if (!ok)
        return false;
    dvz_visual_set_visible(glyph_visual, true);
    _visual_family_state(visual)->text.realized_version = version;
    _visual_family_state(visual)->text.realized_layout_version = layout_version;
    _visual_family_state(visual)->text.realized_controller_mode = attach->controller_mode;
    return true;
}



/**
 * Update or create the internal glyph visual for one batched text visual.
 *
 * @param figure the figure being emitted
 * @param panel the panel carrying the text visual
 * @param attach the panel attachment for the text visual
 * @param visual the batched text visual
 * @return whether preparation succeeded
 */
/**
 * Measure one string's layout box exactly as `_text_visual_prepare()` lays it out.
 *
 * The box is the one the per-item `anchor` attribute refers to (layout width by line height),
 * in the same logical pixels as the item `position` and `size` attributes.
 *
 * @param figure the figure owning the visual (selects the screen scale), or NULL
 * @param visual the text visual
 * @param string the string
 * @param size_px the item text size in logical pixels
 * @param spec_size_px the largest item size of the visual (selects the SDF atlas)
 * @param out_width output layout width in logical pixels
 * @param out_height output layout height in logical pixels
 * @return whether the string could be measured
 */
bool _text_visual_measure_plain(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, float* out_width, float* out_height)
{
    ANN(out_width);
    ANN(out_height);
    *out_width = 0.0f;
    *out_height = 0.0f;
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_TEXT || visual->scene == NULL ||
        string == NULL)
        return false;
    float screen_scale = figure != NULL ? _scene_screen_scale(figure) : 1.0f;
    if (!(screen_scale > 0.0f) || !isfinite(screen_scale))
        screen_scale = 1.0f;
    if (spec_size_px <= 0.0f)
        spec_size_px = visual->scene->font_defaults.text_size_px;
    spec_size_px *= screen_scale;

    DvzTextRenderer renderer = _visual_family_state(visual)->text.renderer;
    DvzTextStyle backend_style = {
        DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
        .font = _visual_family_state(visual)->text.font,
        .size_px = spec_size_px,
        .renderer = renderer,
    };
    DvzTextAtlasBackend backend = _text_renderer_backend(
        renderer, &backend_style, visual->scene->font_defaults.text_size_px);
    DvzTextStyle style = {
        DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
        .font = _visual_family_state(visual)->text.font,
        .size_px = size_px * screen_scale,
        .renderer = renderer,
    };
    const DvzTextLayout* layout = &_visual_family_state(visual)->text.layout;
    uint32_t columns = 0;
    uint32_t lines = 0;
    uint32_t visible = 0;
    _text_measure_cells(string, &columns, &lines, &visible);
    float width = 0.0f;
    float height = 0.0f;
    if (backend != DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP)
    {
        DvzFont* font = _text_sdf_font(visual->scene, &backend_style);
        DvzTextAtlasSpec spec = _scene_text_atlas_spec(backend, spec_size_px);
        const char* strings[1] = {string};
        if (font == NULL || !_scene_text_atlas_ensure_strings(font, &spec, strings, 1))
            return false;
        DvzTextAtlas* font_atlas = _text_font_atlas(font, &spec);
        if (font_atlas == NULL)
            return false;
        float scale = _text_sdf_layout_scale(&style, font_atlas);
        _text_sdf_measure(string, font_atlas, scale, &width, &height, &visible);
        float natural_line_h = font_atlas->line_height * scale;
        float line_h = _text_layout_line_advance(layout, natural_line_h);
        if (lines > 1u)
            height += (float)(lines - 1u) * (line_h - natural_line_h);
    }
    else
    {
        float scale = _text_bitmap_layout_scale(&style);
        float glyph_w = (float)DVZ_TEXT_BITMAP_GLYPH_WIDTH * scale;
        float glyph_h = (float)DVZ_TEXT_BITMAP_GLYPH_HEIGHT * scale;
        float line_h =
            _text_layout_line_advance(layout, (float)DVZ_TEXT_BITMAP_LINE_HEIGHT * scale);
        width = (float)columns * glyph_w;
        height = (float)(lines - 1u) * line_h + glyph_h;
    }
    if (visible == 0 || width <= 0.0f || height <= 0.0f)
        return false;
    *out_width = width / screen_scale;
    *out_height = height / screen_scale;
    return true;
}



/**
 * Measure one single-line string's Matplotlib text box within its SDF layout box.
 *
 * The layout box is the box the per-item `anchor` attribute refers to; its top lies the atlas
 * ascent above the baseline. The Matplotlib box has the layout width and reaches the ink of the
 * string and of "lp" vertically (see `_scene_font_line_extent_em()`). Bitmap text, multi-line
 * text and strings with glyphs outside the primary font have no such box.
 *
 * @param figure the figure owning the visual (selects the screen scale), or NULL
 * @param visual the text visual
 * @param string the string
 * @param size_px the item text size in logical pixels
 * @param spec_size_px the largest item size of the visual (selects the SDF atlas)
 * @param out_box output box in unscaled logical pixels
 * @return whether the string has a Matplotlib text box
 */
bool _text_visual_measure_line_box_plain(
    const DvzFigure* figure, DvzVisual* visual, const char* string, float size_px,
    float spec_size_px, DvzTextLineBox* out_box)
{
    ANN(out_box);
    *out_box = (DvzTextLineBox){0};
    float width = 0.0f;
    float height = 0.0f;
    if (!_text_visual_measure_plain(
            figure, visual, string, size_px, spec_size_px, &width, &height))
        return false;

    float screen_scale = figure != NULL ? _scene_screen_scale(figure) : 1.0f;
    if (!(screen_scale > 0.0f) || !isfinite(screen_scale))
        screen_scale = 1.0f;
    if (spec_size_px <= 0.0f)
        spec_size_px = visual->scene->font_defaults.text_size_px;
    DvzTextStyle backend_style = {
        DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
        .font = _visual_family_state(visual)->text.font,
        .size_px = spec_size_px * screen_scale,
        .renderer = _visual_family_state(visual)->text.renderer,
    };
    DvzTextAtlasBackend backend = _text_renderer_backend(
        backend_style.renderer, &backend_style, visual->scene->font_defaults.text_size_px);
    if (backend == DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP)
        return false;
    DvzFont* font = _text_sdf_font(visual->scene, &backend_style);
    if (font == NULL)
        return false;
    DvzTextAtlasSpec spec = _scene_text_atlas_spec(backend, spec_size_px * screen_scale);
    DvzTextAtlas* atlas = _text_font_atlas(font, &spec);
    float extent[2] = {0};
    if (atlas == NULL || !(atlas->em_px > 0.0f) ||
        !_scene_font_line_extent_em(font, string, extent))
        return false;

    out_box->layout_width = width;
    out_box->layout_height = height;
    out_box->baseline = atlas->ascent / atlas->em_px * size_px;
    out_box->ascent = extent[0] * size_px;
    out_box->descent = extent[1] * size_px;
    return true;
}



bool _text_visual_prepare(
    DvzFigure* figure, DvzPanel* panel, const DvzPanelAttach* attach, DvzVisual* visual)
{
    ANN(figure);
    ANN(panel);
    ANN(attach);
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_TEXT)
        return true;
    if (!visual->visible)
    {
        _text_visual_hide_glyphs(visual);
        return true;
    }

    const uint32_t count = _visual_family_state(visual)->text.string_count;
    const DvzVisualAttr* position_attr = _text_visual_attr(visual, "position");
    if (count == 0 || _visual_family_state(visual)->text.strings == NULL || position_attr == NULL ||
        position_attr->item_count != count)
    {
        _text_visual_hide_glyphs(visual);
        return true;
    }

    const DvzVisualAttr* anchor_attr = _text_visual_attr(visual, "anchor");
    const DvzVisualAttr* offset_attr = _text_visual_attr(visual, "offset");
    const DvzVisualAttr* size_attr = _text_visual_attr(visual, "size");
    const DvzVisualAttr* color_attr = _text_visual_attr(visual, "color");
    const DvzVisualAttr* angle_attr = _text_visual_attr(visual, "angle");
    if ((anchor_attr != NULL && anchor_attr->item_count != count) ||
        (offset_attr != NULL && offset_attr->item_count != count) ||
        (size_attr != NULL && size_attr->item_count != count) ||
        (color_attr != NULL && color_attr->item_count != count) ||
        (angle_attr != NULL && angle_attr->item_count != count))
    {
        log_error("text visual attributes must match string count");
        return false;
    }

    uint64_t version = _text_visual_version(visual);
    uint64_t layout_version = _text_visual_layout_version(visual);
    float screen_scale = _scene_screen_scale(figure);

    DvzTextRenderer renderer = _visual_family_state(visual)->text.renderer;
    float spec_size_px = 0.0f;
    if (size_attr != NULL && size_attr->data != NULL)
    {
        const float* item_sizes = (const float*)size_attr->data;
        for (uint32_t i = 0; i < count; i++)
        {
            if (item_sizes[i] > spec_size_px)
                spec_size_px = item_sizes[i];
        }
    }
    if (spec_size_px <= 0.0f)
        spec_size_px = visual->scene->font_defaults.text_size_px;
    spec_size_px *= screen_scale;
    DvzTextStyle backend_style = {
        DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
        .font = _visual_family_state(visual)->text.font,
        .size_px = spec_size_px,
        .renderer = renderer,
    };
    DvzTextAtlasBackend backend =
        _text_renderer_backend(renderer, &backend_style, visual->scene->font_defaults.text_size_px);
    DvzVisualAttachDesc glyph_attach = dvz_visual_attach_desc();
    glyph_attach.z_layer = attach->z_layer;
    glyph_attach.controller_mode = attach->controller_mode;
    glyph_attach.coord_space = attach->coord_space;
    glyph_attach.clip_rect = attach->clip_rect;
    glyph_attach.viewport_rect = attach->viewport_rect;
    glyph_attach.domain_x = attach->domain_x;
    glyph_attach.domain_y = attach->domain_y;
    glyph_attach.interpolation = attach->interpolation;
    if (attach->controller_mode == DVZ_CONTROLLER_FIXED)
    {
        glyph_attach.clip_rect = DVZ_VISUAL_CLIP_PANEL;
        glyph_attach.viewport_rect = DVZ_VISUAL_VIEWPORT_PANEL;
    }
    // Formula items are realized into their own glyph visual first, so a plain atlas failure
    // never hides them; the code below skips them.
    if (!_text_visual_prepare_formula(figure, panel, attach, visual, &glyph_attach, version))
        log_error("failed to prepare the formula items of a text visual");
    bool use_builtin = backend == DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP;
    DvzTextAtlas* font_atlas = NULL;
    DvzSampledField* atlas = NULL;
    uint64_t atlas_generation = 0;
    if (!use_builtin)
    {
        DvzTextStyle atlas_style = {
            DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
            .font = _visual_family_state(visual)->text.font,
            .size_px = backend_style.size_px,
            .renderer = renderer,
        };
        DvzFont* font = _text_sdf_font(visual->scene, &atlas_style);
        // Only plain items fill the codepoint atlas: formula sources (commands, braces) never
        // take its slots.
        const char** strings = (const char**)dvz_calloc(count > 0 ? count : 1u, sizeof(char*));
        if (strings == NULL)
            return false;
        for (uint32_t i = 0; i < count; i++)
            strings[i] = _text_visual_item_is_formula(visual, i)
                             ? NULL
                             : _visual_family_state(visual)->text.strings[i];
        DvzTextAtlasSpec spec = _scene_text_atlas_spec(backend, spec_size_px);
        bool ensured = font != NULL &&
                       _scene_text_atlas_ensure_strings(font, &spec, strings, count);
        dvz_free(strings);
        if (!ensured)
            return false;
        font_atlas = _text_font_atlas(font, &spec);
        ANN(font_atlas);
        atlas = font_atlas->field;
        atlas_generation = font_atlas->generation;
    }
    else
    {
        atlas = _text_bitmap_atlas_field(visual->scene);
    }
    if (atlas == NULL)
        return false;

    bool realized_cache_valid =
        _visual_family_state(visual)->text.glyph_visual != NULL &&
        _visual_family_state(_visual_family_state(visual)->text.glyph_visual)->field != NULL &&
        _visual_family_state(visual)->text.realized_version == version &&
        _visual_family_state(visual)->text.atlas_generation == atlas_generation &&
        _visual_family_state(visual)->text.realized_controller_mode == attach->controller_mode &&
        fabsf(_visual_family_state(visual)->text.screen_scale - screen_scale) <= 1e-6f;
    if (realized_cache_valid)
    {
        return _text_sync_glyph_visual_attach(
            panel, _visual_family_state(visual)->text.glyph_visual, &glyph_attach, attach);
    }
    bool position_only_dirty =
        _visual_family_state(visual)->text.glyph_visual != NULL &&
        _visual_family_state(_visual_family_state(visual)->text.glyph_visual)->field != NULL &&
        _visual_family_state(visual)->text.realized_layout_version == layout_version &&
        _visual_family_state(visual)->text.atlas_generation == atlas_generation &&
        fabsf(_visual_family_state(visual)->text.screen_scale - screen_scale) <= 1e-6f;
    if (position_only_dirty)
    {
        if (!_text_sync_glyph_visual_attach(
                panel, _visual_family_state(visual)->text.glyph_visual, &glyph_attach, attach))
            return false;
        return _text_visual_update_glyph_positions(
            figure, panel, attach, visual, position_attr, version, layout_version);
    }

    uint64_t vertex_count64 = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        uint32_t columns = 0;
        uint32_t lines = 0;
        uint32_t visible = 0;
        if (_text_visual_item_is_formula(visual, i))
            continue;
        _text_measure_cells(_visual_family_state(visual)->text.strings[i], &columns, &lines, &visible);
        (void)columns;
        (void)lines;
        uint64_t vertices = 0;
        uint64_t next_vertex_count = 0;
        if (_dvz_mul_u64_overflows(visible, 6u, &vertices) ||
            _dvz_add_u64_overflows(vertex_count64, vertices, &next_vertex_count))
        {
            log_error("text visual glyph vertex count overflow");
            return false;
        }
        vertex_count64 = next_vertex_count;
    }
    if (vertex_count64 == 0)
    {
        if (_visual_family_state(visual)->text.glyph_visual != NULL)
            dvz_visual_set_visible(_visual_family_state(visual)->text.glyph_visual, false);
        return true;
    }
    if (vertex_count64 > UINT32_MAX)
    {
        log_error("text visual glyph vertex count exceeds uint32");
        return false;
    }
    uint32_t vertex_count_max = (uint32_t)vertex_count64;
    uint32_t allocation_vertex_count = vertex_count_max;
    if (_visual_family_state(visual)->text.reserved_glyph_vertices > allocation_vertex_count)
        allocation_vertex_count = _visual_family_state(visual)->text.reserved_glyph_vertices;

    uint64_t position_bytes = 0;
    uint64_t bounds_bytes = 0;
    uint64_t texcoord_bytes = 0;
    uint64_t color_bytes = 0;
    uint64_t angle_bytes = 0;
    if (_dvz_mul_u64_overflows(allocation_vertex_count, 3u * sizeof(float), &position_bytes) ||
        _dvz_mul_u64_overflows(allocation_vertex_count, 4u * sizeof(float), &bounds_bytes) ||
        _dvz_mul_u64_overflows(allocation_vertex_count, 4u * sizeof(float), &texcoord_bytes) ||
        _dvz_mul_u64_overflows(allocation_vertex_count, 4u * sizeof(uint8_t), &color_bytes) ||
        _dvz_mul_u64_overflows(allocation_vertex_count, sizeof(float), &angle_bytes) ||
        position_bytes > SIZE_MAX || bounds_bytes > SIZE_MAX || texcoord_bytes > SIZE_MAX ||
        color_bytes > SIZE_MAX || angle_bytes > SIZE_MAX)
    {
        log_error("text visual glyph buffer size overflow");
        return false;
    }

    float* positions = (float*)dvz_calloc((DvzSize)position_bytes, 1);
    float* bounds = (float*)dvz_calloc((DvzSize)bounds_bytes, 1);
    float* texcoords = (float*)dvz_calloc((DvzSize)texcoord_bytes, 1);
    uint8_t* colors = (uint8_t*)dvz_calloc((DvzSize)color_bytes, 1);
    float* glyph_angles = (float*)dvz_calloc((DvzSize)angle_bytes, 1);
    DvzTextGlyphSpan* spans = (DvzTextGlyphSpan*)dvz_calloc(count, sizeof(DvzTextGlyphSpan));
    if (positions == NULL || bounds == NULL || texcoords == NULL || colors == NULL ||
        glyph_angles == NULL || spans == NULL)
    {
        dvz_free(positions);
        dvz_free(bounds);
        dvz_free(texcoords);
        dvz_free(colors);
        dvz_free(glyph_angles);
        dvz_free(spans);
        log_error("text visual glyph allocation failed");
        return false;
    }

    const float(*target)[3] = (const float(*)[3])position_attr->data;
    const float(*offsets)[2] =
        offset_attr != NULL ? (const float(*)[2])offset_attr->data : NULL;
    const float(*text_anchors)[2] =
        anchor_attr != NULL ? (const float(*)[2])anchor_attr->data : NULL;
    const float* sizes = size_attr != NULL ? (const float*)size_attr->data : NULL;
    const uint8_t(*item_colors)[4] =
        color_attr != NULL ? (const uint8_t(*)[4])color_attr->data : NULL;
    const float* angles = angle_attr != NULL ? (const float*)angle_attr->data : NULL;
    uint32_t vertex_count = 0;

    for (uint32_t i = 0; i < count; i++)
    {
        if (_text_visual_item_is_formula(visual, i))
        {
            spans[i].first_glyph = vertex_count / 6u;
            spans[i].glyph_count = 0;
            continue;
        }
        DvzTextStyle style = {
            DVZ_STRUCT_INIT_FIELDS(DvzTextStyle),
            .font = _visual_family_state(visual)->text.font,
            .size_px = (sizes != NULL ? sizes[i] : 12.0f) * screen_scale,
            .renderer = renderer,
            .color = {255, 255, 255, 255},
        };
        if (item_colors != NULL)
        {
            style.color[0] = item_colors[i][0];
            style.color[1] = item_colors[i][1];
            style.color[2] = item_colors[i][2];
            style.color[3] = item_colors[i][3];
        }
        uint8_t color[4] = {0};
        _text_style_color(&style, color);

        uint32_t visible = 0;
        float scale = 1.0f;
        float glyph_w = 0.0f;
        float glyph_h = 0.0f;
        float line_h = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        uint32_t columns = 0;
        uint32_t lines = 0;
        uint32_t cells_visible = 0;
        _text_measure_cells(
            _visual_family_state(visual)->text.strings[i], &columns, &lines, &cells_visible);
        if (!use_builtin)
        {
            scale = _text_sdf_layout_scale(&style, font_atlas);
            _text_sdf_measure(
                _visual_family_state(visual)->text.strings[i], font_atlas, scale, &width, &height, &visible);
            float natural_line_h = font_atlas->line_height * scale;
            line_h = _text_layout_line_advance(&_visual_family_state(visual)->text.layout, natural_line_h);
            if (lines > 1u)
                height += (float)(lines - 1u) * (line_h - natural_line_h);
        }
        else
        {
            visible = cells_visible;
            scale = _text_bitmap_layout_scale(&style);
            glyph_w = (float)DVZ_TEXT_BITMAP_GLYPH_WIDTH * scale;
            glyph_h = (float)DVZ_TEXT_BITMAP_GLYPH_HEIGHT * scale;
            line_h = _text_layout_line_advance(
                &_visual_family_state(visual)->text.layout,
                (float)DVZ_TEXT_BITMAP_LINE_HEIGHT * scale);
            width = (float)columns * glyph_w;
            height = (float)(lines - 1u) * line_h + glyph_h;
        }
        if (visible == 0 || width <= 0.0f || height <= 0.0f)
        {
            spans[i].first_glyph = vertex_count / 6u;
            spans[i].glyph_count = 0;
            continue;
        }

        float text_anchor[2] = {0.0f, 0.0f};
        if (text_anchors != NULL)
        {
            text_anchor[0] = text_anchors[i][0];
            text_anchor[1] = text_anchors[i][1];
        }
        float align_x = -text_anchor[0] * width;
        float align_y = -text_anchor[1] * height;
        if (offsets != NULL)
        {
            align_x += offsets[i][0];
            align_y += offsets[i][1];
        }
        float angle = angles != NULL ? angles[i] : 0.0f;
        float anchor_position[3] = {target[i][0], target[i][1], target[i][2]};
        spans[i].first_glyph = vertex_count / 6u;

        uint32_t column = 0;
        uint32_t row = 0;
        uint32_t byte_index = 0;
        uint32_t cp = 0;
        float cursor_x = 0.0f;
        while (_text_utf8_next(_visual_family_state(visual)->text.strings[i], &byte_index, &cp))
        {
            if (cp == '\n')
            {
                column = 0;
                cursor_x = 0.0f;
                row++;
                continue;
            }
            if (cp == '\t')
            {
                if (!use_builtin)
                {
                    DvzTextAtlasGlyph* space = _scene_text_atlas_glyph(font_atlas, ' ');
                    cursor_x += space != NULL ? 4.0f * space->advance * scale :
                                                 2.0f * font_atlas->em_px * scale;
                }
                else
                {
                    column += 4u;
                }
                continue;
            }

            float uv[4] = {0};
            float x0 = 0.0f;
            float y0 = 0.0f;
            float x1 = 0.0f;
            float y1 = 0.0f;
            if (!use_builtin)
            {
                DvzTextAtlasGlyph* glyph = _scene_text_atlas_glyph(font_atlas, cp);
                if (glyph == NULL)
                    continue;
                float advance = glyph->advance * scale;
                if (glyph->width <= 0.0f || glyph->height <= 0.0f)
                {
                    cursor_x += advance;
                    continue;
                }
                x0 = align_x + cursor_x + glyph->xoff * scale;
                y0 = align_y + (float)row * line_h + font_atlas->ascent * scale +
                     glyph->yoff * scale;
                x1 = x0 + glyph->width * scale;
                y1 = y0 + glyph->height * scale;
                uv[0] = glyph->uv[0];
                uv[1] = glyph->uv[1];
                uv[2] = glyph->uv[2];
                uv[3] = glyph->uv[3];
                cursor_x += advance;
            }
            else
            {
                x0 = align_x + (float)column * glyph_w;
                y0 = align_y + (float)row * line_h;
                x1 = x0 + glyph_w;
                y1 = y0 + glyph_h;
                _text_bitmap_atlas_uv(cp, uv);
                column++;
            }
            float bounds_rect[4] = {x0, y0, x1, y1};
            for (uint32_t j = 0; j < 6; j++)
            {
                _text_write_glyph_vertex(
                    anchor_position, bounds_rect, uv, color, angle, vertex_count, positions,
                    bounds, texcoords, colors, glyph_angles);
                vertex_count++;
            }
        }
        spans[i].glyph_count = vertex_count / 6u - spans[i].first_glyph;
    }

    bool ok = atlas != NULL;
    if (ok && _visual_family_state(visual)->text.glyph_visual == NULL)
    {
        _visual_family_state(visual)->text.glyph_visual = dvz_glyph(visual->scene, 0);
        if (_visual_family_state(visual)->text.glyph_visual == NULL)
            ok = false;
    }
    if (ok && !_text_sync_glyph_visual_attach(
                  panel, _visual_family_state(visual)->text.glyph_visual, &glyph_attach, attach))
        ok = false;
    if (ok && dvz_visual_set_alpha_mode(_visual_family_state(visual)->text.glyph_visual, DVZ_ALPHA_BLENDED) != 0)
        ok = false;
    if (ok && dvz_visual_set_depth_test(_visual_family_state(visual)->text.glyph_visual, false) != 0)
        ok = false;
    if (ok)
    {
        _visual_family_state(_visual_family_state(visual)->text.glyph_visual)->glyph_atlas_encoding =
            font_atlas != NULL ? font_atlas->encoding : DVZ_TEXT_ATLAS_ENCODING_BITMAP_ALPHA;
        _visual_family_state(_visual_family_state(visual)->text.glyph_visual)->glyph_distance_range_px =
            font_atlas != NULL ? font_atlas->distance_range_px : 1.0f;
        uint32_t upload_vertex_count = vertex_count;
        if (_visual_family_state(visual)->text.reserved_glyph_vertices > upload_vertex_count)
            upload_vertex_count = _visual_family_state(visual)->text.reserved_glyph_vertices;
        DvzVisualDataUpdate updates[5] = {
            {.attr_name = "position", .data = positions, .item_count = upload_vertex_count},
            {.attr_name = "bounds", .data = bounds, .item_count = upload_vertex_count},
            {.attr_name = "texcoords", .data = texcoords, .item_count = upload_vertex_count},
            {.attr_name = "color", .data = colors, .item_count = upload_vertex_count},
            {.attr_name = "angle", .data = glyph_angles, .item_count = upload_vertex_count},
        };
        ok = dvz_visual_set_data_many(_visual_family_state(visual)->text.glyph_visual, updates, 5) == 0 &&
             dvz_visual_set_field(_visual_family_state(visual)->text.glyph_visual, "field", atlas) ==
                 DVZ_OK;
    }
    if (ok)
    {
        dvz_visual_set_visible(_visual_family_state(visual)->text.glyph_visual, true);
        dvz_free(_visual_family_state(visual)->text.spans);
        _visual_family_state(visual)->text.spans = spans;
        _visual_family_state(visual)->text.span_count = count;
        spans = NULL;
        _visual_family_state(visual)->text.realized_version = version;
        _visual_family_state(visual)->text.realized_layout_version = layout_version;
        _visual_family_state(visual)->text.atlas_generation = atlas_generation;
        _visual_family_state(visual)->text.realized_controller_mode = attach->controller_mode;
        _visual_family_state(visual)->text.screen_scale = screen_scale;
    }
    else if (_visual_family_state(visual)->text.glyph_visual != NULL)
    {
        dvz_visual_set_visible(_visual_family_state(visual)->text.glyph_visual, false);
    }

    dvz_free(positions);
    dvz_free(bounds);
    dvz_free(texcoords);
    dvz_free(colors);
    dvz_free(glyph_angles);
    dvz_free(spans);
    return ok;
}
