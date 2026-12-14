/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

#include <float.h>
#include <math.h>

#include "_alloc.h"
#include "_compat.h"
#include "_overflow.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "mesh/internal.h"



/**
 * Check cyclic convexity and coplanarity in double precision after rebasing.
 *
 * @param p four positions in source order
 * @return whether the four corners form a supported ring
 */
static bool _surface_quad_valid(const vec3* p)
{
    double edge[4][3] = {0};
    double normal[3] = {0};
    double scale = 0.0;
    for (uint32_t i = 0; i < 4; i++)
    {
        for (uint32_t k = 0; k < 3; k++)
        {
            if (!isfinite(p[i][k]))
                return false;
            edge[i][k] = (double)p[(i + 1) % 4][k] - p[i][k];
            scale = fmax(scale, fabs(edge[i][k]));
        }
    }
    double length = 0.0;
    for (uint32_t i = 0; i < 4; i++)
    {
        double dot = 0.0;
        for (uint32_t k = 0; k < 3; k++)
        {
            uint32_t j = (i + 1) % 4, u = (k + 1) % 3, v = (k + 2) % 3;
            double n = edge[i][u] * edge[j][v] - edge[i][v] * edge[j][u];
            if (i == 0)
                normal[k] = n;
            dot += normal[k] * n;
        }
        if (dot <= 0.0)
            return false;
        if (i == 0)
            length = sqrt(dot);
    }
    double distance = 0.0;
    for (uint32_t k = 0; k < 3; k++)
        distance += normal[k] * edge[2][k];
    return fabs(distance) <= 8.0 * FLT_EPSILON * scale * length;
}



/**
 * Create a single opaque draw from filled quads and authored pixel-width rings.
 *
 * @param scene owning scene
 * @param positions four cyclic corners per quad
 * @param fills fill colors
 * @param edges stroke colors
 * @param widths stroke widths in framebuffer pixels
 * @param join corner join
 * @param miter_limit maximum miter length in half-widths
 * @param count quad count
 * @return the new mesh or NULL on invalid input or allocation failure
 */
DvzVisual* dvz_surface_quads(
    DvzScene* scene, const vec3* positions, const DvzColor* fills, const DvzColor* edges,
    const float* widths, DvzPathJoin join, float miter_limit, uint32_t count)
{
    uint64_t bytes = 0;
    if (!scene || !positions || !fills || !edges || !widths || !count || count > 65536 ||
        !(join == DVZ_PATH_JOIN_MITER || join == DVZ_PATH_JOIN_ROUND ||
          join == DVZ_PATH_JOIN_BEVEL) ||
        !isfinite(miter_limit) || miter_limit < 1 || miter_limit > 64 ||
        _dvz_mul_u64_overflows(count * 6, sizeof(DvzSurfaceQuadVertex), &bytes) ||
        bytes > SIZE_MAX || (scene->caps.max_buffer_size && bytes > scene->caps.max_buffer_size))
        return NULL;
    for (uint32_t i = 0; i < count; i++)
        if (fills[i].a != 255 || (widths[i] > 0 && edges[i].a != 255 && edges[i].a != 0) ||
            !isfinite(widths[i]) || widths[i] < 0 || widths[i] > 4096 ||
            !_surface_quad_valid(positions + 4 * i))
            return NULL;

    uint32_t n = count * 6;
    DvzVisual* mesh = NULL;
    DvzSurfaceQuadVertex* quads = dvz_calloc(n, sizeof(DvzSurfaceQuadVertex));
    vec3* vertices = dvz_calloc(n, sizeof(vec3));
    DvzColor* colors = dvz_calloc(n, sizeof(DvzColor));
    if (!quads || !vertices || !colors)
        goto cleanup;
    const uint32_t corners[] = {0, 1, 2, 0, 2, 3};
    for (uint32_t i = 0; i < n; i++)
    {
        uint32_t face = i / 6;
        const vec3* p = positions + 4 * face;
        dvz_memcpy(vertices[i], sizeof(vec3), p[corners[i % 6]], sizeof(vec3));
        colors[i] = fills[face];
        for (uint32_t k = 0; k < 4; k++)
            dvz_memcpy(quads[i].corners[k], sizeof(vec3), p[k], sizeof(vec3));
        quads[i].corners[0][3] = edges[face].a ? widths[face] / 2 : 0;
        quads[i].corners[1][3] = (float)join;
        quads[i].corners[2][3] = miter_limit;
        quads[i].edge = edges[face];
    }
    mesh = dvz_mesh(scene, 0);
    if (!mesh)
        goto cleanup;
    // Install explicit colors first so the mesh creates no separate default-color revision.
    if (dvz_visual_set_data(mesh, "color", colors, n) != DVZ_OK ||
        dvz_visual_set_data(mesh, "position", vertices, n) != DVZ_OK ||
        dvz_visual_set_depth_test(mesh, true) != DVZ_OK)
        goto fail;
    DvzVisualAttr* attr = _attr_get_or_create(mesh, "surface_quad", sizeof(DvzSurfaceQuadVertex));
    if (!attr)
        goto fail;
    attr->item_count = attr->dirty_item_count = n;
    attr->data = quads;
    _visual_bump_version(&attr->version);
    quads = NULL;
    goto cleanup;

fail:
    dvz_visual_destroy(mesh);
    mesh = NULL;
cleanup:
    dvz_free(quads);
    dvz_free(vertices);
    dvz_free(colors);
    return mesh;
}



/**
 * Reject mutations that would separate a ring from its source face.
 *
 * @param visual mesh under consideration
 * @return error reason or NULL for a supported mesh
 */
const char* _scene_mesh_profile_error(const DvzVisual* visual)
{
    int quad = _attr_index(visual, "surface_quad");
    if (quad < 0)
        return _scene_mesh_fragment_clip_error(visual);
    int position = _attr_index(visual, "position"), color = _attr_index(visual, "color");
    const DvzVisualFamilyState* state = _visual_family_state(visual);
    if (position < 0 || color < 0 || visual->attr_count != 3 ||
        visual->attrs[position].version != visual->attrs[quad].version ||
        visual->attrs[color].version != visual->attrs[quad].version ||
        visual->attrs[position].item_count != visual->attrs[quad].item_count ||
        visual->attrs[color].item_count != visual->attrs[quad].item_count ||
        visual->attrs[position].buffer || visual->attrs[color].buffer || state->buffer ||
        state->field || state->scale || state->texture.rgba || state->item_state_bank ||
        state->topology != DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
        visual->alpha_mode != DVZ_ALPHA_OPAQUE || !visual->depth_test_enabled ||
        visual->scene_occluder || visual->scene_occluded || visual->material.depth_cue_enabled)
        return "surface quads require immutable opaque unlit depth-tested faces";
    return NULL;
}
