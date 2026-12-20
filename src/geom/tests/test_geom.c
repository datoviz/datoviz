/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing geometry                                                                             */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "test_geom.h"
#include "_alloc.h"
#include "_assertions.h"
#include "datoviz/geom.h"
#include "testing.h"

#include <math.h>
#include <stdio.h>
#include <string.h>



/*************************************************************************************************/
/*  Geometry tests                                                                               */
/*************************************************************************************************/

int test_geometry_alloc(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometry* geometry = dvz_geometry(3, 3);
    AT(geometry != NULL);
    AT(geometry->vertex_count == 3);
    AT(geometry->index_count == 3);
    AT(geometry->positions != NULL);
    AT(geometry->normals != NULL);
    AT(geometry->colors != NULL);
    AT(geometry->texcoords != NULL);
    AT(geometry->indices != NULL);

    AT(dvz_geometry_reset(geometry) == DVZ_OK);
    AT(dvz_geometry_reset(NULL) == DVZ_ERROR);
    AT(geometry->vertex_count == 0);
    AT(geometry->positions == NULL);
    AT(geometry->indices == NULL);

    dvz_geometry_destroy(geometry);
    return 0;
}



int test_geometry_descriptor_abi(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    (void)tstitem;

    DvzGeometryCubeDesc cube = dvz_geometry_cube_desc();
    cube.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_geometry_cube(&cube) == NULL);

    DvzGeometryPlaneDesc plane = dvz_geometry_plane_desc();
    plane.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_geometry_plane(&plane) == NULL);

    DvzGeometrySphereDesc sphere = dvz_geometry_sphere_desc();
    sphere.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_geometry_sphere(&sphere) == NULL);

    DvzGeometrySurfaceGridDesc grid = dvz_geometry_surface_grid_desc();
    grid.rows = 2;
    grid.cols = 2;
    grid.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_geometry_surface_grid(&grid) == NULL);

    DvzGeometryDiscDesc disc = dvz_geometry_disc_desc();
    disc.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_geometry_disc(&disc) == NULL);

    DvzGeometryTorusDesc torus = dvz_geometry_torus_desc();
    torus.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_geometry_torus(&torus) == NULL);

    DvzGeometryObjDesc obj = dvz_geometry_obj_desc();
    obj.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_geometry_obj("missing.obj", &obj) == NULL);

    const dvec2 xy[3] = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
    DvzPolygonDesc polygon = dvz_polygon_desc();
    polygon.outer.xy = xy;
    polygon.outer.count = 3;
    polygon.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_triangulate_polygon(&polygon, NULL) == NULL);

    polygon = dvz_polygon_desc();
    polygon.outer.xy = xy;
    polygon.outer.count = 3;
    DvzTriangulationDesc triangulation = dvz_triangulation_desc();
    triangulation.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_triangulate_polygon(&polygon, &triangulation) == NULL);

    DvzBezierTessellationDesc bezier = dvz_bezier_tessellation_desc();
    bezier.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_tessellate_quadratic_bezier(
                   (dvec3){0.0, 0.0, 0.0}, (dvec3){1.0, 1.0, 0.0}, (dvec3){2.0, 0.0, 0.0},
                   &bezier) == NULL);

    return 0;
}



int test_geometry_cube(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometryCubeDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryCubeDesc), .center = {1.0, 2.0, 3.0}, .size = 2.0};
    desc.color = dvz_color_rgba(10, 20, 30, 255);

    DvzGeometry* cube = dvz_geometry_cube(&desc);
    AT(cube != NULL);
    AT(cube->type == DVZ_GEOMETRY_CUBE);
    AT(cube->vertex_count == 24);
    AT(cube->index_count == 36);

    DvzGeometryBounds bounds = dvz_geometry_bounds(cube);
    AC(bounds.xmin, 0.0, EPS);
    AC(bounds.xmax, 2.0, EPS);
    AC(bounds.ymin, 1.0, EPS);
    AC(bounds.ymax, 3.0, EPS);
    AC(bounds.zmin, 2.0, EPS);
    AC(bounds.zmax, 4.0, EPS);

    for (uint32_t i = 0; i < cube->index_count; i++)
        AT(cube->indices[i] < cube->vertex_count);
    AT(cube->colors[0].r == 10);
    AT(cube->colors[0].g == 20);
    AT(cube->colors[0].b == 30);
    AT(cube->colors[0].a == 255);

    // Each face is ordered +X, -X, +Y, -Y, +Z, -Z. Check both triangles independently.
    for (uint32_t face = 0; face < DVZ_GEOM_CUBE_FACE_COUNT; face++)
    {
        const uint32_t axis = face / 2;
        const double sign = face % 2 == 0 ? 1.0 : -1.0;
        for (uint32_t corner = 0; corner < 4; corner++)
        {
            const uint32_t vertex = 4 * face + corner;
            AC(cube->positions[vertex][axis], desc.center[axis] + sign * desc.size / 2, EPS);
            for (uint32_t k = 0; k < 3; k++)
                AC(cube->normals[vertex][k], k == axis ? sign : 0.0, EPS);
        }

        // Project onto the two cyclic axes to get the axial component of (b-a) x (c-a).
        const uint32_t u = (axis + 1) % 3;
        const uint32_t v = (axis + 2) % 3;
        for (uint32_t i = 6 * face; i < 6 * face + 6; i += 3)
        {
            for (uint32_t j = 0; j < 3; j++)
                AT(cube->indices[i + j] / 4 == face);
            const double* a = cube->positions[cube->indices[i]];
            const double* b = cube->positions[cube->indices[i + 1]];
            const double* c = cube->positions[cube->indices[i + 2]];
            const double cross = (b[u] - a[u]) * (c[v] - a[v]) - (b[v] - a[v]) * (c[u] - a[u]);
            AC(cross, sign * desc.size * desc.size, EPS);
        }
    }

    dvz_geometry_destroy(cube);

    DvzColor face_colors[DVZ_GEOM_CUBE_FACE_COUNT] = {
        {239, 83, 80, 255},  {66, 165, 245, 255}, {102, 187, 106, 255},
        {255, 202, 40, 255}, {171, 71, 188, 255}, {255, 112, 67, 255},
    };
    DvzGeometry* colored_cube = dvz_geometry_cube(&(DvzGeometryCubeDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryCubeDesc),
        .size = 1.0,
        .face_colors = face_colors,
        .face_color_count = DVZ_GEOM_CUBE_FACE_COUNT,
    });
    AT(colored_cube != NULL);
    for (uint32_t face = 0; face < DVZ_GEOM_CUBE_FACE_COUNT; face++)
    {
        for (uint32_t corner = 0; corner < 4; corner++)
        {
            const uint32_t vertex = 4 * face + corner;
            AT(colored_cube->colors[vertex].r == face_colors[face].r);
            AT(colored_cube->colors[vertex].g == face_colors[face].g);
            AT(colored_cube->colors[vertex].b == face_colors[face].b);
            AT(colored_cube->colors[vertex].a == face_colors[face].a);
        }
    }
    dvz_geometry_destroy(colored_cube);

    AT(dvz_geometry_cube(&(DvzGeometryCubeDesc){
           DVZ_STRUCT_INIT_FIELDS(DvzGeometryCubeDesc),
           .size = 1.0,
           .face_colors = face_colors,
           .face_color_count = DVZ_GEOM_CUBE_FACE_COUNT - 1,
       }) == NULL);

    return 0;
}



