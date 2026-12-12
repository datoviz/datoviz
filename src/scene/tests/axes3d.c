/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 3D DATA box and 3D view state tests (ARCH-3D-1 stage 3D-1)                            */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "_assertions.h"
#include "_scene.h"
#include "datoviz/controller/arcball.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"
#include "datoviz/scene/arcball.h"
#include "datoviz/scene/camera.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/* The W3 conversion limits (docs-campaign/w3-mplot3d/test_convert.py). */
static const double AXES3D_W3_LIMITS[3][2] = {{-2.0, 5.0}, {10.0, 14.0}, {-0.5, 30.0}};


/**
 * Create a figure panel with a perspective 3D camera.
 *
 * @param scene the scene
 * @param ortho whether the camera is orthographic
 * @return the panel
 */
static DvzPanel* _axes3d_test_panel(DvzScene* scene, bool ortho)
{
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    if (figure == NULL)
        return NULL;
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    if (panel == NULL)
        return NULL;
    DvzPanelView3DDesc desc = dvz_panel_view3d_desc();
    desc.view.eye[0] = 3.0f;
    desc.view.eye[1] = -4.0f;
    desc.view.eye[2] = 2.5f;
    desc.view.target[0] = 0.5f;
    desc.view.target[1] = 0.5f;
    desc.view.target[2] = 0.5f;
    desc.view.up[0] = 0.0f;
    desc.view.up[1] = 0.0f;
    desc.view.up[2] = 1.0f;
    desc.projection.type = ortho ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
    desc.projection.ortho_height = 3.0f;
    desc.projection.near_clip = 0.05f;
    desc.projection.far_clip = 100.0f;
    if (dvz_panel_set_view3d_desc(panel, &desc) != 0)
        return NULL;
    return panel;
}


static DvzPanelDataBox3D _axes3d_w3_box(double ax, double ay, double az)
{
    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    memcpy(box.limits, AXES3D_W3_LIMITS, sizeof(box.limits));
    box.box_aspect[0] = ax;
    box.box_aspect[1] = ay;
    box.box_aspect[2] = az;
    return box;
}


static bool _axes3d_box_equal(const DvzPanelDataBox3D* a, const DvzPanelDataBox3D* b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}


