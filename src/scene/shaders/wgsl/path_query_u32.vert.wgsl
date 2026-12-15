// datoviz-builtin-shader: scene.path query_u32 vertex v1

#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"
#include "path_join.wgsl"

// WGSL port of glsl/path_query_u32.vert. Picking has to agree with rendering, so keep the
// frames, the quad, the flat join inputs and endpoint-gap inputs identical to
// wgsl/path.vert.wgsl and the GLSL stage.

struct VertexIn {
    @location(0) position_prev: vec3f,
    @location(1) position_start: vec3f,
    @location(2) position_end: vec3f,
    @location(3) position_next: vec3f,
    @location(4) id: u32,
    // Start, end, previous joint and previous far widths; the next widths follow at location 10.
    @location(5) widths: vec4f,
    @location(6) path_flags: u32,
    @location(7) path_distance: f32,
    @location(8) endpoint_start: vec4f,
    @location(9) endpoint_end: vec4f,
    @location(10) next_widths: vec2f,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(linear) pixel: vec2f,
    @location(1) @interpolate(flat) points01: vec4f,
    @location(2) @interpolate(flat) points23: vec4f,
    @location(3) @interpolate(flat) widths: vec4f,
    @location(4) @interpolate(flat) next_widths: vec2f,
    @location(5) @interpolate(flat) ends: u32,
    @location(7) @interpolate(flat) id: u32,
    @location(8) @interpolate(linear) gap_start: vec3f,
    @location(9) @interpolate(linear) gap_end: vec3f,
    // Near ends of the previous and next frames.
    @location(10) @interpolate(flat) nears: vec4f,
}