int test_geometry_plane(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometryPlaneDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryPlaneDesc), .center = {2.0, 3.0, 4.0}, .width = 4.0,
        .height = 2.0};
    DvzGeometry* plane = dvz_geometry_plane(&desc);
    AT(plane != NULL);
    AT(plane->type == DVZ_GEOMETRY_PLANE);
    AT(plane->vertex_count == 4);
    AT(plane->index_count == 6);

    DvzGeometryBounds bounds = dvz_geometry_bounds(plane);
    AC(bounds.xmin, 0.0, EPS);
    AC(bounds.xmax, 4.0, EPS);
    AC(bounds.ymin, 2.0, EPS);
    AC(bounds.ymax, 4.0, EPS);
    AC(bounds.zmin, 4.0, EPS);
    AC(bounds.zmax, 4.0, EPS);

    for (uint32_t i = 0; i < plane->vertex_count; i++)
    {
        AC(plane->normals[i][0], 0.0, EPS);
        AC(plane->normals[i][1], 0.0, EPS);
        AC(plane->normals[i][2], 1.0, EPS);
        AT(plane->colors[i].a == 255);
    }

    dvz_geometry_destroy(plane);
    return 0;
}



int test_geometry_surface_grid(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    double heights[9] = {
        0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0,
    };
    DvzColor colors[9] = {0};
    for (uint32_t i = 0; i < 9; i++)
    {
        colors[i] = dvz_color_rgba((uint8_t)i, 20, 30, 255);
    }

    DvzGeometrySurfaceGridDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometrySurfaceGridDesc),
        .rows = 3,
        .cols = 3,
        .heights = heights,
        .colors = colors,
    };
    DvzGeometry* grid = dvz_geometry_surface_grid(&desc);
    AT(grid != NULL);
    AT(grid->type == DVZ_GEOMETRY_SURFACE_GRID);
    AT(grid->flags & DVZ_GEOMETRY_INDEXING_SURFACE_GRID);
    AT(grid->grid_rows == 3);
    AT(grid->grid_cols == 3);
    AT(grid->vertex_count == 9);
    AT(grid->index_count == 24);

    AC(grid->positions[4][0], 1.0, EPS);
    AC(grid->positions[4][1], 1.0, EPS);
    AC(grid->positions[4][2], 1.0, EPS);
    AC(grid->texcoords[8][0], 1.0, EPS);
    AC(grid->texcoords[8][1], 1.0, EPS);
    AT(grid->colors[8].r == 8);
    AT(grid->colors[8].a == 255);

    AT(grid->indices[0] == 0);
    AT(grid->indices[1] == 1);
    AT(grid->indices[2] == 4);
    for (uint32_t i = 0; i < grid->index_count; i++)
        AT(grid->indices[i] < grid->vertex_count);

    DvzGeometrySurfaceGridDesc invalid = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometrySurfaceGridDesc), .rows = 1, .cols = 3};
    AT(dvz_geometry_surface_grid(&invalid) == NULL);

    dvz_geometry_destroy(grid);
    return 0;
}



