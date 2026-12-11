/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  CPU tessellation of DATA-interpolated polylines on projected panels (ARCH-XFORM-1 X2)        */
/*************************************************************************************************/

/*
 * A DATA-interpolated attachment on a projected panel follows the projection between its
 * vertices. Each source edge is split at its parameter midpoint, in scaled coordinates, while the
 * projected midpoint lies more than 0.25 device pixel from the projected chord midpoint at the
 * largest zoom of the current zoom bucket (pixels per projected unit in [2^b, 2^(b+1))). POLAR
 * edges are first split into pieces turning by at most a quarter turn, so a midpoint that lands on
 * the chord of a long spiral cannot stop the refinement. Each quarter turn then gets at most depth
 * 8 (256 pieces); a deeper need is recorded with its worst error.
 * Edges of constant scaled radius (polar rings) get points at the angular step whose sagitta
 * meets the same tolerance. Source vertices are kept, each added vertex records its source edge
 * and parameter, and a polyline above the vertex budget is not built.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "core/coord_transform_internal.h"

#include <float.h>
#include <math.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "core/axis_scale_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define TESS_MAX_DEPTH 8u
#define DVZ_TESS_PI    3.14159265358979323846
#define TESS_MAX_TURN  (0.5 * DVZ_TESS_PI)



/*************************************************************************************************/
/*  Budget                                                                                       */
/*************************************************************************************************/

static uint64_t _tess_budget = DVZ_COORD_TESS_DEFAULT_BUDGET;


uint64_t _coord_tessellation_set_budget(uint64_t budget)
{
    const uint64_t previous = _tess_budget;
    _tess_budget = budget > 0 ? budget : DVZ_COORD_TESS_DEFAULT_BUDGET;
    return previous;
}


uint64_t _coord_tessellation_budget(void) { return _tess_budget; }


static uint64_t _tess_build_count = 0;


uint64_t _coord_tessellation_build_count(void) { return _tess_build_count; }



/*************************************************************************************************/
/*  Output                                                                                       */
/*************************************************************************************************/

typedef struct
{
    DvzCoordTessPolyline* out;
    uint64_t capacity;
    uint64_t budget;
    double tol;    /* tolerance in projected units at the bucket's largest zoom */
    double ppu;    /* pixels per projected unit at the bucket's largest zoom */
    bool overflow; /* allocation failure */
} TessCtx;


static bool _tess_push(TessCtx* c, const double p[2], double z, uint64_t row, float t)
{
    DvzCoordTessPolyline* out = c->out;
    if (out->count >= c->budget)
    {
        out->budget_exceeded = true;
        return false;
    }
    if (out->count == c->capacity)
    {
        uint64_t cap = c->capacity > 0 ? 2 * c->capacity : 64;
        if (cap > c->budget)
            cap = c->budget;
        float* pos = (float*)dvz_realloc(out->position, cap * 3 * sizeof(float));
        if (pos == NULL)
        {
            c->overflow = true;
            return false;
        }
        out->position = pos;
        uint64_t* rows = (uint64_t*)dvz_realloc(out->src_row, cap * sizeof(uint64_t));
        if (rows == NULL)
        {
            c->overflow = true;
            return false;
        }
        out->src_row = rows;
        float* ts = (float*)dvz_realloc(out->src_t, cap * sizeof(float));
        if (ts == NULL)
        {
            c->overflow = true;
            return false;
        }
        out->src_t = ts;
        c->capacity = cap;
    }
    const uint64_t k = out->count++;
    out->position[3 * k + 0] = (float)p[0];
    out->position[3 * k + 1] = (float)p[1];
    out->position[3 * k + 2] = (float)z;
    out->src_row[k] = row;
    out->src_t[k] = t;
    return true;
}



/*************************************************************************************************/
/*  Edge refinement                                                                              */
/*************************************************************************************************/

static void _tess_project(const DvzCoordProjection* proj, const double s[2], double out[2])
{
    _coord_projection_forward(proj, s, out);
}


/* Midpoint refinement between scaled points a and b (parameters ta, tb), emitting interior points
 * in order. */
