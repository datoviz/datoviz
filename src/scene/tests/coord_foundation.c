/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Shared coordinate foundation S1 tests: attachment binding, signature, anchors, Q1           */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/axis_scale_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2/packet.h"
#include "datoviz/scene.h"
#include "datoviz/scene/text.h"
#include "scene_emit/scale_stage.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static DvzAxisScaleDesc _cf_log(DvzAxisScaleNonpositive nonpositive)
{
    DvzAxisScaleDesc desc = dvz_axis_scale_desc();
    desc.kind = DVZ_AXIS_SCALE_LOG;
    desc.base = 10.0;
    desc.nonpositive = nonpositive;
    return desc;
}


static DvzAxisScaleDesc _cf_symlog(double linthresh)
{
    DvzAxisScaleDesc desc = dvz_axis_scale_desc();
    desc.kind = DVZ_AXIS_SCALE_SYMLOG;
    desc.base = 10.0;
    desc.linthresh = linthresh;
    desc.linscale = 1.0;
    return desc;
}


/* A log-log panel on [1, 1000] in both dimensions. */
static int _cf_loglog(DvzPanel* panel, DvzAxisScaleNonpositive nonpositive)
{
    DvzAxisScaleDesc lg = _cf_log(nonpositive);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &lg) == DVZ_OK);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    return 0;
}


static DvzVisual* _cf_points(DvzScene* scene, const double* xs, const double* ys, uint32_t n)
{
    DvzVisual* points = dvz_point(scene, 0);
    if (points == NULL || n > 16)
        return NULL;
    vec3 pos[16];
    DvzColor color[16];
    float size[16];
    for (uint32_t i = 0; i < n; i++)
    {
        pos[i][0] = (float)xs[i];
        pos[i][1] = (float)ys[i];
        pos[i][2] = 0.0f;
        color[i] = dvz_color_rgba(0, 255, 0, 255);
        size[i] = 7.0f;
    }
    if (dvz_visual_set_data(points, "position", pos, n) != DVZ_OK ||
        dvz_visual_set_data(points, "color", color, n) != DVZ_OK ||
        dvz_visual_set_data(points, "size", size, n) != DVZ_OK)
        return NULL;
    return points;
}


/* A straight vector visual: tails, DATA displacements, red, 3 px wide. */
static DvzVisual* _cf_vectors(DvzScene* scene, const vec3* tails, const vec3* deltas, uint32_t n)
{
    DvzVisual* vector = dvz_vector(scene, 0);
    if (vector == NULL || n > 8)
        return NULL;
    DvzColor color[8];
    float width[8];
    for (uint32_t i = 0; i < n; i++)
    {
        color[i] = dvz_color_rgba(255, 0, 0, 255);
        width[i] = 3.0f;
    }
    if (dvz_visual_set_data(vector, "position", tails, n) != DVZ_OK ||
        dvz_visual_set_data(vector, "vector", deltas, n) != DVZ_OK ||
        dvz_visual_set_data(vector, "color", color, n) != DVZ_OK ||
        dvz_visual_set_data(vector, "stroke_width_px", width, n) != DVZ_OK)
        return NULL;
    return vector;
}


static uint64_t _cf_hash(uint64_t h, const void* data, uint64_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (uint64_t i = 0; i < size; i++)
    {
        h ^= bytes[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}


/* Hash every DRP2 packet span and payload arena of one emitted frame. */
static DvzSceneFrameArtifact* _cf_emit_artifact(DvzFigure* figure)
{
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, NULL);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    return artifact;
}


static int _cf_frame_hash(DvzFigure* figure, uint64_t* out)
{
    DvzSceneFrameArtifact* artifact = _cf_emit_artifact(figure);
    AT(artifact != NULL);
    uint64_t h = UINT64_C(1469598103934665603);
    const DvzDrp2PacketKind kinds[3] = {
        DVZ_DRP2_PACKET_SETUP, DVZ_DRP2_PACKET_UPDATE, DVZ_DRP2_PACKET_FRAME};
    for (uint32_t k = 0; k < 3; k++)
    {
        const void* packet = NULL;
        const void* arena = NULL;
        uint64_t packet_size = 0;
        uint64_t arena_size = 0;
        AT(dvz_scene_frame_artifact_get_packet(
            artifact, kinds[k], &packet, &packet_size, &arena, &arena_size));
        h = _cf_hash(h, &packet_size, sizeof(packet_size));
        h = _cf_hash(h, &arena_size, sizeof(arena_size));
        if (packet != NULL)
            h = _cf_hash(h, packet, packet_size);
        if (arena != NULL)
            h = _cf_hash(h, arena, arena_size);
    }
    dvz_scene_frame_artifact_destroy(artifact);
    *out = h;
    return 0;
}


static const DvzPanelAttach* _cf_attach(const DvzPanel* panel, const DvzVisual* visual)
{
    return _panel_visual_attach(panel, visual);
}



/*************************************************************************************************/
/*  ABI and validation                                                                           */
/*************************************************************************************************/

/* The grown descriptor keeps its V0 prologue; V0 callers are read up to struct_size only, and
 * unsupported domains, interpolations, sizes and flags are refused with the panel unchanged. */
static int test_coord_attach_abi(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzVisualAttachDesc def = dvz_visual_attach_desc();
    AT(def.struct_size == sizeof(DvzVisualAttachDesc));
    AT(sizeof(DvzVisualAttachDesc) == 40);
    AT(offsetof(DvzVisualAttachDesc, domain_x) == DVZ_VISUAL_ATTACH_DESC_SIZE_V0);
    AT(offsetof(DvzVisualAttachDesc, domain_y) == 32);
    AT(offsetof(DvzVisualAttachDesc, interpolation) == 36);
    AT(def.domain_x == 0 && def.domain_y == 0);
    AT(def.interpolation == DVZ_COORD_INTERPOLATION_CHORD);

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 100, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);
    const double xs[1] = {2.0};
    uint32_t count = 0;

    // A V0 descriptor followed by bytes that would be refused if they were read (domain 1).
    {
        DvzVisualAttachDesc poisoned = dvz_visual_attach_desc();
        poisoned.struct_size = DVZ_VISUAL_ATTACH_DESC_SIZE_V0;
        poisoned.z_layer = 5;
        poisoned.coord_space = DVZ_VISUAL_COORD_VIEW;
        poisoned.domain_x = 1;
        poisoned.domain_y = 7;
        poisoned.interpolation = (DvzCoordInterpolation)9;
        DvzVisual* v = _cf_points(scene, xs, xs, 1);
        AT(v != NULL);
        AT(dvz_panel_add_visual(panel, v, &poisoned) == DVZ_OK);
        const DvzPanelAttach* a = _cf_attach(panel, v);
        AT(a != NULL && a->z_layer == 5 && a->coord_space == DVZ_VISUAL_COORD_VIEW);
        AT(a->domain_x == 0 && a->domain_y == 0);
        AT(a->interpolation == DVZ_COORD_INTERPOLATION_CHORD);
        count++;
    }

#if !defined(_WIN32)
    // A V0 descriptor ending exactly at a protected page: reading byte 28 would fault.
    {
        long page = sysconf(_SC_PAGESIZE);
        AT(page > 0);
        uint8_t* map = (uint8_t*)mmap(
            NULL, (size_t)(2 * page), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        AT(map != MAP_FAILED);
        AT(mprotect(map + page, (size_t)page, PROT_NONE) == 0);
        uint8_t* v0 = map + page - DVZ_VISUAL_ATTACH_DESC_SIZE_V0;
        DvzVisualAttachDesc full = dvz_visual_attach_desc();
        full.struct_size = DVZ_VISUAL_ATTACH_DESC_SIZE_V0;
        full.z_layer = -3;
        memcpy(v0, &full, DVZ_VISUAL_ATTACH_DESC_SIZE_V0);
        DvzVisual* v = _cf_points(scene, xs, xs, 1);
        AT(v != NULL);
        AT(dvz_panel_add_visual(panel, v, (const DvzVisualAttachDesc*)(const void*)v0) ==
           DVZ_OK);
        const DvzPanelAttach* a = _cf_attach(panel, v);
        AT(a != NULL && a->z_layer == -3 && a->domain_x == 0 && a->domain_y == 0);
        count++;
        // The composite route resolves the descriptor the same way.
        const dvec2 square[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        DvzPolygon* polygon = dvz_polygon(scene, 0);
        AT(polygon != NULL);
        AT(dvz_polygon_set_geometry(
               polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                            .outer = {.xy = square, .count = 4}}) == DVZ_OK);
        DvzComposite* composite = dvz_polygon_composite(polygon, 0);
        AT(composite != NULL);
        uint32_t before = panel->visual_count;
        AT(dvz_panel_add_composite(panel, composite, (const DvzVisualAttachDesc*)(const void*)v0) ==
           DVZ_OK);
        AT(panel->visual_count > before);
        for (uint32_t i = before; i < panel->visual_count; i++)
            AT(panel->visuals[i].domain_x == 0 && panel->visuals[i].domain_y == 0 &&
               panel->visuals[i].z_layer >= -3);
        count = panel->visual_count;
        AT(munmap(map, (size_t)(2 * page)) == 0);
    }
#endif

    // The current size with DATA interpolation is accepted (no effect on Cartesian panels).
    {
        DvzVisualAttachDesc desc = dvz_visual_attach_desc();
        desc.interpolation = DVZ_COORD_INTERPOLATION_DATA;
        DvzVisual* v = _cf_points(scene, xs, xs, 1);
        AT(dvz_panel_add_visual(panel, v, &desc) == DVZ_OK);
        AT(_cf_attach(panel, v)->interpolation == DVZ_COORD_INTERPOLATION_DATA);
        count = panel->visual_count;
    }

    // Refusals: the panel is unchanged after each.
    DvzVisual* refused = _cf_points(scene, xs, xs, 1);
    AT(refused != NULL);
    const uint32_t sizes[4] = {0, 27, 32, 44};
    for (uint32_t i = 0; i < 4; i++)
    {
        DvzVisualAttachDesc desc = dvz_visual_attach_desc();
        desc.struct_size = sizes[i];
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, refused, &desc) != DVZ_OK);
    }
    for (uint32_t c = 0; c < 6; c++)
    {
        DvzVisualAttachDesc desc = dvz_visual_attach_desc();
        if (c == 0)
            desc.domain_x = 1; // twin X: not available before AXES-2 stage 2
        else if (c == 1)
            desc.domain_y = 1; // twin Y
        else if (c == 2)
            desc.domain_y = 2; // no such domain
        else if (c == 3)
            desc.domain_x = UINT32_MAX;
        else if (c == 4)
            desc.interpolation = (DvzCoordInterpolation)7;
        else
            desc.flags = 0x10u; // unknown flag
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, refused, &desc) != DVZ_OK);
    }
    AT(panel->visual_count == count);
    AT(_cf_attach(panel, refused) == NULL);
    dvz_scene_destroy(scene);
    return 0;
}


