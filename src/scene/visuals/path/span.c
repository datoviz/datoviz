/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope projection bound, span planner, limits and ABI                                 */
/*************************************************************************************************/

/*
 * Precision model. The vertex shader evaluates proj * view * model * p with the stored float32
 * matrices, in any association, fused or not. The compute binning evaluates fl(x * a + c) with
 * float32 coefficients. The planner predicts s(x) = alpha * x + beta in double from the same
 * stored matrices and bounds, for every finite row, the distance from s(x) to any position the
 * GPU may produce:
 *
 * - e_coef: double rounding of the composed coefficients and of s(x) itself, plus any
 *   off-diagonal leakage hidden by that rounding;
 * - e_draw: the whole-chain float32 bound ((1 + g4)^3 - 1) * (|P| |V| |M| |p|), with g4 the
 *   4-term dot-product constant for a faithful rounding unit 2^-23 (round to nearest or toward
 *   zero), plus flush-to-zero, the float32 viewport transform and 1/32 px subpixel snapping
 *   (subPixelPrecisionBits >= 4);
 * - e_bin: the float32 binning evaluation and the rounding of a and c.
 *
 * Flush-to-zero. A GPU may flush subnormal results (FTZ) and inputs (DAZ). Any association of
 * P * V * M * p computes products of contiguous sub-chains, such as P * V, V * M, M * p or
 * V * M * p. A flushed entry of a sub-chain S carries an absolute error below 8 * 2^-126 (four
 * products and three sums of one dot product), and later factors amplify it: the error reaches
 * clip space as |L| (8 * 2^-126 * J) |R| |p|, with L the factors left of S, R those right of
 * it and J the all-ones matrix. e_draw adds that term for every contiguous sub-chain, and for a
 * flushed input entry of P, V, M or p, scaled by (1 + k) for the rounding of later products. A
 * tiny view scale followed by a huge model scale therefore no longer hides a flushed P * V.
 *
 * Overflow. A sub-chain product may overflow float32 even when the composed transform does
 * not, for example a huge V * M undone by a tiny P. Every absolute sub-chain product, with and
 * without |p|, must stay below 2^127; otherwise the view is refused with PRECISION_LIMIT and an
 * unbounded detail.
 *
 * |p| uses the series extents (max |x|, |y|, |z| over finite rows), so the bound is one constant
 * per series and view and the span predicates stay monotone. Bounds above 0.5 px are rejected
 * with PRECISION_LIMIT rather than approximated. The bound is conservative, not tight.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/envelope_core.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define ENV_U32       (1.0 / 8388608.0)            /* 2^-23: faithful float32 rounding unit */
#define ENV_U64       (1.0 / 9007199254740992.0)   /* 2^-53 */
#define ENV_F32_TINY  1.1754943508222875e-38       /* 2^-126 */
#define ENV_F32_RANGE 1.7014118346046923e+38       /* 2^127: sub-chain products stay below */
#define ENV_FTZ_DOT   8.0                          /* flushed terms of one 4-term dot product */
#define ENV_SNAP_PX   (1.0 / 32.0)
#define ENV_MAX_ROWS  2147483646ull                /* 2^31 - 2: sentinel and cap flag stay free */
#define ENV_PORTABLE_BUFFER  (256ull << 20)
#define ENV_PORTABLE_BINDING (128ull << 20)
#define ENV_DOMAIN_LIMIT     INT64_C(2147483646)   /* domain edges are stored as int32 */
#define ENV_MAX_SLOTS        ((1ull << 30) - 1)    /* 4 S instances fit a uint32 count */



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return one entry of a stored column-major matrix.
 *
 * @param m the matrix, m[column][row]
 * @param row the row
 * @param col the column
 * @return the entry as a double
 */
static double _env_at(const float m[4][4], uint32_t row, uint32_t col)
{
    return (double)m[col][row];
}



/**
 * Multiply two row-major double matrices.
 *
 * @param a left factor
 * @param b right factor
 * @param out output product, may not alias the inputs
 */
static void _env_mul(double a[4][4], double b[4][4], double out[4][4])
{
    for (uint32_t r = 0; r < 4; r++)
    {
        for (uint32_t c = 0; c < 4; c++)
        {
            double sum = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                sum += a[r][k] * b[k][c];
            out[r][c] = sum;
        }
    }
}



/**
 * Load a stored matrix as row-major doubles, optionally as absolute values.
 *
 * @param m stored matrix, m[column][row]
 * @param absolute whether to take absolute values
 * @param out output row-major matrix
 */
static void _env_load(const float m[4][4], bool absolute, double out[4][4])
{
    for (uint32_t r = 0; r < 4; r++)
        for (uint32_t c = 0; c < 4; c++)
            out[r][c] = absolute ? fabs(_env_at(m, r, c)) : _env_at(m, r, c);
}



/**
 * Multiply a row-major double matrix by a vector.
 *
 * @param a the matrix
 * @param v the vector
 * @param out output vector, may not alias `v`
 */
static void _env_mul_vec(double a[4][4], const double v[4], double out[4])
{
    for (uint32_t r = 0; r < 4; r++)
        out[r] = a[r][0] * v[0] + a[r][1] * v[1] + a[r][2] * v[2] + a[r][3] * v[3];
}



