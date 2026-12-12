// Screen-space dash coverage of stroked paths. Requires stroke.glsl and path_join.glsl.
//
// The dash scan passes give each segment the arc at its start, reduced modulo the period; the
// vertex stage turns it into the arc at the frame start q1. A fragment's arc coordinate is that
// value plus its distance along the segment, so dashes stay continuous across vertices, joins,
// frustum cuts and panning, and restart at every finite run start (Rougier 2013, section 4:
// reference to the nearest dash end; caps by distance functions, Table 1). Corners do not
// restart the pattern: a dash cap within half a width of a vertex continues along the next
// segment, so caps follow the path there (Rougier 2013, section 7, first limitation).
//
// dash[0] = (even entry count, period, offset, dash cap); dash[1..4] hold the 16 entries, in
// physical pixels. Interval k is on over [P_2k, P_2k+1) of the pattern (half-open).

const uint DVZ_PATH_DASH_MAX_ENTRIES = 16u;
// DvzSegmentCap values not named in stroke.glsl.
const int DVZ_PATH_DASH_CAP_ROUND = 1;
const int DVZ_PATH_DASH_CAP_TRIANGLE_IN = 2;
const int DVZ_PATH_DASH_CAP_SQUARE = 4;


float dvz_path_dash_entry(vec4 dash[5], uint i)
{
    return dash[1u + i / 4u][i % 4u];
}


/* Edge distance of a dash cap past a dash end, beyond >= 0. Butt ends lie exactly on the dash
 * end; square and round ends extend it by half the width. Caps are dilated across the line to
 * the ramp width, as solid strokes are (see dvz_stroke_ramp_dilation()). */
float dvz_path_dash_cap_edge(int capType, float beyond, float across, float width)
{
    float halfWidth = 0.5 * max(width, 0.0);
    float rampHalfWidth = 0.5 * dvz_stroke_ramp_width(width);
    if (capType == DVZ_PATH_DASH_CAP_ROUND)
        return length(vec2(beyond, max(abs(across) - dvz_stroke_ramp_dilation(width), 0.0))) -
               halfWidth;
    if (capType == DVZ_PATH_DASH_CAP_SQUARE)
        return max(beyond - halfWidth, abs(across) - rampHalfWidth);
    if (capType == DVZ_PATH_DASH_CAP_TRIANGLE_IN || capType == DVZ_STROKE_CAP_TRIANGLE_OUT)
        return dvz_path_cap_edge(capType, beyond, across, width);
    // None and butt.
    return max(beyond, abs(across) - rampHalfWidth);
}


/* Whether arc t lies in an on interval, ignoring dashes outside [tmin, tmax]. */
bool dvz_path_dash_inside(vec4 dash[5], float t, float tmin, float tmax)
{
    uint count = uint(round(dash[0].x));
    float period = dash[0].y;
    if (count == 0u || !(period > 0.0))
        return true;
    if (t < tmin || t > tmax)
        return false;
    float x = t + dash[0].z;
    x -= period * floor(x / period);
    float c = 0.0;
    for (uint i = 0u; i + 1u < count && i + 1u < DVZ_PATH_DASH_MAX_ENTRIES; i += 2u)
    {
        float a = c;
        float b = c + dvz_path_dash_entry(dash, i);
        if ((x >= a && x < b) || (a == b && x == a))
            return true;
        c = b + dvz_path_dash_entry(dash, i + 1u);
    }
    return false;
}


/* Edge distance of a dashed straight stroke at arc t and signed distance across from its
 * centreline, with local width, ignoring dash parts outside [tmin, tmax]. */
