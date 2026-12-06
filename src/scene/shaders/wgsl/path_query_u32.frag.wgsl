// datoviz-builtin-shader: scene.path query_u32 fragment v1

#include "scene_material.wgsl"
#include "stroke.wgsl"
#include "path_gap.wgsl"

// WGSL port of glsl/path_query_u32.frag. A pixel reports the segment identity only where the
// rendered stroke has nonzero coverage, so endpoint gaps, caps and joins match the GLSL stage.

struct FragmentIn {
    @location(0) @interpolate(linear) coord: vec2f,
    @location(1) length_px: f32,
    @location(2) @interpolate(linear) line_width: f32,
    @location(3) has_prev: f32,
    @location(4) has_next: f32,
    @location(5) @interpolate(linear) bevel_distance: vec2f,
    @location(6) join_split_distance: f32,
    @location(7) @interpolate(flat) id: u32,
    @location(8) @interpolate(linear) gap_start: vec3f,
    @location(9) @interpolate(linear) gap_end: vec3f,
}

@fragment
fn main(input: FragmentIn) -> @location(0) u32 {
    var distance = input.coord.y;
    var alpha = dvz_stroke_alpha(distance, input.line_width);
    let join_type = i32(round(material.params.z));
    // Bias the shared boundary identically on both sides. Request-centered queries can put a
    // pixel exactly on a joint; interpolation roundoff must not make both adjacent segments
    // reject that pixel.
    let split_boundary = -1e-4;
    if (join_type == 1 &&
        (input.bevel_distance.x < split_boundary || input.bevel_distance.y >= split_boundary)) {
        discard;
    }
    let aa = 1.0;
    if (input.coord.x < 0.0) {
        if (input.has_prev >= 0.5 && join_type == 1) {
            distance = length(input.coord);
            alpha = dvz_stroke_alpha(distance, input.line_width);
        } else if (input.has_prev < 0.5) {
            let cap_type = i32(round(material.params.x));
            alpha = dvz_stroke_cap_alpha(cap_type, -input.coord.x, input.coord.y, input.line_width);
            distance =
                dvz_stroke_cap_distance(cap_type, input.coord.x, input.coord.y, input.line_width);
        }
    } else if (input.coord.x > input.length_px) {
        if (input.has_next >= 0.5 && join_type == 1) {
            distance = length(input.coord - vec2f(input.length_px, 0.0));
            alpha = dvz_stroke_alpha(distance, input.line_width);
        } else if (input.has_next < 0.5) {
            let cap_type = i32(round(material.params.y));
            alpha = dvz_stroke_cap_alpha(
                cap_type, input.coord.x - input.length_px, input.coord.y, input.line_width);
            distance = dvz_stroke_cap_distance(
                cap_type, input.coord.x - input.length_px, input.coord.y, input.line_width);
        }
    }

    let miter_limit = max(material.params.w, 1.0);
    let miter_clip = (miter_limit - 1.0) * (input.line_width * 0.5) + aa;
    let bevel_clip = aa;
    let start_bevel = join_type == 2 && input.coord.x < 0.0 && input.has_prev >= 0.5;
    let end_bevel = join_type == 2 && input.coord.x > input.length_px && input.has_next >= 0.5;
    if (start_bevel) {
        if (input.bevel_distance.x > abs(distance) + bevel_clip) {
            distance = input.bevel_distance.x - bevel_clip;
        }
        alpha = dvz_stroke_alpha(distance, input.line_width);
    } else if (end_bevel) {
        if (input.bevel_distance.y > abs(distance) + bevel_clip) {
            distance = input.bevel_distance.y - bevel_clip;
        }
        alpha = dvz_stroke_alpha(distance, input.line_width);
    } else if (input.coord.x < 0.0 && input.has_prev >= 0.5 && join_type == 0) {
        if (input.bevel_distance.x > abs(distance) + miter_clip) {
            distance = input.bevel_distance.x - miter_clip;
        }
        alpha = dvz_stroke_alpha(distance, input.line_width);
    } else if (input.coord.x > input.length_px && input.has_next >= 0.5 && join_type == 0) {
        if (input.bevel_distance.y > abs(distance) + miter_clip) {
            distance = input.bevel_distance.y - miter_clip;
        }
        alpha = dvz_stroke_alpha(distance, input.line_width);
    }
    alpha *= dvz_path_endpoint_coverage(input.gap_start, input.gap_end);
    // ID zero marks content that renders nothing (transparent); it never occludes.
    if (alpha <= 0.0 || input.id == 0u) {
        discard;
    }
    return input.id;
}