const SIDE_NEGATIVE: u32 = 0x01u;
const ENDPOINT_END: u32 = 0x02u;
const HAS_PREV: u32 = 0x04u;
const HAS_NEXT: u32 = 0x08u;
const WRAP_START: u32 = 0x40u;
const WRAP_END: u32 = 0x80u;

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
    let side_negative = (input.path_flags & SIDE_NEGATIVE) != 0u;
    let endpoint_end = (input.path_flags & ENDPOINT_END) != 0u;
    let has_prev = (input.path_flags & HAS_PREV) != 0u;
    let has_next = (input.path_flags & HAS_NEXT) != 0u;
    let side = select(1.0, -1.0, side_negative);
    let start_width = max(input.widths.x, 0.0);
    let end_width = max(input.widths.y, 0.0);
    let join_type = i32(round(material.params.z));
    let miter_limit = max(material.params.w, 1.0);
    let start_cap = i32(round(material.params.x));
    let end_cap = i32(round(material.params.y));

    let p0_clip = transform(input.position_prev);
    let p1_clip = transform(input.position_start);
    let p2_clip = transform(input.position_end);
    let p3_clip = transform(input.position_next);

    if ((input.path_flags & DVZ_RECT_PAINT) != 0u) {
        // Clip the proxy only. The coverage stage needs the original projected corners.
        var q0 = device_clip_to_top_left_pixel(p0_clip);
        var q1 = device_clip_to_top_left_pixel(p1_clip);
        var q2 = device_clip_to_top_left_pixel(p2_clip);
        var q3 = device_clip_to_top_left_pixel(p3_clip);
        let physical_frame = (mvp.flags & DVZ_PATH_QUERY_PIXEL_FRAME) != 0u;
        if (physical_frame) {
            // Preserve the original render projection/divide/viewport operation sequence.
            let n0 = p0_clip.xy / max(abs(p0_clip.w), 1e-6);
            let n1 = p1_clip.xy / max(abs(p1_clip.w), 1e-6);
            let n2 = p2_clip.xy / max(abs(p2_clip.w), 1e-6);
            let n3 = p3_clip.xy / max(abs(p3_clip.w), 1e-6);
            q0 = vec2f(0.5 * n0.x + 0.5, 0.5 - 0.5 * n0.y) * material.standard_params.zw;
            q1 = vec2f(0.5 * n1.x + 0.5, 0.5 - 0.5 * n1.y) * material.standard_params.zw;
            q2 = vec2f(0.5 * n2.x + 0.5, 0.5 - 0.5 * n2.y) * material.standard_params.zw;
            q3 = vec2f(0.5 * n3.x + 0.5, 0.5 - 0.5 * n3.y) * material.standard_params.zw;
        }
        let pad = vec2f(start_width * 0.5 + 1.0);
        let corner = select(min(q1, q2) - pad, max(q1, q2) + pad,
                            vec2<bool>(endpoint_end, side_negative));
        var pixel = clamp(corner, vec2f(-1), viewport.rect.zw + vec2f(1));
        // Every edge covers the readback pixel; coverage alone owns identity.
        if (physical_frame) { pixel = vec2f(select(0.0, 1.0, endpoint_end), select(0.0, 1.0, side_negative)); }
        output.position = top_left_pixel_to_device_clip(pixel, p1_clip);
        output.id = input.id;
        output.pixel = pixel;
        output.points01 = vec4f(q0, q1);
        output.points23 = vec4f(q2, q3);
        output.widths = input.widths;
        output.next_widths = input.next_widths;
        output.ends = input.path_flags;
        return output;
    }

    // Canonical frames: this segment, and each neighbour exactly as it frames itself. Nothing is
    // projected before it is clipped: device_clip_to_top_left_pixel() mirrors a behind-camera
    // vertex through the viewport centre rather than discarding it.
    var start_clip = p1_clip;
    var end_clip = p2_clip;
    if (!dvz_path_frame(
        &start_clip, &end_clip, viewport.rect.zw, start_width, end_width, material.params)) {
        output.position = vec4f(2.0, 2.0, 1.0, 1.0);
        output.id = input.id;
        output.pixel = vec2f(0.0);
        output.points01 = vec4f(0.0);
        output.points23 = vec4f(0.0);
        output.nears = vec4f(0.0);
        output.widths = vec4f(0.0);
        output.next_widths = vec2f(0.0);
        output.ends = 0u;
        output.gap_start = vec3f(0.0);
        output.gap_end = vec3f(0.0);
        return output;
    }
    // An end the frustum cut is neither a join nor a cap: it ends flat on the boundary. A joint
    // inside both frames is the same point for both of its segments.
    let start_kept = all(start_clip == p1_clip);
    let end_kept = all(end_clip == p2_clip);
    let cap_start = !has_prev && start_kept;
    let cap_end = !has_next && end_kept;
    // Each neighbour frames itself with its own widths: drawn (linked bodies) and frame keeping
    // the joint (join pieces) as in glsl/path.vert and dvz_path_neighbour().
    let prev = dvz_path_neighbour(
        p0_clip, p1_clip, true, has_prev, start_kept, viewport.rect.zw, max(input.widths.w, 0.0),
        max(input.widths.z, 0.0), start_width, end_width, material.params);
    let next = dvz_path_neighbour(
        p2_clip, p3_clip, false, has_next, end_kept, viewport.rect.zw,
        max(input.next_widths.x, 0.0), max(input.next_widths.y, 0.0), start_width, end_width,
        material.params);
    let join_prev = prev.self_join;
    let join_next = next.self_join;

    let q1 = device_clip_to_top_left_pixel(start_clip);
    let q2 = device_clip_to_top_left_pixel(end_clip);
    var q0 = q1;
    var q3 = q2;
    if (prev.link || join_prev) {
        q0 = device_clip_to_top_left_pixel(prev.far_clip);
    }
    if (next.link || join_next) {
        q3 = device_clip_to_top_left_pixel(next.far_clip);
    }
    // Near ends of the neighbour frames; a joint both frames keep is this segment's endpoint.
    var r1 = q1;
    var r2 = q2;
    if (prev.link && !(prev.other_join && join_prev)) {
        r1 = device_clip_to_top_left_pixel(prev.near_clip);
    }
    if (next.link && !(next.other_join && join_next)) {
        r2 = device_clip_to_top_left_pixel(next.near_clip);
    }

    let v1 = dvz_path_direction(q2 - q1).xy;
    let n1 = vec2f(-v1.y, v1.x);

    // The quad holds the body at its widest, the join halves and the caps: see path_join.glsl.
    let half_width = dvz_stroke_outer_half_width(max(start_width, end_width));
    var pixel = q1;
    if (!endpoint_end) {
        // A cut end needs only the padding; a join end its reach plus the padding.
        var extension = select(DVZ_PATH_QUAD_PAD_PX, 0.0, cap_start);
        var lateral = half_width;
        if (join_prev) {
            let j = dvz_path_joint(q0, q1, q2, join_type, miter_limit);
            extension += j.reach_factor * dvz_stroke_outer_half_width(start_width);
        } else if (cap_start) {
            extension = dvz_stroke_cap_extension(start_cap, start_width);
            lateral = max(lateral, dvz_stroke_cap_half_width(start_cap, start_width));
        }
        pixel = q1 - extension * v1 + side * lateral * n1;
    } else {
        var extension = select(DVZ_PATH_QUAD_PAD_PX, 0.0, cap_end);
        var lateral = half_width;
        if (join_next) {
            let j = dvz_path_joint(q1, q2, q3, join_type, miter_limit);
            extension += j.reach_factor * dvz_stroke_outer_half_width(end_width);
        } else if (cap_end) {
            extension = dvz_stroke_cap_extension(end_cap, end_width);
            lateral = max(lateral, dvz_stroke_cap_half_width(end_cap, end_width));
        }
        pixel = q2 + extension * v1 + side * lateral * n1;
    }

    output.gap_start = dvz_path_endpoint_delta(pixel, input.endpoint_start);
    output.gap_end = dvz_path_endpoint_delta(pixel, input.endpoint_end);
    let reference_clip = select(start_clip, end_clip, endpoint_end);
    if ((mvp.flags & DVZ_PATH_QUERY_PIXEL_FRAME) != 0u) {
        pixel += vec2f(0.5) - material.standard_params.xy;
    }
    output.position = top_left_pixel_to_device_clip(pixel, reference_clip);

    var ends = 0u;
    ends |= select(0u, DVZ_PATH_END_JOIN_PREV, join_prev);
    ends |= select(0u, DVZ_PATH_END_JOIN_NEXT, join_next);
    ends |= select(0u, DVZ_PATH_END_CAP_START, cap_start);
    ends |= select(0u, DVZ_PATH_END_CAP_END, cap_end);
    ends |= select(0u, DVZ_PATH_END_LINK_PREV, prev.link);
    ends |= select(0u, DVZ_PATH_END_LINK_NEXT, next.link);
    ends |= select(0u, DVZ_PATH_END_OTHER_JOIN_PREV, prev.other_join);
    ends |= select(0u, DVZ_PATH_END_OTHER_JOIN_NEXT, next.other_join);
    ends |= select(0u, DVZ_PATH_END_WRAP_START, (input.path_flags & WRAP_START) != 0u);
    ends |= select(0u, DVZ_PATH_END_WRAP_END, (input.path_flags & WRAP_END) != 0u);

    output.id = input.id;
    output.pixel = pixel;
    output.points01 = vec4f(q0, q1);
    output.points23 = vec4f(q2, q3);
    output.nears = vec4f(r1, r2);
    output.widths =
        vec4f(start_width, end_width, max(input.widths.z, 0.0), max(input.widths.w, 0.0));
    output.next_widths = max(input.next_widths, vec2f(0.0));
    output.ends = ends;
    return output;
}