/**
 * Return the largest entry of a nonnegative matrix, or infinity when one is not finite.
 *
 * @param a the matrix
 * @return the largest entry
 */
static double _env_max(double a[4][4])
{
    double out = 0.0;
    for (uint32_t r = 0; r < 4; r++)
        for (uint32_t c = 0; c < 4; c++)
            out = isfinite(a[r][c]) ? fmax(out, a[r][c]) : INFINITY;
    return out;
}



/**
 * Return the largest entry of a nonnegative vector, or infinity when one is not finite.
 *
 * @param v the vector
 * @return the largest entry
 */
static double _env_max_vec(const double v[4])
{
    double out = 0.0;
    for (uint32_t r = 0; r < 4; r++)
        out = isfinite(v[r]) ? fmax(out, v[r]) : INFINITY;
    return out;
}



/**
 * Return whether a stored matrix is finite with an exact affine last row.
 *
 * With every factor affine, the clip w is exactly 1 and the perspective divide is exact.
 *
 * @param m stored matrix
 * @return whether the matrix is a finite affine transform
 */
static bool _env_affine(const float m[4][4])
{
    for (uint32_t r = 0; r < 4; r++)
        for (uint32_t c = 0; c < 4; c++)
            if (!isfinite(m[c][r]))
                return false;
    return m[0][3] == 0.0f && m[1][3] == 0.0f && m[2][3] == 0.0f && m[3][3] == 1.0f;
}



/**
 * Convert a pixel error to saturated micro-pixels for diagnostics.
 *
 * @param px error in pixels
 * @return micro-pixels, saturated
 */
static uint64_t _env_micro_px(double px)
{
    double micro = ceil(px * 1e6);
    if (!(micro >= 0.0))
        return UINT64_MAX;
    return micro >= 1.8e19 ? UINT64_MAX : (uint64_t)micro;
}



/**
 * Return a verdict with a reason and details.
 *
 * @param reason the reason
 * @param d0 first detail
 * @param d1 second detail
 * @return the verdict
 */
static DvzPathEnvelopeVerdict _env_verdict(DvzPathLineReason reason, uint64_t d0, uint64_t d1)
{
    DvzPathEnvelopeVerdict v = {.reason = reason};
    v.detail[0] = d0;
    v.detail[1] = d1;
    return v;
}



/*
 * Index-ordered run members with x-read counting. The planner never projects every row: it
 * bisects the run table on run end or start values, then one run.
 */
typedef struct EnvMembers
{
    DvzPathSeriesIndex* index;
    const float* position;
    double alpha;
    double beta;
    double e;
    double edge;
    int kind; /* 0: s + e >= edge, 1: s - e <= edge */
} EnvMembers;



/**
 * Evaluate the monotone member predicate on one row.
 *
 * @param m the member context
 * @param row the row
 * @return the predicate
 */
static bool _env_pred(EnvMembers* m, uint64_t row)
{
    m->index->probes++;
    double s = m->alpha * (double)m->position[3 * row] + m->beta;
    return m->kind == 0 ? s + m->e >= m->edge : s - m->e <= m->edge;
}



/**
 * Find the first member whose predicate holds; it goes false to true in index order.
 *
 * @param m the member context
 * @param out_row output row
 * @param out_run output run
 * @return whether such a member exists
 */
static bool _env_first_true(EnvMembers* m, uint64_t* out_row, uint64_t* out_run)
{
    const DvzPathSeriesIndex* idx = m->index;
    uint64_t lo = 0;
    uint64_t hi = idx->run_count;
    while (lo < hi)
    {
        uint64_t mid = lo + (hi - lo) / 2;
        if (_env_pred(m, idx->run_end[mid] - 1))
            hi = mid;
        else
            lo = mid + 1;
    }
    if (lo == idx->run_count)
        return false;
    uint64_t a = idx->run_start[lo];
    uint64_t b = idx->run_end[lo] - 1;
    while (a < b)
    {
        uint64_t mid = a + (b - a) / 2;
        if (_env_pred(m, mid))
            b = mid;
        else
            a = mid + 1;
    }
    *out_row = a;
    *out_run = lo;
    return true;
}



/**
 * Find the last member whose predicate holds; it goes true to false in index order.
 *
 * @param m the member context
 * @param out_row output row
 * @param out_run output run
 * @return whether such a member exists
 */
static bool _env_last_true(EnvMembers* m, uint64_t* out_row, uint64_t* out_run)
{
    const DvzPathSeriesIndex* idx = m->index;
    // Search over runs r in [0, count): last r whose first member satisfies the predicate.
    uint64_t lo = 0;
    uint64_t hi = idx->run_count; /* answer + 1 lies in [lo, hi] */
    while (lo < hi)
    {
        uint64_t mid = lo + (hi - lo) / 2;
        if (_env_pred(m, idx->run_start[mid]))
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0)
        return false;
    uint64_t r = lo - 1;
    uint64_t a = idx->run_start[r];
    uint64_t b = idx->run_end[r] - 1;
    while (a < b)
    {
        uint64_t mid = a + (b - a + 1) / 2;
        if (_env_pred(m, mid))
            a = mid;
        else
            b = mid - 1;
    }
    *out_row = a;
    *out_run = r;
    return true;
}



