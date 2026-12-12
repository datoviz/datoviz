// Screen-space dash coverage of stroked paths. WGSL port of glsl/path_dash.glsl; keep the two
// identical. Requires stroke.wgsl and path_join.wgsl.
//
// dash[0] = (even entry count, period, offset, dash cap); dash[1..4] hold the 16 entries, in
// physical pixels. Interval k is on over [P_2k, P_2k+1) of the pattern (half-open).

const DVZ_PATH_DASH_MAX_ENTRIES: u32 = 16u;
// DvzSegmentCap values.
const DVZ_PATH_DASH_CAP_ROUND: i32 = 1;
const DVZ_PATH_DASH_CAP_TRIANGLE_IN: i32 = 2;
const DVZ_PATH_DASH_CAP_TRIANGLE_OUT: i32 = 3;
const DVZ_PATH_DASH_CAP_SQUARE: i32 = 4;

fn dvz_path_dash_entry(dash: array<vec4f, 5>, i: u32) -> f32 {
    return dash[1u + i / 4u][i % 4u];
}

// Edge distance of a dash cap past a dash end, beyond >= 0. Butt ends lie exactly on the dash
// end; square and round ends extend it by half the width. Caps are dilated across the line to the
// ramp width, as solid strokes are (see dvz_stroke_ramp_dilation()).
fn dvz_path_dash_cap_edge(cap_type: i32, beyond: f32, across: f32, width: f32) -> f32 {
    let half_width = 0.5 * max(width, 0.0);
    let ramp_half_width = 0.5 * dvz_stroke_ramp_width(width);
    if (cap_type == DVZ_PATH_DASH_CAP_ROUND) {
        return length(vec2f(beyond, max(abs(across) - dvz_stroke_ramp_dilation(width), 0.0))) -
            half_width;
    }
    if (cap_type == DVZ_PATH_DASH_CAP_SQUARE) {
        return max(beyond - half_width, abs(across) - ramp_half_width);
    }
    if (cap_type == DVZ_PATH_DASH_CAP_TRIANGLE_IN || cap_type == DVZ_PATH_DASH_CAP_TRIANGLE_OUT) {
        return dvz_path_cap_edge(cap_type, beyond, across, width);
    }
    // None and butt.
    return max(beyond, abs(across) - ramp_half_width);
}

// Whether arc t lies in an on interval, ignoring dashes outside [tmin, tmax].
fn dvz_path_dash_inside(dash: array<vec4f, 5>, t: f32, tmin: f32, tmax: f32) -> bool {
    let count = u32(round(dash[0].x));
    let period = dash[0].y;
    if (count == 0u || !(period > 0.0)) {
        return true;
    }
    if (t < tmin || t > tmax) {
        return false;
    }
    var x = t + dash[0].z;
    x -= period * floor(x / period);
    var c = 0.0;
    for (var i = 0u; i + 1u < count && i + 1u < DVZ_PATH_DASH_MAX_ENTRIES; i += 2u) {
        let a = c;
        let b = c + dvz_path_dash_entry(dash, i);
        if ((x >= a && x < b) || (a == b && x == a)) {
            return true;
        }
        c = b + dvz_path_dash_entry(dash, i + 1u);
    }
    return false;
}

