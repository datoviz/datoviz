/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 3D axes selection rule (axes3d_far_panes_v1)                                          */
/*************************************************************************************************/

/*
 * C port of docs-campaign/t-axes3d/axes3d_far_panes_v1_reference.py (amendments A-D). The rule
 * is stateless: per camera, viewport and limits it chooses for each axis the far face (pane), the
 * tick edge, the outward screen vector, the axis-label angle, the auto tick target and whether
 * tick labels hide. Z is chosen first because the X/Y choice rejects edges that run along it.
 * Conformance with the reference is tested on its logged views and on a rotation sweep.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_assertions.h"
#include "axes3d_internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define AXES3D_PI 3.14159265358979323846


static void _axes3d_mul(const double m[4][4], const double p[3], double out[4])
{
    for (uint32_t r = 0; r < 4; r++)
        out[r] = m[0][r] * p[0] + m[1][r] * p[1] + m[2][r] * p[2] + m[3][r];
}


/**
 * Return a box point: per axis, the lo or hi limit, or the mid value.
 *
 * @param limits box limits
 * @param sides per axis 0 (lo), 1 (hi) or -1 (mid)
 * @param out output point
 */
static void _axes3d_point(const double limits[3][2], const int sides[3], double out[3])
{
    for (uint32_t i = 0; i < 3; i++)
        out[i] = sides[i] < 0 ? 0.5 * (limits[i][0] + limits[i][1]) : limits[i][sides[i]];
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Fold a counter-clockwise screen angle into (-75, 105] degrees.
 *
 * @param deg angle in degrees
 * @return folded angle
 */
double _axes3d_fold_label_angle(double deg)
{
    if (!isfinite(deg))
        return 0.0;
    deg = fmod(deg, 180.0);
    while (deg > DVZ_AXES3D_LABEL_FOLD_LO_DEG + 180.0)
        deg -= 180.0;
    while (deg <= DVZ_AXES3D_LABEL_FOLD_LO_DEG)
        deg += 180.0;
    return deg;
}


/**
 * Return the text anchor of a tick label: the side or corner of the box facing the edge.
 *
 * @param outward unit outward vector, y down
 * @param out anchor in box units (0..1, y down)
 */
void _axes3d_tick_label_anchor(const double outward[2], float out[2])
{
    ANN(outward);
    ANN(out);
    double m = fmax(fabs(outward[0]), fabs(outward[1]));
    if (!(m > 0.0))
    {
        out[0] = 0.5f;
        out[1] = 0.5f;
        return;
    }
    out[0] = (float)(0.5 - 0.5 * outward[0] / m);
    out[1] = (float)(0.5 - 0.5 * outward[1] / m);
}


/**
 * Pre-rotate a screen offset for a text backend that rotates offsets with the glyphs.
 *
 * @param offset offset in pixels
 * @param angle_deg text angle in degrees
 * @param out rotated offset
 */
void _axes3d_counter_rotate_offset(const double offset[2], double angle_deg, double out[2])
{
    double t = angle_deg * AXES3D_PI / 180.0;
    double c = cos(t);
    double s = sin(t);
    double x = offset[0];
    double y = offset[1];
    out[0] = c * x - s * y;
    out[1] = s * x + c * y;
}


/**
 * Return the distance in pixels from the tick-edge midpoint to the centre of the axis label.
 *
 * @param outward unit outward vector, y down
 * @param angle_deg axis-label angle, counter-clockwise
 * @param label_w axis label width
 * @param label_h axis label height (size)
 * @param tick_label_w widest tick label width
 * @param tick_label_h tick label height (size)
 * @param tick_length tick length
 * @param tick_gap gap between tick end and tick label
 * @param label_gap gap between tick labels and axis label
 * @return the distance
 */
double _axes3d_axis_label_distance(
    const double outward[2], double angle_deg, double label_w, double label_h, double tick_label_w,
    double tick_label_h, double tick_length, double tick_gap, double label_gap)
{
    double ox = outward[0];
    double oy = outward[1];
    double ext = tick_label_w * fabs(ox) + tick_label_h * fabs(oy);
    double t = angle_deg * AXES3D_PI / 180.0;
    double tx = cos(t);
    double ty = -sin(t);
    double half = 0.5 * (label_w * fabs(tx * ox + ty * oy) + label_h * fabs(-ty * ox + tx * oy));
    return tick_length + tick_gap + ext + label_gap + half;
}


/**
 * Project a DATA point to viewport pixels (y down).
 *
 * @param input rule input
 * @param p DATA point
 * @param out pixel position
 * @return whether the point projects to a finite position
 */
bool _axes3d_project_px(const DvzAxes3DRuleInput* input, const double p[3], double out[2])
{
    double c[4] = {0};
    _axes3d_mul(input->data_to_clip, p, c);
    if (!isfinite(c[3]) || c[3] == 0.0)
        return false;
    double nx = c[0] / c[3];
    double ny = c[1] / c[3];
    out[0] = (nx + 1.0) * 0.5 * input->viewport_px[0];
    out[1] = (1.0 - ny) * 0.5 * input->viewport_px[1];
    return isfinite(out[0]) && isfinite(out[1]);
}


/**
 * Return the camera-forward depth of a DATA point (larger is farther).
 *
 * @param input rule input
 * @param p DATA point
 * @return the depth
 */
double _axes3d_depth(const DvzAxes3DRuleInput* input, const double p[3])
{
    double e[4] = {0};
    _axes3d_mul(input->data_to_eye, p, e);
    return -e[2];
}


/**
 * Return the perspective eye position in DATA coordinates.
 *
 * The eye is the eye-space origin. An orthographic projection (clip w independent of the point)
 * has no finite eye position for this purpose, and a singular DATA-to-eye matrix has none either.
 *
 * @param input rule input
 * @param out eye position in DATA coordinates
 * @return whether the projection is perspective and the eye position is finite
 */
bool _axes3d_perspective_eye(const DvzAxes3DRuleInput* input, double out[3])
{
    ANN(input);
    ANN(out);
    const double(*m)[4] = input->data_to_eye;
    const double(*c)[4] = input->data_to_clip;
    double w_lin = fabs(c[0][3]) + fabs(c[1][3]) + fabs(c[2][3]);
    double z_lin = fabs(m[0][2]) + fabs(m[1][2]) + fabs(m[2][2]);
    if (!(w_lin > 1e-9 * z_lin))
        return false;
    // Solve A p = -t with A the linear part (column-major) and t the translation.
    double a[3][3], t[3];
    for (uint32_t r = 0; r < 3; r++)
    {
        for (uint32_t col = 0; col < 3; col++)
            a[r][col] = m[col][r];
        t[r] = -m[3][r];
    }
    double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                 a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                 a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!isfinite(det) || det == 0.0)
        return false;
    for (uint32_t k = 0; k < 3; k++)
    {
        double b[3][3];
        memcpy(b, a, sizeof(b));
        for (uint32_t r = 0; r < 3; r++)
            b[r][k] = t[r];
        double dk = b[0][0] * (b[1][1] * b[2][2] - b[1][2] * b[2][1]) -
                    b[0][1] * (b[1][0] * b[2][2] - b[1][2] * b[2][0]) +
                    b[0][2] * (b[1][0] * b[2][1] - b[1][1] * b[2][0]);
        out[k] = dk / det;
        if (!isfinite(out[k]))
            return false;
    }
    return true;
}