/* A-3: a second attachment of one visual on one panel must bind the same domains. */
static int test_coord_binding_conflict(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 100, 0);
    DvzPanel* a = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    DvzPanel* b = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    const double xs[1] = {2.0};
    DvzVisual* v = _cf_points(scene, xs, xs, 1);
    AT(v != NULL);
    AT(dvz_panel_add_visual(a, v, NULL) == DVZ_OK);
    // Identical binding: accepted, as before.
    AT(dvz_panel_add_visual(a, v, NULL) == DVZ_OK);
    AT(a->visual_count == 2);
    // Another interpolation on the same panel: refused, panel unchanged.
    DvzVisualAttachDesc data = dvz_visual_attach_desc();
    data.interpolation = DVZ_COORD_INTERPOLATION_DATA;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(a, v, &data) != DVZ_OK);
    AT(a->visual_count == 2);
    // Another panel has its own binding.
    AT(dvz_panel_add_visual(b, v, &data) == DVZ_OK);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Signature and negative control                                                               */
/*************************************************************************************************/

/* The attachment signature hashes the bound domains' scales, is 0 for identity chains, ignores
 * ranges and Cartesian interpolation; the panel-only signature would wrongly reuse a variant. */
static int test_coord_signature(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 100, 0);
    DvzPanel* lin = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.25f, 1});
    DvzPanel* logx = dvz_panel(figure, &(DvzPanelDesc){0.25f, 0, 0.25f, 1});
    DvzPanel* logx2 = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.25f, 1});
    DvzPanel* logy = dvz_panel(figure, &(DvzPanelDesc){0.75f, 0, 0.25f, 1});
    DvzAxisScaleDesc lg = _cf_log(DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(logx, DVZ_DIM_X, &lg) == DVZ_OK);
    AT(dvz_panel_set_scale(logx2, DVZ_DIM_X, &lg) == DVZ_OK);
    AT(dvz_panel_set_scale(logy, DVZ_DIM_Y, &lg) == DVZ_OK);
    AT(dvz_panel_set_domain(logx, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(logx2, DVZ_DIM_X, 0.01, 10.0) == DVZ_OK); // another range

    DvzPanelAttach data = {0};
    data.coord_space = DVZ_VISUAL_COORD_DATA;
    DvzPanelAttach chord = data;
    DvzPanelAttach interp = data;
    interp.interpolation = DVZ_COORD_INTERPOLATION_DATA;
    DvzPanelAttach view = data;
    view.coord_space = DVZ_VISUAL_COORD_VIEW;

    // Identity chain: signature 0, the linear fast path.
    AT(_attach_coord_signature(lin, &data) == 0);
    AT(!_attach_scaled(lin, &data));
    // Log X: the signature of the bound (primary) scales, whatever the range.
    const uint64_t sx = _attach_coord_signature(logx, &chord);
    AT(sx != 0);
    AT(sx == _axis_scale_pair_signature(&lg, NULL));
    AT(_attach_coord_signature(logx2, &chord) == sx);
    AT(_attach_coord_signature(logy, &chord) != sx);
    AT(_attach_coord_signature(logx, &interp) == sx); // Cartesian: interpolation has no effect
    AT(_attach_scaled(logx, &chord));
    AT(!_attach_scaled(logx, &view));
    // Symlog parameters enter the signature.
    DvzAxisScaleDesc s1 = _cf_symlog(1.0);
    DvzAxisScaleDesc s2 = _cf_symlog(2.0);
    AT(dvz_panel_set_scale(logx2, DVZ_DIM_X, &s1) == DVZ_OK);
    const uint64_t sym1 = _attach_coord_signature(logx2, &chord);
    AT(dvz_panel_set_scale(logx2, DVZ_DIM_X, &s2) == DVZ_OK);
    AT(_attach_coord_signature(logx2, &chord) != sym1 && sym1 != sx);

    // Negative control. An attachment bound to a domain the panel does not have: the old
    // panel-only signature equals the primary attachment's, so the primary variant would be
    // reused for it; the attachment chain gives it its own signature and does not draw it.
    DvzPanelAttach twin = data;
    twin.domain_y = 1;
    AT(_panel_axis_scale_signature(logx) == sx); // panel-only: same key as the primary binding
    AT(!_attach_binding_resolved(logx, &twin));
    AT(_attach_coord_signature(logx, &twin) != sx);
    AT(_attach_coord_signature(logx, &twin) != 0);
    AT(_attach_scaled(logx, &twin));
    // Even on a linear panel it is not drawn linearly by accident.
    AT(_panel_axis_scale_signature(lin) == 0);
    AT(_attach_scaled(lin, &twin));
    const double xs[1] = {2.0};
    DvzVisual* points = _cf_points(scene, xs, xs, 1);
    AT(points != NULL);
    twin.visual = points;
    AT(!_scene_scale_stage_coord_supported(logx, &twin, points));
    AT(!_scene_scale_stage_coord_supported(lin, &twin, points));
    data.visual = points;
    AT(_scene_scale_stage_coord_supported(logx, &data, points));
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Probe                                                                                        */
/*************************************************************************************************/

/* dvz_panel_visual_coord_supported() reports the families drawn through a log chain. */
static int test_coord_probe(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 100, 0);
    DvzPanel* lin = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    DvzPanel* lg = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    AT(_cf_loglog(lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);

    const double xs[2] = {2.0, 20.0};
    DvzVisual* points = _cf_points(scene, xs, xs, 2);
    const vec3 tails[1] = {{2, 2, 0}};
    const vec3 deltas[1] = {{18, 18, 0}};
    DvzVisual* straight = _cf_vectors(scene, tails, deltas, 1);
    DvzVisual* curved = dvz_vector(scene, 0);
    const vec3 path[3] = {{2, 2, 0}, {20, 5, 0}, {200, 50, 0}};
    const DvzColor colors[3] = {{255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255}};
    const float widths[3] = {2, 2, 2};
    AT(dvz_visual_set_data(curved, "position", path, 3) == DVZ_OK);
    AT(dvz_visual_set_data(curved, "color", colors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(curved, "stroke_width_px", widths, 3) == DVZ_OK);
    DvzVisual* sphere = dvz_sphere(scene, 0);
    const float radius[2] = {1, 1};
    AT(dvz_visual_set_data(sphere, "position", (vec3[2]){{2, 2, 0}, {20, 20, 0}}, 2) == DVZ_OK);
    AT(dvz_visual_set_data(sphere, "radius", radius, 2) == DVZ_OK);
    AT(dvz_visual_set_data(sphere, "color", colors, 2) == DVZ_OK);
    DvzVisual* labels = dvz_labels(scene, 0);
    AT(points && straight && curved && sphere && labels);
    DvzVisual* all[5] = {points, straight, curved, sphere, labels};
    const bool on_log[5] = {true, true, true, false, false};
    for (uint32_t i = 0; i < 5; i++)
    {
        AT(dvz_panel_add_visual(lin, all[i], NULL) == DVZ_OK);
        AT(dvz_panel_add_visual(lg, all[i], NULL) == DVZ_OK);
        AT(dvz_panel_visual_coord_supported(lin, all[i]));
        AT(dvz_panel_visual_coord_supported(lg, all[i]) == on_log[i]);
    }
    // Non-DATA attachments are never mapped through the scales.
    DvzVisual* screen = dvz_sphere(scene, 0);
    AT(dvz_visual_set_data(screen, "position", (vec3[1]){{5, 5, 0}}, 1) == DVZ_OK);
    AT(dvz_visual_set_data(screen, "radius", radius, 1) == DVZ_OK);
    AT(dvz_visual_set_data(screen, "color", colors, 1) == DVZ_OK);
    DvzVisualAttachDesc px = dvz_visual_attach_desc();
    px.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    AT(dvz_panel_add_visual(lg, screen, &px) == DVZ_OK);
    AT(dvz_panel_visual_coord_supported(lg, screen));
    // DATA text realises as glyph anchors on a log panel (own figure: emission needs data).
    DvzFigure* tfig = dvz_figure(scene, 200, 100, 0);
    DvzPanel* tpanel = dvz_panel_full(tfig);
    AT(_cf_loglog(tpanel, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    DvzText* text = dvz_text(tpanel, 0);
    AT(text != NULL);
    DvzTextPlacement placement = dvz_text_placement();
    placement.mode = DVZ_TEXT_PLACEMENT_DATA;
    AT(dvz_text_set_placement(text, &placement) == DVZ_OK);
    AT(dvz_text_set_string(text, "X") == DVZ_OK);
    AT(dvz_text_set_position(text, (const double[3]){10, 10, 0}) == DVZ_OK);
    DvzSceneFrameArtifact* artifact = _cf_emit_artifact(tfig);
    AT(artifact != NULL);
    dvz_scene_frame_artifact_destroy(artifact);
    AT(text->visual != NULL);
    AT(dvz_panel_visual_coord_supported(tpanel, text->visual));
    // Unattached or NULL: false.
    DvzVisual* loose = _cf_points(scene, xs, xs, 1);
    AT(!dvz_panel_visual_coord_supported(lg, loose));
    AT(!dvz_panel_visual_coord_supported(NULL, loose));
    AT(!dvz_panel_visual_coord_supported(lg, NULL));
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Q1 inverse (CPU)                                                                             */
/*************************************************************************************************/

/* The attachment inverse equals dvz_panel_position_to_data() on log and symlog panels, after
 * domain changes, and refuses unbound attachments and pixels outside the plot. */
static int test_coord_q1_inverse(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 300, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    const double xs[1] = {2.0};
    DvzVisual* points = _cf_points(scene, xs, xs, 1);
    AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);
    const DvzPanelAttach* attach = _cf_attach(panel, points);
    AT(attach != NULL);
    DvzAxisScaleDesc lg = _cf_log(DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    DvzAxisScaleDesc sym = _cf_symlog(0.5);
    for (uint32_t c = 0; c < 3; c++)
    {
        if (c == 0)
        {
            AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &lg) == DVZ_OK);
            AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &sym) == DVZ_OK);
            AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1e-3, 1e5) == DVZ_OK);
            AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -40.0, 900.0) == DVZ_OK);
        }
        else if (c == 1)
        {
            // Zoomed and panned.
            AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 3.0, 70.0) == DVZ_OK);
            AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -2.0, 3.0) == DVZ_OK);
        }
        else
        {
            AT(dvz_panel_set_scale(panel, DVZ_DIM_X, NULL) == DVZ_OK);
            AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, NULL) == DVZ_OK);
        }
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(panel, &plot));
        for (uint32_t i = 0; i <= 8; i++)
            for (uint32_t j = 0; j <= 8; j++)
            {
                const double in[2] = {
                    (double)plot.x - (double)0 + (double)plot.width * (0.02 + 0.12 * i),
                    (double)plot.y + (double)plot.height * (0.03 + 0.118 * j)};
                double expected[2] = {0}, got[2] = {0};
                bool ok_e = dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, in, expected);
                bool ok_g = _scene_panel_attach_position_to_data(
                    panel, attach, DVZ_PANEL_COORD_FIGURE_PX, in, got);
                AT(ok_e == ok_g);
                if (!ok_e)
                    continue;
                for (uint32_t k = 0; k < 2; k++)
                    AT(fabs(got[k] - expected[k]) <= 1e-12 * fmax(1.0, fabs(expected[k])));
            }
    }
    // An unbound attachment has no inverse.
    DvzPanelAttach twin = *attach;
    twin.domain_x = 1;
    double out[2] = {0};
    AT(!_scene_panel_attach_position_to_data(
        panel, &twin, DVZ_PANEL_COORD_PANEL_PX, (const double[2]){50, 50}, out));
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Fast path and cache lifecycle (CPU emission)                                                 */
/*************************************************************************************************/

