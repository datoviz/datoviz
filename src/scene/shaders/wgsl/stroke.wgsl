// Shared screen-space stroke helpers. WGSL port of glsl/stroke.glsl; keep both in sync.
//
// Screen-space stroking projects its endpoints through device_clip_to_top_left_pixel(), which
// divides by max(abs(w), 1e-6). That abs() does not clip a vertex behind the camera, it mirrors
// it through the viewport centre, and the quad built from that pixel then stretches across the
// view. Every stroke shader using these helpers therefore clips its segment in clip space first.
//
// This file declares no bindings and includes nothing, so vertex and fragment stages can both
// include it next to common.wgsl or scene_material.wgsl.

const DVZ_STROKE_CAP_NONE: i32 = 0;
const DVZ_STROKE_CAP_TRIANGLE_OUT: i32 = 3;
const DVZ_STROKE_CAP_BUTT: i32 = 5;

const DVZ_STROKE_CLIP_EPS: f32 = 1e-5;

// Half width, in pixels, of the antialiasing ramp of every line coverage (see glsl/stroke.glsl).
const DVZ_STROKE_AA_HALF: f32 = 0.5;

fn dvz_stroke_clip_plane(
    start_clip: ptr<function, vec4f>, end_clip: ptr<function, vec4f>, start_dist: f32,
    end_dist: f32) -> bool {
    if (start_dist < 0.0 && end_dist < 0.0) {
        return false;
    }
    if (start_dist < 0.0 || end_dist < 0.0) {
        let t = start_dist / (start_dist - end_dist);
        let clipped = mix(*start_clip, *end_clip, clamp(t, 0.0, 1.0));
        if (start_dist < 0.0) {
            *start_clip = clipped;
        } else {
            *end_clip = clipped;
        }
    }
    return true;
}

// Clip against the near plane alone. Join neighbours use this: they only supply a direction,
// and the side planes would slide them along their own segment and bend the join away from the
// geometry it belongs to.
fn dvz_stroke_clip_near(start_clip: ptr<function, vec4f>, end_clip: ptr<function, vec4f>) -> bool {
    return dvz_stroke_clip_plane(
        start_clip, end_clip, (*start_clip).w - DVZ_STROKE_CLIP_EPS,
        (*end_clip).w - DVZ_STROKE_CLIP_EPS);
}

fn dvz_stroke_clip_to_view(
    start_clip: ptr<function, vec4f>, end_clip: ptr<function, vec4f>, lateral_margin_px: f32,
    viewport_size: vec2f) -> bool {
    if (!dvz_stroke_clip_near(start_clip, end_clip)) {
        return false;
    }
    // The centerline is not the rendered primitive. Expand only the lateral planes by the
    // screen-space footprint so a visible stroke or cap is not rejected before its analytic
    // quad is built.
    let margin = 2.0 * max(lateral_margin_px, 0.0) / max(viewport_size, vec2f(1.0));
    if (!dvz_stroke_clip_plane(
        start_clip, end_clip, (*start_clip).x + (1.0 + margin.x) * (*start_clip).w,
        (*end_clip).x + (1.0 + margin.x) * (*end_clip).w)) {
        return false;
    }
    if (!dvz_stroke_clip_plane(
        start_clip, end_clip, (1.0 + margin.x) * (*start_clip).w - (*start_clip).x,
        (1.0 + margin.x) * (*end_clip).w - (*end_clip).x)) {
        return false;
    }
    if (!dvz_stroke_clip_plane(
        start_clip, end_clip, (*start_clip).y + (1.0 + margin.y) * (*start_clip).w,
        (*end_clip).y + (1.0 + margin.y) * (*end_clip).w)) {
        return false;
    }
    if (!dvz_stroke_clip_plane(
        start_clip, end_clip, (1.0 + margin.y) * (*start_clip).w - (*start_clip).y,
        (1.0 + margin.y) * (*end_clip).w - (*end_clip).y)) {
        return false;
    }
    if (!dvz_stroke_clip_plane(start_clip, end_clip, (*start_clip).z, (*end_clip).z)) {
        return false;
    }
    return dvz_stroke_clip_plane(
        start_clip, end_clip, (*start_clip).w - (*start_clip).z, (*end_clip).w - (*end_clip).z);
}

// Strokes narrower than one pixel: see dvz_stroke_ramp_width() in stroke.glsl. A sub-pixel stroke
// is shaded as its authored shape dilated across the line to one pixel, and its coverage is scaled
// by its width, so a pixel column sums to the width at any phase. Caps keep their authored shape
// and reach along the line. Strokes at least one pixel wide are unchanged.
fn dvz_stroke_ramp_width(line_width: f32) -> f32 {
    return max(line_width, 1.0);
}

fn dvz_stroke_width_opacity(line_width: f32) -> f32 {
    return clamp(line_width, 0.0, 1.0);
}