int test_geometry_surface_grid_update(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    double heights[4] = {0.0, 0.0, 0.0, 0.0};
    DvzGeometrySurfaceGridDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometrySurfaceGridDesc),
        .rows = 2,
        .cols = 2,
        .heights = heights,
        .origin = {10.0, 20.0, 30.0},
        .col_basis = {2.0, 0.0, 0.0},
        .row_basis = {0.0, 3.0, 0.0},
        .height_axis = {0.0, 0.0, 1.0},
        .height_scale = 2.0,
    };
    DvzGeometry* grid = dvz_geometry_surface_grid(&desc);
    AT(grid != NULL);
    AT(grid->grid_rows == 2);
    AT(grid->grid_cols == 2);
    AC(grid->grid_origin[0], 10.0, EPS);
    AC(grid->grid_row_basis[1], 3.0, EPS);
    AC(grid->grid_col_basis[0], 2.0, EPS);
    AC(grid->grid_height_axis[2], 1.0, EPS);
    AC(grid->grid_height_scale, 2.0, EPS);
    for (uint32_t i = 0; i < 4; i++)
    {
        AC(grid->normals[i][0], 0.0, EPS);
        AC(grid->normals[i][1], 0.0, EPS);
        AC(grid->normals[i][2], 1.0, EPS);
    }

    double updated[4] = {0.0, 1.0, 2.0, 3.0};
    AT(dvz_geometry_surface_grid_update_heights(grid, updated, 4) == 0);
    AC(grid->positions[0][0], 10.0, EPS);
    AC(grid->positions[0][1], 20.0, EPS);
    AC(grid->positions[0][2], 30.0, EPS);
    AC(grid->positions[1][0], 12.0, EPS);
    AC(grid->positions[1][1], 20.0, EPS);
    AC(grid->positions[1][2], 32.0, EPS);
    AC(grid->positions[3][0], 12.0, EPS);
    AC(grid->positions[3][1], 23.0, EPS);
    AC(grid->positions[3][2], 36.0, EPS);
    const double normal_length = sqrt(136.0);
    for (uint32_t i = 0; i < 4; i++)
    {
        AC(grid->normals[i][0], -6.0 / normal_length, EPS);
        AC(grid->normals[i][1], -8.0 / normal_length, EPS);
        AC(grid->normals[i][2], +6.0 / normal_length, EPS);
    }

    // Put the second triangle first and cyclically rotate its corners without changing winding.
    const DvzIndex reordered[6] = {3, 2, 0, 0, 1, 3};
    for (uint32_t i = 0; i < 6; i++)
        grid->indices[i] = reordered[i];

    // A reflected grid must retain its transformed basis and winding on height edits.
    dmat4 reflect = _DMAT4_IDENTITY_INIT;
    reflect[0][0] = -1.0;
    reflect[2][2] = 2.0;
    reflect[3][0] = 5.0;
    AT(dvz_geometry_transform(grid, reflect) == 0);
    AT(dvz_geometry_surface_grid_update_heights(grid, updated, 4) == 0);
    AC(grid->positions[3][0], -7.0, EPS);
    AC(grid->positions[3][1], 23.0, EPS);
    AC(grid->positions[3][2], 72.0, EPS);
    const double length = sqrt(436.0);
    for (uint32_t i = 0; i < 4; i++)
    {
        AC(grid->normals[i][0], 12.0 / length, EPS);
        AC(grid->normals[i][1], -16.0 / length, EPS);
        AC(grid->normals[i][2], 6.0 / length, EPS);
    }

    // Undo the reflection and scale, then verify both triangles and the regenerated normals.
    reflect[2][2] = 0.5;
    AT(dvz_geometry_transform(grid, reflect) == 0);
    AT(dvz_geometry_surface_grid_update_heights(grid, updated, 4) == 0);
    for (uint32_t i = 0; i < 6; i++)
        AT(grid->indices[i] == reordered[i]);
    for (uint32_t i = 0; i < 4; i++)
    {
        AC(grid->normals[i][0], -6.0 / normal_length, EPS);
        AC(grid->normals[i][1], -8.0 / normal_length, EPS);
        AC(grid->normals[i][2], +6.0 / normal_length, EPS);
    }

    AT(dvz_geometry_surface_grid_update_heights(grid, updated, 3) == -1);
    DvzGeometry* plane = dvz_geometry_plane(NULL);
    AT(plane != NULL);
    AT(dvz_geometry_surface_grid_update_heights(plane, updated, 4) == -1);

    dvz_geometry_destroy(plane);
    dvz_geometry_destroy(grid);
    return 0;
}



int test_geometry_surface_grid_normals_reference(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    (void)tstitem;

    enum
    {
        ROWS = 5,
        COLS = 6,
        COUNT = ROWS * COLS,
    };
    double heights[COUNT] = {0};
    for (uint32_t row = 0; row < ROWS; row++)
    {
        for (uint32_t col = 0; col < COLS; col++)
            heights[row * COLS + col] = 0.08 * sin(0.4 * col) + 0.05 * cos(0.3 * row);
    }

    DvzGeometrySurfaceGridDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometrySurfaceGridDesc),
        .rows = ROWS,
        .cols = COLS,
        .heights = heights,
        .col_basis = {1.0, 0.2, 0.1},
        .row_basis = {0.3, 1.0, -0.1},
        .height_axis = {0.1, -0.2, 1.0},
        .height_scale = 1.4,
    };
    DvzGeometry* grid = dvz_geometry_surface_grid(&desc);
    ANN(grid);
    dvec3 reference[COUNT] = {0};
    dvz_memcpy(reference, sizeof(reference), grid->normals, sizeof(reference));

    AT(dvz_geometry_surface_grid_update_heights(grid, heights, COUNT) == DVZ_OK);
    for (uint32_t i = 0; i < COUNT; i++)
    {
        const double dot = reference[i][0] * grid->normals[i][0] +
                           reference[i][1] * grid->normals[i][1] +
                           reference[i][2] * grid->normals[i][2];
        AT(dot > 0.995);
    }
    dvz_geometry_destroy(grid);

    double flat[4] = {0};
    desc = (DvzGeometrySurfaceGridDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometrySurfaceGridDesc),
        .rows = 2,
        .cols = 2,
        .heights = flat,
        .col_basis = {1.0, 0.0, 0.0},
        .row_basis = {1.0, 0.0, 0.0},
    };
    grid = dvz_geometry_surface_grid(&desc);
    ANN(grid);
    AT(dvz_geometry_surface_grid_update_heights(grid, flat, 4) == DVZ_OK);
    for (uint32_t i = 0; i < 4; i++)
    {
        AC(grid->normals[i][0], 0.0, EPS);
        AC(grid->normals[i][1], 0.0, EPS);
        AC(grid->normals[i][2], 1.0, EPS);
    }
    dvz_geometry_destroy(grid);
    return 0;
}