float dvz_path_dash_edge(vec4 dash[5], float t, float across, float width, float tmin, float tmax)
{
    uint count = uint(round(dash[0].x));
    float period = dash[0].y;
    if (count == 0u || !(period > 0.0))
        return -DVZ_PATH_EDGE_NONE;
    int capType = int(round(dash[0].w));
    float halfWidth = 0.5 * dvz_stroke_ramp_width(width);
    float x = t + dash[0].z;
    // Arc of the start of the pattern period holding t.
    float start = period * floor(x / period) - dash[0].z;
    float edge = DVZ_PATH_EDGE_NONE;
    // The last dash of the previous period, every dash of this one, the first of the next.
    float lastOn = 0.0;
    float lastOff = 0.0;
    float c = 0.0;
    for (uint i = 0u; i + 1u < count && i + 1u < DVZ_PATH_DASH_MAX_ENTRIES; i += 2u)
    {
        lastOn = c;
        c += dvz_path_dash_entry(dash, i);
        lastOff = c;
        c += dvz_path_dash_entry(dash, i + 1u);
    }
    for (int k = 0; k < int(count / 2u) + 2; k++)
    {
        float a;
        float b;
        if (k == 0)
        {
            a = start - period + lastOn;
            b = start - period + lastOff;
        }
        else if (k == int(count / 2u) + 1)
        {
            a = start + period;
            b = start + period + dvz_path_dash_entry(dash, 0u);
        }
        else
        {
            uint i = 2u * uint(k - 1);
            float c0 = 0.0;
            for (uint j = 0u; j < i; j++)
                c0 += dvz_path_dash_entry(dash, j);
            a = start + c0;
            b = a + dvz_path_dash_entry(dash, i);
        }
        // A dash cut by a run end ends there flat: the path cap takes over beyond it.
        a = max(a, tmin);
        b = min(b, tmax);
        if (a > b)
            continue;
        float e;
        if (t >= a && t <= b)
            e = abs(across) - halfWidth;
        else
            e = dvz_path_dash_cap_edge(capType, t < a ? a - t : t - b, across, width);
        edge = min(edge, e);
    }
    return edge;
}


/* Dash mask edge of one path fragment: combined with max() into the solid edge. arc is the arc
 * at the frame start q1. Body fragments use their own arc coordinate; join, cap and cut pieces
 * beyond a segment end are kept whole when that end's arc lies in an on interval, and dropped
 * otherwise. */
float dvz_path_dash_mask(
    vec4 dash[5], vec2 pixel, vec4 points01, vec4 points23, vec4 widths, uint ends, float arc)
{
    uint count = uint(round(dash[0].x));
    if (count == 0u || !(dash[0].y > 0.0))
        return -DVZ_PATH_EDGE_NONE;
    vec2 p = floor(pixel) + 0.5;
    vec2 q1 = points01.zw;
    vec2 q2 = points23.xy;
    float lengthPx = 0.0;
    vec2 dir = dvz_path_direction(q2 - q1, lengthPx);
    float along = dot(p - q1, dir);
    float across = dot(p - q1, vec2(-dir.y, dir.x));
    // A run end (open end or closing joint of a ring) bounds the dashes of its run.
    bool runStart = (ends & DVZ_PATH_END_CAP_START) != 0u ||
                    ((ends & DVZ_PATH_END_WRAP_START) != 0u &&
                     (ends & DVZ_PATH_END_JOIN_PREV) != 0u);
    bool runEnd = (ends & DVZ_PATH_END_CAP_END) != 0u ||
                  ((ends & DVZ_PATH_END_WRAP_END) != 0u && (ends & DVZ_PATH_END_JOIN_NEXT) != 0u);
    float tmin = runStart ? arc : -3.0e38;
    float tmax = runEnd ? arc + lengthPx : 3.0e38;
    if (along < 0.0)
        return dvz_path_dash_inside(dash, arc, tmin, tmax) ? -DVZ_PATH_EDGE_NONE
                                                           : DVZ_PATH_EDGE_NONE;
    if (along > lengthPx)
        return dvz_path_dash_inside(dash, arc + lengthPx, tmin, tmax) ? -DVZ_PATH_EDGE_NONE
                                                                      : DVZ_PATH_EDGE_NONE;
    float t = lengthPx > 1e-6 ? along / lengthPx : 0.0;
    float width = mix(widths.x, widths.y, t);
    return dvz_path_dash_edge(dash, arc + along, across, width, tmin, tmax);
}
