// datoviz-builtin-shader: scene.path query_u32 vertex v1

#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"

// WGSL port of glsl/path_query_u32.vert. Picking has to agree with rendering, so keep the
// geometry, clipping, join bounds and endpoint-gap inputs identical to the GLSL stage.

struct VertexIn {
    @location(0) position_prev: vec3f,
    @location(1) position_start: vec3f,
    @location(2) position_end: vec3f,
    @location(3) position_next: vec3f,
    @location(4) id: u32,
    @location(5) line_width: f32,
    @location(6) path_flags: u32,
    @location(7) path_distance: f32,
    @location(8) endpoint_start: vec4f,
    @location(9) endpoint_end: vec4f,
}

struct VertexOut {
    @builtin(position) position: vec4f,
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

const SIDE_NEGATIVE: u32 = 0x01u;
const ENDPOINT_END: u32 = 0x02u;
const HAS_PREV: u32 = 0x04u;
const HAS_NEXT: u32 = 0x08u;

fn safe_normalize(v: vec2f, fallback: vec2f) -> vec2f {
    let n = length(v);
    if (n <= 1e-6) {
        return fallback;
    }
    return v / n;
}

fn line_distance(p0: vec2f, p1: vec2f, p: vec2f) -> f32 {
    let v = p1 - p0;
    let l2 = max(dot(v, v), 1e-6);
    let u = dot(p - p0, v) / l2;
    let h = p0 + u * v;
    return length(p - h);
}

fn compute_u(p0: vec2f, p1: vec2f, p: vec2f) -> f32 {
    let v = p1 - p0;
    let l = max(length(v), 1e-6);
    return dot(p - p0, v) / l;
}

// Vertex half of glsl/path_gap.glsl. Endpoint masks are evaluated in the same physical-pixel
// plane as stroke extrusion. Zero radius bypasses projection entirely; hidden depth endpoints
// contribute no disk.
fn dvz_path_endpoint_delta(pixel: vec2f, endpoint: vec4f) -> vec3f {
    if (endpoint.w <= 0.0) {
        return vec3f(0.0);
    }
    let clip = transform(endpoint.xyz);
    if (clip.w <= 1e-6 || clip.z < 0.0 || clip.z > clip.w) {
        return vec3f(0.0);
    }
    return vec3f(pixel - device_clip_to_top_left_pixel(clip), endpoint.w);
}

@vertex
fn main(input: VertexIn) -> VertexOut {
    var output: VertexOut;
    output.gap_start = vec3f(0.0);
    output.gap_end = vec3f(0.0);
    let side_negative = (input.path_flags & SIDE_NEGATIVE) != 0u;
    let endpoint_end = (input.path_flags & ENDPOINT_END) != 0u;
    var has_prev = (input.path_flags & HAS_PREV) != 0u;
    var has_next = (input.path_flags & HAS_NEXT) != 0u;
    let side = select(1.0, -1.0, side_negative);
    let stroke_width = max(input.line_width, 0.0);
    let half_width = dvz_stroke_outer_half_width(stroke_width);
    let join_type = i32(round(material.params.z));
    let miter_limit = max(material.params.w, 1.0);
    let miter_length_limit = dvz_stroke_miter_length_limit(stroke_width, miter_limit);
    let non_miter_scale = mix(1.0, 2.5, smoothstep(12.0, 48.0, stroke_width));
    let non_miter_length_limit = max(non_miter_scale * (stroke_width * 0.5) + 2.0, half_width);
    let join_length_limit = select(non_miter_length_limit, miter_length_limit, join_type == 0);
    var lateral_margin_px = half_width;
    if (has_prev || has_next) {
        lateral_margin_px = max(lateral_margin_px, join_length_limit);
    }
    if (!has_prev) {
        let start_cap = i32(round(material.params.x));
        lateral_margin_px =
            max(lateral_margin_px, dvz_stroke_cap_clip_radius(start_cap, stroke_width));
    }
    if (!has_next) {
        let end_cap = i32(round(material.params.y));
        lateral_margin_px =
            max(lateral_margin_px, dvz_stroke_cap_clip_radius(end_cap, stroke_width));
    }

    var p0_clip = transform(input.position_prev);
    var p1_clip = transform(input.position_start);
    var p2_clip = transform(input.position_end);
    var p3_clip = transform(input.position_next);

    // Clip before projecting, because device_clip_to_top_left_pixel() mirrors a behind-camera
    // vertex through the viewport centre rather than dropping it.
    let start_original = p1_clip;
    let end_original = p2_clip;
    if (!dvz_stroke_clip_to_view(&p1_clip, &p2_clip, lateral_margin_px, viewport.rect.zw)) {
        output.position = vec4f(2.0, 2.0, 1.0, 1.0);
        output.coord = vec2f(0.0);
        output.length_px = 0.0;
        output.line_width = 0.0;
        output.has_prev = 0.0;
        output.has_next = 0.0;
        output.bevel_distance = vec2f(0.0);
        output.join_split_distance = 0.0;
        output.id = input.id;
        return output;
    }
    let start_clipped = any(p1_clip != start_original);
    let end_clipped = any(p2_clip != end_original);
    var join_prev = has_prev && !start_clipped;
    var join_next = has_next && !end_clipped;
    if (join_prev) {
        join_prev = dvz_stroke_clip_near(&p0_clip, &p1_clip);
    }
    if (join_next) {
        join_next = dvz_stroke_clip_near(&p3_clip, &p2_clip);
    }
    has_prev = has_prev || start_clipped;
    has_next = has_next || end_clipped;

    let p0 = device_clip_to_top_left_pixel(p0_clip);
    let p1 = device_clip_to_top_left_pixel(p1_clip);
    let p2 = device_clip_to_top_left_pixel(p2_clip);
    let p3 = device_clip_to_top_left_pixel(p3_clip);

    var v0 = safe_normalize(p1 - p0, vec2f(1.0, 0.0));
    let v1 = safe_normalize(p2 - p1, v0);
    var v2 = safe_normalize(p3 - p2, v1);
    if (!join_prev) {
        v0 = v1;
    }
    if (!join_next) {
        v2 = v1;
    }
    let n0 = vec2f(-v0.y, v0.x);
    let n1 = vec2f(-v1.y, v1.x);
    let n2 = vec2f(-v2.y, v2.x);

    let length_px = length(p2 - p1);
    let miter_start = safe_normalize(n0 + n1, n1);
    let miter_end = safe_normalize(n1 + n2, n1);
    let denom_start = dot(miter_start, n1);
    let denom_end = dot(miter_end, n1);
    var length_start = select(half_width, half_width / denom_start, denom_start > 1e-3);
    var length_end = select(half_width, half_width / denom_end, denom_end > 1e-3);
    length_start = min(length_start, join_length_limit);
    length_end = min(length_end, join_length_limit);

    let cap_type =
        select(i32(round(material.params.x)), i32(round(material.params.y)), endpoint_end);
    var pixel = p1;
    if (!endpoint_end) {
        if (!has_prev) {
            let cap_extension = dvz_stroke_cap_extension(cap_type, stroke_width);
            let cap_half_width = dvz_stroke_cap_half_width(cap_type, stroke_width);
            pixel = p1 - cap_extension * v1 + side * cap_half_width * n1;
            output.coord = vec2f(-cap_extension, side * cap_half_width);
        } else if (join_type == 1) {
            // A round join is the union of segment capsules. Its support is bounded even when
            // neighbours coincide or reverse direction.
            let extension = select(0.0, half_width, join_prev);
            pixel = p1 - extension * v1 + side * half_width * n1;
            output.coord = vec2f(-extension, side * half_width);
        } else {
            pixel = p1 + side * length_start * miter_start;
            output.coord = vec2f(compute_u(p1, p2, pixel), side * half_width);
        }
    } else {
        if (!has_next) {
            let cap_extension = dvz_stroke_cap_extension(cap_type, stroke_width);
            let cap_half_width = dvz_stroke_cap_half_width(cap_type, stroke_width);
            pixel = p2 + cap_extension * v1 + side * cap_half_width * n1;
            output.coord = vec2f(length_px + cap_extension, side * cap_half_width);
        } else if (join_type == 1) {
            let extension = select(0.0, half_width, join_next);
            pixel = p2 + extension * v1 + side * half_width * n1;
            output.coord = vec2f(length_px + extension, side * half_width);
        } else {
            pixel = p2 + side * length_end * miter_end;
            output.coord = vec2f(compute_u(p1, p2, pixel), side * half_width);
        }
    }

    output.gap_start = dvz_path_endpoint_delta(pixel, input.endpoint_start);
    output.gap_end = dvz_path_endpoint_delta(pixel, input.endpoint_end);
    let reference_clip = select(p1_clip, p2_clip, endpoint_end);
    output.position = top_left_pixel_to_device_clip(pixel, reference_clip);

    output.bevel_distance = vec2f(-half_width);
    output.join_split_distance = 0.0;
    let turn_start = v0.x * v1.y - v0.y * v1.x;
    let turn_end = v1.x * v2.y - v1.y * v2.x;
    let d0 = select(1.0, -1.0, turn_start > 0.0);
    let d1 = select(1.0, -1.0, turn_end > 0.0);
    let start_distance =
        line_distance(p1 + d0 * n0 * half_width, p1 + d0 * n1 * half_width, pixel);
    let end_distance = line_distance(p2 + d1 * n1 * half_width, p2 + d1 * n2 * half_width, pixel);
    output.bevel_distance.x = select(
        -start_distance, select(side * d0 * start_distance, -start_distance, endpoint_end),
        has_prev);
    output.bevel_distance.y = select(
        -end_distance, select(-end_distance, -side * d1 * end_distance, endpoint_end), has_next);
    if (join_type == 1) {
        // Adjacent capsules share one hard bisector boundary, so coverage is applied once. A
        // true reversal has no bisector; keep its bounded retracing geometry instead of erasing a
        // branch.
        let start_split = v0 + v1;
        let end_split = v1 + v2;
        output.bevel_distance = vec2f(1.0, -1.0);
        if (join_prev && length(start_split) > 1e-3 && length_px > 1e-6) {
            output.bevel_distance.x = dot(pixel - p1, normalize(start_split));
        }
        if (join_next && length(end_split) > 1e-3 && length_px > 1e-6) {
            output.bevel_distance.y = dot(pixel - p2, normalize(end_split));
        }
    }
    output.length_px = length_px;
    output.line_width = stroke_width;
    output.has_prev = select(0.0, 1.0, has_prev);
    output.has_next = select(0.0, 1.0, has_next);
    output.id = input.id;
    return output;
}
