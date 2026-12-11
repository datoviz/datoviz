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
#include "datoviz/geom.h"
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


static DvzVisual* _cf_points_rgb(
    DvzScene* scene, const double* xs, const double* ys, uint32_t n, DvzColor rgb, float px)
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
        color[i] = rgb;
        size[i] = px;
    }
    if (dvz_visual_set_data(points, "position", pos, n) != DVZ_OK ||
        dvz_visual_set_data(points, "color", color, n) != DVZ_OK ||
        dvz_visual_set_data(points, "size", size, n) != DVZ_OK)
        return NULL;
    return points;
}


/* Green 7 px DATA points. */
static DvzVisual* _cf_points(DvzScene* scene, const double* xs, const double* ys, uint32_t n)
{
    return _cf_points_rgb(scene, xs, ys, n, dvz_color_rgba(0, 255, 0, 255), 7.0f);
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


/* A-3: a second attachment of one visual on one panel must bind the same domains. Composites
 * follow the same rule: an identical re-add is a no-op, another binding is refused before any
 * role is attached. */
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

    // Composite roles: first add, identical re-add (no-op), conflicting re-add (refused).
    const dvec2 square[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    DvzPolygon* polygon = dvz_polygon(scene, 0);
    AT(polygon != NULL);
    AT(dvz_polygon_set_geometry(
           polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                        .outer = {.xy = square, .count = 4}}) == DVZ_OK);
    DvzComposite* composite = dvz_polygon_composite(polygon, 0);
    AT(composite != NULL);
    const uint32_t base = a->visual_count;
    AT(dvz_panel_add_composite(a, composite, NULL) == DVZ_OK);
    const uint32_t added = a->visual_count;
    AT(added > base);
    DvzPanelAttach snapshot[DVZ_SCENE_MAX_VISUALS];
    memcpy(snapshot, a->visuals, added * sizeof(DvzPanelAttach));
    AT(dvz_panel_add_composite(a, composite, NULL) == DVZ_OK);
    AT(a->visual_count == added);
    DvzVisualAttachDesc same = dvz_visual_attach_desc();
    same.z_layer = 4; /* placement options do not change the binding */
    AT(dvz_panel_add_composite(a, composite, &same) == DVZ_OK);
    AT(a->visual_count == added);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_composite(a, composite, &data) != DVZ_OK);
    AT(a->visual_count == added);
    AT(memcmp(snapshot, a->visuals, added * sizeof(DvzPanelAttach)) == 0);
    // A composite with one role already on a panel and the others missing is refused as a
    // whole: no missing role is attached.
    DvzPanel* c = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(c != NULL);
    AT(dvz_panel_add_visual(c, a->visuals[base].visual, NULL) == DVZ_OK);
    AT(added - base >= 2);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_composite(c, composite, &data) != DVZ_OK);
    AT(c->visual_count == 1);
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
    // dvz_labels is a categorical integer image with image placement (position, extent), not an
    // anchor family. With a complete source it is still refused on log: the refusal is the
    // family's, unlike an RGBA image with the same DATA placement, which has a scaled build.
    DvzVisual* labels = dvz_labels(scene, 0);
    DvzVisual* image = dvz_image(scene, 0);
    AT(labels != NULL && image != NULL);
    DvzScale* categories = dvz_scale(
        scene, &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL});
    AT(categories != NULL);
    const DvzScaleCategory cats[1] = {
        {.category_id = 1, .order = 0, .label = "one", .color = {0, 255, 0, 255}}};
    AT(dvz_scale_set_categories(categories, cats, 1) == DVZ_OK);
    AT(dvz_visual_set_scale(labels, "labels", categories) == 0);
    const int32_t label_values[4] = {1, 1, 1, 1};
    DvzSampledField* label_field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                                      .dim = DVZ_FIELD_DIM_2D, .format = DVZ_FIELD_FORMAT_R32_SINT,
                                      .semantic = DVZ_FIELD_SEMANTIC_LABEL, .width = 2,
                                      .height = 2, .depth = 1});
    AT(label_field != NULL);
    AT(dvz_sampled_field_set_data(
           label_field,
           &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = label_values,
                               .bytes_per_row = 2 * sizeof(int32_t), .rows_per_image = 2}) ==
       DVZ_OK);
    AT(dvz_visual_set_field(labels, "field", label_field) == DVZ_OK);
    const uint8_t rgba[16] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
    DvzSampledField* image_field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                                      .dim = DVZ_FIELD_DIM_2D, .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                                      .semantic = DVZ_FIELD_SEMANTIC_COLOR, .width = 2,
                                      .height = 2, .depth = 1});
    AT(image_field != NULL);
    AT(dvz_sampled_field_set_data(
           image_field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = rgba,
                                            .bytes_per_row = 8, .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(image, "field", image_field) == DVZ_OK);
    const vec3 placement_pos[1] = {{2.0f, 2.0f, 0.0f}};
    const vec2 placement_ext[1] = {{18.0f, 18.0f}};
    for (uint32_t v = 0; v < 2; v++)
    {
        DvzVisual* placed = v == 0 ? labels : image;
        AT(dvz_visual_set_data(placed, "position", placement_pos, 1) == DVZ_OK);
        AT(dvz_visual_set_data(placed, "extent", placement_ext, 1) == DVZ_OK);
    }
    AT(points && straight && curved && sphere);
    DvzVisual* all[6] = {points, straight, curved, sphere, labels, image};
    const bool on_log[6] = {true, true, true, false, false, true};
    for (uint32_t i = 0; i < 6; i++)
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
    // Reused visual (re-audit R-A): the first attachment draws, a later DATA one does not, so the
    // probe answers false for the visual. The same pair on the linear panel draws everywhere.
    AT(dvz_panel_add_visual(lg, screen, NULL) == DVZ_OK);
    AT(!dvz_panel_visual_coord_supported(lg, screen));
    AT(dvz_panel_add_visual(lin, screen, &px) == DVZ_OK);
    AT(dvz_panel_add_visual(lin, screen, NULL) == DVZ_OK);
    AT(dvz_panel_visual_coord_supported(lin, screen));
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

/* Analytic scales written here, independent of src/scene/core/axis_scale.c: log10 and
 * Matplotlib's symlog (base 10, linscale 1, slope k = linscale / (1 - 1/base)). */
static double _cf_oracle_fwd(int kind, double t, double x)
{
    if (kind == 1)
        return log10(x);
    if (kind == 2)
    {
        const double k = 1.0 / (1.0 - 0.1);
        return fabs(x) <= t ? x * k : copysign(t * (k + log10(fabs(x) / t)), x);
    }
    return x;
}


static double _cf_oracle_inv(int kind, double t, double y)
{
    if (kind == 1)
        return pow(10.0, y);
    if (kind == 2)
    {
        const double k = 1.0 / (1.0 - 0.1);
        return fabs(y) <= t * k ? y / k : copysign(t * pow(10.0, fabs(y) / t - k), y);
    }
    return y;
}


/* Pixel -> DATA with the plot rectangle and visible domain known from the test inputs only. */
static void _cf_oracle_pixel_to_data(
    const double rect[4], const int kind[2], double t, const double lo[2], const double hi[2],
    const double px[2], double out[2])
{
    const double u = (px[0] - rect[0]) / rect[2];
    const double v = (px[1] - rect[1]) / rect[3];
    const double sx0 = _cf_oracle_fwd(kind[0], t, lo[0]), sx1 = _cf_oracle_fwd(kind[0], t, hi[0]);
    const double sy0 = _cf_oracle_fwd(kind[1], t, lo[1]), sy1 = _cf_oracle_fwd(kind[1], t, hi[1]);
    out[0] = _cf_oracle_inv(kind[0], t, sx0 + u * (sx1 - sx0));
    out[1] = _cf_oracle_inv(kind[1], t, sy1 - v * (sy1 - sy0));
}


/* DATA -> logical figure pixel with the same independent inputs. */
static void _cf_oracle_data_to_pixel(
    const double rect[4], const int kind[2], double t, const double lo[2], const double hi[2],
    const double data[2], double out[2])
{
    const double sx0 = _cf_oracle_fwd(kind[0], t, lo[0]), sx1 = _cf_oracle_fwd(kind[0], t, hi[0]);
    const double sy0 = _cf_oracle_fwd(kind[1], t, lo[1]), sy1 = _cf_oracle_fwd(kind[1], t, hi[1]);
    out[0] = rect[0] + (_cf_oracle_fwd(kind[0], t, data[0]) - sx0) / (sx1 - sx0) * rect[2];
    out[1] = rect[1] + (sy1 - _cf_oracle_fwd(kind[1], t, data[1])) / (sy1 - sy0) * rect[3];
}


/* Largest error of a DATA point against an oracle one, as a fraction of the visible span in
 * the scaled space of each dimension. */
static double _cf_oracle_scaled_err(
    const int kind[2], double t, const double lo[2], const double hi[2], const double a[2],
    const double b[2])
{
    double err = 0.0;
    for (uint32_t k = 0; k < 2; k++)
    {
        const double span =
            fabs(_cf_oracle_fwd(kind[k], t, hi[k]) - _cf_oracle_fwd(kind[k], t, lo[k]));
        err = fmax(
            err, fabs(_cf_oracle_fwd(kind[k], t, a[k]) - _cf_oracle_fwd(kind[k], t, b[k])) / span);
    }
    return err;
}


/* Q1's attachment inverse against an analytic oracle on a padded panel: log X and symlog Y, a
 * domain change, a bound panzoom after zoom and pan, and linear axes. The plot rectangle is fixed
 * by the figure size and padding; the navigation state is read back as the visible domain. The
 * tolerance covers the float32-stored affine model and navigation extent. Pixels in the padding
 * extrapolate through the same chain. Unbound attachments and empty viewports have no inverse. */
static int test_coord_q1_inverse(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 300, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_padding(
           panel, &(DvzPanelReserve){
                      .left_px = 40.0f, .right_px = 10.0f, .top_px = 12.0f, .bottom_px = 30.0f}) ==
       DVZ_OK);
    const double rect[4] = {40.0, 12.0, 250.0, 158.0};
    const double xs[1] = {2.0};
    DvzVisual* points = _cf_points(scene, xs, xs, 1);
    AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);
    const DvzPanelAttach* attach = _cf_attach(panel, points);
    AT(attach != NULL);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AT(plot.x == 40.0f && plot.y == 12.0f && plot.width == 250.0f && plot.height == 158.0f);

    const double t = 0.5;
    DvzAxisScaleDesc lg = _cf_log(DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    DvzAxisScaleDesc sym = _cf_symlog(t);
    DvzPanzoom* pz = NULL;
    double max_err = 0.0;
    for (uint32_t c = 0; c < 4; c++)
    {
        int kind[2] = {1, 2};
        double lo[2] = {0}, hi[2] = {0};
        if (c == 0)
        {
            AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &lg) == DVZ_OK);
            AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &sym) == DVZ_OK);
            AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1e-3, 1e5) == DVZ_OK);
            AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -40.0, 900.0) == DVZ_OK);
            lo[0] = 1e-3, hi[0] = 1e5, lo[1] = -40.0, hi[1] = 900.0;
        }
        else if (c == 1)
        {
            AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 3.0, 70.0) == DVZ_OK);
            AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -2.0, 3.0) == DVZ_OK);
            lo[0] = 3.0, hi[0] = 70.0, lo[1] = -2.0, hi[1] = 3.0;
        }
        else if (c == 2)
        {
            // Navigation: zoom then pan; the oracle reads the resulting visible domain.
            DvzController* controller = dvz_panzoom(scene, NULL);
            AT(controller != NULL);
            AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
            pz = dvz_controller_panzoom(controller);
            AT(pz != NULL);
            dvz_panzoom_zoom(pz, (vec2){2.5f, 1.5f});
            dvz_panzoom_pan(pz, (vec2){0.3f, -0.2f});
            AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &lo[0], &hi[0]));
            AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &lo[1], &hi[1]));
            // The navigation really moved the view away from the set domain.
            AT(fabs(log10(hi[0] / lo[0]) - log10(70.0 / 3.0)) > 0.1);
        }
        else
        {
            AT(dvz_panel_set_scale(panel, DVZ_DIM_X, NULL) == DVZ_OK);
            AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, NULL) == DVZ_OK);
            AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &lo[0], &hi[0]));
            AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &lo[1], &hi[1]));
            kind[0] = kind[1] = 0;
        }
        for (int32_t i = -1; i <= 9; i++)
            for (int32_t j = -1; j <= 9; j++)
            {
                // From the padding (i, j = -1) through the plot to the far edges.
                const double px[2] = {
                    rect[0] + rect[2] * (0.03 + 0.12 * i), rect[1] + rect[3] * (0.02 + 0.118 * j)};
                double expected[2] = {0}, got[2] = {0};
                _cf_oracle_pixel_to_data(rect, kind, t, lo, hi, px, expected);
                AT(_scene_panel_attach_viewport_to_data(panel, attach, rect, px, got));
                for (uint32_t k = 0; k < 2; k++)
                {
                    // Compare in the scaled space, where float32 storage bounds the error.
                    const double se = _cf_oracle_fwd(kind[k], t, expected[k]);
                    const double sg = _cf_oracle_fwd(kind[k], t, got[k]);
                    const double span = fabs(
                        _cf_oracle_fwd(kind[k], t, hi[k]) - _cf_oracle_fwd(kind[k], t, lo[k]));
                    const double err = fabs(sg - se) / span;
                    max_err = fmax(max_err, err);
                    AT(err < 2e-6);
                }
            }
    }
    log_info("q1 analytic oracle: max scaled-space error %.3g of the visible span", max_err);
    // An unbound attachment, an empty viewport and a non-finite pixel have no inverse.
    DvzPanelAttach twin = *attach;
    twin.domain_x = 1;
    double out[2] = {0};
    AT(!_scene_panel_attach_viewport_to_data(panel, &twin, rect, (const double[2]){50, 50}, out));
    AT(!_scene_panel_attach_viewport_to_data(
        panel, attach, (const double[4]){40, 12, 0, 158}, (const double[2]){50, 50}, out));
    AT(!_scene_panel_attach_viewport_to_data(
        panel, attach, rect, (const double[2]){NAN, 50}, out));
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