static bool _tess_refine(
    TessCtx* c, const DvzCoordProjection* proj, const double sa[2], const double sb[2],
    const double pa[2], const double pb[2], double za, double zb, double ta, double tb,
    uint32_t depth, uint64_t row)
{
    const double sm[2] = {0.5 * (sa[0] + sb[0]), 0.5 * (sa[1] + sb[1])};
    double pm[2] = {0};
    _tess_project(proj, sm, pm);
    if (!isfinite(pm[0]) || !isfinite(pm[1]))
        return true;
    const double ex = pm[0] - 0.5 * (pa[0] + pb[0]);
    const double ey = pm[1] - 0.5 * (pa[1] + pb[1]);
    const double err = hypot(ex, ey);
    // A midpoint test alone misses a long spiral whose midpoint lands on the chord (a turn of
    // 2 pi): POLAR edges are split until each piece turns by at most a quarter turn.
    const double dtheta = proj->kind == DVZ_COORD_TRANSFORM_POLAR ? fabs(sb[0] - sa[0]) : 0.0;
    const bool force = dtheta > TESS_MAX_TURN;
    if (!force && !(err > c->tol))
        return true;
    // Quarter-turn splits do not count toward the depth: each quarter turn gets up to 2^8
    // pieces, and the vertex budget bounds the total.
    if (!force && depth >= TESS_MAX_DEPTH)
    {
        c->out->depth_limited = true;
        c->out->worst_error_px = fmax(c->out->worst_error_px, err * c->ppu);
        return true;
    }
    const uint32_t next = force ? depth : depth + 1;
    const double zm = 0.5 * (za + zb);
    const double tm = 0.5 * (ta + tb);
    if (!_tess_refine(c, proj, sa, sm, pa, pm, za, zm, ta, tm, next, row))
        return false;
    if (!_tess_push(c, pm, zm, row, (float)tm))
        return false;
    return _tess_refine(c, proj, sm, sb, pm, pb, zm, zb, tm, tb, next, row);
}


/* Constant scaled radius on POLAR: points at the angular step of the tolerance. */
static bool _tess_ring(
    TessCtx* c, const DvzCoordProjection* proj, const double sa[2], const double sb[2], double za,
    double zb, uint64_t row)
{
    const double rho = sa[1] - proj->rho0;
    const double dtheta = fabs(sb[0] - sa[0]);
    if (!(rho > 0.0) || !(dtheta > 0.0))
        return true;
    const double ratio = 1.0 - c->tol / rho;
    const double step = ratio <= -1.0 ? DVZ_TESS_PI : 2.0 * acos(ratio);
    double n = ceil(dtheta / step);
    // Up to 2^8 pieces per quarter turn, like the midpoint refinement.
    const double max_pieces =
        (double)(1u << TESS_MAX_DEPTH) * fmax(1.0, ceil(dtheta / TESS_MAX_TURN));
    if (n > max_pieces)
    {
        const double half = 0.5 * dtheta / max_pieces;
        c->out->depth_limited = true;
        c->out->worst_error_px = fmax(c->out->worst_error_px, rho * (1.0 - cos(half)) * c->ppu);
        n = max_pieces;
    }
    const uint32_t pieces = (uint32_t)n;
    for (uint32_t k = 1; k < pieces; k++)
    {
        const double t = (double)k / (double)pieces;
        const double s[2] = {sa[0] + t * (sb[0] - sa[0]), sa[1]};
        double p[2] = {0};
        _tess_project(proj, s, p);
        if (!_tess_push(c, p, za + t * (zb - za), row, (float)t))
            return false;
    }
    return true;
}



/*************************************************************************************************/
/*  Polylines                                                                                    */
/*************************************************************************************************/