/* Build the same linear scene with a NULL, a V0-size or a DATA-interpolated descriptor. */
static int _cf_linear_scene(uint32_t mode, uint64_t* out_hash)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 160, 120, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0) == DVZ_OK);
    const double xs[3] = {1.0, 4.0, 9.0};
    DvzVisual* points = _cf_points(scene, xs, xs, 3);
    const vec3 tails[1] = {{1, 1, 0}};
    const vec3 deltas[1] = {{5, 3, 0}};
    DvzVisual* vector = _cf_vectors(scene, tails, deltas, 1);
    AT(points != NULL && vector != NULL);
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    if (mode == 1)
        desc.struct_size = DVZ_VISUAL_ATTACH_DESC_SIZE_V0;
    if (mode == 2)
        desc.interpolation = DVZ_COORD_INTERPOLATION_DATA;
    AT(dvz_panel_add_visual(panel, points, mode == 0 ? NULL : &desc) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, vector, mode == 0 ? NULL : &desc) == DVZ_OK);
    DvzText* text = dvz_text(panel, 0);
    DvzTextPlacement placement = dvz_text_placement();
    placement.mode = DVZ_TEXT_PLACEMENT_DATA;
    AT(dvz_text_set_placement(text, &placement) == DVZ_OK);
    AT(dvz_text_set_string(text, "A") == DVZ_OK);
    AT(dvz_text_set_position(text, (const double[3]){5, 5, 0}) == DVZ_OK);
    AT(_cf_frame_hash(figure, out_hash) == 0);
    AT(_scene_scale_stage_variant_count(points) == 0);
    AT(_scene_scale_stage_variant_count(vector) == 0);
    dvz_scene_destroy(scene);
    return 0;
}