/* Deterministic uniform values in [0, 1). */
static double _axes3d_lcg(uint64_t* state)
{
    *state = *state * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(*state >> 11) / 9007199254740992.0;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

int test_axes3d_data_box_desc_and_layout(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    AT(box.struct_size == DVZ_STRUCT_SIZE(DvzPanelDataBox3D));
    AT(box.flags == 0);
    for (uint32_t i = 0; i < 3; i++)
    {
        AT(box.limits[i][0] == 0.0);
        AT(box.limits[i][1] == 1.0);
        AT(box.box_aspect[i] == 1.0);
    }

    // Layout contract (F-28): double arrays only, natural alignment, no vec4/mat4 member.
    AT(sizeof(DvzPanelDataBox3D) == 80);
    AT(offsetof(DvzPanelDataBox3D, limits) == 8);
    AT(offsetof(DvzPanelDataBox3D, box_aspect) == 56);
    AT(_Alignof(DvzPanelDataBox3D) == 8);

    // The 3D view state keeps its 64-bit offsets and size without the 16-byte requirement.
    if (sizeof(void*) == 8)
    {
        AT(sizeof(DvzPanelView3DState) == 304);
        AT(offsetof(DvzPanelView3DState, model_matrix) == 112);
        AT(offsetof(DvzPanelView3DState, view_matrix) == 176);
        AT(offsetof(DvzPanelView3DState, projection_matrix) == 240);
    }
    AT(_Alignof(DvzPanelView3DState) <= 8);
    return 0;
}



int test_axes3d_data_box_set_get_clear(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzPanel* panel = _axes3d_test_panel(scene, false);
    ANN(panel);

    DvzPanelDataBox3D out = {0};
    AT(!dvz_panel_data_box3d(panel, &out));
    // Clearing a panel without a box is a no-op success.
    AT(dvz_panel_set_data_box3d(panel, NULL) == DVZ_OK);

    uint64_t revision = panel->view3d_revision;
    DvzPanelDataBox3D box = _axes3d_w3_box(2.0, 1.0, 1.0);
    AT(dvz_panel_set_data_box3d(panel, &box) == DVZ_OK);
    AT(dvz_panel_data_box3d(panel, &out));
    AT(_axes3d_box_equal(&out, &box));
    AT(panel->view3d_revision != revision);

    // Setting the same box again changes nothing.
    revision = panel->view3d_revision;
    AT(dvz_panel_set_data_box3d(panel, &box) == DVZ_OK);
    AT(panel->view3d_revision == revision);

    AT(dvz_panel_set_data_box3d(panel, NULL) == DVZ_OK);
    AT(!dvz_panel_data_box3d(panel, &out));
    AT(dvz_panel_set_data_box3d(NULL, &box) == DVZ_ERROR);
    AT(!dvz_panel_data_box3d(NULL, &out));
    AT(!dvz_panel_data_box3d(panel, NULL));

    dvz_scene_destroy(scene);
    return 0;
}



int test_axes3d_data_box_refusals_keep_panel(TstContext* suite, const TstCase* item)
{
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);

    // A 2D panel (no camera) refuses a box.
    DvzFigure* figure2d = dvz_figure(scene, 400, 300, 0);
    ANN(figure2d);
    DvzPanel* panel2d = dvz_panel(figure2d, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel2d);
    DvzPanelDataBox3D good = _axes3d_w3_box(1.0, 1.0, 1.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_data_box3d(panel2d, &good) == DVZ_ERROR);
    AT(!panel2d->has_data_box3d);

    DvzPanel* panel = _axes3d_test_panel(scene, false);
    ANN(panel);
    AT(dvz_panel_set_data_box3d(panel, &good) == DVZ_OK);
    uint64_t revision = panel->view3d_revision;

    DvzPanelDataBox3D bad[12];
    for (uint32_t i = 0; i < 12; i++)
        bad[i] = good;
    bad[0].limits[0][0] = 5.0; /* reversed */
    bad[0].limits[0][1] = -2.0;
    bad[1].limits[1][1] = bad[1].limits[1][0]; /* degenerate lo == hi */
    bad[2].limits[2][0] = NAN;
    bad[3].limits[2][1] = INFINITY;
    bad[4].box_aspect[0] = 0.0; /* zero box aspect */
    bad[5].box_aspect[1] = -1.0;
    bad[6].box_aspect[2] = NAN;
    bad[7].box_aspect[2] = INFINITY;
    bad[8].struct_size = 8;          /* wrong ABI */
    bad[9].flags = 1u;               /* unknown flag */
    bad[10].limits[0][0] = -1.7e308; /* range overflows */
    bad[10].limits[0][1] = 1.7e308;
    bad[11].box_aspect[0] = 1e-320; /* scale underflows to a subnormal or zero */
    bad[11].limits[0][1] = 1e300;
    bad[11].limits[0][0] = -1e300;
    for (uint32_t i = 0; i < 12; i++)
    {
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_data_box3d(panel, &bad[i]) == DVZ_ERROR);
        DvzPanelDataBox3D out = {0};
        AT(dvz_panel_data_box3d(panel, &out));
        AT(_axes3d_box_equal(&out, &good));
        AT(panel->view3d_revision == revision);
    }

    dvz_scene_destroy(scene);
    return 0;
}