/**
 * Return the number of 128-invocation groups for a 2D dispatch, or zero when it cannot fit.
 *
 * @param count invocation count
 * @param max_dim workgroups per dimension
 * @return whether the dispatch fits
 */
static bool _env_dispatch_fits(uint64_t count, uint32_t max_dim)
{
    uint64_t groups = (count + DVZ_PATH_ENVELOPE_WORKGROUP - 1) / DVZ_PATH_ENVELOPE_WORKGROUP;
    uint64_t gx = groups < max_dim ? groups : max_dim;
    gx = gx > 0 ? gx : 1;
    uint64_t gy = (groups + gx - 1) / gx;
    return gy <= max_dim;
}



/**
 * Return the greatest common divisor of two positive integers.
 *
 * @param a first value
 * @param b second value
 * @return the gcd
 */
static uint64_t _env_gcd(uint64_t a, uint64_t b)
{
    while (b != 0)
    {
        uint64_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the portable device floor: WebGPU defaults intersected with Vulkan minimums.
 *
 * @return the limits
 */
DvzPathEnvelopeLimits _path_envelope_portable_limits(void)
{
    DvzPathEnvelopeLimits limits = {
        .max_buffer_size = ENV_PORTABLE_BUFFER,
        .max_storage_binding = ENV_PORTABLE_BINDING,
        .storage_align = 256,
        .max_workgroups_per_dim = 65535,
        .max_storage_buffers_per_stage = 4,
    };
    return limits;
}



/**
 * Resolve the screen affines of one view and bound every GPU projection error.
 *
 * @param view the attachment view, with the stored float32 matrices
 * @param index the series index, for the data extents
 * @param out output affines and bounds, filled on PRECISION_LIMIT except when a sub-chain
 *            product can overflow float32, which leaves them zero with unbounded details
 * @return NONE, UNSUPPORTED_TRANSFORM, UNSUPPORTED_VIEW or PRECISION_LIMIT
 */
DvzPathEnvelopeVerdict _path_envelope_projection(
    const DvzPathEnvelopeView* view, const DvzPathSeriesIndex* index,
    DvzPathEnvelopeProjection* out)
{
    ANN(view);
    ANN(index);
    ANN(out);
    dvz_memset(out, sizeof(DvzPathEnvelopeProjection), 0, sizeof(DvzPathEnvelopeProjection));
    if (!_env_affine(view->model) || !_env_affine(view->view) || !_env_affine(view->proj))
        return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM, 1, 0);
    double half_w = 0.5 * view->viewport_width;
    double half_h = 0.5 * view->viewport_height;
    if (!isfinite(view->viewport_x) || !isfinite(view->viewport_y) || !(half_w > 0.0) ||
        !(half_h > 0.0) || !isfinite(half_w) || !isfinite(half_h) ||
        !(view->right > view->left))
        return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, 0, 0);

    double m[4][4];
    double v[4][4];
    double p[4][4];
    double am[4][4];
    double av[4][4];
    double ap[4][4];
    double tmp[4][4];
    double comp[4][4];
    double pv_abs[4][4];
    double vm_abs[4][4];
    double chain_abs[4][4];
    _env_load(view->model, false, m);
    _env_load(view->view, false, v);
    _env_load(view->proj, false, p);
    _env_load(view->model, true, am);
    _env_load(view->view, true, av);
    _env_load(view->proj, true, ap);
    _env_mul(v, m, tmp);
    _env_mul(p, tmp, comp);
    _env_mul(ap, av, pv_abs);
    _env_mul(av, am, vm_abs);
    _env_mul(pv_abs, am, chain_abs);

    // Separable rows: x from x, y from y, depth from z only. Zero entries of the composed
    // product must be exact; rounding-hidden leakage is bounded below.
    if (comp[0][1] != 0.0 || comp[0][2] != 0.0 || comp[1][0] != 0.0 || comp[1][2] != 0.0 ||
        comp[2][0] != 0.0 || comp[2][1] != 0.0 || comp[0][0] == 0.0 || comp[1][1] == 0.0 ||
        !isfinite(comp[0][0]) || !isfinite(comp[0][3]) || !isfinite(comp[1][1]) ||
        !isfinite(comp[1][3]))
        return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM, 2, 0);

    const double X = index->x_abs_max;
    const double Y = index->y_abs_max;
    const double Z = index->z_abs_max;
    // |p| pushed through the absolute chain from the right: |M| |p|, |V| |M| |p|, and the whole.
    const double p_abs[4] = {X, Y, Z, 1.0};
    double mp[4];
    double vmp[4];
    double pvmp[4];
    _env_mul_vec(am, p_abs, mp);
    _env_mul_vec(av, mp, vmp);
    _env_mul_vec(ap, vmp, pvmp);
    // Every contiguous sub-chain product, with and without |p|, must stay in float32 range.
    double range = fmax(fmax(_env_max(pv_abs), _env_max(vm_abs)), _env_max(chain_abs));
    range = fmax(range, fmax(fmax(_env_max_vec(mp), _env_max_vec(vmp)), _env_max_vec(pvmp)));
    range = fmax(range, fmax(fmax(_env_max(am), _env_max(av)), _env_max(ap)));
    range = fmax(range, _env_max_vec(p_abs));
    if (!(range < ENV_F32_RANGE))
        return _env_verdict(DVZ_PATH_LINE_REASON_PRECISION_LIMIT, UINT64_MAX, UINT64_MAX);
    const double sum_p = X + Y + Z + 1.0;
    const double sum_mp = mp[0] + mp[1] + mp[2] + mp[3];
    const double sum_vmp = vmp[0] + vmp[1] + vmp[2] + vmp[3];
    // Double composition of two products of 4-term dot products.
    const double gd = 4.0 * ENV_U64 / (1.0 - 4.0 * ENV_U64);
    const double kd = (1.0 + gd) * (1.0 + gd) - 1.0;
    // Float32 chain of three products, any association, fused or not.
    const double gf = 4.0 * ENV_U32 / (1.0 - 4.0 * ENV_U32);
    const double kf = (1.0 + gf) * (1.0 + gf) * (1.0 + gf) - 1.0;

    double bounds[2] = {0.0, 0.0};
    for (uint32_t axis = 0; axis < 2; axis++)
    {
        const double half = axis == 0 ? half_w : half_h;
        const double origin = axis == 0 ? view->viewport_x : view->viewport_y;
        const uint32_t r = axis;
        const double scale = half * comp[r][r];
        const double offset = origin + half + half * comp[r][3];
        const double extent = axis == 0 ? X : Y;
        // |p| through the absolute chain, all columns: leakage paths through other axes count.
        const double abs_ndc =
            chain_abs[r][0] * X + chain_abs[r][1] * Y + chain_abs[r][2] * Z + chain_abs[r][3];
        // Double coefficients and the double evaluation of s.
        double e_scale = half * kd * chain_abs[r][r] + 2.0 * ENV_U64 * fabs(scale);
        double e_offset = half * kd * chain_abs[r][3] +
                          4.0 * ENV_U64 * (fabs(origin) + half + fabs(half * comp[r][3]));
        double e_leak = 0.0;
        for (uint32_t c = 0; c < 3; c++)
        {
            if (c == r)
                continue;
            double ext = c == 0 ? X : (c == 1 ? Y : Z);
            e_leak += half * kd * chain_abs[r][c] * ext;
        }
        double e_coef = e_scale * extent + e_offset + e_leak +
                        2.0 * ENV_U64 * (fabs(scale) * extent + fabs(offset));
        // Float32 chain, flush-to-zero, viewport transform and subpixel snapping.
        double p_row = ap[r][0] + ap[r][1] + ap[r][2] + ap[r][3];
        double pv_row = pv_abs[r][0] + pv_abs[r][1] + pv_abs[r][2] + pv_abs[r][3];
        double chain_row = chain_abs[r][0] + chain_abs[r][1] + chain_abs[r][2] + chain_abs[r][3];
        // Row r of |L| J |R| |p| for each flushed sub-chain or input, L left and R right of it.
        double amplified = sum_mp           /* P * V, then M and p */
                           + p_row * sum_p  /* V * M after P, then p */
                           + pv_row         /* M * p after P * V */
                           + sum_p          /* P * V * M, then p */
                           + p_row          /* V * M * p after P */
                           + 1.0            /* the clip vector */
                           + sum_vmp        /* inputs of P */
                           + p_row * sum_mp /* inputs of V */
                           + pv_row * sum_p /* inputs of M */
                           + chain_row;     /* inputs of p */
        double e_ftz = (1.0 + kf) * ENV_FTZ_DOT * ENV_F32_TINY * amplified;
        double e_draw = half * (kf * abs_ndc + e_ftz) +
                        2.0 * ENV_U32 * (half * abs_ndc + fabs(origin) + half) + ENV_SNAP_PX;
        double e_axis = e_coef + e_draw;
        if (axis == 0)
        {
            out->alpha = scale;
            out->beta = offset;
            out->a = (float)scale;
            out->c = (float)offset;
            out->e_coef = e_coef;
            out->e_draw = e_draw;
            out->e_ftz = half * e_ftz;
            // Compute binning fl(x * a + c) against the planner's s(x).
            double a32 = (double)out->a;
            double c32 = (double)out->c;
            // Flushed x * a and x + c results, and a flushed subnormal x.
            double e_bin = ENV_U32 * (2.0 + ENV_U32) * fabs(a32) * X + ENV_U32 * fabs(c32) +
                           fabs(a32 - scale) * X + fabs(c32 - offset) +
                           (2.0 + fabs(a32)) * ENV_F32_TINY;
            out->e_bin = e_bin;
            e_axis += e_bin;
        }
        else
        {
            out->gamma = scale;
            out->delta = offset;
        }
        bounds[axis] = e_axis;
    }
    out->e_x = bounds[0];
    out->e_y = bounds[1];

    if (!isfinite(out->alpha) || !isfinite(out->beta) || !isfinite(out->gamma) ||
        !isfinite(out->delta) || out->a == 0.0f || !isfinite(out->a) || !isfinite(out->c) ||
        !isfinite(out->e_x) || !isfinite(out->e_y) ||
        !isfinite(fabs(out->alpha) * X + fabs(out->beta)) ||
        !(fabs(out->alpha) * X + fabs(out->beta) < 3.0e38))
        return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, 1, 0);
    if (out->e_x > DVZ_PATH_ENVELOPE_PRECISION_MAX_PX ||
        out->e_y > DVZ_PATH_ENVELOPE_PRECISION_MAX_PX)
        return _env_verdict(
            DVZ_PATH_LINE_REASON_PRECISION_LIMIT, _env_micro_px(out->e_x),
            _env_micro_px(out->e_y));
    return _env_verdict(DVZ_PATH_LINE_REASON_NONE, 0, 0);
}



