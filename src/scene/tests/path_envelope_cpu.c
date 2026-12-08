/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope CPU core tests                                                                 */
/*************************************************************************************************/

/*
 * The oracle below is written from the intent: it scans every row, groups by column and keeps
 * the first, minimum, maximum and last members plus the crossing endpoints of each run. It does
 * not reuse the planner or any GPU slot reduction, so a planner defect cannot cancel out.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "path/envelope_core.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

typedef struct EnvRng
{
    uint64_t state;
} EnvRng;



static uint64_t _rng_next(EnvRng* rng)
{
    uint64_t x = rng->state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng->state = x;
    return x;
}



static double _rng_unit(EnvRng* rng) { return (double)(_rng_next(rng) >> 11) / 9007199254740992.0; }



static double _rng_range(EnvRng* rng, double lo, double hi)
{
    return lo + (hi - lo) * _rng_unit(rng);
}



static bool _row_finite(const float* row)
{
    return isfinite(row[0]) && isfinite(row[1]) && isfinite(row[2]);
}



static void _mat_affine(float m[4][4], float sx, float tx, float sy, float ty)
{
    memset(m, 0, 16 * sizeof(float));
    m[0][0] = sx;
    m[1][1] = sy;
    m[2][2] = 1.0f;
    m[3][0] = tx;
    m[3][1] = ty;
    m[3][3] = 1.0f;
}



static DvzPathEnvelopeView _view_identity(double width, double height)
{
    DvzPathEnvelopeView view = {0};
    _mat_affine(view.model, 1, 0, 1, 0);
    _mat_affine(view.view, 1, 0, 1, 0);
    _mat_affine(view.proj, 1, 0, 1, 0);
    view.viewport_width = width;
    view.viewport_height = height;
    view.left = 0;
    view.right = (int64_t)width;
    return view;
}



/* Float32 m * v with m[column][row], in the shader's written order. */
static void _f32_mat_vec(float m[4][4], const float v[4], float out[4])
{
    for (uint32_t r = 0; r < 4; r++)
        out[r] = m[0][r] * v[0] + m[1][r] * v[1] + m[2][r] * v[2] + m[3][r] * v[3];
}



/* Float32 a * b, both column-major. */
static void _f32_mat_mul(float a[4][4], float b[4][4], float out[4][4])
{
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            out[c][r] = a[0][r] * b[c][0] + a[1][r] * b[c][1] + a[2][r] * b[c][2] +
                        a[3][r] * b[c][3];
}



/* Screen x of the float32 chain, sequential (precomposed = false) or precomposed. */
static float _f32_screen_x(DvzPathEnvelopeView* view, float x, float y, float z, bool precomposed)
{
    float p[4] = {x, y, z, 1.0f};
    float clip[4];
    if (precomposed)
    {
        float vm[4][4];
        float pvm[4][4];
        _f32_mat_mul(view->view, view->model, vm);
        _f32_mat_mul(view->proj, vm, pvm);
        _f32_mat_vec(pvm, p, clip);
    }
    else
    {
        float a[4];
        float b[4];
        _f32_mat_vec(view->model, p, a);
        _f32_mat_vec(view->view, a, b);
        _f32_mat_vec(view->proj, b, clip);
    }
    float half = (float)(0.5 * view->viewport_width);
    return (float)view->viewport_x + (clip[0] / clip[3] + 1.0f) * half;
}



/* Float32 evaluation orders of P * V * M * p that a driver may choose. */
typedef enum
{
    ENV_ASSOC_SEQ,   /* P * (V * (M * p)) */
    ENV_ASSOC_VM,    /* (P * (V * M)) * p */
    ENV_ASSOC_PV,    /* ((P * V) * M) * p */
    ENV_ASSOC_PV_MP, /* (P * V) * (M * p) */
    ENV_ASSOC_VMP,   /* P * ((V * M) * p) */
    ENV_ASSOC_COUNT,
} EnvAssoc;



/* Flush a subnormal to a signed zero when `ftz` is set, as FTZ and DAZ hardware does. */
static float _ftz(float v, bool ftz)
{
    return ftz && v != 0.0f && fabsf(v) < FLT_MIN ? copysignf(0.0f, v) : v;
}



/* Float32 dot product of row r of m (column-major) with v, flushing inputs and results. */
static float _ftz_dot(float m[4][4], uint32_t r, const float v[4], bool ftz)
{
    float acc = 0.0f;
    for (uint32_t k = 0; k < 4; k++)
    {
        float prod = _ftz(_ftz(m[k][r], ftz) * _ftz(v[k], ftz), ftz);
        acc = _ftz(acc + prod, ftz);
    }
    return acc;
}



static void _ftz_mat_vec(float m[4][4], const float v[4], float out[4], bool ftz)
{
    for (uint32_t r = 0; r < 4; r++)
        out[r] = _ftz_dot(m, r, v, ftz);
}



static void _ftz_mat_mul(float a[4][4], float b[4][4], float out[4][4], bool ftz)
{
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            out[c][r] = _ftz_dot(a, r, b[c], ftz);
}



/* Screen x of the float32 chain in one association, with or without FTZ/DAZ. */
static float
_f32_chain_x(DvzPathEnvelopeView* view, float x, float y, float z, EnvAssoc assoc, bool ftz)
{
    float p[4] = {x, y, z, 1.0f};
    float a[4][4];
    float b[4][4];
    float u[4];
    float w[4];
    float clip[4];
    switch (assoc)
    {
    case ENV_ASSOC_SEQ:
        _ftz_mat_vec(view->model, p, u, ftz);
        _ftz_mat_vec(view->view, u, w, ftz);
        _ftz_mat_vec(view->proj, w, clip, ftz);
        break;
    case ENV_ASSOC_VM:
        _ftz_mat_mul(view->view, view->model, a, ftz);
        _ftz_mat_mul(view->proj, a, b, ftz);
        _ftz_mat_vec(b, p, clip, ftz);
        break;
    case ENV_ASSOC_PV:
        _ftz_mat_mul(view->proj, view->view, a, ftz);
        _ftz_mat_mul(a, view->model, b, ftz);
        _ftz_mat_vec(b, p, clip, ftz);
        break;
    case ENV_ASSOC_PV_MP:
        _ftz_mat_mul(view->proj, view->view, a, ftz);
        _ftz_mat_vec(view->model, p, u, ftz);
        _ftz_mat_vec(a, u, clip, ftz);
        break;
    default:
        _ftz_mat_mul(view->view, view->model, a, ftz);
        _ftz_mat_vec(a, p, u, ftz);
        _ftz_mat_vec(view->proj, u, clip, ftz);
        break;
    }
    float half = (float)(0.5 * view->viewport_width);
    float ndc = _ftz(clip[0] / clip[3], ftz);
    return _ftz((float)view->viewport_x + _ftz((ndc + 1.0f) * half, ftz), ftz);
}



/*
 * Independent centerline-envelope oracle (C port of the private reference.py model, extended
 * with subpath breaks). Input: projected screen positions and per-row finiteness.
 */
typedef struct EnvOracle
{
    uint64_t selected;
    uint64_t runs;
    uint64_t bound;
} EnvOracle;



static void _oracle_add(uint64_t* chosen, uint64_t* count, uint8_t* mark, uint64_t row)
{
    if (mark[row])
        return;
    mark[row] = 1;
    chosen[(*count)++] = row;
}