int test_axes3d_data_box_matches_w3_transform(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    // W3 (docs-campaign/w3-mplot3d/mpl3d_to_gsp.py): scale = ba / (hi - lo), offset = -lo * scale,
    // world = data * scale + offset. Box aspects of the W3 grid: default, (2, 1, 1), (1, 1, .5).
    const double aspects[3][3] = {{1.0, 1.0, 1.0}, {2.0, 1.0, 1.0}, {1.0, 1.0, 0.5}};
    uint64_t rng = 12345u;
    double max_err = 0.0;
    for (uint32_t a = 0; a < 3; a++)
    {
        DvzPanelDataBox3D box = _axes3d_w3_box(aspects[a][0], aspects[a][1], aspects[a][2]);
        double matrix[4][4] = {{0}};
        _scene_data_box3d_matrix(&box, matrix);
        for (uint32_t k = 0; k < 400; k++)
        {
            double data[3] = {0};
            for (uint32_t i = 0; i < 3; i++)
            {
                double lo = AXES3D_W3_LIMITS[i][0];
                double hi = AXES3D_W3_LIMITS[i][1];
                // Include points outside the limits: they are drawn, not clipped.
                data[i] = lo + (hi - lo) * (1.6 * _axes3d_lcg(&rng) - 0.3);
            }
            double world[3] = {0};
            _scene_data_box3d_to_world(&box, data, world);
            for (uint32_t i = 0; i < 3; i++)
            {
                double lo = AXES3D_W3_LIMITS[i][0];
                double hi = AXES3D_W3_LIMITS[i][1];
                double scale = aspects[a][i] / (hi - lo);
                double offset = -lo * scale;
                double w3 = data[i] * scale + offset;
                max_err = fmax(max_err, fabs(world[i] - w3));
                // The matrix form agrees too.
                double via_matrix = matrix[i][i] * data[i] + matrix[3][i];
                max_err = fmax(max_err, fabs(via_matrix - w3));
            }
        }
        // Box corners map to [0, aspect].
        double lo3[3] = {AXES3D_W3_LIMITS[0][0], AXES3D_W3_LIMITS[1][0], AXES3D_W3_LIMITS[2][0]};
        double hi3[3] = {AXES3D_W3_LIMITS[0][1], AXES3D_W3_LIMITS[1][1], AXES3D_W3_LIMITS[2][1]};
        double wlo[3] = {0};
        double whi[3] = {0};
        _scene_data_box3d_to_world(&box, lo3, wlo);
        _scene_data_box3d_to_world(&box, hi3, whi);
        for (uint32_t i = 0; i < 3; i++)
        {
            AT(fabs(wlo[i]) <= 1e-15);
            AT(fabs(whi[i] - aspects[a][i]) <= 1e-12);
        }
    }
    AT(max_err <= 1e-9);
    return 0;
}



int test_axes3d_data_box_drives_attachment_mvp(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzPanel* panel = _axes3d_test_panel(scene, false);
    ANN(panel);
    DvzVisual* visual = dvz_point(scene, 0);
    ANN(visual);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);
    DvzPanelAttach* attach = &panel->visuals[panel->visual_count - 1];
    AT(attach->visual == visual);
    AT(attach->coord_space == DVZ_VISUAL_COORD_DATA);

    DvzMVP before = {0};
    AT(_scene_panel_attachment_mvp(panel, visual, attach, NULL, &before));

    DvzPanelDataBox3D box = _axes3d_w3_box(2.0, 1.0, 0.5);
    AT(dvz_panel_set_data_box3d(panel, &box) == DVZ_OK);
    DvzMVP apply = {0};
    _scene_panel_apply_mvp(panel, &apply);
    DvzMVP after = {0};
    AT(_scene_panel_attachment_mvp(panel, visual, attach, NULL, &after));

    // Camera matrices are untouched; only the model gains the box mapping.
    for (uint32_t c = 0; c < 4; c++)
    {
        for (uint32_t r = 0; r < 4; r++)
        {
            AC(after.view[c][r], before.view[c][r], 1e-7f);
            AC(after.proj[c][r], before.proj[c][r], 1e-7f);
        }
    }
    // A DATA point through the attachment model equals apply.model * box(point).
    double data[3] = {1.25, 12.5, 7.0};
    double world[3] = {0};
    _scene_data_box3d_to_world(&box, data, world);
    vec4 p = {(float)data[0], (float)data[1], (float)data[2], 1.0f};
    vec4 got = {0};
    glm_mat4_mulv(after.model, p, got);
    vec4 w = {(float)world[0], (float)world[1], (float)world[2], 1.0f};
    vec4 expected = {0};
    glm_mat4_mulv(apply.model, w, expected);
    for (uint32_t i = 0; i < 4; i++)
        AC(got[i], expected[i], 2e-5f);

    // Clearing the box returns DATA to world.
    AT(dvz_panel_set_data_box3d(panel, NULL) == DVZ_OK);
    DvzMVP cleared = {0};
    AT(_scene_panel_attachment_mvp(panel, visual, attach, NULL, &cleared));
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            AC(cleared.model[c][r], before.model[c][r], 1e-7f);

    // The retained source is not modified by the box.
    AT(visual->has_local_transform == false);

    dvz_scene_destroy(scene);
    return 0;
}