/* Identity chains keep today's DRP2 stream byte for byte, whatever the descriptor form. */
static int test_coord_fast_path(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    uint64_t h[3] = {0};
    uint64_t again = 0;
    // The first scene of a process emits one setup float differently (a process-level default,
    // unrelated to attachments); warm it up so the comparisons below are byte for byte.
    uint64_t warmup = 0;
    AT(_cf_linear_scene(0, &warmup) == 0);
    AT(_cf_linear_scene(0, &h[0]) == 0);
    AT(_cf_linear_scene(0, &again) == 0);
    if (again != h[0])
        log_error("fast path: two identical scenes emit different streams");
    AT(again == h[0]);
    for (uint32_t m = 1; m < 3; m++)
    {
        AT(_cf_linear_scene(m, &h[m]) == 0);
        if (h[m] != h[0])
            log_error("fast path: descriptor form %u changes the stream", m);
        AT(h[m] == h[0]);
    }
    return 0;
}


static int _cf_find_variant(const DvzVisual* visual, uint64_t signature, uint64_t* out_stamp)
{
    for (uint32_t i = 0; i < _scene_scale_stage_variant_count(visual); i++)
    {
        uint64_t sig = 0, stamp = 0;
        AT(_scene_scale_stage_variant_info(visual, i, &sig, &stamp, NULL));
        if (sig == signature)
        {
            *out_stamp = stamp;
            return 0;
        }
    }
    return -1;
}


static int _cf_emit(DvzFigure* figure)
{
    DvzSceneFrameArtifact* artifact = _cf_emit_artifact(figure);
    AT(artifact != NULL);
    dvz_scene_frame_artifact_destroy(artifact);
    return 0;
}


/* One visual on a linear, a log-X and a log-Y panel holds one variant per non-identity
 * signature; data and style updates rebuild them in place; hiding, scale switches and destroying
 * release them through the sweep. */