/* Local transform then per-axis scales, in float64. */
static void
_tess_scaled(const DvzVisual* visual, const DvzCoordChain* chain, const float* row, double out[3])
{
    double p[3] = {row[0], row[1], row[2]};
    if (visual != NULL && visual->has_local_transform)
    {
        double q[4] = {0};
        for (uint32_t r = 0; r < 4; r++)
            q[r] = (double)visual->local_transform[0][r] * p[0] +
                   (double)visual->local_transform[1][r] * p[1] +
                   (double)visual->local_transform[2][r] * p[2] +
                   (double)visual->local_transform[3][r];
        const double w = q[3] != 0.0 ? q[3] : 1.0;
        p[0] = q[0] / w;
        p[1] = q[1] / w;
        p[2] = q[2] / w;
    }
    out[0] = _axis_scale_forward(&chain->scales[0], p[0]);
    out[1] = _axis_scale_forward(&chain->scales[1], p[1]);
    out[2] = p[2];
}


bool _coord_tessellate_polyline(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* rows, uint64_t count,
    const uint32_t* subpath_lengths, uint32_t subpath_count, DvzCoordTessPolyline* out)
{
    ANN(chain);
    ANN(out);
    memset(out, 0, sizeof(*out));
    if (rows == NULL || count == 0)
        return true;
    _tess_build_count++;
    const uint32_t n_sub = subpath_count > 0 ? subpath_count : 1;
    out->subpath_lengths = (uint32_t*)dvz_calloc(n_sub, sizeof(uint32_t));
    if (out->subpath_lengths == NULL)
        return false;
    out->subpath_count = subpath_count;

    TessCtx c = {
        .out = out,
        .budget = _tess_budget / DVZ_COORD_TESS_VERTICES_PER_ROW,
        .ppu = chain->px_per_unit,
        .tol =
            chain->px_per_unit > 0.0 ? DVZ_COORD_TESS_TOLERANCE_PX / chain->px_per_unit : INFINITY,
    };
    const DvzCoordProjection* proj = &chain->projection;
    uint64_t offset = 0;
    for (uint32_t sp = 0; sp < n_sub; sp++)
    {
        const uint64_t length = subpath_count > 0 ? subpath_lengths[sp] : count;
        if (offset + length > count)
            break;
        const uint64_t before = out->count;
        double s0[3] = {0}, p0[2] = {0};
        for (uint64_t i = 0; i < length; i++)
        {
            const uint64_t r = offset + i;
            double s1[3] = {0}, p1[2] = {0};
            _tess_scaled(visual, chain, &rows[3 * r], s1);
            _tess_project(proj, s1, p1);
            if (i > 0 && isfinite(p0[0]) && isfinite(p0[1]) && isfinite(p1[0]) && isfinite(p1[1]))
            {
                const bool ring = proj->kind == DVZ_COORD_TRANSFORM_POLAR && s0[1] == s1[1];
                const bool ok =
                    ring
                        ? _tess_ring(&c, proj, s0, s1, s0[2], s1[2], r - 1)
                        : _tess_refine(&c, proj, s0, s1, p0, p1, s0[2], s1[2], 0.0, 1.0, 0, r - 1);
                if (!ok)
                    goto stop;
            }
            if (!_tess_push(&c, p1, s1[2], r, 0.0f))
                goto stop;
            memcpy(s0, s1, sizeof(s0));
            memcpy(p0, p1, sizeof(p0));
        }
        out->subpath_lengths[sp] = (uint32_t)(out->count - before);
        offset += length;
    }
    return true;

stop:
    if (c.overflow)
    {
        _coord_tess_polyline_free(out);
        return false;
    }
    // Budget exceeded: nothing usable is returned; the attachment is not drawn.
    const bool exceeded = out->budget_exceeded;
    _coord_tess_polyline_free(out);
    out->budget_exceeded = exceeded;
    return true;
}


void _coord_tess_polyline_free(DvzCoordTessPolyline* tess)
{
    if (tess == NULL)
        return;
    dvz_free(tess->position);
    dvz_free(tess->src_row);
    dvz_free(tess->src_t);
    dvz_free(tess->subpath_lengths);
    memset(tess, 0, sizeof(*tess));
}



/*************************************************************************************************/
/*  Triangle fills (XA4)                                                                         */
/*************************************************************************************************/

typedef struct
{
    const DvzCoordProjection* proj;
    double tol; /* tolerance in projected units at the bucket's largest zoom */
    double ppu; /* pixels per projected unit at the bucket's largest zoom */
    bool depth_limited;
    double worst_error_px;
} FillCtx;