int test_axes3d_view3d_state_includes_arcball(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzPanel* panel = _axes3d_test_panel(scene, false);
    ANN(panel);
    DvzController* controller = dvz_arcball(scene, NULL);
    ANN(controller);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
    DvzArcball* arcball = dvz_controller_arcball(controller);
    ANN(arcball);
    AT(dvz_arcball_rotate_axis(arcball, 0.6f, (vec3){0.0f, 0.0f, 1.0f}) == DVZ_OK);
    AT(dvz_arcball_rotate_axis(arcball, 0.3f, (vec3){1.0f, 0.0f, 0.0f}) == DVZ_OK);

    DvzPanelView3DState state = {0};
    AT(dvz_panel_view3d_state(panel, &state));
    AT(state.enabled);

    DvzMVP drawn = {0};
    _scene_panel_apply_mvp(panel, &drawn);
    bool model_is_identity = true;
    for (uint32_t c = 0; c < 4; c++)
    {
        for (uint32_t r = 0; r < 4; r++)
        {
            AC(state.model_matrix[c][r], drawn.model[c][r], 1e-6f);
            AC(state.view_matrix[c][r], drawn.view[c][r], 1e-6f);
            AC(state.projection_matrix[c][r], drawn.proj[c][r], 1e-6f);
            if (fabsf(state.model_matrix[c][r] - (c == r ? 1.0f : 0.0f)) > 1e-4f)
                model_is_identity = false;
        }
    }
    // The arcball rotation is in the reported model matrix (it was missing before the fix).
    AT(!model_is_identity);

    // The record has no 16-byte requirement: an 8-byte-aligned destination works.
    _Alignas(16) unsigned char storage[sizeof(DvzPanelView3DState) + 8];
    DvzPanelView3DState* shifted = (DvzPanelView3DState*)(void*)(storage + 8);
    AT(dvz_panel_view3d_state(panel, shifted));
    AT(memcmp(shifted->model_matrix, state.model_matrix, sizeof(state.model_matrix)) == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Project one world point with the panel's drawn MVP into logical figure pixels (top-left).
 */
static void _axes3d_drawn_px(DvzPanel* panel, const vec3 world, float out[2])
{
    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    mat4 vp = GLM_MAT4_IDENTITY_INIT;
    mat4 mvp_mat = GLM_MAT4_IDENTITY_INIT;
    glm_mat4_mul(mvp.proj, mvp.view, vp);
    glm_mat4_mul(vp, mvp.model, mvp_mat);
    vec4 clip = {0};
    glm_mat4_mulv(mvp_mat, (vec4){world[0], world[1], world[2], 1.0f}, clip);
    DvzRect plot = {0};
    dvz_panel_plot_rect_px(panel, &plot);
    // DATA visuals draw in the plot viewport (PANEL_LAYOUT plot viewport rule).
    out[0] = plot.x + (clip[0] / clip[3] + 1.0f) * 0.5f * plot.width;
    out[1] = plot.y + (1.0f - clip[1] / clip[3]) * 0.5f * plot.height;
}



/**
 * Independent oracle: the camera's lookat and perspective with an explicit viewport aspect.
 */
static void _axes3d_oracle_px(
    const DvzPanelView3DDesc* desc, const DvzRect* rect, float aspect, const vec3 world,
    float out[2])
{
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 proj = GLM_MAT4_IDENTITY_INIT;
    mat4 vp = GLM_MAT4_IDENTITY_INIT;
    vec3 eye = {desc->view.eye[0], desc->view.eye[1], desc->view.eye[2]};
    vec3 target = {desc->view.target[0], desc->view.target[1], desc->view.target[2]};
    vec3 up = {desc->view.up[0], desc->view.up[1], desc->view.up[2]};
    glm_lookat(eye, target, up, view);
    glm_perspective(
        desc->projection.fov_y, aspect, desc->projection.near_clip, desc->projection.far_clip,
        proj);
    glm_mat4_mul(proj, view, vp);
    vec4 clip = {0};
    glm_mat4_mulv(vp, (vec4){world[0], world[1], world[2], 1.0f}, clip);
    out[0] = rect->x + (clip[0] / clip[3] + 1.0f) * 0.5f * rect->width;
    out[1] = rect->y + (1.0f - clip[1] / clip[3]) * 0.5f * rect->height;
}



int test_axes3d_camera_aspect_follows_plot_rect(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    ANN(figure);
    // Offset, non-square panel.
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.08f, 0.06f, 0.62f, 0.84f});
    ANN(panel);
    DvzPanelView3DDesc desc = dvz_panel_view3d_desc();
    desc.view.eye[0] = 2.2f;
    desc.view.eye[1] = -2.4f;
    desc.view.eye[2] = 2.1f;
    desc.view.target[0] = 0.5f;
    desc.view.target[1] = 0.5f;
    desc.view.target[2] = 0.5f;
    desc.view.up[2] = 1.0f;
    desc.projection.type = DVZ_CAMERA_PERSPECTIVE;
    desc.projection.fov_y = 0.6f;
    desc.projection.near_clip = 0.05f;
    desc.projection.far_clip = 20.0f;
    AT(dvz_panel_set_view3d_desc(panel, &desc) == DVZ_OK);

    const vec3 corners[4] = {{0, 0, 0}, {1, 0, 1}, {0, 1, 1}, {1, 1, 0}};
    DvzRect panel_rect = {0};
    DvzRect plot = {0};
    _scene_panel_pixel_rect(
        panel, &panel_rect.x, &panel_rect.y, &panel_rect.width, &panel_rect.height);
    float got[2] = {0};
    float want[2] = {0};

    // Untitled: the plot rectangle is the panel, as before.
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AC(plot.height, panel_rect.height, 1e-4f);
    for (uint32_t i = 0; i < 4; i++)
    {
        _axes3d_drawn_px(panel, corners[i], got);
        _axes3d_oracle_px(&desc, &plot, plot.width / plot.height, corners[i], want);
        AC(got[0], want[0], 1e-3f);
        AC(got[1], want[1], 1e-3f);
    }

    // A title shrinks the plot rectangle from the top; the camera aspect follows it.
    DvzPanelTitleDesc tdesc = dvz_panel_title_desc();
    tdesc.text = "View3D title";
    DvzPanelTitle* title = dvz_panel_title(panel, &tdesc);
    ANN(title);
    float heights[3] = {0};
    const char* texts[3] = {"View3D title", "two\nlines", "three\nstacked\nlines"};
    for (uint32_t step = 0; step < 3; step++)
    {
        AT(dvz_panel_title_set_text(title, texts[step]) == DVZ_OK);
        AT(dvz_panel_plot_rect_px(panel, &plot));
        heights[step] = plot.height;
        AT(plot.height < panel_rect.height - 1.0f);
        AC(plot.y + plot.height, panel_rect.y + panel_rect.height, 1e-3f);
        AC(plot.width, panel_rect.width, 1e-4f);
        float max_old = 0.0f;
        for (uint32_t i = 0; i < 4; i++)
        {
            _axes3d_drawn_px(panel, corners[i], got);
            _axes3d_oracle_px(&desc, &plot, plot.width / plot.height, corners[i], want);
            AC(got[0], want[0], 1e-3f);
            AC(got[1], want[1], 1e-3f);
            // Negative control: the old whole-panel aspect misses the oracle.
            float old[2] = {0};
            _axes3d_oracle_px(&desc, &plot, panel_rect.width / panel_rect.height, corners[i], old);
            max_old = fmaxf(max_old, hypotf(old[0] - want[0], old[1] - want[1]));
        }
        AT(max_old > 1.0f);

        // The reported 3D state uses the matrices the panel draws with.
        DvzPanelView3DState state = {0};
        AT(dvz_panel_view3d_state(panel, &state));
        DvzMVP drawn = {0};
        _scene_panel_apply_mvp(panel, &drawn);
        for (uint32_t c = 0; c < 4; c++)
            for (uint32_t r = 0; r < 4; r++)
                AC(state.projection_matrix[c][r], drawn.proj[c][r], 1e-6f);
        AC(drawn.proj[1][1] / drawn.proj[0][0], plot.width / plot.height, 1e-5f);
    }
    // Taller title bands give shorter plots.
    AT(heights[1] < heights[0] - 1.0f);
    AT(heights[2] < heights[1] - 1.0f);

    // A figure resize keeps the camera on the new plot rectangle.
    AT(dvz_figure_resize(figure, 900, 420) == DVZ_OK);
    AT(dvz_panel_plot_rect_px(panel, &plot));
    _axes3d_drawn_px(panel, corners[1], got);
    _axes3d_oracle_px(&desc, &plot, plot.width / plot.height, corners[1], want);
    AC(got[0], want[0], 1e-3f);
    AC(got[1], want[1], 1e-3f);

    // Removing the title restores the whole-panel plot and aspect.
    dvz_panel_title_destroy(title);
    _scene_panel_pixel_rect(
        panel, &panel_rect.x, &panel_rect.y, &panel_rect.width, &panel_rect.height);
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AC(plot.height, panel_rect.height, 1e-4f);
    DvzMVP drawn = {0};
    _scene_panel_apply_mvp(panel, &drawn);
    AC(drawn.proj[1][1] / drawn.proj[0][0], panel_rect.width / panel_rect.height, 1e-5f);

    dvz_scene_destroy(scene);
    return 0;
}