static int test_coord_cache_lifecycle(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 300, 100, 0);
    DvzPanel* lin = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.33f, 1});
    DvzPanel* logx = dvz_panel(figure, &(DvzPanelDesc){0.33f, 0, 0.33f, 1});
    DvzPanel* logy = dvz_panel(figure, &(DvzPanelDesc){0.66f, 0, 0.34f, 1});
    DvzAxisScaleDesc lg = _cf_log(DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(logx, DVZ_DIM_X, &lg) == DVZ_OK);
    AT(dvz_panel_set_scale(logy, DVZ_DIM_Y, &lg) == DVZ_OK);
    const vec3 tails[2] = {{2, 2, 0}, {3, 30, 0}};
    const vec3 deltas[2] = {{18, 18, 0}, {30, -20, 0}};
    DvzVisual* vector = _cf_vectors(scene, tails, deltas, 2);
    AT(vector != NULL);
    DvzPanel* panels[3] = {lin, logx, logy};
    for (uint32_t i = 0; i < 3; i++)
        AT(dvz_panel_add_visual(panels[i], vector, NULL) == DVZ_OK);
    const uint64_t sx = _attach_coord_signature(logx, _cf_attach(logx, vector));
    const uint64_t sy = _attach_coord_signature(logy, _cf_attach(logy, vector));
    AT(sx != 0 && sy != 0 && sx != sy);

    AT(_cf_emit(figure) == 0);
    AT(_scene_scale_stage_variant_count(vector) == 2);
    uint64_t stamp_x = 0, stamp_y = 0;
    AT(_cf_find_variant(vector, sx, &stamp_x) == 0);
    AT(_cf_find_variant(vector, sy, &stamp_y) == 0);
    // The retained source is never modified.
    const float* src = (const float*)vector->attrs[_attr_index(vector, "position")].data;
    AT(src[0] == 2.0f && src[4] == 30.0f);

    // An unchanged emission keeps the stamps.
    AT(_cf_emit(figure) == 0);
    uint64_t s = 0;
    AT(_cf_find_variant(vector, sx, &s) == 0 && s == stamp_x);

    // Data update: both variants rebuild.
    const vec3 moved[2] = {{4, 4, 0}, {3, 30, 0}};
    AT(dvz_visual_set_data(vector, "position", moved, 2) == DVZ_OK);
    AT(_cf_emit(figure) == 0);
    AT(_scene_scale_stage_variant_count(vector) == 2);
    AT(_cf_find_variant(vector, sx, &s) == 0 && s != stamp_x);
    stamp_x = s;
    AT(_cf_find_variant(vector, sy, &s) == 0 && s != stamp_y);
    stamp_y = s;

    // Style update that moves DATA endpoints (vector scale): rebuild.
    DvzVectorStyle style = dvz_vector_style();
    style.scale = 0.5f;
    AT(dvz_vector_set_style(vector, &style) == DVZ_OK);
    AT(_cf_emit(figure) == 0);
    AT(_cf_find_variant(vector, sx, &s) == 0 && s != stamp_x);

    // Hidden: every variant is released; shown again: rebuilt.
    AT(dvz_visual_set_visible(vector, false) == DVZ_OK);
    AT(_cf_emit(figure) == 0);
    AT(_scene_scale_stage_variant_count(vector) == 0);
    AT(dvz_visual_set_visible(vector, true) == DVZ_OK);
    AT(_cf_emit(figure) == 0);
    AT(_scene_scale_stage_variant_count(vector) == 2);

    // Rebind the log-Y panel to linear: its variant is released, the log-X one stays.
    AT(dvz_panel_set_scale(logy, DVZ_DIM_Y, NULL) == DVZ_OK);
    AT(_cf_emit(figure) == 0);
    AT(_scene_scale_stage_variant_count(vector) == 1);
    AT(_cf_find_variant(vector, sx, &s) == 0);
    AT(_cf_find_variant(vector, sy, &s) != 0);

    // Detach by destroying the log-X panel: no variant is left.
    dvz_panel_destroy(logx);
    AT(_cf_emit(figure) == 0);
    AT(_scene_scale_stage_variant_count(vector) == 0);
    dvz_scene_destroy(scene);
    return 0;
}


/* Screen bounds of a log attachment follow the attachment chain (minpos for nonpositive). */
static int test_coord_bounds(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_cf_loglog(panel, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    const vec3 tails[2] = {{-5, 10, 0}, {10, 10, 0}};
    const vec3 deltas[2] = {{0, 1, 0}, {90, 90, 0}};
    DvzVisual* vector = _cf_vectors(scene, tails, deltas, 2);
    AT(dvz_panel_add_visual(panel, vector, NULL) == DVZ_OK);
    DvzBounds b = {0};
    AT(dvz_panel_visual_bounds(panel, vector, DVZ_BOUNDS_SPACE_SCREEN, &b) == DVZ_OK);
    double lo[2] = {0}, hi[2] = {0};
    AT(dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){10, 10}, lo));
    AT(dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){100, 100}, hi));
    // X starts at the smallest positive coordinate (10), not at the masked -5.
    AT(fabs(b.min[0] - fmin(lo[0], hi[0])) < 0.75);
    AT(fabs(b.max[0] - fmax(lo[0], hi[0])) < 0.75);
    AT(fabs(b.min[1] - fmin(lo[1], hi[1])) < 0.75);
    AT(fabs(b.max[1] - fmax(lo[1], hi[1])) < 0.75);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

#define CF_W 320u
#define CF_H 160u

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* lin; /* left half: linear reference */
    DvzPanel* lg;  /* right half: log-log */
    DvzApp* app;
    DvzView* view;
    float device;
    uint32_t fw, fh; /* framebuffer size */
    uint8_t* rgba;
} CfGpu;


static int _cf_gpu_scene(CfGpu* g)
{
    g->scene = dvz_scene();
    g->figure = dvz_figure(g->scene, CF_W, CF_H, 0);
    g->lin = dvz_panel(g->figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    g->lg = dvz_panel(g->figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    AT(g->lin != NULL && g->lg != NULL);
    AT(dvz_panel_set_background_color(g->lin, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(dvz_panel_set_background_color(g->lg, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    return 0;
}


/* Returns 1 when ready, 0 when the GPU is unavailable (skip). */
static int _cf_gpu_app(TstContext* suite, CfGpu* g, float device, float user)
{
    g->app = dvz_app(g->scene);
    if (g->app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    g->view = dvz_view_offscreen(g->app, g->figure, CF_W, CF_H);
    if (g->view == NULL)
        return -1;
    g->device = device;
    if (device != 1.0f && dvz_view_resize_scaled(g->view, CF_W, CF_H, device) != 0)
        return -1;
    if (user != 1.0f && dvz_view_set_user_scale(g->view, user) != DVZ_OK)
        return -1;
    g->fw = (uint32_t)lroundf((float)CF_W * device);
    g->fh = (uint32_t)lroundf((float)CF_H * device);
    return 1;
}


static int _cf_gpu_frame(CfGpu* g, const char* name)
{
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        AT(dvz_view_request_frame(g->view) == DVZ_OK);
        AT(dvz_view_render_once(g->view) == DVZ_CANVAS_FRAME_READY);
    }
    dvz_free(g->rgba);
    g->rgba = NULL;
    uint32_t width = 0, height = 0;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(g->view), &width, &height, &g->rgba) == DVZ_OK);
    AT(g->rgba != NULL && width == g->fw && height == g->fh);
    char path[TST_PATH_MAX] = {0};
    if (name != NULL && tst_tmp_path(name, path, sizeof(path)) == 0 &&
        dvz_view_capture_png(g->view, path) == 0)
        log_info("coordinate foundation capture: %s", path);
    return 0;
}


static void _cf_gpu_free(CfGpu* g)
{
    dvz_free(g->rgba);
    if (g->app != NULL)
        dvz_app_destroy(g->app);
    if (g->scene != NULL)
        dvz_scene_destroy(g->scene);
    *g = (CfGpu){0};
}


/* Device pixel of a DATA point. */
static int _cf_dev(const CfGpu* g, DvzPanel* panel, double x, double y, double out[2])
{
    double fig[2] = {0};
    AT(dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){x, y}, fig));
    out[0] = fig[0] * g->device;
    out[1] = fig[1] * g->device;
    return 0;
}


/* Weighted centroid and lit count of the color-dominant channel in a device-pixel window. */
static uint32_t _cf_centroid(
    const CfGpu* g, uint32_t channel, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
    double out[2])
{
    double sx = 0, sy = 0, sw = 0;
    uint32_t lit = 0;
    for (int32_t y = y0 < 0 ? 0 : y0; y < y1 && y < (int32_t)g->fh; y++)
        for (int32_t x = x0 < 0 ? 0 : x0; x < x1 && x < (int32_t)g->fw; x++)
        {
            const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + (size_t)x)];
            int other = 0;
            for (uint32_t c = 0; c < 3; c++)
                if (c != channel && p[c] > other)
                    other = p[c];
            double w = (double)p[channel] - (double)other;
            if (w <= 40.0)
                continue;
            lit++;
            sx += w * (x + 0.5);
            sy += w * (y + 0.5);
            sw += w;
        }
    out[0] = sw > 0 ? sx / sw : NAN;
    out[1] = sw > 0 ? sy / sw : NAN;
    return lit;
}