// Dilation across the line, on each side, from the authored to the ramp width: see stroke.glsl.
fn dvz_stroke_ramp_dilation(line_width: f32) -> f32 {
    return 0.5 * (dvz_stroke_ramp_width(line_width) - max(line_width, 0.0));
}

fn dvz_stroke_alpha(distance: f32, line_width: f32) -> f32 {
    let half_width = dvz_stroke_ramp_width(line_width) * 0.5;
    return dvz_stroke_width_opacity(line_width) * (1.0 - smoothstep(
        half_width - DVZ_STROKE_AA_HALF, half_width + DVZ_STROKE_AA_HALF, abs(distance)));
}

fn dvz_stroke_outer_half_width(line_width: f32) -> f32 {
    // Quad margin beyond the half width: covers the antialiasing ramp with room to spare.
    let margin = 1.5;
    return max(line_width, 0.0) * 0.5 + margin;
}

fn dvz_stroke_triangle_head_length(line_width: f32) -> f32 {
    return max(max(line_width, 0.0) * 3.0, dvz_stroke_outer_half_width(line_width));
}

fn dvz_stroke_triangle_head_half_width(line_width: f32) -> f32 {
    return max(max(line_width, 0.0) * 1.5, dvz_stroke_outer_half_width(line_width));
}

fn dvz_stroke_cap_extension(cap_type: i32, line_width: f32) -> f32 {
    if (cap_type == DVZ_STROKE_CAP_NONE || cap_type == DVZ_STROKE_CAP_BUTT) {
        return 0.0;
    }
    if (cap_type == DVZ_STROKE_CAP_TRIANGLE_OUT) {
        return dvz_stroke_triangle_head_length(line_width) + 1.0;
    }
    return dvz_stroke_outer_half_width(line_width);
}

fn dvz_stroke_cap_half_width(cap_type: i32, line_width: f32) -> f32 {
    if (cap_type == DVZ_STROKE_CAP_TRIANGLE_OUT) {
        return dvz_stroke_triangle_head_half_width(line_width) + 1.0;
    }
    return dvz_stroke_outer_half_width(line_width);
}

fn dvz_stroke_cap_clip_radius(cap_type: i32, line_width: f32) -> f32 {
    let extension = dvz_stroke_cap_extension(cap_type, line_width);
    let half_width = dvz_stroke_cap_half_width(cap_type, line_width);
    return length(vec2f(extension, half_width));
}

fn dvz_stroke_miter_length_limit(line_width: f32, miter_limit: f32) -> f32 {
    let half_width = dvz_stroke_outer_half_width(line_width);
    return max(max(miter_limit, 1.0) * (max(line_width, 0.0) * 0.5) + 2.0, half_width);
}

fn dvz_stroke_cap_distance(cap_type: i32, dx: f32, dy: f32, line_width: f32) -> f32 {
    // Cap geometry, not antialiasing: flat caps reach one pixel past the endpoint.
    let cap_reach = 1.0;
    let half_width = max(line_width, 0.0) * 0.5;
    let t = max(half_width - cap_reach, 0.0);
    let x = abs(dx);
    let y = abs(dy);

    if (cap_type == 0) {
        return 1e6;
    }
    if (cap_type == 1) {
        return length(vec2f(x, y));
    }
    if (cap_type == 2) {
        return max(y, t + x - y);
    }
    if (cap_type == 4) {
        return max(x, y);
    }
    if (cap_type == 5) {
        return max(x + t, y);
    }
    return max(x + t, y);
}

fn dvz_stroke_triangle_out_alpha(dx: f32, dy: f32, line_width: f32) -> f32 {
    let x = max(dx, 0.0);
    let y = abs(dy);
    let length_px = dvz_stroke_triangle_head_length(line_width);
    let half_width = dvz_stroke_triangle_head_half_width(line_width);
    let scale = min(length_px, half_width);
    let edge_distance =
        (x / max(length_px, 1e-6) + y / max(half_width, 1e-6) - 1.0) * scale;
    let tip_distance = x - length_px;
    let distance = max(edge_distance, tip_distance);
    return 1.0 - smoothstep(-DVZ_STROKE_AA_HALF, DVZ_STROKE_AA_HALF, distance);
}

fn dvz_stroke_cap_alpha(cap_type: i32, dx: f32, dy: f32, line_width: f32) -> f32 {
    if (cap_type == DVZ_STROKE_CAP_TRIANGLE_OUT) {
        return dvz_stroke_triangle_out_alpha(dx, dy, line_width);
    }
    let dilation = dvz_stroke_ramp_dilation(line_width);
    let across = max(abs(dy) - dilation, 0.0);
    return dvz_stroke_alpha(
        dvz_stroke_cap_distance(cap_type, dx, across, line_width) + dilation, line_width);
}