int test_geometry_sphere(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometrySphereDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometrySphereDesc),
        .center = {1.0, 2.0, 3.0},
        .radius = 2.0,
        .rings = 4,
        .sectors = 8,
    };
    DvzGeometry* sphere = dvz_geometry_sphere(&desc);
    AT(sphere != NULL);
    AT(sphere->type == DVZ_GEOMETRY_SPHERE);
    AT(sphere->vertex_count == 45);
    AT(sphere->index_count == 192);

    DvzGeometryBounds bounds = dvz_geometry_bounds(sphere);
    AC(bounds.xmin, -1.0, EPS);
    AC(bounds.xmax, 3.0, EPS);
    AC(bounds.ymin, 0.0, EPS);
    AC(bounds.ymax, 4.0, EPS);
    AC(bounds.zmin, 1.0, EPS);
    AC(bounds.zmax, 5.0, EPS);

    for (uint32_t i = 0; i < sphere->index_count; i++)
        AT(sphere->indices[i] < sphere->vertex_count);
    for (uint32_t i = 0; i < sphere->vertex_count; i++)
    {
        const double norm = sqrt(
            sphere->normals[i][0] * sphere->normals[i][0] +
            sphere->normals[i][1] * sphere->normals[i][1] +
            sphere->normals[i][2] * sphere->normals[i][2]);
        AC(norm, 1.0, EPS);
    }
    AC(sphere->texcoords[0][0], 0.0, EPS);
    AC(sphere->texcoords[8][0], 1.0, EPS);
    AT(dvz_geometry_sphere(&(DvzGeometrySphereDesc){
           DVZ_STRUCT_INIT_FIELDS(DvzGeometrySphereDesc), .radius = -1.0}) == NULL);

    dvz_geometry_destroy(sphere);
    return 0;
}



int test_geometry_builtin_shapes(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    (void)tstitem;

    DvzGeometry* disc = dvz_geometry_disc(&(DvzGeometryDiscDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryDiscDesc), .radius = 1.0, .segments = 8});
    AT(disc != NULL);
    AT(disc->vertex_count == 9);
    AT(disc->index_count == 24);
    AT(disc->flags & DVZ_GEOMETRY_INDEXING_TRIANGLES);
    dvz_geometry_destroy(disc);

    DvzGeometry* sector = dvz_geometry_sector(&(DvzGeometrySectorDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometrySectorDesc), .radius = 1.0, .sweep_angle = DVZ_PI,
        .segments = 4});
    AT(sector != NULL);
    AT(sector->vertex_count == 6);
    AT(sector->index_count == 12);
    dvz_geometry_destroy(sector);

    DvzGeometry* polygon = dvz_geometry_regular_polygon(&(DvzGeometryRegularPolygonDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryRegularPolygonDesc), .radius = 1.0, .sides = 5});
    AT(polygon != NULL);
    AT(polygon->vertex_count == 6);
    AT(polygon->index_count == 15);
    dvz_geometry_destroy(polygon);

    DvzGeometry* star = dvz_geometry_star(&(DvzGeometryStarDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryStarDesc), .outer_radius = 1.0, .inner_radius = 0.4,
        .points = 5});
    AT(star != NULL);
    AT(star->vertex_count == 11);
    AT(star->index_count == 30);
    dvz_geometry_destroy(star);

    DvzGeometry* cylinder = dvz_geometry_cylinder(&(DvzGeometryCylinderDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryCylinderDesc), .radius = 1.0, .height = 2.0,
        .sectors = 8});
    AT(cylinder != NULL);
    AT(cylinder->type == DVZ_GEOMETRY_CYLINDER);
    AT(cylinder->vertex_count == 38);
    AT(cylinder->index_count == 96);
    dvz_geometry_destroy(cylinder);

    DvzGeometry* cone = dvz_geometry_cone(&(DvzGeometryConeDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryConeDesc), .radius = 1.0, .height = 2.0, .sectors = 8});
    AT(cone != NULL);
    AT(cone->type == DVZ_GEOMETRY_CONE);
    AT(cone->vertex_count == 34);
    AT(cone->index_count == 48);
    dvz_geometry_destroy(cone);

    DvzGeometry* torus = dvz_geometry_torus(&(DvzGeometryTorusDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryTorusDesc), .major_radius = 1.0, .minor_radius = 0.2,
        .rings = 8, .sectors = 6});
    AT(torus != NULL);
    AT(torus->type == DVZ_GEOMETRY_TORUS);
    AT(torus->vertex_count == 63);
    AT(torus->index_count == 288);
    dvz_geometry_destroy(torus);

    DvzGeometry* arrow = dvz_geometry_arrow(&(DvzGeometryArrowDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryArrowDesc), .length = 2.0, .shaft_radius = 0.1,
        .head_radius = 0.28, .head_length = 0.55, .sectors = 8});
    AT(arrow != NULL);
    AT(arrow->type == DVZ_GEOMETRY_ARROW);
    AT(arrow->vertex_count == 72);
    AT(arrow->index_count == 144);
    dvz_geometry_destroy(arrow);

    AT(dvz_geometry_disc(&(DvzGeometryDiscDesc){
           DVZ_STRUCT_INIT_FIELDS(DvzGeometryDiscDesc), .radius = 1.0, .segments = 2}) == NULL);
    AT(dvz_geometry_arrow(&(DvzGeometryArrowDesc){
           DVZ_STRUCT_INIT_FIELDS(DvzGeometryArrowDesc), .length = 1.0, .shaft_radius = 0.1,
           .head_radius = 0.2, .head_length = 1.0, .sectors = 8}) == NULL);

    return 0;
}