static bool _oracle_reduce(
    const double* sx, const double* sy, const uint8_t* finite, uint64_t n,
    const uint32_t* lengths, uint32_t count, double left, double right, uint8_t* selected,
    EnvOracle* out)
{
    memset(out, 0, sizeof(*out));
    memset(selected, 0, n);
    bool increasing = true;
    bool decreasing = true;
    bool has = false;
    double prev = 0.0;
    for (uint64_t i = 0; i < n; i++)
    {
        if (!finite[i])
            continue;
        if (has)
        {
            increasing &= sx[i] >= prev;
            decreasing &= sx[i] <= prev;
        }
        prev = sx[i];
        has = true;
    }
    if (!increasing && !decreasing)
        return false;

    uint8_t* sub_start = (uint8_t*)dvz_calloc(n + 1, 1);
    uint8_t* mark = (uint8_t*)dvz_calloc(n + 1, 1);
    uint64_t* chosen = (uint64_t*)dvz_calloc(n + 4, sizeof(uint64_t));
    uint64_t offset = 0;
    for (uint32_t s = 0; s < count; s++)
    {
        if (offset < n)
            sub_start[offset] = 1;
        offset += lengths[s];
    }

    uint64_t a = 0;
    while (a < n)
    {
        if (!finite[a])
        {
            a++;
            continue;
        }
        uint64_t b = a + 1;
        while (b < n && finite[b] && !sub_start[b])
            b++;
        if (b - a >= 2 && !(fmax(sx[a], sx[b - 1]) < left) && !(fmin(sx[a], sx[b - 1]) > right))
        {
            uint64_t nch = 0;
            uint64_t i = a;
            while (i < b)
            {
                if (!(sx[i] >= left && sx[i] < right))
                {
                    i++;
                    continue;
                }
                double bin = floor(sx[i]);
                uint64_t lo = i;
                uint64_t hi = i;
                uint64_t j = i;
                while (j < b && sx[j] >= left && sx[j] < right && floor(sx[j]) == bin)
                {
                    lo = sy[j] < sy[lo] ? j : lo;
                    hi = sy[j] > sy[hi] ? j : hi;
                    j++;
                }
                _oracle_add(chosen, &nch, mark, i);
                _oracle_add(chosen, &nch, mark, j - 1);
                _oracle_add(chosen, &nch, mark, lo);
                _oracle_add(chosen, &nch, mark, hi);
                i = j;
            }
            uint64_t before = UINT64_MAX;
            uint64_t after = UINT64_MAX;
            for (uint64_t k = a; k < b; k++)
            {
                if (sx[k] < left && (before == UINT64_MAX || increasing))
                    before = k;
                if (sx[k] >= right && (after == UINT64_MAX || !increasing))
                    after = k;
            }
            if (before != UINT64_MAX)
                _oracle_add(chosen, &nch, mark, before);
            if (after != UINT64_MAX)
                _oracle_add(chosen, &nch, mark, after);
            // An endpoint exactly at the domain edge can form the only crossing segment.
            if (nch == 1)
            {
                uint64_t row = chosen[0];
                if (row > a)
                    _oracle_add(chosen, &nch, mark, row - 1);
                else if (row + 1 < b)
                    _oracle_add(chosen, &nch, mark, row + 1);
            }
            if (nch >= 2)
            {
                for (uint64_t k = 0; k < nch; k++)
                    selected[chosen[k]] = 1;
                out->selected += nch;
                out->runs++;
            }
            for (uint64_t k = 0; k < nch; k++)
                mark[chosen[k]] = 0;
        }
        a = b;
    }
    uint64_t bins = (uint64_t)(ceil(right) - floor(left));
    out->bound = 4 * (bins + out->runs) + 2 * out->runs;
    dvz_free(sub_start);
    dvz_free(mark);
    dvz_free(chosen);
    return true;
}



/* Run the oracle on 2D screen points; non-finite points are gaps. */
static bool _oracle_points(
    const double* xy, uint64_t n, double left, double right, uint8_t* selected, EnvOracle* out)
{
    double* sx = (double*)dvz_calloc(n + 1, sizeof(double));
    double* sy = (double*)dvz_calloc(n + 1, sizeof(double));
    uint8_t* finite = (uint8_t*)dvz_calloc(n + 1, 1);
    for (uint64_t i = 0; i < n; i++)
    {
        sx[i] = xy[2 * i];
        sy[i] = xy[2 * i + 1];
        finite[i] = isfinite(sx[i]) && isfinite(sy[i]);
    }
    bool ok = _oracle_reduce(sx, sy, finite, n, NULL, 0, left, right, selected, out);
    dvz_free(sx);
    dvz_free(sy);
    dvz_free(finite);
    return ok;
}



static bool _selected_equals(const uint8_t* selected, uint64_t n, const uint64_t* rows, uint64_t count)
{
    uint64_t total = 0;
    for (uint64_t i = 0; i < n; i++)
        total += selected[i];
    if (total != count)
        return false;
    for (uint64_t k = 0; k < count; k++)
        if (!selected[rows[k]])
            return false;
    return true;
}



/* Compare an index with a fresh build of the same rows. */
static int _check_index_matches(
    const DvzPathSeriesIndex* got, const float* position, uint64_t n, const uint32_t* lengths,
    uint32_t count)
{
    DvzPathSeriesIndex fresh = {0};
    AT(_path_series_index_build(&fresh, position, n, lengths, count));
    AT(got->point_count == fresh.point_count);
    AT(got->finite_count == fresh.finite_count);
    AT(got->up == fresh.up);
    AT(got->down == fresh.down);
    AT(got->z_mismatch == fresh.z_mismatch);
    AT(got->span_count == fresh.span_count);
    AT(got->run_count == fresh.run_count);
    AT(got->singleton_count == fresh.singleton_count);
    for (uint64_t k = 0; k < fresh.span_count; k++)
    {
        AT(got->span_start[k] == fresh.span_start[k]);
        AT(got->span_end[k] == fresh.span_end[k]);
    }
    for (uint64_t k = 0; k < fresh.run_count; k++)
    {
        AT(got->run_start[k] == fresh.run_start[k]);
        AT(got->run_end[k] == fresh.run_end[k]);
    }
    // Extents may stay conservative after range updates, never smaller.
    AT(got->x_abs_max >= fresh.x_abs_max);
    AT(got->y_abs_max >= fresh.y_abs_max);
    AT(got->z_abs_max >= fresh.z_abs_max);
    _path_series_index_destroy(&fresh);
    return 0;
}



static DvzPathEnvelopeStyle _style_ok(void)
{
    DvzPathEnvelopeStyle style = {
        .alpha_mode_opaque = true,
        .material_opacity = 1.0f,
        .material_base_alpha = 1.0f,
        .color_alpha_min = 255,
        .blend_source_over = true,
        .uniform_color = true,
        .uniform_width = true,
        .width_px = 2.0f,
        .reject_singletons = true,
    };
    return style;
}



/*
 * Check one planned view against the brute-force F/G definition and the oracle under four
 * screen-x models: the exact s(x), the float32 binning fl(x * a + c), and s(x) shifted by just
 * under +E and -E.
 */
static int _check_span_case(
    const float* position, uint64_t n, const uint32_t* lengths, uint32_t count,
    const DvzPathEnvelopeView* view, uint64_t* out_probes)
{
    DvzPathSeriesIndex index = {0};
    AT(_path_series_index_build(&index, position, n, lengths, count));
    AT(_path_series_direction(&index) != 2);
    DvzPathEnvelopeLimits limits = _path_envelope_portable_limits();
    DvzPathEnvelopePlan plan = _path_envelope_plan_view(&index, position, view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_NONE);
    const DvzPathEnvelopeProjection* pr = &plan.projection;
    const DvzPathEnvelopeSpan* span = &plan.span;
    if (out_probes != NULL)
        *out_probes = span->probes;

    // Brute force: F and G by a linear scan of run members.
    double left = (double)view->left;
    double right = (double)view->right;
    int dir = _path_series_direction(&index);
    int sigma = (pr->alpha > 0 ? 1 : -1) * (dir != 0 ? dir : 1);
    AT(span->sigma == sigma);
    uint64_t f = UINT64_MAX;
    uint64_t g = UINT64_MAX;
    uint64_t f_run = 0;
    uint64_t g_run = 0;
    for (uint64_t r = 0; r < index.run_count; r++)
    {
        for (uint64_t i = index.run_start[r]; i < index.run_end[r]; i++)
        {
            double s = pr->alpha * (double)position[3 * i] + pr->beta;
            bool pf = sigma > 0 ? s + pr->e_x >= left : s - pr->e_x <= right;
            bool pg = sigma > 0 ? s - pr->e_x <= right : s + pr->e_x >= left;
            if (pf && f == UINT64_MAX)
            {
                f = i;
                f_run = r;
            }
            if (pg)
            {
                g = i;
                g_run = r;
            }
        }
    }
    bool empty = f == UINT64_MAX || g == UINT64_MAX || (g < f && g_run != f_run);
    AT(span->empty == empty);
    if (!empty)
    {
        uint64_t lo = f;
        uint64_t lo_run = f_run;
        if (lo > index.run_start[lo_run])
            lo--;
        else if (lo_run > 0)
            lo = index.run_end[--lo_run] - 1;
        uint64_t hi = g;
        uint64_t hi_run = g_run;
        if (hi + 1 < index.run_end[hi_run])
            hi++;
        else if (hi_run + 1 < index.run_count)
            hi = index.run_start[++hi_run];
        AT(span->p_lo == lo);
        AT(span->p_hi == hi);
        AT(span->r_lo == lo_run);
        AT(span->r_hi == hi_run);
        AT(span->span_samples == hi - lo + 1);
        AT(span->span_runs == hi_run - lo_run + 1);
        AT(plan.slots == plan.bins + 1 + span->span_runs);
        AT(plan.submitted_instances == 4 * plan.slots);
    }

    double* sx = (double*)dvz_calloc(n + 1, sizeof(double));
    double* sy = (double*)dvz_calloc(n + 1, sizeof(double));
    uint8_t* finite = (uint8_t*)dvz_calloc(n + 1, 1);
    uint8_t* masked = (uint8_t*)dvz_calloc(n + 1, 1);
    uint8_t* full_sel = (uint8_t*)dvz_calloc(n + 1, 1);
    uint8_t* span_sel = (uint8_t*)dvz_calloc(n + 1, 1);
    int failed = 0;
    for (uint32_t model = 0; model < 4 && !failed; model++)
    {
        for (uint64_t i = 0; i < n; i++)
        {
            const float* row = position + 3 * i;
            finite[i] = _row_finite(row);
            double s = pr->alpha * (double)row[0] + pr->beta;
            if (model == 1)
            {
                float t = row[0] * pr->a;
                s = (double)(t + pr->c);
            }
            else if (model == 2)
                s += 0.999 * pr->e_x;
            else if (model == 3)
                s -= 0.999 * pr->e_x;
            sx[i] = finite[i] ? s : NAN;
            sy[i] = finite[i] ? pr->gamma * (double)row[1] + pr->delta : NAN;
            masked[i] = finite[i] && !span->empty && i >= span->p_lo && i <= span->p_hi;
        }
        EnvOracle full = {0};
        EnvOracle part = {0};
        if (!_oracle_reduce(sx, sy, finite, n, lengths, count, left, right, full_sel, &full) ||
            !_oracle_reduce(sx, sy, masked, n, lengths, count, left, right, span_sel, &part))
        {
            failed = 1;
            break;
        }
        failed |= full.selected > full.bound;
        failed |= memcmp(full_sel, span_sel, n) != 0;
        if (span->empty)
            failed |= full.selected != 0;
    }
    dvz_free(sx);
    dvz_free(sy);
    dvz_free(finite);
    dvz_free(masked);
    dvz_free(full_sel);
    dvz_free(span_sel);
    _path_series_index_destroy(&index);
    AT(!failed);
    return 0;
}