// Edge distance of a dashed straight stroke at arc t and signed distance across from its
// centreline, with local width, ignoring dash parts outside [tmin, tmax].
fn dvz_path_dash_edge(
    dash: array<vec4f, 5>, t: f32, across: f32, width: f32, tmin: f32, tmax: f32) -> f32 {
    let count = u32(round(dash[0].x));
    let period = dash[0].y;
    if (count == 0u || !(period > 0.0)) {
        return -DVZ_PATH_EDGE_NONE;
    }
    let cap_type = i32(round(dash[0].w));
    let half_width = 0.5 * dvz_stroke_ramp_width(width);
    let x = t + dash[0].z;
    // Arc of the start of the pattern period holding t.
    let start = period * floor(x / period) - dash[0].z;
    var edge = DVZ_PATH_EDGE_NONE;
    // The last dash of the previous period, every dash of this one, the first of the next.
    var last_on = 0.0;
    var last_off = 0.0;
    var c = 0.0;
    for (var i = 0u; i + 1u < count && i + 1u < DVZ_PATH_DASH_MAX_ENTRIES; i += 2u) {
        last_on = c;
        c += dvz_path_dash_entry(dash, i);
        last_off = c;
        c += dvz_path_dash_entry(dash, i + 1u);
    }
    let dashes = i32(count / 2u);
    for (var k = 0; k < dashes + 2; k++) {
        var a: f32;
        var b: f32;
        if (k == 0) {
            a = start - period + last_on;
            b = start - period + last_off;
        } else if (k == dashes + 1) {
            a = start + period;
            b = start + period + dvz_path_dash_entry(dash, 0u);
        } else {
            let i = 2u * u32(k - 1);
            var c0 = 0.0;
            for (var j = 0u; j < i; j++) {
                c0 += dvz_path_dash_entry(dash, j);
            }
            a = start + c0;
            b = a + dvz_path_dash_entry(dash, i);
        }
        // A dash cut by a run end ends there flat: the path cap takes over beyond it.
        a = max(a, tmin);
        b = min(b, tmax);
        if (a > b) {
            continue;
        }
        var e: f32;
        if (t >= a && t <= b) {
            e = abs(across) - half_width;
        } else {
            var beyond = t - b;
            if (t < a) {
                beyond = a - t;
            }
            e = dvz_path_dash_cap_edge(cap_type, beyond, across, width);
        }
        edge = min(edge, e);
    }
    return edge;
}

// Dash mask edge of one path fragment: combined with max() into the solid edge. arc is the arc
// at the frame start q1.
fn dvz_path_dash_mask(
    dash: array<vec4f, 5>, pixel: vec2f, points01: vec4f, points23: vec4f, widths: vec4f,
    ends: u32, arc: f32) -> f32 {
    let count = u32(round(dash[0].x));
    if (count == 0u || !(dash[0].y > 0.0)) {
        return -DVZ_PATH_EDGE_NONE;
    }
    let p = floor(pixel) + 0.5;
    let q1 = points01.zw;
    let q2 = points23.xy;
    let d = dvz_path_direction(q2 - q1);
    let dir = d.xy;
    let length_px = d.z;
    let along = dot(p - q1, dir);
    let across = dot(p - q1, vec2f(-dir.y, dir.x));
    // A run end (open end or closing joint of a ring) bounds the dashes of its run.
    let run_start = (ends & DVZ_PATH_END_CAP_START) != 0u ||
        ((ends & DVZ_PATH_END_WRAP_START) != 0u && (ends & DVZ_PATH_END_JOIN_PREV) != 0u);
    let run_end = (ends & DVZ_PATH_END_CAP_END) != 0u ||
        ((ends & DVZ_PATH_END_WRAP_END) != 0u && (ends & DVZ_PATH_END_JOIN_NEXT) != 0u);
    var tmin = -3.0e38;
    if (run_start) {
        tmin = arc;
    }
    var tmax = 3.0e38;
    if (run_end) {
        tmax = arc + length_px;
    }
    if (along < 0.0) {
        if (dvz_path_dash_inside(dash, arc, tmin, tmax)) {
            return -DVZ_PATH_EDGE_NONE;
        }
        return DVZ_PATH_EDGE_NONE;
    }
    if (along > length_px) {
        if (dvz_path_dash_inside(dash, arc + length_px, tmin, tmax)) {
            return -DVZ_PATH_EDGE_NONE;
        }
        return DVZ_PATH_EDGE_NONE;
    }
    var t = 0.0;
    if (length_px > 1e-6) {
        t = along / length_px;
    }
    let width = mix(widths.x, widths.y, t);
    return dvz_path_dash_edge(dash, arc + along, across, width, tmin, tmax);
}