/**
 * Select the source span that can affect the envelope of one view, in O(log N) x reads.
 *
 * Let sigma be +1 when screen x increases with the source index. For sigma = +1, F is the first
 * run member with s + E >= left and G the last with s - E <= right; sigma = -1 mirrors the
 * edges. The span is [pred(F), succ(G)], the neighbouring run members, possibly in adjacent
 * runs. Every member before pred(F) is certainly in the source-first group and every member
 * after succ(G) certainly in the source-last group, so excluding them changes no retained
 * representative or segment. `left` and `right` bound the binned centerline domain; the caller
 * widens the clip domain by the stroke reach before planning.
 *
 * @param index the series index, x monotone
 * @param position packed xyz rows
 * @param projection the view projection and its bound
 * @param left first column of the domain
 * @param right one past the last column
 * @param out output span; `empty` when no member can reach the domain
 * @return false when the series is not monotone
 */
bool _path_envelope_find_span(
    DvzPathSeriesIndex* index, const float* position, const DvzPathEnvelopeProjection* projection,
    int64_t left, int64_t right, DvzPathEnvelopeSpan* out)
{
    ANN(index);
    ANN(projection);
    ANN(out);
    dvz_memset(out, sizeof(DvzPathEnvelopeSpan), 0, sizeof(DvzPathEnvelopeSpan));
    int direction = _path_series_direction(index);
    if (direction == 2)
        return false;
    out->sigma = (projection->alpha > 0.0 ? 1 : -1) * (direction != 0 ? direction : 1);
    out->empty = true;
    if (index->run_count == 0)
        return true;
    ANN(position);
    uint64_t probes_before = index->probes;

    EnvMembers first = {
        .index = index,
        .position = position,
        .alpha = projection->alpha,
        .beta = projection->beta,
        .e = projection->e_x,
    };
    EnvMembers last = first;
    if (out->sigma > 0)
    {
        first.kind = 0;
        first.edge = (double)left;
        last.kind = 1;
        last.edge = (double)right;
    }
    else
    {
        first.kind = 1;
        first.edge = (double)right;
        last.kind = 0;
        last.edge = (double)left;
    }
    uint64_t f_row = 0;
    uint64_t f_run = 0;
    uint64_t g_row = 0;
    uint64_t g_run = 0;
    bool has_f = _env_first_true(&first, &f_row, &f_run);
    bool has_g = _env_last_true(&last, &g_row, &g_run);
    out->probes = index->probes - probes_before;
    // Every member satisfies one predicate or both, so G >= pred(F). When G = pred(F), the two
    // members straddle the domain: one segment crosses it if they share a run, none otherwise.
    if (!has_f || !has_g || (g_row < f_row && g_run != f_run))
        return true;

    // pred(F) and succ(G) among run members, possibly in adjacent runs.
    if (f_row > index->run_start[f_run])
        f_row--;
    else if (f_run > 0)
    {
        f_run--;
        f_row = index->run_end[f_run] - 1;
    }
    if (g_row + 1 < index->run_end[g_run])
        g_row++;
    else if (g_run + 1 < index->run_count)
    {
        g_run++;
        g_row = index->run_start[g_run];
    }
    out->empty = false;
    out->p_lo = f_row;
    out->p_hi = g_row;
    out->r_lo = f_run;
    out->r_hi = g_run;
    out->span_samples = g_row - f_row + 1;
    out->span_runs = g_run - f_run + 1;
    return true;
}