int test_geometry_count_overflow(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    (void)tstitem;

    DvzGeometryDiscDesc disc = dvz_geometry_disc_desc();
    disc.segments = UINT32_MAX;
    DvzGeometry* geometry = dvz_geometry_disc(&disc);
    AT(geometry == NULL);

    DvzGeometrySectorDesc sector = dvz_geometry_sector_desc();
    sector.segments = UINT32_MAX;
    geometry = dvz_geometry_sector(&sector);
    AT(geometry == NULL);

    DvzGeometryStarDesc star = dvz_geometry_star_desc();
    star.points = UINT32_MAX / 2u;
    geometry = dvz_geometry_star(&star);
    AT(geometry == NULL);

    DvzGeometryCylinderDesc cylinder = dvz_geometry_cylinder_desc();
    cylinder.sectors = UINT32_MAX;
    geometry = dvz_geometry_cylinder(&cylinder);
    AT(geometry == NULL);

    DvzGeometryConeDesc cone = dvz_geometry_cone_desc();
    cone.sectors = UINT32_MAX;
    geometry = dvz_geometry_cone(&cone);
    AT(geometry == NULL);

    DvzGeometryTorusDesc torus = dvz_geometry_torus_desc();
    torus.rings = UINT32_MAX;
    torus.sectors = UINT32_MAX;
    geometry = dvz_geometry_torus(&torus);
    AT(geometry == NULL);

    DvzGeometryArrowDesc arrow = dvz_geometry_arrow_desc();
    arrow.sectors = UINT32_MAX;
    geometry = dvz_geometry_arrow(&arrow);
    AT(geometry == NULL);
    return 0;
}



static bool _write_obj_test_file(const char* path, const char* contents)
{
    ANN(path);
    ANN(contents);

    FILE* fp = fopen(path, "wb");
    if (fp == NULL)
        return false;
    const size_t size = strlen(contents);
    const bool ok = fwrite(contents, 1, size, fp) == size;
    fclose(fp);
    return ok;
}



int test_geometry_obj_loader(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    (void)tstitem;

    const char* path = "build/test_geom_obj_loader.obj";
    const char obj[] = "  v -1 0 0 1\n"
                       "v 1 0 0\n"
                       "v 1 1 0\n"
                       "v -1 1 0\n"
                       "\tvt 0.1 0.2 0\n"
                       "vt 0.8 0.2\n"
                       "vt 0.9 0.9\n"
                       "vt 0.2 0.8\n"
                       "vn 0 0 1\n"
                       "vn 0 1 0\n"
                       " f\t-4/-1/-2 -3/-4/-1 -2/-2/-2 -1/-3/-1 # independent negative indices\n";
    AT(_write_obj_test_file(path, obj));

    DvzGeometry* geometry = dvz_geometry_obj(
        path, &(DvzGeometryObjDesc){
                  DVZ_STRUCT_INIT_FIELDS(DvzGeometryObjDesc),
                  .color = dvz_color_rgba(10, 20, 30, 255),
              });
    AT(geometry != NULL);
    AT(geometry->type == DVZ_GEOMETRY_CUSTOM);
    AT(geometry->vertex_count == 6);
    AT(geometry->index_count == 6);
    const uint32_t position_indices[6] = {0, 1, 2, 0, 2, 3};
    const uint32_t texcoord_indices[6] = {3, 0, 2, 3, 2, 1};
    const uint32_t normal_indices[6] = {0, 1, 0, 0, 0, 1};
    const dvec3 positions[4] = {{-1, 0, 0}, {1, 0, 0}, {1, 1, 0}, {-1, 1, 0}};
    const dvec2 texcoords[4] = {{0.1, 0.2}, {0.8, 0.2}, {0.9, 0.9}, {0.2, 0.8}};
    const dvec3 normals[2] = {{0, 0, 1}, {0, 1, 0}};
    for (uint32_t i = 0; i < geometry->vertex_count; i++)
    {
        AT(geometry->indices[i] == i);
        AC(geometry->positions[i][0], positions[position_indices[i]][0], EPS);
        AC(geometry->positions[i][1], positions[position_indices[i]][1], EPS);
        AC(geometry->positions[i][2], positions[position_indices[i]][2], EPS);
        AC(geometry->texcoords[i][0], texcoords[texcoord_indices[i]][0], EPS);
        AC(geometry->texcoords[i][1], texcoords[texcoord_indices[i]][1], EPS);
        AC(geometry->normals[i][0], normals[normal_indices[i]][0], EPS);
        AC(geometry->normals[i][1], normals[normal_indices[i]][1], EPS);
        AC(geometry->normals[i][2], normals[normal_indices[i]][2], EPS);
        AT(geometry->colors[i].r == 10);
        AT(geometry->colors[i].g == 20);
        AT(geometry->colors[i].b == 30);
        AT(geometry->colors[i].a == 255);
    }
    dvz_geometry_destroy(geometry);

    const char no_texcoords[] = "v 0 0 0\n"
                                "v 1 0 0\n"
                                "v 0 1 0\n"
                                "vn 0 0 -1\n"
                                "f 1//1 2//1 3//1\n";
    AT(_write_obj_test_file(path, no_texcoords));
    geometry = dvz_geometry_obj(path, NULL);
    AT(geometry != NULL);
    for (uint32_t i = 0; i < geometry->vertex_count; i++)
    {
        AC(geometry->texcoords[i][0], 0.0, EPS);
        AC(geometry->texcoords[i][1], 0.0, EPS);
        AC(geometry->normals[i][2], -1.0, EPS);
    }
    dvz_geometry_destroy(geometry);

    const char no_attributes[] = "v 0 0 0\n"
                                 "v 1 0 0\n"
                                 "v 0 1 0\n"
                                 "f 1 2 3\n";
    AT(_write_obj_test_file(path, no_attributes));
    geometry = dvz_geometry_obj(path, NULL);
    AT(geometry != NULL);
    for (uint32_t i = 0; i < geometry->vertex_count; i++)
    {
        AC(geometry->texcoords[i][0], 0.0, EPS);
        AC(geometry->texcoords[i][1], 0.0, EPS);
        AC(geometry->normals[i][0], 0.0, EPS);
        AC(geometry->normals[i][1], 0.0, EPS);
        AC(geometry->normals[i][2], 1.0, EPS);
    }
    dvz_geometry_destroy(geometry);

    const char* malformed[] = {
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nf 1/2 2/1 3/1\n",
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nf 1/ 2/1 3/1\n",
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nf 1// 2//1 3//1\n",
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nf -4 -2 -1\n",
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2\n",
        "v nan 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n",
        "v 0 0 0junk\nv 1 0 0\nv 0 1 0\nf 1 2 3\n",
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 inf 1\nf 1//1 2//1 3//1\n",
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0 junk\nf 1/1 2/1 3/1\n",
    };
    for (uint32_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i++)
    {
        AT(_write_obj_test_file(path, malformed[i]));
        AT(dvz_geometry_obj(path, NULL) == NULL);
    }

    char oversized[2300] = "v 0 0 0\n"
                           "v 1 0 0\n"
                           "v 0 1 0\n"
                           "#";
    size_t offset = strlen(oversized);
    memset(&oversized[offset], 'x', 2100);
    offset += 2100;
    const char suffix[] = "\nf 1 2 3\n";
    memcpy(&oversized[offset], suffix, sizeof(suffix));
    AT(_write_obj_test_file(path, oversized));
    AT(dvz_geometry_obj(path, NULL) == NULL);

    remove(path);
    return 0;
}