/* Compare the left (linear reference) and right (log) halves pixel by pixel. */
static uint32_t _cf_half_mismatch(const CfGpu* g, uint32_t* out_lit)
{
    const uint32_t half = g->fw / 2;
    uint32_t bad = 0, lit = 0;
    for (uint32_t y = 0; y < g->fh; y++)
        for (uint32_t x = 0; x < half; x++)
        {
            const uint8_t* a = &g->rgba[4 * ((size_t)y * g->fw + x)];
            const uint8_t* b = &g->rgba[4 * ((size_t)y * g->fw + x + half)];
            if (a[0] > 60 || a[1] > 60 || a[2] > 60 || b[0] > 60 || b[1] > 60 || b[2] > 60)
                lit++;
            for (uint32_t c = 0; c < 3; c++)
                if (abs((int)a[c] - (int)b[c]) > 48)
                {
                    bad++;
                    break;
                }
        }
    *out_lit = lit;
    return bad;
}


static int _cf_query(CfGpu* g, DvzPanel* panel, double x, double y, DvzQueryResult* out)
{
    static uint64_t request_id = 9100;
    request_id++;
    AT(dvz_panel_query_data(
           panel, x, y,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
               .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
    AT(dvz_view_render_once(g->view) == DVZ_CANVAS_FRAME_READY);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(g->scene, &result));
    AT(result.request_id == request_id);
    *out = result;
    return 0;
}


/* Q1: a hit carries the exact inverse of its pixel, equal to dvz_panel_position_to_data. */
static int _cf_check_q1(DvzPanel* panel, const DvzQueryResult* r)
{
    AT(r->hit && r->status == DVZ_QUERY_STATUS_HIT);
    AT(r->has_data_position);
    double expected[2] = {0};
    AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_PANEL_PX, r->panel_position, expected));
    for (uint32_t k = 0; k < 2; k++)
        AT(fabs(r->data_position[k] - expected[k]) <= 1e-12 * fmax(1.0, fabs(expected[k])));
    AT(r->data_position[2] == 0.0);
    return 0;
}


/* Anchor families on a log-log panel draw exactly like their CPU float64 reference: the same
 * text, vectors and points with log10-mapped DATA on a linear panel over [0, 3]. Pixel offsets,
 * sizes, rotations, stroke widths and caps are unchanged; checked at DPR 1, DPR 2 and user
 * scale 2, with render, query and Q1 agreeing. */
static int _cf_anchor_run(TstContext* suite, float device, float user, const char* name)
{
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    AT(_cf_loglog(g.lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_X, 0.0, 3.0) == DVZ_OK);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_Y, 0.0, 3.0) == DVZ_OK);

    // Vectors: DATA tails and displacements on the log panel, log10-mapped on the reference.
    const double tail[2][2] = {{2.0, 3.0}, {40.0, 400.0}};
    const double head[2][2] = {{30.0, 50.0}, {400.0, 60.0}};
    vec3 t_log[2], d_log[2], t_ref[2], d_ref[2];
    for (uint32_t i = 0; i < 2; i++)
        for (uint32_t k = 0; k < 2; k++)
        {
            t_log[i][k] = (float)tail[i][k];
            d_log[i][k] = (float)(head[i][k] - tail[i][k]);
            t_ref[i][k] = (float)log10((double)t_log[i][k]);
            d_ref[i][k] = (float)(log10((double)(t_log[i][k] + d_log[i][k])) -
                                  (double)t_ref[i][k]);
        }
    for (uint32_t i = 0; i < 2; i++)
        t_log[i][2] = d_log[i][2] = t_ref[i][2] = d_ref[i][2] = 0.0f;
    DvzVisual* v_log = _cf_vectors(g.scene, (const vec3*)t_log, (const vec3*)d_log, 2);
    DvzVisual* v_ref = _cf_vectors(g.scene, (const vec3*)t_ref, (const vec3*)d_ref, 2);
    AT(v_log != NULL && v_ref != NULL);
    AT(dvz_visual_set_query_capabilities(v_log, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(g.lg, v_log, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(g.lin, v_ref, NULL) == DVZ_OK);

    // DATA text: offset, rotation and size in pixels; anchored at (10, 200).
    DvzText* texts[2] = {dvz_text(g.lin, 0), dvz_text(g.lg, 0)};
    const double anchor[2] = {10.0, 200.0};
    for (uint32_t p = 0; p < 2; p++)
    {
        AT(texts[p] != NULL);
        DvzTextPlacement placement = dvz_text_placement();
        placement.mode = DVZ_TEXT_PLACEMENT_DATA;
        AT(dvz_text_set_placement(texts[p], &placement) == DVZ_OK);
        DvzTextItem it = {DVZ_STRUCT_INIT_FIELDS(DvzTextItem)};
        it.string = "Ag";
        it.position[0] = p == 0 ? log10(anchor[0]) : anchor[0];
        it.position[1] = p == 0 ? log10(anchor[1]) : anchor[1];
        it.offset[0] = 6.0f;
        it.offset[1] = -4.0f;
        it.anchor[0] = 0.0f;
        it.anchor[1] = 0.0f;
        it.size_px = 18.0f;
        it.color = dvz_color_rgba(0, 0, 255, 255);
        it.angle = 0.3f;
        AT(dvz_text_set_items(texts[p], &it, 1) == DVZ_OK);
    }

    int ready = _cf_gpu_app(suite, &g, device, user);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    AT(_cf_gpu_frame(&g, name) == 0);

    // The log half equals the CPU float64 reference half.
    uint32_t lit = 0;
    uint32_t bad = _cf_half_mismatch(&g, &lit);
    log_info("anchor families dpr %.0f user %.0f: %u lit, %u mismatched", device, user, lit, bad);
    AT(lit > 200);
    AT(bad * 100 <= lit); // under 1% of lit pixels, from rasterisation round-off only

    // Text: the blue ink centroid relative to the anchor is the same on both panels.
    double a_lin[2], a_log[2], c_lin[2], c_log[2];
    AT(_cf_dev(&g, g.lin, log10(anchor[0]), log10(anchor[1]), a_lin) == 0);
    AT(_cf_dev(&g, g.lg, anchor[0], anchor[1], a_log) == 0);
    const int32_t r = (int32_t)(40.0f * g.device * user);
    AT(_cf_centroid(&g, 2, (int32_t)a_lin[0] - r, (int32_t)a_lin[1] - r, (int32_t)a_lin[0] + r,
                    (int32_t)a_lin[1] + r, c_lin) > 10);
    AT(_cf_centroid(&g, 2, (int32_t)a_log[0] - r, (int32_t)a_log[1] - r, (int32_t)a_log[0] + r,
                    (int32_t)a_log[1] + r, c_log) > 10);
    AT(fabs((c_log[0] - a_log[0]) - (c_lin[0] - a_lin[0])) <= 0.5 * g.device);
    AT(fabs((c_log[1] - a_log[1]) - (c_lin[1] - a_lin[1])) <= 0.5 * g.device);

    // Vectors: the red ink at the mapped midpoint of each arrow shaft; query hits the source item
    // and Q1 reports the exact inverse of the query pixel.
    for (uint32_t i = 0; i < 2; i++)
    {
        double ta[2], hb[2];
        AT(_cf_dev(&g, g.lg, tail[i][0], tail[i][1], ta) == 0);
        AT(_cf_dev(&g, g.lg, head[i][0], head[i][1], hb) == 0);
        double mid[2] = {0.5 * (ta[0] + hb[0]), 0.5 * (ta[1] + hb[1])};
        double c[2];
        const int32_t w = (int32_t)(3.0 * g.device);
        AT(_cf_centroid(&g, 0, (int32_t)mid[0] - w, (int32_t)mid[1] - w, (int32_t)mid[0] + w + 1,
                        (int32_t)mid[1] + w + 1, c) > 0);
        // Query at the DATA point under the mapped midpoint.
        double data[2] = {0};
        AT(dvz_panel_position_to_data(
            g.lg, DVZ_PANEL_COORD_FIGURE_PX,
            (const double[2]){mid[0] / g.device, mid[1] / g.device}, data));
        DvzQueryResult res = {0};
        AT(_cf_query(&g, g.lg, data[0], data[1], &res) == 0);
        AT(res.visual_id == _scene_visual_public_id(g.scene, v_log));
        AT(res.item_id == i);
        AT(_cf_check_q1(g.lg, &res) == 0);
    }
    // The retained source is unchanged.
    const float* src = (const float*)v_log->attrs[_attr_index(v_log, "position")].data;
    AT(src[0] == 2.0f && src[3] == 40.0f);
    _cf_gpu_free(&g);
    return 0;
}


static int test_coord_gpu_anchor_families(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_cf_anchor_run(suite, 1.0f, 1.0f, "coord_anchor_dpr1.png") == 0);
    AT(_cf_anchor_run(suite, 2.0f, 1.0f, "coord_anchor_dpr2.png") == 0);
    AT(_cf_anchor_run(suite, 1.0f, 2.0f, "coord_anchor_user2.png") == 0);
    return 0;
}