/**
 * Plan one view: projection bound, limits, span, slots, capacity and windows.
 *
 * Every rejection happens here, before any allocation or GPU effect.
 *
 * @param index the series index, already eligible
 * @param position packed xyz rows
 * @param view the attachment view
 * @param limits device limits
 * @param old_capacity current slot capacity of the attachment, zero when none
 * @return the plan; `verdict.reason` is NONE when the envelope can draw
 */
DvzPathEnvelopePlan _path_envelope_plan_view(
    DvzPathSeriesIndex* index, const float* position, const DvzPathEnvelopeView* view,
    const DvzPathEnvelopeLimits* limits, uint64_t old_capacity)
{
    ANN(index);
    ANN(view);
    ANN(limits);
    DvzPathEnvelopePlan plan = {0};
    plan.verdict = _path_envelope_projection(view, index, &plan.projection);
    if (plan.verdict.reason != DVZ_PATH_LINE_REASON_NONE)
        return plan;

    const uint64_t binding = limits->max_storage_binding < limits->max_buffer_size
                                 ? limits->max_storage_binding
                                 : limits->max_buffer_size;
    plan.verdict = _path_envelope_check_series_limits(index, limits);
    if (plan.verdict.reason != DVZ_PATH_LINE_REASON_NONE)
        return plan;
    if (view->left > view->right || view->left < -ENV_DOMAIN_LIMIT ||
        view->right > ENV_DOMAIN_LIMIT)
    {
        // Views come from _path_envelope_domain(); anything else is refused, never narrowed.
        plan.verdict = _env_verdict(
            DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, UINT64_MAX, (uint64_t)ENV_DOMAIN_LIMIT);
        return plan;
    }

    if (!_path_envelope_find_span(
            index, position, &plan.projection, view->left, view->right, &plan.span))
    {
        plan.verdict = _env_verdict(
            DVZ_PATH_LINE_REASON_NON_MONOTONE_X, index->up, index->down);
        return plan;
    }
    if (plan.span.empty)
        return plan;

    plan.bins = (uint64_t)(view->right - view->left);
    plan.slots = plan.bins + 1 + plan.span.span_runs;
    uint64_t instance_slot_bytes =
        DVZ_PATH_ENVELOPE_INSTANCE_BYTES * DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT;
    uint64_t cap_max = binding / instance_slot_bytes;
    if (plan.slots > cap_max || plan.slots > ENV_MAX_SLOTS)
    {
        plan.verdict =
            _env_verdict(
                DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, plan.slots,
                cap_max < ENV_MAX_SLOTS ? cap_max : ENV_MAX_SLOTS);
        return plan;
    }
    if (plan.slots <= old_capacity)
        plan.capacity = old_capacity;
    else
    {
        uint64_t grown = old_capacity + (old_capacity + 1) / 2;
        uint64_t want = plan.slots > grown ? plan.slots : grown;
        plan.capacity = want < cap_max ? want : cap_max;
    }

    // Fixed window grid: K samples per window at offsets that are multiples of the alignment.
    uint64_t align = limits->storage_align > 0 ? limits->storage_align : 1;
    uint64_t quantum = align / _env_gcd(align, DVZ_PATH_ENVELOPE_POSITION_BYTES);
    uint64_t k = (limits->max_storage_binding / (DVZ_PATH_ENVELOPE_POSITION_BYTES * quantum)) *
                 quantum;
    if (k == 0)
    {
        plan.verdict = _env_verdict(
            DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, DVZ_PATH_ENVELOPE_POSITION_BYTES * quantum,
            limits->max_storage_binding);
        return plan;
    }
    plan.window_samples = k;
    plan.window_first = plan.span.p_lo / k;
    plan.window_count = plan.span.p_hi / k - plan.window_first + 1;
    plan.compute_passes = 3 * plan.window_count + 2;
    plan.submitted_instances = DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT * plan.slots;
    if (!_env_dispatch_fits(plan.slots, limits->max_workgroups_per_dim) ||
        !_env_dispatch_fits(plan.submitted_instances, limits->max_workgroups_per_dim) ||
        !_env_dispatch_fits(k, limits->max_workgroups_per_dim) ||
        limits->max_storage_buffers_per_stage < 4)
    {
        plan.verdict = _env_verdict(
            DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, plan.submitted_instances,
            limits->max_workgroups_per_dim);
        return plan;
    }
    plan.gpu_bytes = (DVZ_PATH_ENVELOPE_SLOT_BYTES + instance_slot_bytes) * plan.capacity +
                     DVZ_PATH_ENVELOPE_PARAM_STRIDE * (plan.window_count + 1);
    return plan;
}