int test_axes3d_ortho_bounds_ignore_title_aspect(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    // Explicit orthographic bounds own the projection: a title moves the viewport, not the box.
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzPanel* panel = _axes3d_test_panel(scene, true);
    ANN(panel);
    DvzCamera* camera = dvz_panel_camera(panel);
    ANN(camera);
    AT(dvz_camera_set_orthographic_bounds(camera, -1.6f, 1.6f, -1.1f, 1.1f, 0.05f, 50.0f) ==
       DVZ_OK);
    DvzMVP before = {0};
    _scene_panel_apply_mvp(panel, &before);
    DvzPanelTitleDesc tdesc = dvz_panel_title_desc();
    tdesc.text = "ortho";
    DvzPanelTitle* title = dvz_panel_title(panel, &tdesc);
    ANN(title);
    DvzMVP after = {0};
    _scene_panel_apply_mvp(panel, &after);
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            AC(after.proj[c][r], before.proj[c][r], 1e-7f);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Suite                                                                                        */
/*************************************************************************************************/

int test_scene_axes3d(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,axes3d";
    TST_MODULE(suite, "scene");
    TST_GROUP("axes3d");
    TST_CASE(test_axes3d_data_box_desc_and_layout);
    TST_CASE(test_axes3d_data_box_set_get_clear);
    TST_CASE(test_axes3d_data_box_refusals_keep_panel);
    TST_CASE(test_axes3d_data_box_matches_w3_transform);
    TST_CASE(test_axes3d_data_box_drives_attachment_mvp);
    TST_CASE(test_axes3d_view3d_state_includes_arcball);
    TST_CASE(test_axes3d_camera_aspect_follows_plot_rect);
    TST_CASE(test_axes3d_ortho_bounds_ignore_title_aspect);
    return 0;
}