int test_geometry_transform(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometry* plane = dvz_geometry_plane(NULL);
    AT(plane != NULL);

    dmat4 transform = _DMAT4_IDENTITY_INIT;
    transform[3][0] = 2.0;
    transform[3][1] = -1.0;
    transform[3][2] = 3.0;

    AT(dvz_geometry_transform(plane, transform) == 0);
    DvzGeometryBounds bounds = dvz_geometry_bounds(plane);
    AC(bounds.xmin, 1.5, EPS);
    AC(bounds.xmax, 2.5, EPS);
    AC(bounds.ymin, -1.5, EPS);
    AC(bounds.ymax, -0.5, EPS);
    AC(bounds.zmin, 3.0, EPS);
    AC(bounds.zmax, 3.0, EPS);

    for (uint32_t i = 0; i < plane->vertex_count; i++)
    {
        AC(plane->normals[i][0], 0.0, EPS);
        AC(plane->normals[i][1], 0.0, EPS);
        AC(plane->normals[i][2], 1.0, EPS);
    }

    // Recomputed face normals must agree with the transformed normals after reflection.
    dmat4 mirror = _DMAT4_IDENTITY_INIT;
    mirror[0][0] = -1.0;
    AT(dvz_geometry_transform(plane, mirror) == 0);
    AT(dvz_geometry_compute_normals(plane) == 0);
    for (uint32_t i = 0; i < plane->vertex_count; i++)
        AC(plane->normals[i][2], 1.0, EPS);

    dvz_geometry_destroy(plane);
    return 0;
}



int test_geometry_merge(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometryPlaneDesc desc0 = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryPlaneDesc), .center = {0.0, 0.0, 0.0}, .width = 1.0,
        .height = 1.0};
    DvzGeometryPlaneDesc desc1 = {
        DVZ_STRUCT_INIT_FIELDS(DvzGeometryPlaneDesc), .center = {2.0, 0.0, 0.0}, .width = 1.0,
        .height = 1.0};
    DvzGeometry* plane0 = dvz_geometry_plane(&desc0);
    DvzGeometry* plane1 = dvz_geometry_plane(&desc1);
    AT(plane0 != NULL);
    AT(plane1 != NULL);

    const DvzGeometry* parts[2] = {plane0, plane1};
    DvzGeometry* merged = dvz_geometry_merge(2, parts);
    AT(merged != NULL);
    AT(merged->type == DVZ_GEOMETRY_CUSTOM);
    AT(merged->vertex_count == 8);
    AT(merged->index_count == 12);
    AT(merged->indices[0] == 0);
    AT(merged->indices[5] == 3);
    AT(merged->indices[6] == 4);
    AT(merged->indices[11] == 7);

    DvzGeometryBounds bounds = dvz_geometry_bounds(merged);
    AC(bounds.xmin, -0.5, EPS);
    AC(bounds.xmax, 2.5, EPS);
    AC(bounds.ymin, -0.5, EPS);
    AC(bounds.ymax, 0.5, EPS);

    dvz_geometry_destroy(merged);
    dvz_geometry_destroy(plane0);
    dvz_geometry_destroy(plane1);
    return 0;
}



int test_geometry_edges(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometry* plane = dvz_geometry_plane(NULL);
    AT(plane != NULL);

    DvzGeometryEdges* edges = dvz_geometry_edges(plane);
    AT(edges != NULL);
    AT(edges->edge_count == 5);

    uint32_t boundary_count = 0;
    uint32_t interior_count = 0;
    bool found_diagonal = false;
    for (uint32_t i = 0; i < edges->edge_count; i++)
    {
        const DvzGeometryEdge* edge = &edges->edges[i];
        AT(edge->v0 < plane->vertex_count);
        AT(edge->v1 < plane->vertex_count);
        AT(edge->v0 <= edge->v1);
        if (edge->flags & DVZ_GEOMETRY_EDGE_BOUNDARY)
            boundary_count++;
        if (edge->adjacent_count == 2)
            interior_count++;
        if (edge->v0 == 0 && edge->v1 == 2)
            found_diagonal = true;
    }
    AT(boundary_count == 4);
    AT(interior_count == 1);
    AT(found_diagonal);

    dvz_geometry_edges_destroy(edges);
    dvz_geometry_destroy(plane);
    return 0;
}