/**
 * Check the view-independent resource limits of one envelope series.
 *
 * Row count, packed positions and the complete run table, which P1, P2 and P3 bind whole.
 * Every check happens before any allocation or GPU effect.
 *
 * @param index the series index
 * @param limits device limits of the emission
 * @return the verdict; RESOURCE_LIMIT states the size and the limit
 */
DvzPathEnvelopeVerdict _path_envelope_check_series_limits(
    const DvzPathSeriesIndex* index, const DvzPathEnvelopeLimits* limits)
{
    ANN(index);
    ANN(limits);
    const uint64_t n = index->point_count;
    const uint64_t binding = limits->max_storage_binding < limits->max_buffer_size
                                 ? limits->max_storage_binding
                                 : limits->max_buffer_size;
    if (n > ENV_MAX_ROWS)
        return _env_verdict(DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, n, ENV_MAX_ROWS);
    // n <= ENV_MAX_ROWS < 2^31, so these products cannot overflow.
    if (DVZ_PATH_ENVELOPE_POSITION_BYTES * n > limits->max_buffer_size)
        return _env_verdict(
            DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, DVZ_PATH_ENVELOPE_POSITION_BYTES * n,
            limits->max_buffer_size);
    uint64_t table = DVZ_PATH_ENVELOPE_RUN_BYTES * index->run_count;
    if (table > binding)
        return _env_verdict(DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, table, binding);
    return _env_verdict(DVZ_PATH_LINE_REASON_NONE, 0, 0);
}



/**
 * Return a reach or extent in whole pixels for a structured detail, saturating.
 *
 * @param px a nonnegative value, possibly infinite or NaN
 * @return ceil(px), or UINT64_MAX when it does not fit
 */