/* Q1 on an unpadded PLOT viewport, whose plot rectangle lies on the pixel grid: the inverse of the
 * query pixel equals dvz_panel_position_to_data up to float64 rounding (both evaluate the same
 * float32-stored affine model and navigation extent). */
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
    // and Q1 reports the inverse of the query pixel.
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


/* Q1 on a shared point visual: log-panel hits keep the source item ids and report the pixel
 * inverse; the masked item is drawn on the linear panel only; an empty pixel misses; a FIXED
 * pixel-space marker is not a query candidate (miss); a VIEW marker is hit without a DATA
 * position. */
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
    // A FIXED pixel-space marker in the top-left corner of the log panel: FIXED attachments are
    // never query candidates, so a query on it misses.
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
    // A VIEW-space marker (navigated, not DATA) near the bottom-right of the log panel.
    DvzVisual* view_marker = dvz_point(g.scene, 0);
    vec3 vpos[1] = {{0.8f, -0.8f, 0}};
    DvzColor vcol[1] = {{0, 0, 255, 255}};
    AT(dvz_visual_set_data(view_marker, "position", vpos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(view_marker, "color", vcol, 1) == DVZ_OK);
    AT(dvz_visual_set_data(view_marker, "size", ssize, 1) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(view_marker, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    DvzVisualAttachDesc vw = dvz_visual_attach_desc();
    vw.coord_space = DVZ_VISUAL_COORD_VIEW;
    AT(dvz_panel_add_visual(g.lg, view_marker, &vw) == DVZ_OK);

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
    // The FIXED marker is drawn but is not a query candidate: a miss, no DATA position.
    const uint8_t* yellow = &g.rgba[4 * ((size_t)12 * g.fw + 172)];
    AT(yellow[0] > 200 && yellow[1] > 200 && yellow[2] < 60);
    AT(dvz_panel_query_px(
           g.lg, 12.0, 12.0,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 9050,
               .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
    AT(dvz_view_render_once(g.view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_scene_poll_query(g.scene, &r) && r.request_id == 9050);
    AT(!r.hit && !r.has_data_position);
    // The VIEW marker is hit at its ink, with its own id, and carries no DATA position.
    double c[2] = {0};
    AT(_cf_centroid(&g, 2, 160, 0, 320, 160, c) > 20);
    AT(dvz_panel_query_px(
           g.lg, c[0] - 160.0, c[1],
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 9051,
               .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
    AT(dvz_view_render_once(g.view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_scene_poll_query(g.scene, &r) && r.request_id == 9051);
    AT(r.hit && r.status == DVZ_QUERY_STATUS_HIT);
    AT(r.visual_id == _scene_visual_public_id(g.scene, view_marker) && r.item_id == 0);
    AT(!r.has_data_position);
    _cf_gpu_free(&g);
    return 0;
}


/* Query at a panel-local logical pixel and wait for the result. */
static int _cf_query_px(CfGpu* g, DvzPanel* panel, double x, double y, DvzQueryResult* out)
{
    static uint64_t request_id = 9300;
    request_id++;
    AT(dvz_panel_query_px(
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


/* One drawn DATA point checked end to end: the ink lies where the analytic oracle puts the
 * source point; a query at the ink returns the source visual and item; Q1 is the oracle inverse
 * of the query pixel and lies within the point's pixel footprint of the source point. Returns 1
 * when checked, 0 when the oracle puts the point outside the viewport, -1 on failure. */
static int _cf_padded_item(
    CfGpu* g, DvzPanel* panel, double panel_x, const double rect[4], const int kind[2],
    double t, const double lo[2], const double hi[2], const double src[2], uint32_t channel,
    const DvzVisual* visual, uint32_t item_id, double* max_q1_err)
{
    double pred[2] = {0};
    _cf_oracle_data_to_pixel(rect, kind, t, lo, hi, src, pred);
    const double margin = 8.0;
    if (pred[0] < rect[0] + margin || pred[0] > rect[0] + rect[2] - margin ||
        pred[1] < rect[1] + margin || pred[1] > rect[1] + rect[3] - margin)
        return 0;
    const double d = (double)g->device;
    const int32_t r = (int32_t)(9.0 * d);
    double c[2] = {0};
    const uint32_t lit = _cf_centroid(
        g, channel, (int32_t)(pred[0] * d) - r, (int32_t)(pred[1] * d) - r,
        (int32_t)(pred[0] * d) + r + 1, (int32_t)(pred[1] * d) + r + 1, c);
    if (lit == 0 || fabs(c[0] - pred[0] * d) > 1.0 * d || fabs(c[1] - pred[1] * d) > 1.0 * d)
        log_error(
            "padded item %u: %u lit, ink (%.2f, %.2f), oracle (%.2f, %.2f) device px", item_id,
            lit, c[0], c[1], pred[0] * d, pred[1] * d);
    AT(lit > 0);
    AT(fabs(c[0] - pred[0] * d) <= 1.0 * d && fabs(c[1] - pred[1] * d) <= 1.0 * d);

    // Query at the drawn ink, in panel-local logical pixels.
    const double ink[2] = {c[0] / d, c[1] / d};
    DvzQueryResult res = {0};
    AT(_cf_query_px(g, panel, ink[0] - panel_x, ink[1], &res) == 0);
    if (!res.hit || res.item_id != item_id || !res.has_data_position)
        log_error(
            "padded item %u: query at ink (%.2f, %.2f) hit %d item %" PRIu64 " flag %d", item_id,
            ink[0], ink[1], res.hit, res.item_id, res.has_data_position);
    AT(res.hit && res.status == DVZ_QUERY_STATUS_HIT);
    AT(res.visual_id == _scene_visual_public_id(g->scene, visual) && res.item_id == item_id);
    AT(res.has_data_position && res.data_position[2] == 0.0);
    double expected[2] = {0};
    _cf_oracle_pixel_to_data(rect, kind, t, lo, hi, ink, expected);
    const double err = _cf_oracle_scaled_err(kind, t, lo, hi, res.data_position, expected);
    *max_q1_err = fmax(*max_q1_err, err);
    if (err > 1e-5)
        log_error(
            "padded item %u: Q1 (%.6g, %.6g), oracle (%.6g, %.6g), source (%.6g, %.6g)", item_id,
            res.data_position[0], res.data_position[1], expected[0], expected[1], src[0], src[1]);
    AT(err <= 1e-5);
    // The ink centroid is within one device pixel of the source point.
    AT(_cf_oracle_scaled_err(kind, t, lo, hi, res.data_position, src) * fmin(rect[2], rect[3]) <=
       1.5);
    return 1;
}


/* Render, query and Q1 agree on padded panels (N1, N2). Two panels with asymmetric padding: log-log
 * on the left, symlog X / log Y on the right. A shared red point visual uses the default PLOT
 * viewport on both. Green points on the log panel use the PANEL viewport. A blue VIEW marker is
 * non-DATA. At DPR 1 and 2, before and after a zoom and pan of the log panel, the analytic oracle
 * (padding, visible domain, scale formulas) predicts the ink, the query at the ink returns the
 * source item, and Q1 is the oracle inverse. Queries in the padding miss. */
static int _cf_padded_run(TstContext* suite, float device)
{
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    const DvzPanelReserve pad = {
        .left_px = 34.0f, .right_px = 9.0f, .top_px = 11.0f, .bottom_px = 23.0f};
    AT(dvz_panel_set_padding(g.lin, &pad) == DVZ_OK);
    AT(dvz_panel_set_padding(g.lg, &pad) == DVZ_OK);
    DvzPanel* lg = g.lin; /* left: log-log */
    DvzPanel* sm = g.lg;  /* right: symlog X, log Y */
    const double t = 1.0;
    AT(_cf_loglog(lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    DvzAxisScaleDesc sym = _cf_symlog(t);
    DvzAxisScaleDesc lgd = _cf_log(DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(sm, DVZ_DIM_X, &sym) == DVZ_OK);
    AT(dvz_panel_set_scale(sm, DVZ_DIM_Y, &lgd) == DVZ_OK);
    AT(dvz_panel_set_domain(sm, DVZ_DIM_X, -50.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(sm, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);

    const double rx[4] = {3.0, 30.0, 300.0, -6.0}, ry[4] = {3.0, 30.0, 300.0, 40.0};
    DvzVisual* red = _cf_points_rgb(g.scene, rx, ry, 4, dvz_color_rgba(255, 0, 0, 255), 12.0f);
    const double gx[2] = {10.0, 100.0}, gy[2] = {10.0, 100.0};
    DvzVisual* green =
        _cf_points_rgb(g.scene, gx, gy, 2, dvz_color_rgba(0, 255, 0, 255), 12.0f);
    AT(red != NULL && green != NULL);
    AT(dvz_visual_set_query_capabilities(red, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(green, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(lg, red, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(sm, red, NULL) == DVZ_OK);
    DvzVisualAttachDesc whole = dvz_visual_attach_desc();
    whole.viewport_rect = DVZ_VISUAL_VIEWPORT_PANEL;
    AT(dvz_panel_add_visual(lg, green, &whole) == DVZ_OK);
    DvzVisual* blue = dvz_point(g.scene, 0);
    AT(dvz_visual_set_data(blue, "position", (vec3[1]){{0.6f, 0.6f, 0}}, 1) == DVZ_OK);
    AT(dvz_visual_set_data(blue, "color", (DvzColor[1]){{0, 0, 255, 255}}, 1) == DVZ_OK);
    AT(dvz_visual_set_data(blue, "size", (float[1]){12.0f}, 1) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(blue, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    DvzVisualAttachDesc vw = dvz_visual_attach_desc();
    vw.coord_space = DVZ_VISUAL_COORD_VIEW;
    AT(dvz_panel_add_visual(sm, blue, &vw) == DVZ_OK);

    int ready = _cf_gpu_app(suite, &g, device, 1.0f);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    // Oracle rectangles from the figure layout and the padding only.
    const double plot_lg[4] = {0.0 + 34.0, 11.0, 160.0 - 43.0, 160.0 - 34.0};
    const double plot_sm[4] = {160.0 + 34.0, 11.0, 160.0 - 43.0, 160.0 - 34.0};
    const double whole_lg[4] = {0.0, 0.0, 160.0, 160.0};
    const int kind_lg[2] = {1, 1}, kind_sm[2] = {2, 1};
    double max_q1_err = 0.0;
    for (uint32_t nav = 0; nav < 2; nav++)
    {
        if (nav == 1)
        {
            DvzController* controller = dvz_panzoom(g.scene, NULL);
            AT(controller != NULL);
            AT(dvz_panel_bind_controller(lg, controller, DVZ_DIM_MASK_XY) == 0);
            DvzPanzoom* pz = dvz_controller_panzoom(controller);
            AT(pz != NULL);
            dvz_panzoom_zoom(pz, (vec2){1.4f, 1.25f});
            dvz_panzoom_pan(pz, (vec2){0.12f, -0.08f});
        }
        char name[64] = {0};
        snprintf(name, sizeof(name), "coord_padded_dpr%.0f_nav%u.png", device, nav);
        AT(_cf_gpu_frame(&g, name) == 0);
        double lo_lg[2], hi_lg[2], lo_sm[2], hi_sm[2];
        for (uint32_t k = 0; k < 2; k++)
        {
            AT(dvz_panel_visible_domain(lg, (DvzDim)k, &lo_lg[k], &hi_lg[k]));
            AT(dvz_panel_visible_domain(sm, (DvzDim)k, &lo_sm[k], &hi_sm[k]));
        }
        if (nav == 0)
        {
            // Without navigation the visible domain is the set domain.
            AT(fabs(lo_lg[0] - 1.0) < 1e-9 && fabs(hi_lg[0] - 1000.0) < 1e-6);
            AT(fabs(lo_sm[0] + 50.0) < 1e-9 && fabs(hi_sm[0] - 1000.0) < 1e-6);
        }
        else
        {
            AT(fabs(log10(hi_lg[0] / lo_lg[0]) - 3.0) > 0.3);
        }
        uint32_t checked = 0;
        for (uint32_t i = 0; i < 4; i++)
        {
            const double src[2] = {rx[i], ry[i]};
            // Item 3 has x <= 0: masked on the log panel, drawn on the symlog panel.
            if (i < 3)
            {
                int rc = _cf_padded_item(
                    &g, lg, 0.0, plot_lg, kind_lg, t, lo_lg, hi_lg, src, 0, red, i, &max_q1_err);
                AT(rc >= 0);
                checked += (uint32_t)rc;
            }
            int rc = _cf_padded_item(
                &g, sm, 160.0, plot_sm, kind_sm, t, lo_sm, hi_sm, src, 0, red, i, &max_q1_err);
            AT(rc >= 0);
            checked += (uint32_t)rc;
        }
        // N1: PANEL-viewport DATA points invert through the whole panel rectangle.
        for (uint32_t i = 0; i < 2; i++)
        {
            const double src[2] = {gx[i], gy[i]};
            int rc = _cf_padded_item(
                &g, lg, 0.0, whole_lg, kind_lg, t, lo_lg, hi_lg, src, 1, green, i, &max_q1_err);
            AT(rc >= 0);
            checked += (uint32_t)rc;
        }
        log_info(
            "padded dpr %.0f nav %u: %u items checked, max Q1 oracle error %.3g of span", device,
            nav, checked, max_q1_err);
        AT(checked >= (nav == 0 ? 9u : 5u));
        // Queries in the padding miss on both panels.
        DvzQueryResult r = {0};
        AT(_cf_query_px(&g, lg, 12.0, 80.0, &r) == 0);
        AT(!r.hit && !r.has_data_position);
        AT(_cf_query_px(&g, sm, 80.0, 150.0, &r) == 0);
        AT(!r.hit && !r.has_data_position);
        // The VIEW marker is hit at its ink and carries no DATA position.
        double c[2] = {0};
        const double d = (double)g.device;
        AT(_cf_centroid(&g, 2, (int32_t)(160 * d), 0, (int32_t)g.fw, (int32_t)g.fh, c) > 10);
        AT(_cf_query_px(&g, sm, c[0] / d - 160.0, c[1] / d, &r) == 0);
        AT(r.hit && r.visual_id == _scene_visual_public_id(g.scene, blue));
        AT(!r.has_data_position);
    }
    // Source rows are unchanged by derived variants and queries.
    const float* src = (const float*)red->attrs[_attr_index(red, "position")].data;
    AT(src[0] == 3.0f && src[9] == -6.0f && src[10] == 40.0f);
    _cf_gpu_free(&g);
    return 0;
}


/* One visual attached four times to one padded log-log panel (A-3: one binding, several
 * placements): DATA in the PLOT viewport, DATA in the PANEL viewport, VIEW, and DATA FIXED. Each
 * rendered placement is predicted by the analytic oracle. A query at each APPLY placement hits
 * that placement, and Q1 inverts through the attachment that was hit: DATA placements give the
 * oracle inverse of their own viewport, the VIEW placement gives no DATA position. After a zoom
 * and pan the FIXED placement keeps its pixels and is not queryable. DPR 2. */
static int test_coord_gpu_multi_attach(TstContext* suite, const TstCase* item)
{
    (void)item;
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    DvzPanel* lg = g.lin;
    const DvzPanelReserve pad = {
        .left_px = 30.0f, .right_px = 8.0f, .top_px = 10.0f, .bottom_px = 24.0f};
    AT(dvz_panel_set_padding(lg, &pad) == DVZ_OK);
    AT(_cf_loglog(lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    AT(dvz_panel_set_domain(lg, DVZ_DIM_X, 0.01, 1.0) == DVZ_OK);
    AT(dvz_panel_set_domain(lg, DVZ_DIM_Y, 0.01, 1.0) == DVZ_OK);

    // Positions valid both as DATA on [0.01, 1] and as VIEW NDC; with the navigation below every
    // pair of placements is at least 20 px apart (Chebyshev), before and after navigation.
    const double px[2] = {0.03, 0.03}, py[2] = {0.015, 0.5};
    DvzVisual* v = _cf_points_rgb(g.scene, px, py, 2, dvz_color_rgba(255, 0, 0, 255), 8.0f);
    AT(v != NULL);
    AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    DvzVisualAttachDesc plot = dvz_visual_attach_desc();
    DvzVisualAttachDesc whole = plot;
    whole.viewport_rect = DVZ_VISUAL_VIEWPORT_PANEL;
    whole.clip_rect = DVZ_VISUAL_CLIP_PANEL;
    DvzVisualAttachDesc view = plot;
    view.coord_space = DVZ_VISUAL_COORD_VIEW;
    DvzVisualAttachDesc fixed = plot;
    fixed.controller_mode = DVZ_CONTROLLER_FIXED;
    AT(dvz_panel_add_visual(lg, v, &plot) == DVZ_OK);
    AT(dvz_panel_add_visual(lg, v, &whole) == DVZ_OK);
    AT(dvz_panel_add_visual(lg, v, &view) == DVZ_OK);
    AT(dvz_panel_add_visual(lg, v, &fixed) == DVZ_OK);
    uint32_t placements = 0;
    for (uint32_t i = 0; i < lg->visual_count; i++)
        placements += lg->visuals[i].visual == v ? 1u : 0u;
    AT(placements == 4);

    int ready = _cf_gpu_app(suite, &g, 2.0f, 1.0f);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    const double d = (double)g.device;
    const double plot_rect[4] = {30.0, 10.0, 160.0 - 38.0, 160.0 - 34.0};
    const double whole_rect[4] = {0.0, 0.0, 160.0, 160.0};
    const int kind[2] = {1, 1};
    const double lo0[2] = {0.01, 0.01}, hi0[2] = {1.0, 1.0};
    const uint64_t vid = _scene_visual_public_id(g.scene, v);
    double max_q1_err = 0.0;
    for (uint32_t nav = 0; nav < 2; nav++)
    {
        if (nav == 1)
        {
            DvzController* controller = dvz_panzoom(g.scene, NULL);
            AT(controller != NULL);
            AT(dvz_panel_bind_controller(lg, controller, DVZ_DIM_MASK_XY) == 0);
            DvzPanzoom* pz = dvz_controller_panzoom(controller);
            AT(pz != NULL);
            dvz_panzoom_zoom(pz, (vec2){1.2f, 0.7f});
            dvz_panzoom_pan(pz, (vec2){-0.2f, -0.3f});
        }
        char name[64] = {0};
        snprintf(name, sizeof(name), "coord_multi_attach_nav%u.png", nav);
        AT(_cf_gpu_frame(&g, name) == 0);
        double lo[2], hi[2];
        for (uint32_t k = 0; k < 2; k++)
            AT(dvz_panel_visible_domain(lg, (DvzDim)k, &lo[k], &hi[k]));

        // Both DATA placements: ink at the oracle, query hits that placement, Q1 through it.
        uint32_t checked = 0;
        for (uint32_t i = 0; i < 2; i++)
        {
            const double src[2] = {px[i], py[i]};
            int rc = _cf_padded_item(
                &g, lg, 0.0, plot_rect, kind, 1.0, lo, hi, src, 0, v, i, &max_q1_err);
            AT(rc >= 0);
            checked += (uint32_t)rc;
            rc = _cf_padded_item(
                &g, lg, 0.0, whole_rect, kind, 1.0, lo, hi, src, 0, v, i, &max_q1_err);
            AT(rc >= 0);
            checked += (uint32_t)rc;
        }
        log_info("multi-attach nav %u: %u DATA placements checked, max Q1 error %.3g", nav,
                 checked, max_q1_err);
        AT(checked == 4);

        if (nav == 0)
        {
            // The VIEW placement: NDC on the plot rectangle; hit, but never a DATA position.
            for (uint32_t i = 0; i < 2; i++)
            {
                const double pred[2] = {
                    plot_rect[0] + 0.5 * (px[i] + 1.0) * plot_rect[2],
                    plot_rect[1] + 0.5 * (1.0 - py[i]) * plot_rect[3]};
                const int32_t r = (int32_t)(7.0 * d);
                double c[2] = {0};
                AT(_cf_centroid(
                       &g, 0, (int32_t)(pred[0] * d) - r, (int32_t)(pred[1] * d) - r,
                       (int32_t)(pred[0] * d) + r + 1, (int32_t)(pred[1] * d) + r + 1, c) > 0);
                AT(fabs(c[0] - pred[0] * d) <= d && fabs(c[1] - pred[1] * d) <= d);
                DvzQueryResult res = {0};
                AT(_cf_query_px(&g, lg, c[0] / d, c[1] / d, &res) == 0);
                AT(res.hit && res.status == DVZ_QUERY_STATUS_HIT);
                AT(res.visual_id == vid && res.item_id == i);
                AT(!res.has_data_position);
            }
        }
        else
        {
            // The FIXED placement keeps the un-navigated pixels and is excluded from queries.
            for (uint32_t i = 0; i < 2; i++)
            {
                const double src[2] = {px[i], py[i]};
                double pred[2] = {0};
                _cf_oracle_data_to_pixel(plot_rect, kind, 1.0, lo0, hi0, src, pred);
                // No navigated DATA placement of either item lies on it.
                for (uint32_t j = 0; j < 2; j++)
                {
                    const double other[2] = {px[j], py[j]};
                    double a[2] = {0}, b[2] = {0};
                    _cf_oracle_data_to_pixel(plot_rect, kind, 1.0, lo, hi, other, a);
                    _cf_oracle_data_to_pixel(whole_rect, kind, 1.0, lo, hi, other, b);
                    AT(hypot(a[0] - pred[0], a[1] - pred[1]) > 16.0);
                    AT(hypot(b[0] - pred[0], b[1] - pred[1]) > 16.0);
                }
                const int32_t r = (int32_t)(6.0 * d);
                double c[2] = {0};
                AT(_cf_centroid(
                       &g, 0, (int32_t)(pred[0] * d) - r, (int32_t)(pred[1] * d) - r,
                       (int32_t)(pred[0] * d) + r + 1, (int32_t)(pred[1] * d) + r + 1, c) > 0);
                AT(fabs(c[0] - pred[0] * d) <= d && fabs(c[1] - pred[1] * d) <= d);
                DvzQueryResult res = {0};
                AT(_cf_query_px(&g, lg, c[0] / d, c[1] / d, &res) == 0);
                if (res.hit || res.has_data_position)
                    log_error(
                        "FIXED item %u at (%.2f, %.2f): hit %d item %" PRIu64 " flag %d", i,
                        c[0] / d, c[1] / d, res.hit, res.item_id, res.has_data_position);
                AT(!res.hit && !res.has_data_position);
            }
        }
    }
    _cf_gpu_free(&g);
    return 0;
}


/* Query at the oracle centre of a DATA rectangle on panel `lg` (left half, unpadded). */
static int _cf_mesh_query(
    CfGpu* g, DvzPanel* lg, const int kind[2], const double lo[2], const double hi[2],
    const double rect_lo[2], const double rect_hi[2], DvzQueryResult* out)
{
    const double whole[4] = {0.0, 0.0, 160.0, 160.0};
    double a[2] = {0}, b[2] = {0};
    _cf_oracle_data_to_pixel(whole, kind, 1.0, lo, hi, rect_lo, a);
    _cf_oracle_data_to_pixel(whole, kind, 1.0, lo, hi, rect_hi, b);
    AT(_cf_query_px(g, lg, 0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1]), out) == 0);
    return 0;
}


/* The retained single-visual mesh query cache never serves scaled rows: toggling a panel between
 * log and linear scales, with unchanged positions, moves the queryable mesh with its render. */
static int test_coord_gpu_mesh_rescale(TstContext* suite, const TstCase* item)
{
    (void)item;
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    DvzPanel* lg = g.lin;
    AT(_cf_loglog(lg, DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    AT(dvz_panel_set_domain(lg, DVZ_DIM_X, 1.0, 100.0) == DVZ_OK);
    AT(dvz_panel_set_domain(lg, DVZ_DIM_Y, 1.0, 100.0) == DVZ_OK);
    DvzVisual* mesh = dvz_mesh(g.scene, 0);
    DvzGeometry* geometry = dvz_geometry(4, 6);
    AT(mesh != NULL && geometry != NULL);
    const double corner[4][2] = {{20, 20}, {40, 20}, {20, 40}, {40, 40}};
    const DvzIndex index[6] = {0, 1, 2, 2, 1, 3};
    for (uint32_t i = 0; i < 4; i++)
    {
        geometry->positions[i][0] = corner[i][0];
        geometry->positions[i][1] = corner[i][1];
        geometry->positions[i][2] = 0.0;
        geometry->colors[i] = dvz_color_rgba(255, 0, 0, 255);
    }
    for (uint32_t i = 0; i < 6; i++)
        geometry->indices[i] = index[i];
    AT(dvz_mesh_set_geometry(mesh, geometry) == DVZ_OK);
    dvz_geometry_destroy(geometry);
    AT(dvz_visual_set_query_capabilities(mesh, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(lg, mesh, NULL) == DVZ_OK);
    int ready = _cf_gpu_app(suite, &g, 1.0f, 1.0f);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    const uint64_t vid = _scene_visual_public_id(g.scene, mesh);
    const double lo[2] = {1.0, 1.0}, hi[2] = {100.0, 100.0};
    const double rlo[2] = {20.0, 20.0}, rhi[2] = {40.0, 40.0};
    const int log_kind[2] = {1, 1}, lin_kind[2] = {0, 0};
    const DvzAxisScaleDesc lgs = _cf_log(DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    DvzAxisScaleDesc lin = dvz_axis_scale_desc();
    lin.kind = DVZ_AXIS_SCALE_LINEAR;
    for (uint32_t step = 0; step < 3; step++)
    {
        const bool is_log = step != 1;
        if (step > 0)
            for (uint32_t k = 0; k < 2; k++)
                AT(dvz_panel_set_scale(lg, (DvzDim)k, is_log ? &lgs : &lin) == DVZ_OK);
        AT(_cf_gpu_frame(&g, NULL) == 0);
        DvzQueryResult here = {0}, there = {0};
        AT(_cf_mesh_query(&g, lg, is_log ? log_kind : lin_kind, lo, hi, rlo, rhi, &here) == 0);
        AT(_cf_mesh_query(&g, lg, is_log ? lin_kind : log_kind, lo, hi, rlo, rhi, &there) == 0);
        if (!here.hit || there.hit)
            log_error("mesh rescale step %u: hit at drawn place %d, at other place %d", step,
                      here.hit, there.hit);
        AT(here.hit && here.visual_id == vid);
        AT(!there.hit);
    }
    _cf_gpu_free(&g);
    return 0;
}


static int test_coord_gpu_padded(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_cf_padded_run(suite, 1.0f) == 0);
    AT(_cf_padded_run(suite, 2.0f) == 0);
    return 0;
}


/* Queue many pixel queries, render until all are answered, and return them in request order. */
static int _cf_query_px_batch(
    CfGpu* g, DvzPanel* panel, const double (*px)[2], uint32_t n, DvzQueryResult* out)
{
    static uint64_t base = 20000;
    // Stay within the pending-request queue: chunk large batches.
    const uint32_t chunk = DVZ_SCENE_MAX_PENDING_REQUESTS / 2;
    if (n > chunk)
    {
        for (uint32_t i = 0; i < n; i += chunk)
            AT(_cf_query_px_batch(g, panel, px + i, n - i < chunk ? n - i : chunk, out + i) == 0);
        return 0;
    }
    for (uint32_t i = 0; i < n; i++)
        AT(dvz_panel_query_px(
               panel, px[i][0], px[i][1],
               &(DvzQueryRequest){
                   DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = base + i,
                   .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
    uint32_t got = 0;
    for (uint32_t frame = 0; frame < n + 4 && got < n; frame++)
    {
        AT(dvz_view_render_once(g->view) == DVZ_CANVAS_FRAME_READY);
        DvzQueryResult r = {0};
        while (dvz_scene_poll_query(g->scene, &r))
        {
            AT(r.request_id >= base && r.request_id < base + n);
            out[r.request_id - base] = r;
            got++;
        }
    }
    AT(got == n);
    base += n;
    return 0;
}


/* Port of the padded world-points regression of main 02e174eca ("Map world queries through each
 * attachment viewport and clip rect"), whose paint-query harness this base lacks. Same sub-panel,
 * points, colours, sizes, padding and zoomed window: data-space points on a linear panel, with
 * and without padding, full and zoomed (two points clipped at the plot edge). Every sampled pixel
 * showing a point colour must hit that point; background pixels, the padding and the clipped
 * parts must miss. */
static int test_coord_gpu_padded_sweep(TstContext* suite, const TstCase* item)
{
    (void)item;
    const DvzPanelDesc sub = {0.12f, 0.08f, 0.76f, 0.80f};
    const DvzColor colors[4] = {
        {230, 40, 40, 255}, {40, 230, 40, 255}, {40, 40, 230, 255}, {230, 230, 40, 255}};
    const vec3 positions[4] = {
        {2.55f, 3.6f, 0.0f}, {5.0f, 5.5f, 0.0f}, {7.45f, 8.4f, 0.0f}, {3.5f, 7.0f, 0.0f}};
    const float sizes[4] = {16.0f, 14.0f, 16.0f, 12.0f};
    const DvzPanelReserve reserve = {
        .left_px = 22.0f, .right_px = 7.0f, .bottom_px = 17.0f, .top_px = 5.0f};
    for (uint32_t padded = 0; padded < 2; padded++)
    {
        CfGpu g = {0};
        g.scene = dvz_scene();
        g.figure = dvz_figure(g.scene, CF_W, CF_H, 0);
        DvzPanel* panel = dvz_panel(g.figure, &sub);
        AT(panel != NULL);
        if (padded)
            AT(dvz_panel_set_padding(panel, &reserve) == DVZ_OK);
        AT(dvz_panel_set_background_color(panel, (DvzColor){12, 14, 16, 255}) == DVZ_OK);
        DvzVisual* point = dvz_point(g.scene, 0);
        AT(dvz_visual_set_data(point, "position", positions, 4) == DVZ_OK);
        AT(dvz_visual_set_data(point, "color", colors, 4) == DVZ_OK);
        AT(dvz_visual_set_data(point, "diameter_px", sizes, 4) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, point, NULL) == DVZ_OK);
        int ready = _cf_gpu_app(suite, &g, 1.0f, 1.0f);
        if (ready <= 0)
        {
            _cf_gpu_free(&g);
            return ready < 0 ? -1 : 0;
        }
        const uint64_t vid = _scene_visual_public_id(g.scene, point);
        for (uint32_t view = 0; view < 2; view++)
        {
            AT(dvz_panel_set_domain(panel, DVZ_DIM_X, view == 0 ? 0.0 : 2.5, view == 0 ? 10.0 : 7.5) ==
               DVZ_OK);
            AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, view == 0 ? 0.0 : 3.0, view == 0 ? 10.0 : 9.0) ==
               DVZ_OK);
            AT(_cf_gpu_frame(&g, NULL) == 0);
            const uint32_t px0 = (uint32_t)(sub.x * CF_W + 0.5f), py0 = (uint32_t)(sub.y * CF_H + 0.5f);
            const uint32_t pw = (uint32_t)(sub.width * CF_W + 0.5f);
            const uint32_t ph = (uint32_t)(sub.height * CF_H + 0.5f);
            const uint8_t* bg = &g.rgba[4 * ((size_t)(py0 + 1) * g.fw + (px0 + 1))];
            enum { CAP = 4096 };
            static double req[CAP][2];
            static int role[CAP];
            static DvzQueryResult res[CAP];
            uint32_t n = 0;
            for (uint32_t y = py0 + 1; y + 1 < py0 + ph; y += 3)
                for (uint32_t x = px0 + 1; x + 1 < px0 + pw; x += 3)
                {
                    AT(n < CAP);
                    const uint8_t* c = &g.rgba[4 * ((size_t)y * g.fw + x)];
                    int k = -2;
                    for (uint32_t q = 0; q < 4; q++)
                        if (abs((int)c[0] - colors[q].r) <= 2 && abs((int)c[1] - colors[q].g) <= 2 &&
                            abs((int)c[2] - colors[q].b) <= 2)
                            k = (int)q;
                    const bool is_bg = c[0] == bg[0] && c[1] == bg[1] && c[2] == bg[2];
                    if (k == -2 && !is_bg)
                        continue; // anti-aliased edge
                    req[n][0] = (double)x + 0.5 - (double)sub.x * CF_W;
                    req[n][1] = (double)y + 0.5 - (double)sub.y * CF_H;
                    role[n] = k;
                    n++;
                }
            AT(_cf_query_px_batch(&g, panel, (const double(*)[2])req, n, res) == 0);
            uint32_t hits[4] = {0}, background = 0, background_hit = 0, wrong = 0;
            for (uint32_t i = 0; i < n; i++)
            {
                if (role[i] >= 0)
                {
                    if (res[i].hit && res[i].visual_id == vid && res[i].item_id == (uint64_t)role[i])
                        hits[role[i]]++;
                    else
                        wrong++;
                }
                else
                {
                    background++;
                    background_hit += res[i].hit ? 1u : 0u;
                }
            }
            log_info(
                "padded sweep (padded %u, view %u): %u samples, points=%u/%u/%u/%u wrong=%u bg=%u "
                "bg_hits=%u",
                padded, view, n, hits[0], hits[1], hits[2], hits[3], wrong, background,
                background_hit);
            for (uint32_t k = 0; k < 4; k++)
                AT(hits[k] > 0);
            AT(wrong == 0);
            AT(background > 0);
            AT(background_hit * 10 < hits[0] + hits[1] + hits[2] + hits[3]);
        }
        _cf_gpu_free(&g);
    }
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


/* Unclipped DATA text anchors follow data, navigation and the scale at DPR 2 (N4 render half).
 * Log-log on the left, symlog X / log Y on the right, both padded. Each panel has one blue "W"
 * inside the plot and one green "W" left of the plot. Before and after zooms and pans of both
 * panels, the ink keeps the same offset from the analytic oracle anchor (padding, visible domain,
 * scale formulas) as the first frame, on both scales and in the margin. */
static int test_coord_gpu_unclipped_nav(TstContext* suite, const TstCase* item)
{
    (void)item;
    CfGpu g = {0};
    AT(_cf_gpu_scene(&g) == 0);
    const DvzPanelReserve pad = {.left_px = 44.0f, .right_px = 6.0f, .top_px = 8.0f, .bottom_px = 18.0f};
    DvzPanel* panels[2] = {g.lin, g.lg};
    const double t = 1.0;
    AT(_cf_loglog(panels[0], DVZ_AXIS_SCALE_NONPOSITIVE_MASK) == 0);
    DvzAxisScaleDesc sym = _cf_symlog(t);
    DvzAxisScaleDesc lgd = _cf_log(DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(panels[1], DVZ_DIM_X, &sym) == DVZ_OK);
    AT(dvz_panel_set_scale(panels[1], DVZ_DIM_Y, &lgd) == DVZ_OK);
    AT(dvz_panel_set_domain(panels[1], DVZ_DIM_X, -20.0, 500.0) == DVZ_OK);
    AT(dvz_panel_set_domain(panels[1], DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    // Inside-plot anchors, and margin anchors left of the plot (x below the visible minimum).
    const double inside[2][2] = {{20.0, 30.0}, {4.0, 30.0}};
    const double outside[2][2] = {{0.6, 300.0}, {-40.0, 300.0}};
    for (uint32_t p = 0; p < 2; p++)
    {
        AT(dvz_panel_set_padding(panels[p], &pad) == DVZ_OK);
        DvzText* text = dvz_text(panels[p], 0);
        AT(text != NULL);
        DvzTextPlacement placement = dvz_text_placement();
        placement.mode = DVZ_TEXT_PLACEMENT_DATA;
        placement.flags = DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP;
        AT(dvz_text_set_placement(text, &placement) == DVZ_OK);
        DvzTextItem it[2] = {
            {DVZ_STRUCT_INIT_FIELDS(DvzTextItem)}, {DVZ_STRUCT_INIT_FIELDS(DvzTextItem)}};
        for (uint32_t i = 0; i < 2; i++)
        {
            const double* a = i == 0 ? inside[p] : outside[p];
            it[i].string = "W";
            it[i].position[0] = a[0];
            it[i].position[1] = a[1];
            it[i].size_px = 16.0f;
            it[i].color = i == 0 ? dvz_color_rgba(0, 0, 255, 255) : dvz_color_rgba(0, 255, 0, 255);
        }
        AT(dvz_text_set_items(text, it, 2) == DVZ_OK);
    }
    int ready = _cf_gpu_app(suite, &g, 2.0f, 1.0f);
    if (ready <= 0)
    {
        _cf_gpu_free(&g);
        return ready < 0 ? -1 : 0;
    }
    const double d = (double)g.device;
    const int kinds[2][2] = {{1, 1}, {2, 1}};
    DvzPanzoom* pz[2] = {NULL, NULL};
    double ref[2] = {NAN, NAN};
    uint32_t checked = 0, margin_checked = 0;
    for (uint32_t nav = 0; nav < 3; nav++)
    {
        if (nav == 1)
        {
            for (uint32_t p = 0; p < 2; p++)
            {
                DvzController* controller = dvz_panzoom(g.scene, NULL);
                AT(controller != NULL);
                AT(dvz_panel_bind_controller(panels[p], controller, DVZ_DIM_MASK_XY) == 0);
                pz[p] = dvz_controller_panzoom(controller);
                AT(pz[p] != NULL);
                dvz_panzoom_zoom(pz[p], (vec2){1.3f, 1.2f});
            }
        }
        else if (nav == 2)
        {
            for (uint32_t p = 0; p < 2; p++)
                dvz_panzoom_pan(pz[p], (vec2){-0.15f, 0.1f});
        }
        AT(_cf_gpu_frame(&g, nav == 2 ? "coord_unclipped_nav.png" : NULL) == 0);
        for (uint32_t p = 0; p < 2; p++)
        {
            double lo[2], hi[2];
            for (uint32_t k = 0; k < 2; k++)
                AT(dvz_panel_visible_domain(panels[p], (DvzDim)k, &lo[k], &hi[k]));
            const double x0 = 160.0 * p;
            const double rect[4] = {x0 + 44.0, 8.0, 160.0 - 50.0, 160.0 - 26.0};
            for (uint32_t i = 0; i < 2; i++)
            {
                const double* src = i == 0 ? inside[p] : outside[p];
                double a[2] = {0};
                _cf_oracle_data_to_pixel(rect, kinds[p], t, lo, hi, src, a);
                // Keep anchors whose glyph stays inside the panel; margin ones must be left of
                // the plot.
                if (a[0] < x0 + 6.0 || a[0] > x0 + 150.0 || a[1] < 20.0 || a[1] > 150.0)
                    continue;
                if (i == 1 && a[0] >= rect[0])
                    continue;
                double c[2] = {0};
                const int32_t r = (int32_t)(20.0 * d);
                const uint32_t lit = _cf_centroid(
                    &g, i == 0 ? 2u : 1u, (int32_t)(a[0] * d) - r, (int32_t)(a[1] * d) - r,
                    (int32_t)(a[0] * d) + r, (int32_t)(a[1] * d) + r, c);
                const double off[2] = {c[0] / d - a[0], c[1] / d - a[1]};
                if (isnan(ref[0]))
                {
                    ref[0] = off[0];
                    ref[1] = off[1];
                }
                if (lit <= 5 || fabs(off[0] - ref[0]) > 1.0 || fabs(off[1] - ref[1]) > 1.0)
                    log_error(
                        "unclipped nav %u panel %u item %u: %u lit, offset (%.2f, %.2f), "
                        "reference (%.2f, %.2f) logical px",
                        nav, p, i, lit, off[0], off[1], ref[0], ref[1]);
                AT(lit > 5);
                AT(fabs(off[0] - ref[0]) <= 1.0 && fabs(off[1] - ref[1]) <= 1.0);
                checked++;
                margin_checked += i;
            }
        }
    }
    log_info("unclipped nav dpr 2: %u anchors checked, %u in the margin", checked, margin_checked);
    AT(checked >= 8 && margin_checked >= 2);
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
    const char* gpu_names[] = {
        "test_coord_gpu_anchor_families", "test_coord_gpu_q1", "test_coord_gpu_padded",
        "test_coord_gpu_padded_sweep", "test_coord_gpu_multi_attach",
        "test_coord_gpu_mesh_rescale",
        "test_coord_gpu_unclipped_text", "test_coord_gpu_unclipped_nav",
        "test_coord_gpu_unsupported"};
    TstFunction gpu_fns[] = {
        test_coord_gpu_anchor_families, test_coord_gpu_q1, test_coord_gpu_padded,
        test_coord_gpu_padded_sweep, test_coord_gpu_multi_attach,
        test_coord_gpu_mesh_rescale,
        test_coord_gpu_unclipped_text, test_coord_gpu_unclipped_nav, test_coord_gpu_unsupported};
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(gpu_fns); i++)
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