/* Scaled point at piece s of m along the canonical edge a -> b; the ends are exact. */
static void _fill_edge_point(
    const double a[2], const double b[2], uint32_t s, uint32_t m, double out[2])
{
    if (s == 0)
    {
        out[0] = a[0];
        out[1] = a[1];
        return;
    }
    if (s == m)
    {
        out[0] = b[0];
        out[1] = b[1];
        return;
    }
    const double u = (double)s / (double)m;
    out[0] = a[0] + u * (b[0] - a[0]);
    out[1] = a[1] + u * (b[1] - a[1]);
}


/* Canonical edge orientation: the lexicographically smaller scaled point first. */
static bool _fill_edge_swapped(const double a[2], const double b[2])
{
    return a[0] > b[0] || (a[0] == b[0] && a[1] > b[1]);
}


/*
 * Power-of-two piece count of one scaled edge: the smallest count whose projected pieces all stay
 * within the tolerance of their chord, at least one piece per quarter turn on POLAR. The count
 * depends on the unordered edge only.
 */
static uint32_t _fill_edge_pieces(FillCtx* c, const double a_in[2], const double b_in[2])
{
    const bool swap = _fill_edge_swapped(a_in, b_in);
    const double* a = swap ? b_in : a_in;
    const double* b = swap ? a_in : b_in;
    uint32_t m0 = 1;
    if (c->proj->kind == DVZ_COORD_TRANSFORM_POLAR)
    {
        const double turns = ceil(fabs(b[0] - a[0]) / TESS_MAX_TURN);
        while ((double)m0 < turns && m0 < (1u << 20))
            m0 <<= 1;
    }
    const uint32_t m_max = m0 << TESS_MAX_DEPTH;
    for (uint32_t m = m0;; m <<= 1)
    {
        double worst = 0.0;
        double s0[2] = {0}, p0[2] = {0};
        _fill_edge_point(a, b, 0, m, s0);
        _tess_project(c->proj, s0, p0);
        for (uint32_t k = 0; k < m; k++)
        {
            double s1[2] = {0}, p1[2] = {0}, sm[2] = {0}, pm[2] = {0};
            _fill_edge_point(a, b, k + 1, m, s1);
            _tess_project(c->proj, s1, p1);
            sm[0] = 0.5 * (s0[0] + s1[0]);
            sm[1] = 0.5 * (s0[1] + s1[1]);
            _tess_project(c->proj, sm, pm);
            const double err = hypot(pm[0] - 0.5 * (p0[0] + p1[0]), pm[1] - 0.5 * (p0[1] + p1[1]));
            if (isfinite(err))
                worst = fmax(worst, err);
            memcpy(p0, p1, sizeof(p0));
            memcpy(s0, s1, sizeof(s0));
        }
        if (!(worst > c->tol))
            return m;
        if (m >= m_max)
        {
            c->depth_limited = true;
            c->worst_error_px = fmax(c->worst_error_px, worst * c->ppu);
            return m;
        }
    }
}


/* Grid vertex index of (i, j) in a level-n triangle grid (i + j <= n). */
static uint64_t _fill_grid_index(uint32_t n, uint32_t i, uint32_t j)
{
    return (uint64_t)i * (n + 1) - (uint64_t)i * (i - (i > 0 ? 1u : 0u)) / 2u + j;
}


static uint64_t _fill_grid_vertices(uint32_t n) { return (uint64_t)(n + 1) * (n + 2) / 2; }


typedef struct
{
    double s[3][3]; /* scaled corners */
    uint32_t pieces[3]; /* edges 0-1, 0-2, 1-2 */
    uint32_t level;
    bool valid;
} FillTri;


static uint64_t _fill_corner(const uint32_t* tri_index, uint64_t t, uint32_t k)
{
    return tri_index != NULL ? (uint64_t)tri_index[3 * t + k] : 3 * t + k;
}


/*
 * Snap a boundary grid point onto its edge polyline. The edge runs from corner ca to corner cb
 * with own parameter q / n; the polyline has m pieces in the canonical orientation. Returns the
 * projected point and the weight of corner cb.
 */