static uint64_t _env_detail_px(double px)
{
    if (!(px >= 0.0))
        return UINT64_MAX;
    double up = ceil(px);
    return up < 1.8e19 ? (uint64_t)up : UINT64_MAX;
}



/**
 * Widen one draw's visible column range by the stroke reach, with checked conversions.
 *
 * The domain is [floor(x0 - reach) - 1, ceil(x1 + reach) + 1). The shaders store its edges as
 * 32-bit signed integers, so both edges must lie within +/-ENV_DOMAIN_LIMIT. Every bound is
 * checked in double before any cast, subtraction or narrowing; a reach that does not fit is a
 * RESOURCE_LIMIT with the reach and the limit, never clamped.
 *
 * @param x0 first visible physical x, finite
 * @param x1 end of the visible physical x range, finite, greater than x0
 * @param reach_px stroke reach in physical pixels
 * @param out_left output first domain column
 * @param out_right output end domain column
 * @return the verdict
 */
DvzPathEnvelopeVerdict _path_envelope_domain(
    double x0, double x1, double reach_px, int64_t* out_left, int64_t* out_right)
{
    ANN(out_left);
    ANN(out_right);
    *out_left = 0;
    *out_right = 0;
    if (!isfinite(x0) || !isfinite(x1) || !(x1 > x0))
        return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, 0, 0);
    const double limit = (double)ENV_DOMAIN_LIMIT;
    if (!isfinite(reach_px) || !(reach_px >= 0.0) || reach_px > limit)
        return _env_verdict(
            DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, _env_detail_px(reach_px),
            (uint64_t)ENV_DOMAIN_LIMIT);
    // Exact in double: every operand is below 2^33 in magnitude.
    double left = floor(x0 - reach_px) - 1.0;
    double right = ceil(x1 + reach_px) + 1.0;
    if (!(left >= -limit) || !(right <= limit))
        return _env_verdict(
            DVZ_PATH_LINE_REASON_RESOURCE_LIMIT, _env_detail_px(reach_px),
            (uint64_t)ENV_DOMAIN_LIMIT);
    *out_left = (int64_t)left;
    *out_right = (int64_t)right;
    return _env_verdict(DVZ_PATH_LINE_REASON_NONE, 0, 0);
}



/**
 * Map a float32 y to an unsigned key whose order matches the float order.
 *
 * -0 is canonicalised to +0, negatives map to ~bits and others to bits | 0x80000000.
 *
 * @param y a finite y
 * @return the key
 */
uint32_t _path_envelope_ykey(float y)
{
    float value = y == 0.0f ? 0.0f : y;
    uint32_t bits = 0;
    dvz_memcpy(&bits, sizeof(bits), &value, sizeof(value));
    return (bits & 0x80000000u) != 0 ? ~bits : (bits | 0x80000000u);
}



/**
 * Encode one envelope instance as eight words: p0 at 0, a at 12, p1 at 16, b at 28.
 *
 * @param p0 first endpoint
 * @param a first endpoint source index and cap flag
 * @param p1 second endpoint
 * @param b second endpoint source index and cap flag
 * @param out output words
 */
void _path_envelope_encode_instance(
    const float p0[3], uint32_t a, const float p1[3], uint32_t b,
    uint32_t out[DVZ_PATH_ENVELOPE_INSTANCE_WORDS])
{
    ANN(p0);
    ANN(p1);
    ANN(out);
    dvz_memcpy(out + 0, 3 * sizeof(uint32_t), p0, 3 * sizeof(float));
    out[3] = a;
    dvz_memcpy(out + 4, 3 * sizeof(uint32_t), p1, 3 * sizeof(float));
    out[7] = b;
}



/**
 * Return how far the stroke shader's coverage of one endpoint cap reaches from the endpoint.
 *
 * Mirrors the cap quad of src/scene/shaders/glsl/stroke.glsl: the cap extends
 * dvz_stroke_cap_extension() along the segment and dvz_stroke_cap_half_width() across it, so
 * its footprint lies in a disk of radius hypot(extension, half_width). Square and triangle-out
 * caps reach their rotated corners and tips, well beyond w / 2 + 1.5.
 *
 * @param cap the cap type
 * @param width_px the stroke width in physical pixels
 * @return the reach in pixels, or NAN for an unsupported cap type
 */
double _path_envelope_cap_reach(DvzSegmentCap cap, double width_px)
{
    double w = width_px > 0.0 ? width_px : 0.0;
    double outer = 0.5 * w + 1.5;
    double extension = 0.0;
    double half = outer;
    switch (cap)
    {
    case DVZ_SEGMENT_CAP_NONE:
    case DVZ_SEGMENT_CAP_BUTT:
        extension = 0.0;
        break;
    case DVZ_SEGMENT_CAP_ROUND:
    case DVZ_SEGMENT_CAP_TRIANGLE_IN:
    case DVZ_SEGMENT_CAP_SQUARE:
        extension = outer;
        break;
    case DVZ_SEGMENT_CAP_TRIANGLE_OUT:
        extension = fmax(3.0 * w, outer) + 1.0;
        half = fmax(1.5 * w, outer) + 1.0;
        break;
    default:
        return NAN;
    }
    return hypot(extension, half);
}