/* Q1 on a shared point visual: log-panel hits keep the source item ids, report the exact inverse;
 * a masked item, a gap, a miss and a pixel-space visual leave the flag false. */
static int test_coord_gpu_q1(TstContext* suite, const TstCase* item)
{
    (void)item;
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    AT(_cf_loglog(g.lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_X, -10.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    const double xs[4] = {-5.0, 3.0, 30.0, 300.0};
    const double ys[4] = {500.0, 3.0, 30.0, 300.0};
    DvzVisual* points = _cf_points(g.scene, xs, ys, 4);
    AT(points != NULL);
    AT(dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(g.lin, points, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(g.lg, points, NULL) == DVZ_OK);
    // A pixel-space marker in the top-left corner of the log panel.
    DvzVisual* screen = dvz_point(g.scene, 0);
    vec3 spos[1] = {{12, 12, 0}};
    DvzColor scol[1] = {{255, 255, 0, 255}};
    float ssize[1] = {14};
    AT(dvz_visual_set_data(screen, "position", spos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(screen, "color", scol, 1) == DVZ_OK);
    AT(dvz_visual_set_data(screen, "size", ssize, 1) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(screen, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    DvzVisualAttachDesc px = dvz_visual_attach_desc();
    px.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    px.controller_mode = DVZ_CONTROLLER_FIXED;
    AT(dvz_panel_add_visual(g.lg, screen, &px) == DVZ_OK);

    int ready = _cf_gpu_app(suite, &g, 1.0f, 1.0f);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    AT(_cf_gpu_frame(&g, "coord_q1.png") == 0);
    const uint64_t vid = _scene_visual_public_id(g.scene, points);
    DvzQueryResult r = {0};
    for (uint32_t i = 1; i < 4; i++)
    {
        // Slightly off the point centre: the inverse is of the query pixel, not of the item.
        AT(_cf_query(&g, g.lg, xs[i] * 1.03, ys[i] * 0.98, &r) == 0);
        AT(r.visual_id == vid && r.item_id == i);
        AT(_cf_check_q1(g.lg, &r) == 0);
        AT(fabs(log10(r.data_position[0]) - log10(xs[i] * 1.03)) < 1e-3);
        AT(fabs(log10(r.data_position[1]) - log10(ys[i] * 0.98)) < 1e-3);
        // The same visual on the linear panel: linear inverse, same ids.
        AT(_cf_query(&g, g.lin, xs[i], ys[i], &r) == 0);
        AT(r.visual_id == vid && r.item_id == i);
        AT(_cf_check_q1(g.lin, &r) == 0);
    }
    // The masked item 0 (x <= 0) is drawn on the linear panel only.
    AT(_cf_query(&g, g.lin, xs[0], ys[0], &r) == 0);
    AT(r.hit && r.item_id == 0 && r.has_data_position);
    // On the log panel, the empty plot between points misses: no DATA position.
    AT(_cf_query(&g, g.lg, 10.0, 100.0, &r) == 0);
    AT(!r.hit && !r.has_data_position);
    // The pixel-space marker: hit but not a DATA attachment.
    double corner[2] = {0};
    AT(dvz_panel_position_to_data(g.lg, DVZ_PANEL_COORD_PANEL_PX, (const double[2]){12, 12}, corner));
    AT(_cf_query(&g, g.lg, corner[0], corner[1], &r) == 0);
    if (r.hit)
    {
        AT(r.visual_id == _scene_visual_public_id(g.scene, screen));
        AT(!r.has_data_position);
    }
    _cf_gpu_free(&g);
    return 0;
}


/* Unclipped DATA text on a log MASK axis keeps its NO_PLOT_CLIP route. The old DATA-0 probe was
 * undefined there, so such text silently fell back to the plot-clipped route and vanished in the
 * panel margin. Here the text inside the plot keeps the pixel offset of a linear reference across
 * domain changes, and text anchored in the left margin is still drawn. */
static int test_coord_gpu_unclipped_text(TstContext* suite, const TstCase* item)
{
    (void)item;
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    AT(_cf_loglog(g.lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_X, 0.0, 3.0) == DVZ_OK);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_Y, 0.0, 3.0) == DVZ_OK);
    const DvzPanelReserve margin = {.left_px = 40.0f};
    AT(dvz_panel_set_reserve(g.lg, &margin) == DVZ_OK);
    AT(dvz_panel_set_reserve(g.lin, &margin) == DVZ_OK);
    DvzPanel* panels[2] = {g.lin, g.lg};
    for (uint32_t p = 0; p < 2; p++)
    {
        DvzText* text = dvz_text(panels[p], 0);
        DvzTextPlacement placement = dvz_text_placement();
        placement.mode = DVZ_TEXT_PLACEMENT_DATA;
        placement.flags = DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP;
        AT(dvz_text_set_placement(text, &placement) == DVZ_OK);
        // Item 0 inside the plot (blue), item 1 in the left margin (green): x = 0.5 < 1.
        DvzTextItem it[2] = {
            {DVZ_STRUCT_INIT_FIELDS(DvzTextItem)}, {DVZ_STRUCT_INIT_FIELDS(DvzTextItem)}};
        for (uint32_t i = 0; i < 2; i++)
        {
            const double x = i == 0 ? 10.0 : 0.5;
            it[i].string = "W";
            it[i].position[0] = p == 0 ? log10(x) : x;
            it[i].position[1] = p == 0 ? log10(30.0) : 30.0;
            it[i].size_px = 16.0f;
            it[i].color = i == 0 ? dvz_color_rgba(0, 0, 255, 255) : dvz_color_rgba(0, 255, 0, 255);
        }
        AT(dvz_text_set_items(text, it, 2) == DVZ_OK);
    }
    int ready = _cf_gpu_app(suite, &g, 1.0f, 1.0f);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    const double domains[3][2] = {{1.0, 1000.0}, {1.0, 100.0}, {3.0, 30.0}};
    double ref[2] = {0};
    for (uint32_t d = 0; d < 3; d++)
    {
        AT(dvz_panel_set_domain(g.lg, DVZ_DIM_X, domains[d][0], domains[d][1]) == DVZ_OK);
        AT(_cf_gpu_frame(&g, d == 0 ? "coord_unclipped_text.png" : NULL) == 0);
        double a[2], c[2];
        if (d == 0)
        {
            AT(_cf_dev(&g, g.lin, 1.0, log10(30.0), a) == 0);
            AT(_cf_centroid(&g, 2, (int32_t)a[0] - 24, (int32_t)a[1] - 24, (int32_t)a[0] + 24,
                            (int32_t)a[1] + 24, c) > 5);
            ref[0] = c[0] - a[0];
            ref[1] = c[1] - a[1];
        }
        AT(_cf_dev(&g, g.lg, 10.0, 30.0, a) == 0);
        AT(_cf_centroid(&g, 2, (int32_t)a[0] - 24, (int32_t)a[1] - 24, (int32_t)a[0] + 24,
                        (int32_t)a[1] + 24, c) > 5);
        if (fabs(c[0] - a[0] - ref[0]) > 1.0 || fabs(c[1] - a[1] - ref[1]) > 1.0)
            log_error(
                "unclipped text at domain %u: ink offset (%.2f, %.2f), reference (%.2f, %.2f)", d,
                c[0] - a[0], c[1] - a[1], ref[0], ref[1]);
        AT(fabs(c[0] - a[0] - ref[0]) <= 1.0 && fabs(c[1] - a[1] - ref[1]) <= 1.0);
        if (d == 2)
            continue; // the margin anchor leaves the panel on the zoomed domain
        // The margin text: left of the plot, still drawn at the same offset.
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(g.lg, &plot));
        AT(_cf_dev(&g, g.lg, 0.5, 30.0, a) == 0);
        AT(a[0] < (double)plot.x);
        uint32_t lit = _cf_centroid(
            &g, 1, (int32_t)a[0] - 24, (int32_t)a[1] - 24, (int32_t)a[0] + 24, (int32_t)a[1] + 24,
            c);
        if (lit <= 5 || fabs(c[0] - a[0] - ref[0]) > 1.0 || fabs(c[1] - a[1] - ref[1]) > 1.0)
            log_error(
                "margin text at domain %u: %u lit, ink offset (%.2f, %.2f), reference (%.2f, "
                "%.2f)",
                d, lit, c[0] - a[0], c[1] - a[1], ref[0], ref[1]);
        AT(lit > 5);
        AT(fabs(c[0] - a[0] - ref[0]) <= 1.0 && fabs(c[1] - a[1] - ref[1]) <= 1.0);
    }
    _cf_gpu_free(&g);
    return 0;
}


/* Families with no derived form stay unsupported on a log panel: not drawn (no silent stale
 * draw), probe false; the same visuals draw on the linear panel. */
static int test_coord_gpu_unsupported(TstContext* suite, const TstCase* item)
{
    (void)item;
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    AT(_cf_loglog(g.lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    AT(dvz_panel_set_domain(g.lg, DVZ_DIM_X, 1.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_domain(g.lg, DVZ_DIM_Y, 1.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_X, 1.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_domain(g.lin, DVZ_DIM_Y, 1.0, 10.0) == DVZ_OK);
    DvzVisual* sphere = dvz_sphere(g.scene, 0);
    vec3 pos[1] = {{5, 5, 0}};
    DvzColor color[1] = {{255, 0, 0, 255}};
    float radius[1] = {0.6f};
    AT(dvz_visual_set_data(sphere, "position", pos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(sphere, "color", color, 1) == DVZ_OK);
    AT(dvz_visual_set_data(sphere, "radius", radius, 1) == DVZ_OK);
    AT(dvz_panel_add_visual(g.lin, sphere, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(g.lg, sphere, NULL) == DVZ_OK);
    AT(dvz_panel_visual_coord_supported(g.lin, sphere));
    AT(!dvz_panel_visual_coord_supported(g.lg, sphere));
    int ready = _cf_gpu_app(suite, &g, 1.0f, 1.0f);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    AT(_cf_gpu_frame(&g, "coord_unsupported.png") == 0);
    double c[2];
    // Drawn on the linear panel, nothing on the log panel.
    AT(_cf_centroid(&g, 0, 0, 0, (int32_t)g.fw / 2, (int32_t)g.fh, c) > 20);
    AT(_cf_centroid(&g, 0, (int32_t)g.fw / 2, 0, (int32_t)g.fw, (int32_t)g.fh, c) == 0);
    _cf_gpu_free(&g);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Entry point                                                                                  */
/*************************************************************************************************/

int test_scene_coord_foundation(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("coord-foundation");
    const char* tags = "scene";
    TST_CASE(test_coord_attach_abi);
    TST_CASE(test_coord_binding_conflict);
    TST_CASE(test_coord_signature);
    TST_CASE(test_coord_probe);
    TST_CASE(test_coord_q1_inverse);
    TST_CASE(test_coord_fast_path);
    TST_CASE(test_coord_cache_lifecycle);
    TST_CASE(test_coord_bounds);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[4] = {
        "test_coord_gpu_anchor_families", "test_coord_gpu_q1", "test_coord_gpu_unclipped_text",
        "test_coord_gpu_unsupported"};
    TstFunction gpu_fns[4] = {
        test_coord_gpu_anchor_families, test_coord_gpu_q1, test_coord_gpu_unclipped_text,
        test_coord_gpu_unsupported};
    for (uint32_t i = 0; i < 4; i++)
    {
        TstCaseDesc desc = tst_case_desc(gpu_names[i], gpu_names[i], gpu_fns[i]);
        desc.tags = "scene";
        desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
        desc.isolation = TST_ISOLATION_PROCESS;
        desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
        tst_suite_add_case(suite, desc);
    }
#endif
    return 0;
}