int test_geometry_contours(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    DvzGeometry* plane = dvz_geometry_plane(NULL);
    AT(plane != NULL);

    double values[4] = {0};
    for (uint32_t i = 0; i < plane->vertex_count; i++)
        values[i] = plane->positions[i][0];
    double levels[1] = {0.0};

    DvzGeometryContours* contours =
        dvz_geometry_contours(plane, values, plane->vertex_count, levels, 1);
    AT(contours != NULL);
    AT(contours->segment_count == 2);

    for (uint32_t i = 0; i < contours->segment_count; i++)
    {
        const DvzGeometryContourSegment* segment = &contours->segments[i];
        AC(segment->p0[0], 0.0, EPS);
        AC(segment->p1[0], 0.0, EPS);
        AC(segment->level, 0.0, EPS);
        AT(segment->level_index == 0);
        AT(segment->face_index < 2);
    }

    AT(dvz_geometry_contours(plane, values, plane->vertex_count - 1, levels, 1) == NULL);

    dvz_geometry_contours_destroy(contours);
    dvz_geometry_destroy(plane);
    return 0;
}



int test_geometry_polygon_triangulation(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    const dvec2 triangle_xy[3] = {
        {0.0, 0.0},
        {1.0, 0.0},
        {0.0, 1.0},
    };
    DvzGeometry* triangle = dvz_triangulate_polygon(
        &(DvzPolygonDesc){
            DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = triangle_xy, .count = 3}},
        NULL);
    AT(triangle != NULL);
    AT(triangle->type == DVZ_GEOMETRY_CUSTOM);
    AT(triangle->flags & DVZ_GEOMETRY_INDEXING_TRIANGLES);
    AT(triangle->flags & DVZ_GEOMETRY_INDEXING_TRIANGULATION);
    AT(triangle->vertex_count == 3);
    AT(triangle->index_count == 3);
    for (uint32_t i = 0; i < triangle->index_count; i++)
        AT(triangle->indices[i] < triangle->vertex_count);
    for (uint32_t i = 0; i < triangle->vertex_count; i++)
    {
        AC(triangle->positions[i][2], 0.0, EPS);
        AC(triangle->normals[i][0], 0.0, EPS);
        AC(triangle->normals[i][1], 0.0, EPS);
        AC(triangle->normals[i][2], 1.0, EPS);
        AC(triangle->texcoords[i][0], 0.0, EPS);
        AC(triangle->texcoords[i][1], 0.0, EPS);
        AT(triangle->colors[i].r == 255);
        AT(triangle->colors[i].g == 255);
        AT(triangle->colors[i].b == 255);
        AT(triangle->colors[i].a == 255);
    }
    dvz_geometry_destroy(triangle);

    const dvec2 square_xy[4] = {
        {0.0, 0.0},
        {2.0, 0.0},
        {2.0, 2.0},
        {0.0, 2.0},
    };
    DvzGeometry* square = dvz_triangulate_polygon(
        &(DvzPolygonDesc){
            DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = square_xy, .count = 4}},
        NULL);
    AT(square != NULL);
    AT(square->vertex_count == 4);
    AT(square->index_count == 6);
    for (uint32_t i = 0; i < square->index_count; i++)
        AT(square->indices[i] < square->vertex_count);
    dvz_geometry_destroy(square);

    // Earcut enables its z-order linked-list path above 80 vertices. Keep this regression large
    // enough to exercise sortLinked(), whose non-null tail invariant is easy for analyzers to miss.
    const uint32_t stress_count = 128;
    dvec2 stress_xy[128] = {{0}};
    for (uint32_t i = 0; i < stress_count; i++)
    {
        const double angle = DVZ_2PI * (double)i / (double)stress_count;
        stress_xy[i][0] = cos(angle);
        stress_xy[i][1] = sin(angle);
    }
    DvzGeometry* stress = dvz_triangulate_polygon(
        &(DvzPolygonDesc){
            DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
            .outer = {.xy = (const dvec2*)stress_xy, .count = stress_count}},
        NULL);
    AT(stress != NULL);
    AT(stress->vertex_count == stress_count);
    AT(stress->index_count == 3u * (stress_count - 2u));
    for (uint32_t i = 0; i < stress->index_count; i++)
        AT(stress->indices[i] < stress->vertex_count);
    dvz_geometry_destroy(stress);

    const dvec2 closed_xy[5] = {
        {0.0, 0.0}, {2.0, 0.0}, {2.0, 2.0}, {0.0, 2.0}, {0.0, 0.0},
    };
    DvzGeometry* closed = dvz_triangulate_polygon(
        &(DvzPolygonDesc){
            DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = closed_xy, .count = 5}},
        NULL);
    AT(closed != NULL);
    AT(closed->vertex_count == 4);
    AT(closed->index_count == 6);
    dvz_geometry_destroy(closed);

    const dvec2 hole_xy[4] = {
        {0.5, 0.5},
        {1.5, 0.5},
        {1.5, 1.5},
        {0.5, 1.5},
    };
    const DvzPolygonRing holes[1] = {{.xy = hole_xy, .count = 4}};
    DvzGeometry* holed = dvz_triangulate_polygon(
        &(DvzPolygonDesc){
            DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
            .outer = {.xy = square_xy, .count = 4},
            .holes = holes,
            .hole_count = 1,
        },
        &(DvzTriangulationDesc){
            DVZ_STRUCT_INIT_FIELDS(DvzTriangulationDesc),
            .backend = DVZ_TRIANGULATION_BACKEND_EARCUT});
    AT(holed != NULL);
    AT(holed->vertex_count == 8);
    AT(holed->index_count > 0);
    AT(holed->index_count % 3 == 0);
    for (uint32_t i = 0; i < holed->index_count; i++)
        AT(holed->indices[i] < holed->vertex_count);
    dvz_geometry_destroy(holed);

    return 0;
}