/**
 * Return the conservative blocker radius around any envelope segment endpoint.
 *
 * It covers both authored end caps, round inner caps and joins, the gated projection error
 * (at most 0.5 px) and one pixel of safety. A query pixel within this radius of an envelope
 * segment may be covered by it, so underlying IDs are withheld there and only there. The radius
 * is conservative, not exact.
 *
 * @param start_cap the path start cap
 * @param end_cap the path end cap
 * @param width_px the stroke width in physical pixels
 * @return the radius, or NAN when a cap type is unsupported (reject before any effect)
 */
double _path_envelope_blocker_reach(DvzSegmentCap start_cap, DvzSegmentCap end_cap, double width_px)
{
    double start = _path_envelope_cap_reach(start_cap, width_px);
    double end = _path_envelope_cap_reach(end_cap, width_px);
    double inner = _path_envelope_cap_reach(DVZ_SEGMENT_CAP_ROUND, width_px);
    if (isnan(start) || isnan(end))
        return NAN;
    return fmax(fmax(start, end), inner) + 0.5 + 1.0;
}



/**
 * Return the envelope limits of a device whose largest buffer is `max_buffer_size`.
 *
 * The portable floor applies unless the device is smaller; zero means unknown, which keeps the
 * floor. The storage binding never exceeds the buffer size.
 *
 * @param max_buffer_size device largest buffer in bytes, or zero when unknown
 * @return the limits
 */
DvzPathEnvelopeLimits _path_envelope_limits_for(uint64_t max_buffer_size)
{
    DvzPathEnvelopeLimits limits = _path_envelope_portable_limits();
    if (max_buffer_size != 0 && max_buffer_size < limits.max_buffer_size)
        limits.max_buffer_size = max_buffer_size;
    if (limits.max_storage_binding > limits.max_buffer_size)
        limits.max_storage_binding = limits.max_buffer_size;
    return limits;
}



/**
 * Convert a finite double to the nearest integer below, when it fits the domain range.
 *
 * @param value the value
 * @param out output integer, zero on failure
 * @return whether the value is finite and its floor lies within the domain range
 */
bool _path_envelope_floor_i64(double value, int64_t* out)
{
    *out = 0;
    if (!isfinite(value))
        return false;
    double f = floor(value);
    if (!(f >= -DVZ_PATH_ENVELOPE_DOMAIN_MAX) || !(f <= DVZ_PATH_ENVELOPE_DOMAIN_MAX))
        return false;
    *out = (int64_t)f;
    return true;
}



/**
 * Resolve the binned column domain of one draw from its viewport, scissor and stroke reach.
 *
 * The domain is the columns whose pixel centre the draw can touch, widened by the reach and one
 * column on each side, so that every row whose stroke can reach a visible pixel bins inside it.
 * Every bound is checked before it is converted: a reach beyond the raster extent, which a
 * finite but huge width gives, is refused as RESOURCE_LIMIT before any cast or effect, never
 * capped. Planning and queries share this function.
 *
 * @param vx viewport x, attachment pixels
 * @param vy viewport y
 * @param vw viewport width
 * @param vh viewport height
 * @param sx scissor x
 * @param sy scissor y
 * @param sw scissor width
 * @param sh scissor height
 * @param reach_px stroke reach widening the domain, physical pixels
 * @param view output view: its viewport and domain fields are set, its matrices are untouched
 * @param out_empty set when the draw covers no pixel
 * @return NONE, UNSUPPORTED_VIEW (no viewport, nonfinite rectangle or reach) or RESOURCE_LIMIT
 *         (reach in whole pixels, raster limit)
 */
DvzPathEnvelopeVerdict _path_envelope_view_domain(
    double vx, double vy, double vw, double vh, double sx, double sy, double sw, double sh,
    double reach_px, DvzPathEnvelopeView* view, bool* out_empty)
{
    ANN(view);
    ANN(out_empty);
    *out_empty = false;
    view->viewport_x = view->viewport_y = view->viewport_width = view->viewport_height = 0.0;
    view->left = view->right = 0;
    const double limit = DVZ_PATH_ENVELOPE_DOMAIN_MAX;
    const double rect[8] = {vx, vy, vw, vh, sx, sy, sw, sh};
    for (uint32_t i = 0; i < 8; i++)
        if (!isfinite(rect[i]) || !(fabs(rect[i]) <= limit))
            return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, 2, 0);
    if (!(vw > 0.0) || !(vh > 0.0))
        return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, 0, 0);
    view->viewport_x = vx;
    view->viewport_y = vy;
    view->viewport_width = vw;
    view->viewport_height = vh;
    double x0 = fmax(vx, sx);
    double x1 = fmin(vx + vw, sx + sw);
    double y0 = fmax(vy, sy);
    double y1 = fmin(vy + vh, sy + sh);
    if (!(x1 > x0) || !(y1 > y0))
    {
        *out_empty = true;
        return _env_verdict(DVZ_PATH_LINE_REASON_NONE, 0, 0);
    }
    if (isnan(reach_px) || !(reach_px >= 0.0))
        return _env_verdict(DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW, 1, 0);
    return _path_envelope_domain(x0, x1, reach_px, &view->left, &view->right);
}