static void _fill_boundary_point(
    const FillCtx* c, const FillTri* tri, uint32_t ca, uint32_t cb, uint32_t m, uint32_t q,
    uint32_t n, double out[2], double* out_wb)
{
    const double* a = tri->s[ca];
    const double* b = tri->s[cb];
    const bool swap = _fill_edge_swapped(a, b);
    const uint32_t qc = swap ? n - q : q;
    // Round qc * m / n to the nearest piece, in integers.
    const uint32_t sc = (uint32_t)(((uint64_t)2 * qc * m + n) / ((uint64_t)2 * n));
    double sp[2] = {0};
    _fill_edge_point(swap ? b : a, swap ? a : b, sc, m, sp);
    _tess_project(c->proj, sp, out);
    const uint32_t s_own = swap ? m - sc : sc;
    *out_wb = (double)s_own / (double)m;
}


bool _coord_tessellate_triangles(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* rows, uint64_t row_count,
    const uint32_t* tri_index, uint64_t tri_count, DvzCoordTessFill* out)
{
    ANN(chain);
    ANN(out);
    memset(out, 0, sizeof(*out));
    out->tri_count = tri_count;
    if (rows == NULL || row_count == 0 || tri_count == 0)
        return true;
    _tess_build_count++;
    FillCtx c = {
        .proj = &chain->projection,
        .ppu = chain->px_per_unit,
        .tol =
            chain->px_per_unit > 0.0 ? DVZ_COORD_TESS_TOLERANCE_PX / chain->px_per_unit : INFINITY,
    };
    FillTri* tris = (FillTri*)dvz_calloc(tri_count, sizeof(FillTri));
    if (tris == NULL)
        return false;

    // Pass 1: edge piece counts, triangle levels and the derived sizes, against the budget.
    const uint64_t budget = _tess_budget;
    uint64_t vertices = 0, indices = 0;
    for (uint64_t t = 0; t < tri_count; t++)
    {
        FillTri* tri = &tris[t];
        tri->valid = true;
        for (uint32_t k = 0; k < 3 && tri->valid; k++)
        {
            const uint64_t r = _fill_corner(tri_index, t, k);
            double p[2] = {0};
            tri->valid = r < row_count;
            if (!tri->valid)
                break;
            _tess_scaled(visual, chain, &rows[3 * r], tri->s[k]);
            _tess_project(c.proj, tri->s[k], p);
            tri->valid = isfinite(p[0]) && isfinite(p[1]);
        }
        if (!tri->valid)
        {
            out->hidden++;
            continue;
        }
        tri->pieces[0] = _fill_edge_pieces(&c, tri->s[0], tri->s[1]);
        tri->pieces[1] = _fill_edge_pieces(&c, tri->s[0], tri->s[2]);
        tri->pieces[2] = _fill_edge_pieces(&c, tri->s[1], tri->s[2]);
        uint32_t n = tri->pieces[0];
        n = n > tri->pieces[1] ? n : tri->pieces[1];
        n = n > tri->pieces[2] ? n : tri->pieces[2];
        tri->level = n;
        vertices += _fill_grid_vertices(n);
        indices += 3 * (uint64_t)n * n;
        if (vertices > budget || vertices > UINT32_MAX || indices > UINT32_MAX)
        {
            out->budget_exceeded = true;
            dvz_free(tris);
            return true;
        }
    }
    out->depth_limited = c.depth_limited;
    out->worst_error_px = c.worst_error_px;
    if (vertices == 0)
    {
        dvz_free(tris);
        return true;
    }

    out->position = (float*)dvz_calloc(vertices * 3, sizeof(float));
    out->weight = (float*)dvz_calloc(vertices * 3, sizeof(float));
    out->src_tri = (uint32_t*)dvz_calloc(vertices, sizeof(uint32_t));
    out->index = (uint32_t*)dvz_calloc(indices, sizeof(uint32_t));
    if (out->position == NULL || out->weight == NULL || out->src_tri == NULL || out->index == NULL)
    {
        dvz_free(tris);
        _coord_tess_fill_free(out);
        return false;
    }

    // Pass 2: grid points (interior projected, boundary snapped onto the edge polylines) and the
    // n * n triangles of each grid.
    uint64_t v0 = 0, ii = 0;
    for (uint64_t t = 0; t < tri_count; t++)
    {
        const FillTri* tri = &tris[t];
        if (!tri->valid)
            continue;
        const uint32_t n = tri->level;
        for (uint32_t i = 0; i <= n; i++)
        {
            for (uint32_t j = 0; i + j <= n; j++)
            {
                double w1 = (double)i / n, w2 = (double)j / n;
                double p[2] = {0};
                if (i == 0 && j == 0)
                    _tess_project(c.proj, tri->s[0], p);
                else if (i == n)
                    _tess_project(c.proj, tri->s[1], p);
                else if (j == n)
                    _tess_project(c.proj, tri->s[2], p);
                else if (j == 0) // edge 0 -> 1
                {
                    double wb = 0.0;
                    _fill_boundary_point(&c, tri, 0, 1, tri->pieces[0], i, n, p, &wb);
                    w1 = wb;
                    w2 = 0.0;
                }
                else if (i == 0) // edge 0 -> 2
                {
                    double wb = 0.0;
                    _fill_boundary_point(&c, tri, 0, 2, tri->pieces[1], j, n, p, &wb);
                    w1 = 0.0;
                    w2 = wb;
                }
                else if (i + j == n) // edge 1 -> 2
                {
                    double wb = 0.0;
                    _fill_boundary_point(&c, tri, 1, 2, tri->pieces[2], j, n, p, &wb);
                    w1 = 1.0 - wb;
                    w2 = wb;
                }
                else
                {
                    const double s[2] = {
                        tri->s[0][0] + w1 * (tri->s[1][0] - tri->s[0][0]) +
                            w2 * (tri->s[2][0] - tri->s[0][0]),
                        tri->s[0][1] + w1 * (tri->s[1][1] - tri->s[0][1]) +
                            w2 * (tri->s[2][1] - tri->s[0][1]),
                    };
                    _tess_project(c.proj, s, p);
                }
                const double w0 = 1.0 - w1 - w2;
                const uint64_t v = v0 + _fill_grid_index(n, i, j);
                out->position[3 * v + 0] = (float)p[0];
                out->position[3 * v + 1] = (float)p[1];
                out->position[3 * v + 2] =
                    (float)(w0 * tri->s[0][2] + w1 * tri->s[1][2] + w2 * tri->s[2][2]);
                out->weight[3 * v + 0] = (float)w0;
                out->weight[3 * v + 1] = (float)w1;
                out->weight[3 * v + 2] = (float)w2;
                out->src_tri[v] = (uint32_t)t;
            }
        }
        for (uint32_t i = 0; i < n; i++)
        {
            for (uint32_t j = 0; i + j < n; j++)
            {
                out->index[ii++] = (uint32_t)(v0 + _fill_grid_index(n, i, j));
                out->index[ii++] = (uint32_t)(v0 + _fill_grid_index(n, i + 1, j));
                out->index[ii++] = (uint32_t)(v0 + _fill_grid_index(n, i, j + 1));
                if (i + j + 1 < n)
                {
                    out->index[ii++] = (uint32_t)(v0 + _fill_grid_index(n, i + 1, j));
                    out->index[ii++] = (uint32_t)(v0 + _fill_grid_index(n, i + 1, j + 1));
                    out->index[ii++] = (uint32_t)(v0 + _fill_grid_index(n, i, j + 1));
                }
            }
        }
        v0 += _fill_grid_vertices(n);
    }
    ASSERT(v0 == vertices);
    ASSERT(ii == indices);
    out->vertex_count = vertices;
    out->index_count = indices;
    dvz_free(tris);
    return true;
}


void _coord_tess_fill_free(DvzCoordTessFill* fill)
{
    if (fill == NULL)
        return;
    dvz_free(fill->position);
    dvz_free(fill->weight);
    dvz_free(fill->src_tri);
    dvz_free(fill->index);
    const uint64_t tri_count = fill->tri_count;
    memset(fill, 0, sizeof(*fill));
    fill->tri_count = tri_count;
}