/**
 * Run the axes3d_far_panes_v1 selection.
 *
 * @param input camera-side input
 * @param out per-axis selection (x, y, z)
 * @return DVZ_AXES3D_STATUS_OK, BEHIND_CAMERA or DEGENERATE
 */
uint32_t _axes3d_rule_select(const DvzAxes3DRuleInput* input, DvzAxes3DRuleAxis out[3])
{
    ANN(input);
    ANN(out);
    memset(out, 0, 3 * sizeof(DvzAxes3DRuleAxis));
    if (!(input->viewport_px[0] > 0.0) || !(input->viewport_px[1] > 0.0) ||
        !isfinite(input->viewport_px[0]) || !isfinite(input->viewport_px[1]))
        return DVZ_AXES3D_STATUS_DEGENERATE;
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            if (!isfinite(input->data_to_eye[c][r]) || !isfinite(input->data_to_clip[c][r]))
                return DVZ_AXES3D_STATUS_DEGENERATE;
    for (uint32_t i = 0; i < 3; i++)
        if (!isfinite(input->limits[i][0]) || !isfinite(input->limits[i][1]) ||
            !(input->limits[i][0] < input->limits[i][1]))
            return DVZ_AXES3D_STATUS_DEGENERATE;

    // Every corner must be in front of the camera.
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2; j++)
            for (int k = 0; k < 2; k++)
            {
                int sides[3] = {i, j, k};
                double corner[3] = {0};
                _axes3d_point(input->limits, sides, corner);
                double depth = _axes3d_depth(input, corner);
                if (!isfinite(depth))
                    return DVZ_AXES3D_STATUS_DEGENERATE;
                if (depth <= 0.0)
                    return DVZ_AXES3D_STATUS_BEHIND_CAMERA;
            }

    double centre_px[2] = {0};
    {
        int mid[3] = {-1, -1, -1};
        double centre[3] = {0};
        _axes3d_point(input->limits, mid, centre);
        if (!_axes3d_project_px(input, centre, centre_px))
            return DVZ_AXES3D_STATUS_DEGENERATE;
    }

    // Perspective correction (native amendment of the reference rule): when the eye lies outside
    // the slab lo <= x_i <= hi of an axis, the far pane is the geometric back face, the one on the
    // other side of the box from the eye. Forward depth alone picks the face that faces the eye
    // when the camera target is panned away from the box centre. With a centred target, the eye
    // is outside the slab exactly when forward depth already picks that face, so centred views
    // are unchanged. Inside the slab, and in orthographic projection, forward depth decides.
    double eye[3] = {0};
    const bool has_eye = _axes3d_perspective_eye(input, eye);
    uint32_t far[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        if (has_eye && eye[i] > input->limits[i][1])
        {
            far[i] = 0u;
            continue;
        }
        if (has_eye && eye[i] < input->limits[i][0])
        {
            far[i] = 1u;
            continue;
        }
        int lo[3] = {-1, -1, -1};
        int hi[3] = {-1, -1, -1};
        lo[i] = 0;
        hi[i] = 1;
        double plo[3] = {0};
        double phi[3] = {0};
        _axes3d_point(input->limits, lo, plo);
        _axes3d_point(input->limits, hi, phi);
        // A tie selects lo. Exact ties (cardinal views) must not depend on rounding, so depths
        // within a relative 1e-9 count as equal.
        double dlo = _axes3d_depth(input, plo);
        double dhi = _axes3d_depth(input, phi);
        double tol = 1e-9 * fmax(fabs(dlo), fabs(dhi));
        far[i] = dhi - dlo > tol ? 1u : 0u;
    }

    // Z first: the X/Y choice rejects edges that run along the Z tick edge.
    const uint32_t order[3] = {2, 0, 1};
    for (uint32_t oi = 0; oi < 3; oi++)
    {
        uint32_t i = order[oi];
        uint32_t b = i == 0 ? 1u : 0u;
        uint32_t c = i == 2 ? 1u : 2u;
        typedef struct
        {
            double score;
            uint32_t sb, sc;
            double mid[2];
            double p0[2], p1[2];
        } Cand;
        Cand cands[2] = {0};
        const uint32_t sb_list[2] = {far[b], 1u - far[b]};
        const uint32_t sc_list[2] = {1u - far[c], far[c]};
        for (uint32_t k = 0; k < 2; k++)
        {
            int s_lo[3] = {0};
            int s_hi[3] = {0};
            s_lo[b] = s_hi[b] = (int)sb_list[k];
            s_lo[c] = s_hi[c] = (int)sc_list[k];
            s_lo[i] = 0;
            s_hi[i] = 1;
            double q0[3] = {0};
            double q1[3] = {0};
            _axes3d_point(input->limits, s_lo, q0);
            _axes3d_point(input->limits, s_hi, q1);
            Cand* cand = &cands[k];
            cand->sb = sb_list[k];
            cand->sc = sc_list[k];
            if (!_axes3d_project_px(input, q0, cand->p0) ||
                !_axes3d_project_px(input, q1, cand->p1))
                return DVZ_AXES3D_STATUS_DEGENERATE;
            cand->mid[0] = 0.5 * (cand->p0[0] + cand->p1[0]);
            cand->mid[1] = 0.5 * (cand->p0[1] + cand->p1[1]);
            // Z: leftmost midpoint; X and Y: lowest midpoint on screen (largest y, y down).
            cand->score = i == 2 ? -cand->mid[0] : cand->mid[1];
        }
        if (i != 2)
        {
            const DvzAxes3DRuleAxis* z = &out[2];
            double zdx = z->edge_px[1][0] - z->edge_px[0][0];
            double zdy = z->edge_px[1][1] - z->edge_px[0][1];
            double zlen = hypot(zdx, zdy);
            if (zlen >= DVZ_AXES3D_COLLINEAR_MIN_Z_PX)
            {
                double zd[2] = {zdx / zlen, zdy / zlen};
                // The other horizontal axis: both edges hold it fixed, so equal sides on it
                // means the X/Y edge shares a box corner with the Z tick edge.
                uint32_t k_axis = 1u - i;
                // Z edge sides: edge_side[0] is on axis 0 (x), edge_side[1] on axis 1 (y).
                uint32_t z_side = z->edge_side[k_axis];
                double cos_max = cos(DVZ_AXES3D_COLLINEAR_MAX_DEG * AXES3D_PI / 180.0);
                for (uint32_t k = 0; k < 2; k++)
                {
                    Cand* cand = &cands[k];
                    // Candidate sides: sb on axis b, sc on axis c; k_axis is b for X (b = 1)
                    // and b for Y (b = 0).
                    uint32_t cand_side = k_axis == b ? cand->sb : cand->sc;
                    double dx = cand->p1[0] - cand->p0[0];
                    double dy = cand->p1[1] - cand->p0[1];
                    double n = fmax(hypot(dx, dy), 1e-9);
                    double cosv = fabs((dx * zd[0] + dy * zd[1]) / n);
                    if (cand_side == z_side && cosv > cos_max)
                        cand->score -= 1e6; // rejected unless both candidates are
                }
            }
        }
        // A tie keeps the first candidate; scores within 1e-9 px count as equal.
        const Cand* best = cands[0].score >= cands[1].score - 1e-9 ? &cands[0] : &cands[1];
        DvzAxes3DRuleAxis* axis = &out[i];
        axis->far_side = far[i];
        axis->edge_side[0] = best->sb;
        axis->edge_side[1] = best->sc;
        axis->tick_edge = best->sb | (best->sc << 1);
        memcpy(axis->edge_px[0], best->p0, sizeof(best->p0));
        memcpy(axis->edge_px[1], best->p1, sizeof(best->p1));
        double ox = best->mid[0] - centre_px[0];
        double oy = best->mid[1] - centre_px[1];
        double on = hypot(ox, oy);
        if (on >= DVZ_AXES3D_OUTWARD_MIN_PX)
        {
            axis->outward_px[0] = ox / on;
            axis->outward_px[1] = oy / on;
        }
        else
        {
            axis->outward_px[0] = i == 2 ? -1.0 : 0.0;
            axis->outward_px[1] = i == 2 ? 0.0 : 1.0;
        }
        double dx = best->p1[0] - best->p0[0];
        double dy = best->p1[1] - best->p0[1];
        double length = hypot(dx, dy);
        axis->edge_length_px = length;
        axis->label_angle_deg =
            length < 1.0 ? 0.0 : _axes3d_fold_label_angle(atan2(-dy, dx) * 180.0 / AXES3D_PI);
        double target = fmin(
            fmax(length / DVZ_AXES3D_PX_PER_TICK, (double)DVZ_AXES3D_TICK_TARGET_MIN),
            (double)DVZ_AXES3D_TICK_TARGET_MAX);
        axis->tick_target = (uint32_t)target;
        axis->labels_hidden = length < DVZ_AXES3D_MIN_LABEL_EDGE_PX;
    }
    return DVZ_AXES3D_STATUS_OK;
}


/**
 * Greedy, stateless label cull: keep a candidate box unless it overlaps a box already kept.
 *
 * Boxes are tested in order. Non-candidate entries (axis labels) are never culled and do not
 * block later boxes.
 *
 * @param boxes boxes as x0, y0, x1, y1
 * @param candidate whether each entry takes part in the cull
 * @param count number of boxes
 * @param kept output: whether each box is kept
 * @return number of culled candidate boxes
 */
uint32_t
_axes3d_cull_boxes(const float (*boxes)[4], const bool* candidate, uint32_t count, bool* kept)
{
    uint32_t culled = 0;
    for (uint32_t k = 0; k < count; k++)
    {
        kept[k] = true;
        if (!candidate[k])
            continue;
        for (uint32_t q = 0; q < k; q++)
        {
            if (!candidate[q] || !kept[q])
                continue;
            if (boxes[k][0] < boxes[q][2] && boxes[q][0] < boxes[k][2] &&
                boxes[k][1] < boxes[q][3] && boxes[q][1] < boxes[k][3])
            {
                kept[k] = false;
                culled++;
                break;
            }
        }
    }
    return culled;
}