int test_geometry_polygon_triangulation_invalid(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);

    const dvec2 two_xy[2] = {
        {0.0, 0.0},
        {1.0, 0.0},
    };
    AT(dvz_triangulate_polygon(
           &(DvzPolygonDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = two_xy, .count = 2}},
           NULL) == NULL);

    const dvec2 square_xy[4] = {
        {0.0, 0.0},
        {1.0, 0.0},
        {1.0, 1.0},
        {0.0, 1.0},
    };
    AT(dvz_triangulate_polygon(
           &(DvzPolygonDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = square_xy, .count = 4},
               .hole_count = 1},
           NULL) == NULL);

    const DvzPolygonRing short_hole[1] = {{.xy = two_xy, .count = 2}};
    AT(dvz_triangulate_polygon(
           &(DvzPolygonDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
               .outer = {.xy = square_xy, .count = 4},
               .holes = short_hole,
               .hole_count = 1,
           },
           NULL) == NULL);

    const dvec2 nan_xy[3] = {
        {0.0, 0.0},
        {NAN, 0.0},
        {0.0, 1.0},
    };
    AT(dvz_triangulate_polygon(
           &(DvzPolygonDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = nan_xy, .count = 3}},
           NULL) == NULL);

    const dvec2 zero_area_xy[3] = {
        {0.0, 0.0},
        {1.0, 0.0},
        {2.0, 0.0},
    };
    AT(dvz_triangulate_polygon(
           &(DvzPolygonDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = zero_area_xy, .count = 3}},
           NULL) == NULL);

    AT(dvz_triangulate_polygon(
           &(DvzPolygonDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {.xy = square_xy, .count = 4}},
           &(DvzTriangulationDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzTriangulationDesc),
               .backend = (DvzTriangulationBackend)UINT32_MAX}) == NULL);

    return 0;
}



int test_geometry_bezier_tessellation(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    (void)tstitem;

    DvzBezierTessellationDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzBezierTessellationDesc), .segment_count = 4};

    DvzTessellatedPath* quadratic = dvz_tessellate_quadratic_bezier(
        (dvec3){0.0, 0.0, 0.0}, (dvec3){1.0, 1.0, 0.0}, (dvec3){2.0, 0.0, 0.0}, &desc);
    AT(quadratic != NULL);
    AT(quadratic->point_count == 5);
    AC(quadratic->points[0][0], 0.0, EPS);
    AC(quadratic->points[0][1], 0.0, EPS);
    AC(quadratic->points[2][0], 1.0, EPS);
    AC(quadratic->points[2][1], 0.5, EPS);
    AC(quadratic->points[4][0], 2.0, EPS);
    AC(quadratic->points[4][1], 0.0, EPS);
    dvz_tessellated_path_destroy(quadratic);

    DvzTessellatedPath* cubic = dvz_tessellate_cubic_bezier(
        (dvec3){0.0, 0.0, 0.0}, (dvec3){0.0, 1.0, 0.0}, (dvec3){1.0, 1.0, 0.0},
        (dvec3){1.0, 0.0, 0.0}, &desc);
    AT(cubic != NULL);
    AT(cubic->point_count == 5);
    AC(cubic->points[0][0], 0.0, EPS);
    AC(cubic->points[0][1], 0.0, EPS);
    AC(cubic->points[2][0], 0.5, EPS);
    AC(cubic->points[2][1], 0.75, EPS);
    AC(cubic->points[4][0], 1.0, EPS);
    AC(cubic->points[4][1], 0.0, EPS);
    dvz_tessellated_path_destroy(cubic);

    desc.segment_count = 0;
    DvzTessellatedPath* fallback = dvz_tessellate_quadratic_bezier(
        (dvec3){0.0, 0.0, 0.0}, (dvec3){1.0, 1.0, 0.0}, (dvec3){2.0, 0.0, 0.0}, &desc);
    AT(fallback != NULL);
    AT(fallback->point_count == 33);
    dvz_tessellated_path_destroy(fallback);

    desc = dvz_bezier_tessellation_desc();
    desc.tolerance = -1.0;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_tessellate_cubic_bezier(
                   (dvec3){0.0, 0.0, 0.0}, (dvec3){0.0, 1.0, 0.0}, (dvec3){1.0, 1.0, 0.0},
                   (dvec3){1.0, 0.0, 0.0}, &desc) == NULL);

    return 0;
}



/*************************************************************************************************/
/*  Entry-point                                                                                  */
/*************************************************************************************************/

int test_geom(TstSuite* suite)
{
    ANN(suite);

    const char* tags = "geom";

    TST_MODULE(suite, "geom");
    TST_GROUP("geometry");
    TST_CASE(test_geometry_alloc);
    TST_CASE(test_geometry_descriptor_abi);
    TST_CASE(test_geometry_cube);
    TST_CASE(test_geometry_plane);
    TST_CASE(test_geometry_surface_grid);
    TST_CASE(test_geometry_surface_grid_update);
    TST_CASE(test_geometry_surface_grid_normals_reference);
    TST_CASE(test_geometry_sphere);
    TST_CASE(test_geometry_builtin_shapes);
    TST_CASE(test_geometry_count_overflow);
    TST_CASE(test_geometry_obj_loader);
    TST_CASE(test_geometry_transform);
    TST_CASE(test_geometry_merge);
    TST_CASE(test_geometry_edges);
    TST_CASE(test_geometry_contours);
    TST_CASE(test_geometry_polygon_triangulation);
    TST_CASE(test_geometry_polygon_triangulation_invalid);
    TST_CASE(test_geometry_bezier_tessellation);

    return 0;
}