/* Fill a monotone random series with plateaus, gaps and subpaths. */
static uint32_t _random_series(
    EnvRng* rng, float* position, uint64_t n, double x0, double x1, bool reverse,
    uint32_t* lengths, uint32_t max_subpaths)
{
    double x = x0;
    double step = (x1 - x0) / (double)n;
    for (uint64_t i = 0; i < n; i++)
    {
        uint64_t row = reverse ? n - 1 - i : i;
        if (_rng_unit(rng) > 0.2)
            x += step * _rng_range(rng, 0.0, 2.0);
        position[3 * row + 0] = (float)x;
        position[3 * row + 1] = (float)_rng_range(rng, -1.0, 1.0);
        position[3 * row + 2] = 0.0f;
        if (_rng_unit(rng) < 0.03)
            position[3 * row + (_rng_next(rng) % 3)] = NAN;
    }
    uint32_t count = 0;
    uint64_t left = n;
    while (left > 0 && count + 1 < max_subpaths && _rng_unit(rng) < 0.7)
    {
        uint32_t len = (uint32_t)(1 + _rng_next(rng) % (left < 400 ? left : 400));
        lengths[count++] = len;
        left -= len;
    }
    if (count > 0 && left > 0)
        lengths[count++] = (uint32_t)left;
    return count;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Check finite spans, runs, singletons, pair counters and gap-crossing neighbours.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_series_index(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    // x = [0, 1, NaN, 10, 11, NaN, 20, 21]: three runs, globally increasing across the gaps.
    float position[8 * 3] = {
        0, 0, 0, 1, 0, 0, NAN, 0, 0, 10, 0, 0, 11, 0, 0, NAN, 0, 0, 20, 0, 0, 21, 0, 0,
    };
    DvzPathSeriesIndex index = {0};
    AT(_path_series_index_build(&index, position, 8, NULL, 0));
    AT(index.span_count == 3 && index.run_count == 3 && index.singleton_count == 0);
    AT(index.finite_count == 6 && index.up == 5 && index.down == 0);
    AT(_path_series_direction(&index) == 1);
    AT(_path_series_finite_pred(&index, 3) == 1);
    AT(_path_series_finite_succ(&index, 2) == 3);
    AT(_path_series_finite_pred(&index, 0) == UINT64_MAX);
    AT(_path_series_finite_succ(&index, 8) == UINT64_MAX);

    // Row 3 -> x = -1. Each run stays increasing, but the pair 1 -> -1 across the gap breaks
    // global monotonicity: an immediate-neighbour check per run would miss it.
    float old_row[3] = {10, 0, 0};
    position[3 * 3] = -1.0f;
    DvzPathSeriesUpdate update = {0};
    AT(_path_series_update_range(&index, position, 8, 3, 1, old_row, NULL, 0, &update));
    AT(!update.rebuilt && update.pred == 1 && update.succ == 4);
    AT(index.up == 4 && index.down == 1);
    AT(_path_series_direction(&index) == 2);
    DvzPathEnvelopeStyle style = _style_ok();
    DvzPathEnvelopeVerdict verdict = _path_envelope_check_series(&style, &index);
    AT(verdict.reason == DVZ_PATH_LINE_REASON_NON_MONOTONE_X);
    AT(verdict.detail[0] == 4 && verdict.detail[1] == 1);
    AT(_check_index_matches(&index, position, 8, NULL, 0) == 0);

    // Subpaths split runs; a one-row piece is a singleton; finite xy with NaN z is a gap.
    float sub[7 * 3] = {
        0, 0, 0, 1, 0, 0, 2, 0, 0, 3, 0, NAN, 4, 0, 0, 5, 0, 0, 6, 0, 0,
    };
    uint32_t lengths[3] = {3, 2, 2};
    AT(_path_series_index_build(&index, sub, 7, lengths, 3));
    AT(index.span_count == 2);
    AT(index.run_count == 2 && index.singleton_count == 1);
    AT(index.run_start[0] == 0 && index.run_end[0] == 3);
    AT(index.run_start[1] == 5 && index.run_end[1] == 7);
    AT(index.up == 5);
    uint32_t bad[2] = {3, 3};
    AT_EXPECTED_ERROR_STRICT(suite, !_path_series_index_build(&index, sub, 7, bad, 2));

    // Brute-force neighbours on a random gap pattern.
    EnvRng rng = {0x9E3779B97F4A7C15ull};
    float rows[257 * 3];
    for (uint32_t i = 0; i < 257; i++)
    {
        rows[3 * i] = (float)i;
        rows[3 * i + 1] = 0.0f;
        rows[3 * i + 2] = _rng_unit(&rng) < 0.3 ? NAN : 0.0f;
    }
    AT(_path_series_index_build(&index, rows, 257, NULL, 0));
    for (uint64_t r = 0; r <= 257; r++)
    {
        uint64_t pred = UINT64_MAX;
        for (uint64_t k = 0; k < r && k < 257; k++)
            pred = _row_finite(rows + 3 * k) ? k : pred;
        uint64_t succ = UINT64_MAX;
        for (uint64_t k = r; k < 257 && succ == UINT64_MAX; k++)
            succ = _row_finite(rows + 3 * k) ? k : succ;
        AT(_path_series_finite_pred(&index, r) == pred);
        AT(_path_series_finite_succ(&index, r) == succ);
    }
    _path_series_index_destroy(&index);
    return 0;
}



/**
 * Check random partial, full, growing and shrinking updates against a full recount.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_series_update(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    EnvRng rng = {0xD1B54A32D192ED03ull};
    const uint64_t cap = 400;
    float* position = (float*)dvz_calloc(3 * cap, sizeof(float));
    float* old_rows = (float*)dvz_calloc(3 * cap, sizeof(float));
    uint64_t n = 300;
    for (uint64_t i = 0; i < n; i++)
    {
        position[3 * i] = (float)i;
        position[3 * i + 1] = (float)_rng_range(&rng, -1, 1);
        position[3 * i + 2] = _rng_unit(&rng) < 0.1 ? NAN : 0.0f;
    }
    DvzPathSeriesIndex index = {0};
    AT(_path_series_index_build(&index, position, n, NULL, 0));
    uint32_t partial = 0;
    uint32_t rebuilt = 0;
    for (uint32_t it = 0; it < 600; it++)
    {
        uint32_t op = (uint32_t)(_rng_next(&rng) % 10);
        uint64_t new_n = n;
        uint64_t first = 0;
        uint64_t count = 0;
        if (op == 0)
        {
            // Grow or shrink: every table moves.
            new_n = 50 + _rng_next(&rng) % (cap - 50);
            for (uint64_t i = n; i < new_n; i++)
            {
                position[3 * i] = (float)i;
                position[3 * i + 1] = 0.0f;
                position[3 * i + 2] = 0.0f;
            }
            first = 0;
            count = new_n;
        }
        else
        {
            first = _rng_next(&rng) % n;
            count = 1 + _rng_next(&rng) % (n - first < 8 ? n - first : 8);
            if (op == 1)
            {
                first = 0;
                count = n;
            }
        }
        bool size_changed = new_n != n;
        bool finiteness_changed = false;
        memcpy(old_rows, position + 3 * first, 3 * count * sizeof(float));
        if (!size_changed)
        {
            for (uint64_t k = 0; k < count; k++)
            {
                float* row = position + 3 * (first + k);
                bool was = _row_finite(row);
                double u = _rng_unit(&rng);
                if (u < 0.6)
                    row[0] = (float)((double)(first + k) + _rng_range(&rng, -0.4, 0.4));
                else if (u < 0.8)
                    row[0] = (float)_rng_range(&rng, -50, 350);
                else if (u < 0.9)
                    row[2] = isfinite(row[2]) ? NAN : 0.0f;
                else if (u < 0.95)
                    row[2] = _rng_unit(&rng) < 0.5 ? 1.0f : -0.0f;
                else
                    row[1] = (float)_rng_range(&rng, -1, 1);
                finiteness_changed |= was != _row_finite(row);
            }
        }
        DvzPathSeriesUpdate update = {0};
        AT(_path_series_update_range(
            &index, position, new_n, first, count, old_rows, NULL, 0, &update));
        n = new_n;
        bool expect = size_changed || finiteness_changed || index.z_mismatch > 0;
        AT(update.rebuilt == expect);
        partial += !update.rebuilt;
        rebuilt += update.rebuilt;
        AT(_check_index_matches(&index, position, n, NULL, 0) == 0);
        // Restore a planar series now and then so cheap updates keep being exercised.
        if (index.z_mismatch > 0 && _rng_unit(&rng) < 0.5)
        {
            for (uint64_t i = 0; i < n; i++)
                position[3 * i + 2] = isfinite(position[3 * i + 2]) ? 0.0f : NAN;
            AT(_path_series_index_build(&index, position, n, NULL, 0));
        }
    }
    AT(partial > 100 && rebuilt > 50);
    AT_EXPECTED_ERROR_STRICT(
        suite, !_path_series_update_range(
                   &index, position, n, n, 1, old_rows, NULL, 0,
                   &(DvzPathSeriesUpdate){0}));
    _path_series_index_destroy(&index);
    dvz_free(position);
    dvz_free(old_rows);
    return 0;
}



/**
 * Check the fixed order of the view-independent eligibility checks.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_eligibility(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    // Non-planar, non-monotone, with a singleton: every index check fails.
    float worst[6 * 3] = {0, 0, 0, 2, 0, 1, NAN, 0, 0, 1, 0, 0, NAN, 0, 0, 5, 0, 0};
    DvzPathSeriesIndex index = {0};
    AT(_path_series_index_build(&index, worst, 6, NULL, 0));

    const DvzPathLineReason expected[7] = {
        DVZ_PATH_LINE_REASON_UNSUPPORTED_VISUAL_STATE, DVZ_PATH_LINE_REASON_NOT_OPAQUE,
        DVZ_PATH_LINE_REASON_UNSUPPORTED_BLEND,        DVZ_PATH_LINE_REASON_DEPTH_CUE,
        DVZ_PATH_LINE_REASON_NON_UNIFORM_STYLE,        DVZ_PATH_LINE_REASON_CLOSED_SUBPATH,
        DVZ_PATH_LINE_REASON_ENDPOINT_GAPS,
    };
    // Apply failures i..6: the earliest one wins.
    for (uint32_t i = 0; i < 7; i++)
    {
        DvzPathEnvelopeStyle style = _style_ok();
        for (uint32_t j = i; j < 7; j++)
        {
            switch (j)
            {
            case 0:
                style.item_state = true;
                break;
            case 1:
                style.color_alpha_min = 254;
                break;
            case 2:
                style.blend_source_over = false;
                break;
            case 3:
                style.depth_cue = true;
                break;
            case 4:
                style.uniform_width = false;
                break;
            case 5:
                style.closed_subpaths = 2;
                break;
            default:
                style.endpoint_gaps = true;
                break;
            }
        }
        AT(_path_envelope_check_series(&style, &index).reason == expected[i]);
    }
    // Material alpha below one is not opaque even with opaque vertex colors.
    DvzPathEnvelopeStyle style = _style_ok();
    style.material_opacity = 0.999f;
    AT(_path_envelope_check_series(&style, &index).reason == DVZ_PATH_LINE_REASON_NOT_OPAQUE);
    style = _style_ok();
    style.width_px = NAN;
    AT(_path_envelope_check_series(&style, &index).reason ==
       DVZ_PATH_LINE_REASON_NON_UNIFORM_STYLE);

    style = _style_ok();
    DvzPathEnvelopeVerdict v = _path_envelope_check_series(&style, &index);
    AT(v.reason == DVZ_PATH_LINE_REASON_NON_PLANAR_Z && v.detail[0] == 1);
    worst[3 * 1 + 2] = 0.0f;
    AT(_path_series_index_build(&index, worst, 6, NULL, 0));
    AT(_path_envelope_check_series(&style, &index).reason == DVZ_PATH_LINE_REASON_NON_MONOTONE_X);
    worst[3 * 3] = 3.0f;
    AT(_path_series_index_build(&index, worst, 6, NULL, 0));
    v = _path_envelope_check_series(&style, &index);
    AT(v.reason == DVZ_PATH_LINE_REASON_SINGLETON_RUNS && v.detail[0] == 2);
    style.reject_singletons = false;
    AT(_path_envelope_check_series(&style, &index).reason == DVZ_PATH_LINE_REASON_NONE);
    float lonely[3 * 3] = {0, 0, 0, NAN, 0, 0, 1, 0, 0};
    AT(_path_series_index_build(&index, lonely, 3, NULL, 0));
    AT(_path_envelope_check_series(&style, &index).reason == DVZ_PATH_LINE_REASON_NO_FINITE_RUNS);
    _path_series_index_destroy(&index);
    return 0;
}



/**
 * Check the transform predicate and the whole-chain precision bound, including Sol's
 * counterexample where the planner and a precomposed float32 chain differ by about 490 px.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_projection(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzPathSeriesIndex index = {0};
    DvzPathEnvelopeProjection pr = {0};

    // Counterexample: model translate x -42857140, view scale x 0.7 and translate x 3e7,
    // identity projection, 1920 px wide, x = -4.
    float rows[2 * 3] = {-4, 0, 0, -3, 0, 0};
    AT(_path_series_index_build(&index, rows, 2, NULL, 0));
    DvzPathEnvelopeView view = _view_identity(1920, 1080);
    _mat_affine(view.model, 1.0f, -42857140.0f, 1.0f, 0.0f);
    _mat_affine(view.view, 0.7f, 30000000.0f, 1.0f, 0.0f);
    DvzPathEnvelopeVerdict v = _path_envelope_projection(&view, &index, &pr);
    double s = pr.alpha * -4.0 + pr.beta;
    AC(s, 682.46094, 1e-3);
    float composed = _f32_screen_x(&view, -4.0f, 0.0f, 0.0f, true);
    float sequential = _f32_screen_x(&view, -4.0f, 0.0f, 0.0f, false);
    AC((double)composed, 192.00005, 1e-2);
    AT(fabs((double)composed - s) > 490.0);
    // The bound covers both evaluations, so the planner refuses instead of guessing.
    AT(fabs((double)composed - s) <= pr.e_x);
    AT(fabs((double)sequential - s) <= pr.e_x);
    AT(v.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
    AT(v.detail[0] >= 490000000ull);
    DvzPathEnvelopeLimits limits = _path_envelope_portable_limits();
    DvzPathEnvelopePlan plan = _path_envelope_plan_view(&index, rows, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
    AT(plan.capacity == 0 && plan.gpu_bytes == 0 && plan.span.probes == 0);

    // Cancellation: a model offset undone by the view. Small offsets pass with a bound that
    // covers both float32 chains; large ones are refused.
    EnvRng rng = {0xA0761D6478BD642Full};
    float data[64 * 3];
    for (uint32_t i = 0; i < 64; i++)
    {
        data[3 * i] = (float)_rng_range(&rng, -256.0, 256.0);
        data[3 * i + 1] = (float)_rng_range(&rng, -1, 1);
        data[3 * i + 2] = 0.0f;
    }
    AT(_path_series_index_build(&index, data, 64, NULL, 0));
    const float offsets[4] = {0.0f, 1024.0f, 65536.0f, 1048576.0f};
    uint32_t accepted = 0;
    for (uint32_t k = 0; k < 4; k++)
    {
        view = _view_identity(512, 512);
        _mat_affine(view.model, 1.0f, offsets[k], 1.0f, 0.0f);
        _mat_affine(view.view, 1.0f, -offsets[k], 1.0f, 0.0f);
        _mat_affine(view.proj, 1.0f / 256.0f, 0.0f, 1.0f, 0.0f);
        v = _path_envelope_projection(&view, &index, &pr);
        for (uint32_t i = 0; i < 64; i++)
        {
            double exact = pr.alpha * (double)data[3 * i] + pr.beta;
            AT(fabs((double)_f32_screen_x(&view, data[3 * i], 0, 0, true) - exact) <= pr.e_x);
            AT(fabs((double)_f32_screen_x(&view, data[3 * i], 0, 0, false) - exact) <= pr.e_x);
            float t = data[3 * i] * pr.a;
            AT(fabs((double)(t + pr.c) - exact) <= pr.e_x);
        }
        if (v.reason == DVZ_PATH_LINE_REASON_NONE)
        {
            accepted++;
        }
        else
        {
            AT(v.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
        }
        AT((v.reason == DVZ_PATH_LINE_REASON_NONE) == (pr.e_x <= 0.5 && pr.e_y <= 0.5));
    }
    // About 3 * 2^-21 * 2 T px of chain error: offsets up to 2^16 pass, 2^20 does not.
    AT(accepted == 3 && v.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);

    // Plain views: tiny bounds.
    view = _view_identity(512, 512);
    _mat_affine(view.proj, 1.0f / 256.0f, -1.0f, 1.0f, 0.0f);
    AT(_path_envelope_projection(&view, &index, &pr).reason == DVZ_PATH_LINE_REASON_NONE);
    AT(pr.alpha == 1.0 && pr.beta == 0.0 && pr.e_x < 0.05);

    // Transform rejections: rotation, shear into x from z, projective row, non-finite.
    DvzPathEnvelopeView bad = view;
    bad.model[1][0] = 0.25f;
    AT(_path_envelope_projection(&bad, &index, &pr).reason ==
       DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM);
    bad = view;
    bad.view[2][0] = 1.0f;
    AT(_path_envelope_projection(&bad, &index, &pr).reason ==
       DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM);
    bad = view;
    bad.proj[2][3] = -1.0f;
    AT(_path_envelope_projection(&bad, &index, &pr).reason ==
       DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM);
    bad = view;
    bad.model[0][0] = INFINITY;
    AT(_path_envelope_projection(&bad, &index, &pr).reason ==
       DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM);
    bad = view;
    bad.model[0][0] = 0.0f;
    AT(_path_envelope_projection(&bad, &index, &pr).reason ==
       DVZ_PATH_LINE_REASON_UNSUPPORTED_TRANSFORM);
    // A rotation that cancels to exact zeros in the composed product is still separable.
    bad = view;
    bad.model[0][0] = 0.0f;
    bad.model[1][0] = 1.0f;
    bad.model[0][1] = 1.0f;
    bad.model[1][1] = 0.0f;
    bad.view[0][0] = 0.0f;
    bad.view[1][0] = 1.0f;
    bad.view[0][1] = 1.0f;
    bad.view[1][1] = 0.0f;
    AT(_path_envelope_projection(&bad, &index, &pr).reason == DVZ_PATH_LINE_REASON_NONE);
    // Flips are accepted.
    bad = view;
    bad.model[0][0] = -1.0f;
    AT(_path_envelope_projection(&bad, &index, &pr).reason == DVZ_PATH_LINE_REASON_NONE);
    AT(pr.alpha == -1.0);
    // View rejections.
    bad = view;
    bad.viewport_width = 0.0;
    AT(_path_envelope_projection(&bad, &index, &pr).reason ==
       DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW);
    bad = view;
    bad.right = bad.left;
    AT(_path_envelope_projection(&bad, &index, &pr).reason ==
       DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW);
    _path_series_index_destroy(&index);
    return 0;
}



/**
 * Check that the precision bound covers flush-to-zero in every association of the chain, and
 * that sub-chain overflow is refused.
 *
 * The audit counterexample has x scales 1e-30 (P), 1e-10 (V) and 1e38 (M). P * V is subnormal;
 * flushing it before M moves x = 1 from about 969.6 px to 960 px. A bound that ignores the
 * amplification by M accepts the view; the full-chain bound refuses it.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_projection_ftz(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzPathSeriesIndex index = {0};
    DvzPathEnvelopeProjection pr = {0};

    float rows[2 * 3] = {0.5f, 0, 0, 1, 0, 0};
    AT(_path_series_index_build(&index, rows, 2, NULL, 0));
    DvzPathEnvelopeView view = _view_identity(1920, 1080);
    _mat_affine(view.proj, 1e-30f, 0.0f, 1.0f, 0.0f);
    _mat_affine(view.view, 1e-10f, 0.0f, 1.0f, 0.0f);
    _mat_affine(view.model, 1e38f, 0.0f, 1.0f, 0.0f);
    DvzPathEnvelopeVerdict v = _path_envelope_projection(&view, &index, &pr);
    double s = pr.alpha * 1.0 + pr.beta;
    AC(s, 969.6, 0.05);
    float flushed = _f32_chain_x(&view, 1.0f, 0.0f, 0.0f, ENV_ASSOC_PV, true);
    AC((double)flushed, 960.0, 1e-3);
    AT(fabs((double)flushed - s) > 9.0);
    // Gradual underflow keeps P * V as a subnormal: no visible error.
    AT(fabs((double)_f32_chain_x(&view, 1.0f, 0.0f, 0.0f, ENV_ASSOC_PV, false) - s) < 0.01);
    // The FTZ term alone covers the flushed association, so the planner refuses.
    AT(pr.e_ftz >= fabs((double)flushed - s));
    for (uint32_t assoc = 0; assoc < ENV_ASSOC_COUNT; assoc++)
        for (uint32_t ftz = 0; ftz < 2; ftz++)
            AT(fabs(
                   (double)_f32_chain_x(&view, 1.0f, 0.0f, 0.0f, (EnvAssoc)assoc, ftz != 0) - s) <=
               pr.e_x);
    AT(v.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
    AT(v.detail[0] >= 9000000ull);
    DvzPathEnvelopeLimits limits = _path_envelope_portable_limits();
    DvzPathEnvelopePlan plan = _path_envelope_plan_view(&index, rows, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
    AT(plan.capacity == 0 && plan.gpu_bytes == 0 && plan.span.probes == 0);

    // Same composed scale, but P * V = 1e-30 stays normal: the flush bound amplified by
    // M = 1e30 is about 1e-4 px, and the view passes.
    _mat_affine(view.model, 1e30f, 0.0f, 1.0f, 0.0f);
    _mat_affine(view.proj, 1e-20f, 0.0f, 1.0f, 0.0f);
    v = _path_envelope_projection(&view, &index, &pr);
    AT(v.reason == DVZ_PATH_LINE_REASON_NONE);
    AT(pr.e_ftz > 0.0 && pr.e_ftz < 1e-3);
    for (uint32_t assoc = 0; assoc < ENV_ASSOC_COUNT; assoc++)
        AT(fabs(
               (double)_f32_chain_x(&view, 1.0f, 0.0f, 0.0f, (EnvAssoc)assoc, true) -
               (pr.alpha + pr.beta)) <= pr.e_x);

    // Overflow: V * M = 1e39 overflows float32 although P * V * M = 1e9 does not.
    float tiny_rows[2 * 3] = {5e-10f, 0, 0, 1e-9f, 0, 0};
    AT(_path_series_index_build(&index, tiny_rows, 2, NULL, 0));
    view = _view_identity(1920, 1080);
    _mat_affine(view.proj, 1e-30f, 0.0f, 1.0f, 0.0f);
    _mat_affine(view.view, 1e30f, 0.0f, 1.0f, 0.0f);
    _mat_affine(view.model, 1e9f, 0.0f, 1.0f, 0.0f);
    AT(!isfinite(_f32_chain_x(&view, 1e-9f, 0.0f, 0.0f, ENV_ASSOC_VM, false)));
    AT(isfinite(_f32_chain_x(&view, 1e-9f, 0.0f, 0.0f, ENV_ASSOC_SEQ, false)));
    v = _path_envelope_projection(&view, &index, &pr);
    AT(v.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
    AT(v.detail[0] == UINT64_MAX && v.detail[1] == UINT64_MAX);
    plan = _path_envelope_plan_view(&index, tiny_rows, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
    AT(plan.capacity == 0 && plan.gpu_bytes == 0);

    // Sweep: factor scales from 1e-37 to 1e37 whose product stays near 1, so intermediates
    // underflow or grow while the composed view is ordinary. Every finite float32 evaluation,
    // in every association, with and without FTZ, must lie within the bound of an accepted view.
    EnvRng rng = {0x9E3779B97F4A7C15ull};
    uint32_t accepted = 0;
    uint32_t refused = 0;
    uint32_t ftz_refused = 0;
    for (uint32_t trial = 0; trial < 400; trial++)
    {
        double ep = _rng_range(&rng, -37.0, 3.0);
        double ev = _rng_range(&rng, -30.0, 30.0);
        double em = _rng_range(&rng, -2.0, 2.0) - ep - ev;
        if (em < -37.0 || em > 37.0)
            continue;
        double extent = pow(10.0, _rng_range(&rng, -3.0, 3.0));
        float data[8 * 3];
        for (uint32_t i = 0; i < 8; i++)
        {
            data[3 * i] = (float)(extent * ((double)i / 7.0 * 2.0 - 1.0));
            data[3 * i + 1] = 0.0f;
            data[3 * i + 2] = 0.0f;
        }
        AT(_path_series_index_build(&index, data, 8, NULL, 0));
        view = _view_identity(512, 512);
        _mat_affine(view.proj, (float)pow(10.0, ep), (float)_rng_range(&rng, -0.5, 0.5), 1, 0);
        _mat_affine(view.view, (float)pow(10.0, ev), 0.0f, 1.0f, 0.0f);
        _mat_affine(view.model, (float)pow(10.0, em), 0.0f, 1.0f, 0.0f);
        v = _path_envelope_projection(&view, &index, &pr);
        if (v.reason != DVZ_PATH_LINE_REASON_NONE)
        {
            AT(v.reason == DVZ_PATH_LINE_REASON_PRECISION_LIMIT);
            refused++;
            ftz_refused += pr.e_ftz > 0.5;
            continue;
        }
        accepted++;
        for (uint32_t i = 0; i < 8; i++)
        {
            double exact = pr.alpha * (double)data[3 * i] + pr.beta;
            for (uint32_t assoc = 0; assoc < ENV_ASSOC_COUNT; assoc++)
            {
                for (uint32_t ftz = 0; ftz < 2; ftz++)
                {
                    float got = _f32_chain_x(&view, data[3 * i], 0, 0, (EnvAssoc)assoc, ftz != 0);
                    AT(isfinite(got));
                    AT(fabs((double)got - exact) <= pr.e_x);
                }
            }
        }
    }
    AT(accepted >= 100);
    AT(ftz_refused >= 10);
    AT(refused >= ftz_refused);
    _path_series_index_destroy(&index);
    return 0;
}



/**
 * Reproduce every case of the private reference.py self-test with the C oracle.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_reference(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    uint8_t sel[300];
    EnvOracle out = {0};

    // Both extrema orders.
    double a[8] = {0.1, 0, 0.2, -8, 0.3, 9, 0.4, 0};
    double b[8] = {0.1, 0, 0.2, 9, 0.3, -8, 0.4, 0};
    uint64_t all4[4] = {0, 1, 2, 3};
    AT(_oracle_points(a, 4, 0, 1, sel, &out) && _selected_equals(sel, 4, all4, 4));
    AT(_oracle_points(b, 4, 0, 1, sel, &out) && _selected_equals(sel, 4, all4, 4));
    // Duplicate x.
    double c[8] = {0, 0, 0, 8, 0, -9, 0, 0};
    AT(_oracle_points(c, 4, 0, 1, sel, &out) && _selected_equals(sel, 4, all4, 4));
    // Full crossings, both directions.
    double d[4] = {-10, -5, 20, 7};
    double e[4] = {20, 7, -10, -5};
    uint64_t pair[2] = {0, 1};
    AT(_oracle_points(d, 2, 0, 10, sel, &out) && _selected_equals(sel, 2, pair, 2));
    AT(_oracle_points(e, 2, 0, 10, sel, &out) && _selected_equals(sel, 2, pair, 2));
    // Bin-boundary spike.
    double f[10] = {-2, 0, 0.999, -7, 1, 8, 1.01, 0, 3, 0};
    AT(_oracle_points(f, 5, 0, 2, sel, &out) && sel[1] && sel[2]);
    // Many gaps inside one bin: every two-point run survives.
    double many[600];
    for (uint32_t i = 0; i < 300; i++)
    {
        many[2 * i] = i % 3 == 2 ? NAN : 0.2;
        many[2 * i + 1] = i % 3 == 0 ? -1.0 : (i % 3 == 1 ? 1.0 : NAN);
    }
    AT(_oracle_points(many, 300, 0, 1, sel, &out));
    AT(out.runs == 100 && out.selected == 200 && out.bound >= 200);
    // A finite singleton between gaps is not an invented dot or connector.
    double g[12] = {0, 1, NAN, 0, 1, 3, NAN, 0, 2, 0, 3, 1};
    uint64_t tail[2] = {4, 5};
    AT(_oracle_points(g, 6, 0, 4, sel, &out) && _selected_equals(sel, 6, tail, 2));
    // An x reset across a gap fails closed.
    double h[10] = {0, 0, 1, 1, NAN, 0, 0, 2, 1, 3};
    AT(!_oracle_points(h, 5, 0, 2, sel, &out));

    // Random property: per run and column, first, min, max and last are retained.
    EnvRng rng = {42};
    const uint64_t n = 5000;
    double* xy = (double*)dvz_calloc(2 * n, sizeof(double));
    uint8_t* big = (uint8_t*)dvz_calloc(n, 1);
    int failed = 0;
    for (uint32_t seed = 0; seed < 50 && !failed; seed++)
    {
        // Sorted x in about [-50, 150], reversed for odd seeds.
        double x = -50;
        for (uint64_t i = 0; i < n; i++)
        {
            x += _rng_range(&rng, 0, 400.0 / (double)n);
            uint64_t row = seed % 2 ? n - 1 - i : i;
            xy[2 * row] = x;
            xy[2 * row + 1] = _rng_range(&rng, -3, 3);
        }
        for (uint32_t k = 0; k < 25; k++)
        {
            uint64_t row = _rng_next(&rng) % n;
            xy[2 * row] = NAN;
            xy[2 * row + 1] = NAN;
        }
        if (!_oracle_points(xy, n, 0, 100, big, &out))
        {
            failed = 1;
            break;
        }
        failed |= out.selected > out.bound;
        uint64_t start = 0;
        while (start < n && !failed)
        {
            if (!isfinite(xy[2 * start]))
            {
                start++;
                continue;
            }
            uint64_t end = start;
            while (end < n && isfinite(xy[2 * end]))
                end++;
            if (end - start >= 2)
            {
                for (int column = 0; column < 100; column++)
                {
                    uint64_t first = UINT64_MAX;
                    uint64_t last = 0;
                    uint64_t lo = 0;
                    uint64_t hi = 0;
                    for (uint64_t i = start; i < end; i++)
                    {
                        if (!(column <= xy[2 * i] && xy[2 * i] < column + 1))
                            continue;
                        if (first == UINT64_MAX)
                        {
                            first = lo = hi = i;
                        }
                        last = i;
                        lo = xy[2 * i + 1] < xy[2 * lo + 1] ? i : lo;
                        hi = xy[2 * i + 1] > xy[2 * hi + 1] ? i : hi;
                    }
                    if (first != UINT64_MAX)
                        failed |= !(big[first] && big[last] && big[lo] && big[hi]);
                }
            }
            start = end;
        }
    }
    dvz_free(xy);
    dvz_free(big);
    AT(!failed);
    return 0;
}



/**
 * Check the span planner against brute force and the oracle on random, edge, plateau and
 * cross-gap views, and that x reads grow with log N.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_span(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    EnvRng rng = {0xC2B2AE3D27D4EB4Full};
    const uint64_t n = 3000;
    float* position = (float*)dvz_calloc(3 * n, sizeof(float));
    uint32_t lengths[64];
    for (uint32_t it = 0; it < 120; it++)
    {
        bool reverse = it % 2 == 1;
        uint32_t count = _random_series(
            &rng, position, n, _rng_range(&rng, -150, 50), _rng_range(&rng, 60, 300), reverse,
            lengths, it % 3 == 0 ? 0 : 64);
        DvzPathEnvelopeView view = _view_identity(640, 480);
        float sx = (float)_rng_range(&rng, 0.5, 2.0) * (it % 4 == 3 ? -1.0f : 1.0f);
        _mat_affine(view.model, sx, (float)_rng_range(&rng, -5, 5), 1.0f, 0.0f);
        _mat_affine(view.proj, 2.0f / 400.0f, (float)_rng_range(&rng, -0.5, 0.5), 1.0f, 0.0f);
        if (it % 5 == 0)
        {
            view.left = 100;
            view.right = 260;
        }
        if (it % 7 == 0)
        {
            // Domain far outside the data: nothing can draw.
            view.left = 5000;
            view.right = 5100;
        }
        AT(_check_span_case(position, n, count > 0 ? lengths : NULL, count, &view, NULL) == 0);
    }

    // Edges: rows exactly on, just inside and just outside the domain edges, with plateaus.
    // alpha = 1 and beta = 0 exactly, so s(x) = x.
    const float xs[] = {
        90.0f,  99.0f,  99.99f, 100.0f, 100.0f, 100.0f, 100.25f, 150.0f, 199.0f,
        199.99f, 200.0f, 200.0f, 200.001f, 230.0f, 240.0f,
    };
    const uint64_t m = sizeof(xs) / sizeof(xs[0]);
    float edge[sizeof(xs) / sizeof(xs[0]) * 3];
    for (uint64_t i = 0; i < m; i++)
    {
        edge[3 * i] = xs[i];
        edge[3 * i + 1] = (float)(i % 3) - 1.0f;
        edge[3 * i + 2] = 0.0f;
    }
    DvzPathEnvelopeView view = _view_identity(512, 512);
    _mat_affine(view.proj, 1.0f / 256.0f, -1.0f, 1.0f, 0.0f);
    view.left = 100;
    view.right = 200;
    AT(_check_span_case(edge, m, NULL, 0, &view, NULL) == 0);
    // Same rows with a gap before each edge and two subpaths.
    edge[3 * 2 + 1] = NAN;
    edge[3 * 11 + 1] = NAN;
    uint32_t two[2] = {7, (uint32_t)(m - 7)};
    AT(_check_span_case(edge, m, two, 2, &view, NULL) == 0);
    // Two members straddling a narrow domain, same run then split by a gap.
    float straddle[3 * 3] = {0, 0, 0, 300, 0, 0, 301, 0, 0};
    view.left = 140;
    view.right = 141;
    AT(_check_span_case(straddle, 3, NULL, 0, &view, NULL) == 0);
    float split[5 * 3] = {0, 0, 0, 1, 0, 0, NAN, 0, 0, 300, 0, 0, 301, 0, 0};
    AT(_check_span_case(split, 5, NULL, 0, &view, NULL) == 0);

    // Plateau: a tiny scale maps thousands of rows to each column.
    const uint64_t pn = 20000;
    float* plateau = (float*)dvz_calloc(3 * pn, sizeof(float));
    for (uint64_t i = 0; i < pn; i++)
    {
        plateau[3 * i] = (float)i * 50.0f;
        plateau[3 * i + 1] = (float)_rng_range(&rng, -1, 1);
    }
    view = _view_identity(512, 512);
    _mat_affine(view.model, 1e-4f, 0.0f, 1.0f, 0.0f);
    _mat_affine(view.proj, 1.0f / 256.0f, -1.0f, 1.0f, 0.0f);
    view.left = 10;
    view.right = 90;
    AT(_check_span_case(plateau, pn, NULL, 0, &view, NULL) == 0);
    dvz_free(plateau);

    // x reads grow with log N: about 4 log2 N.
    for (uint32_t bits = 10; bits <= 20; bits += 5)
    {
        uint64_t count = 1ull << bits;
        float* rows = (float*)dvz_calloc(3 * count, sizeof(float));
        for (uint64_t i = 0; i < count; i++)
            rows[3 * i] = (float)i;
        DvzPathSeriesIndex index = {0};
        AT(_path_series_index_build(&index, rows, count, NULL, 0));
        DvzPathEnvelopeProjection pr = {0};
        view = _view_identity(512, 512);
        _mat_affine(view.proj, 1.0f / 256.0f, -1.0f, 1.0f, 0.0f);
        _mat_affine(view.model, 512.0f / (float)count, 0.0f, 1.0f, 0.0f);
        AT(_path_envelope_projection(&view, &index, &pr).reason == DVZ_PATH_LINE_REASON_NONE);
        DvzPathEnvelopeSpan span = {0};
        AT(_path_envelope_find_span(&index, rows, &pr, 100, 200, &span));
        AT(!span.empty);
        AT(span.probes <= 4 * (uint64_t)bits + 4);
        _path_series_index_destroy(&index);
        dvz_free(rows);
    }
    dvz_free(position);
    return 0;
}



/**
 * Check the complete run table under small limits, capacity growth and clamping, windows,
 * passes, byte totals and dispatch limits.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_limits(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzPathEnvelopeLimits portable = _path_envelope_portable_limits();
    AT(portable.max_buffer_size == 256ull << 20 && portable.max_storage_binding == 128ull << 20);
    AT(portable.storage_align == 256 && portable.max_workgroups_per_dim == 65535);

    // 1000 two-row runs separated by gaps; the view sees only a few of them.
    const uint64_t runs = 1000;
    const uint64_t n = 3 * runs;
    float* rows = (float*)dvz_calloc(3 * n, sizeof(float));
    for (uint64_t r = 0; r < runs; r++)
    {
        rows[3 * (3 * r) + 0] = (float)(4 * r);
        rows[3 * (3 * r + 1) + 0] = (float)(4 * r + 1);
        rows[3 * (3 * r + 2) + 0] = NAN;
    }
    DvzPathSeriesIndex index = {0};
    AT(_path_series_index_build(&index, rows, n, NULL, 0));
    AT(index.run_count == runs);
    DvzPathEnvelopeView view = _view_identity(32, 32);
    _mat_affine(view.proj, 1.0f / 16.0f, -1.0f, 1.0f, 0.0f);
    DvzPathEnvelopeLimits limits = portable;
    limits.max_storage_binding = 4096;
    DvzPathEnvelopePlan plan = _path_envelope_plan_view(&index, rows, &view, &limits, 0);
    // 8 R = 8000 bytes of run table exceed the binding although few runs are visible.
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(plan.verdict.detail[0] == 8000 && plan.verdict.detail[1] == 4096);
    AT(plan.span.probes == 0 && plan.capacity == 0);

    limits.max_storage_binding = 8192;
    plan = _path_envelope_plan_view(&index, rows, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_NONE);
    AT(plan.bins == 32 && plan.span.span_runs <= 10);
    AT(plan.slots == 33 + plan.span.span_runs);
    AT(plan.capacity == plan.slots);
    // Fixed windows: q = 256 / gcd(256, 12) = 64, K = floor(8192 / 768) * 64 = 640.
    AT(plan.window_samples == 640);
    AT(plan.window_first == plan.span.p_lo / 640);
    AT(plan.compute_passes == 3 * plan.window_count + 2);
    AT(plan.gpu_bytes == 168 * plan.capacity + 256 * (plan.window_count + 1));

    // Capacity: keep when it fits, grow by half, clamp at binding / 128 = 64 slots.
    uint64_t s = plan.slots;
    plan = _path_envelope_plan_view(&index, rows, &view, &limits, s + 5);
    AT(plan.capacity == s + 5);
    plan = _path_envelope_plan_view(&index, rows, &view, &limits, s - 1);
    AT(plan.capacity == (s - 1) + s / 2 || plan.capacity == 64);
    AT(plan.capacity <= 64 && plan.capacity >= s);
    plan = _path_envelope_plan_view(&index, rows, &view, &limits, s - 2);
    uint64_t grown = (s - 2) + (s - 1) / 2;
    AT(plan.capacity == (grown < 64 ? grown : 64));
    // Growth past the cap clamps to 64 slots.
    view = _view_identity(48, 48);
    _mat_affine(view.proj, 1.0f / 24.0f, -1.0f, 1.0f, 0.0f);
    plan = _path_envelope_plan_view(&index, rows, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_NONE);
    s = plan.slots;
    AT(s > 44 && s <= 64);
    plan = _path_envelope_plan_view(&index, rows, &view, &limits, s - 1);
    AT(plan.capacity == 64);
    view = _view_identity(64, 64);
    _mat_affine(view.proj, 1.0f / 32.0f, -1.0f, 1.0f, 0.0f);
    plan = _path_envelope_plan_view(&index, rows, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(plan.verdict.detail[1] == 64);

    // Window grid on the portable floor and a multi-window span.
    AT(_path_envelope_plan_view(&index, rows, &view, &portable, 0).window_samples == 11184768);
    limits = portable;
    limits.max_storage_binding = 1536;
    limits.max_buffer_size = 1ull << 20;
    view = _view_identity(8, 8);
    _mat_affine(view.model, 1.0f / 64.0f, 0.0f, 1.0f, 0.0f);
    _mat_affine(view.proj, 1.0f / 4.0f, -1.0f, 1.0f, 0.0f);
    float* line = (float*)dvz_calloc(3 * 1024, sizeof(float));
    for (uint64_t i = 0; i < 1024; i++)
        line[3 * i] = (float)i;
    AT(_path_series_index_build(&index, line, 1024, NULL, 0));
    plan = _path_envelope_plan_view(&index, line, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_NONE);
    AT(plan.window_samples == 128);
    AT(plan.window_first == plan.span.p_lo / 128);
    AT(plan.window_count == plan.span.p_hi / 128 - plan.window_first + 1);
    AT(plan.window_count >= 4 && plan.compute_passes == 3 * plan.window_count + 2);

    // Packed positions: 12 N bytes must fit one buffer.
    limits.max_buffer_size = 12 * 1024 - 1;
    plan = _path_envelope_plan_view(&index, line, &view, &limits, 0);
    AT(plan.verdict.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(plan.verdict.detail[0] == 12 * 1024);
    // Dispatch limits and storage-buffer count.
    limits = portable;
    limits.max_workgroups_per_dim = 0;
    AT(_path_envelope_plan_view(&index, line, &view, &limits, 0).verdict.reason ==
       DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    limits = portable;
    limits.max_storage_buffers_per_stage = 3;
    AT(_path_envelope_plan_view(&index, line, &view, &limits, 0).verdict.reason ==
       DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    _path_series_index_destroy(&index);
    dvz_free(rows);
    dvz_free(line);
    return 0;
}



/**
 * Check the instance byte layout, packed positions and the y key order.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_abi(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    AT(DVZ_PATH_ENVELOPE_INSTANCE_BYTES == DVZ_PATH_ENVELOPE_INSTANCE_WORDS * 4);
    AT(DVZ_PATH_ENVELOPE_SLOT_BYTES == DVZ_PATH_ENVELOPE_SLOT_WORDS * 4);
    AT(DVZ_PATH_ENVELOPE_PARAM_WORDS * 4 <= DVZ_PATH_ENVELOPE_PARAM_STRIDE);
    AT(DVZ_PATH_ENVELOPE_POSITION_BYTES == 3 * sizeof(float));

    float p0[3] = {1.5f, -2.0f, 0.25f};
    float p1[3] = {3.0f, 4.0f, 0.25f};
    uint32_t words[DVZ_PATH_ENVELOPE_INSTANCE_WORDS] = {0};
    _path_envelope_encode_instance(p0, 7u | DVZ_PATH_ENVELOPE_CAP_FLAG, p1, 9u, words);
    uint8_t bytes[DVZ_PATH_ENVELOPE_INSTANCE_BYTES];
    memcpy(bytes, words, sizeof(bytes));
    float f[3];
    uint32_t u = 0;
    memcpy(f, bytes + DVZ_PATH_ENVELOPE_INSTANCE_P0, sizeof(f));
    AT(f[0] == 1.5f && f[1] == -2.0f && f[2] == 0.25f);
    memcpy(&u, bytes + DVZ_PATH_ENVELOPE_INSTANCE_A, 4);
    AT(u == (7u | DVZ_PATH_ENVELOPE_CAP_FLAG));
    memcpy(f, bytes + DVZ_PATH_ENVELOPE_INSTANCE_P1, sizeof(f));
    AT(f[0] == 3.0f && f[1] == 4.0f && f[2] == 0.25f);
    memcpy(&u, bytes + DVZ_PATH_ENVELOPE_INSTANCE_B, 4);
    AT(u == 9u);
    // The earlier 0/12/24/28 packing would have put p1 at 24; it must not.
    AT(DVZ_PATH_ENVELOPE_INSTANCE_P1 == 16 && DVZ_PATH_ENVELOPE_INSTANCE_B == 28);

    // Packed rows: row i, component c at float word 3 i + c (no vec3 16-byte stride).
    float packed[3 * 3] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t* raw = (uint8_t*)packed;
    memcpy(&f[0], raw + 2 * DVZ_PATH_ENVELOPE_POSITION_BYTES + 4, 4);
    AT(f[0] == 7.0f);

    // y keys: order matches float order; -0 and +0 share one key; the sentinel stays above.
    const float ys[] = {
        -FLT_MAX, -1.0f, -FLT_MIN, -1e-45f, -0.0f, 0.0f, 1e-45f, FLT_MIN, 1.0f, FLT_MAX,
    };
    const uint32_t count = sizeof(ys) / sizeof(ys[0]);
    for (uint32_t i = 0; i + 1 < count; i++)
    {
        uint32_t k0 = _path_envelope_ykey(ys[i]);
        uint32_t k1 = _path_envelope_ykey(ys[i + 1]);
        if (ys[i] == ys[i + 1])
        {
            AT(k0 == k1);
        }
        else
        {
            AT(k0 < k1);
        }
        AT(k1 < DVZ_PATH_ENVELOPE_EMPTY);
    }
    AT(_path_envelope_ykey(-0.0f) == 0x80000000u);
    return 0;
}



/**
 * Check cap reach against the stroke shader's cap quads, including Sol's rotated square-cap
 * counterexample, and refusal of unknown caps.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_caps(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const double w = 40.0;
    const double outer = w / 2 + 1.5;
    AC(_path_envelope_cap_reach(DVZ_SEGMENT_CAP_BUTT, w), outer, 1e-12);
    AC(_path_envelope_cap_reach(DVZ_SEGMENT_CAP_NONE, w), outer, 1e-12);
    AC(_path_envelope_cap_reach(DVZ_SEGMENT_CAP_ROUND, w), hypot(outer, outer), 1e-12);
    AC(_path_envelope_cap_reach(DVZ_SEGMENT_CAP_SQUARE, w), hypot(outer, outer), 1e-12);
    AC(_path_envelope_cap_reach(DVZ_SEGMENT_CAP_TRIANGLE_OUT, w), hypot(3 * w + 1, 1.5 * w + 1),
       1e-9);
    AT(isnan(_path_envelope_cap_reach((DvzSegmentCap)99, w)));
    AT(isnan(_path_envelope_blocker_reach(DVZ_SEGMENT_CAP_ROUND, (DvzSegmentCap)99, w)));

    // Segment (100, 100) -> (150, 150), width 40, square start cap. Query pixel centre
    // (72.5, 100.5) lies inside the cap: longitudinal -19.09, lateral 19.80.
    const double dx = 1.0 / sqrt(2.0);
    const double vx = 72.5 - 100.0;
    const double vy = 100.5 - 100.0;
    double along = vx * dx + vy * dx;
    double across = -vx * dx + vy * dx;
    AC(along, -19.09, 0.01);
    AC(across, 19.80, 0.01);
    AT(along >= -w / 2 && along <= 0 && fabs(across) <= w / 2);
    double dist = hypot(vx, vy);
    double old_radius = w / 2 + 1.0 + 0.5 + 1.0;
    AT(dist > old_radius);
    double reach = _path_envelope_blocker_reach(DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_BUTT, w);
    AT(dist + 0.5 * sqrt(2.0) <= reach);

    // Triangle-out tip: 3 w + 1 along the segment, beyond any w-based radius.
    reach = _path_envelope_blocker_reach(DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_TRIANGLE_OUT, w);
    AT(reach >= 3 * w + 1 + 0.5 * sqrt(2.0));
    AT(3 * w > old_radius);
    // Round joins between envelope segments are covered even with butt end caps.
    reach = _path_envelope_blocker_reach(DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT, w);
    AT(reach >= hypot(outer, outer) + 0.5);
    return 0;
}
