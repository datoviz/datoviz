#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"

// WGSL port of glsl/path_envelope.vert: one capped stroke quad per envelope instance.

struct VertexIn {
    @location(0) position_start: vec3f,
    @location(1) start_end: u32,
    @location(2) position_end: vec3f,
    @location(3) end_end: u32,
    @location(4) color: vec4f,
    @location(5) line_width: f32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) color: vec4f,
    @location(1) coord: vec2f,
    @location(2) length_px: f32,
    @location(3) line_width: f32,
    @location(4) @interpolate(flat) caps: vec2i,
}

const ENV_EMPTY: u32 = 0xFFFFFFFFu;
const ENV_CAP_FLAG: u32 = 0x80000000u;
const ENV_CAP_ROUND: i32 = 1;

fn env_dead() -> VertexOut {
    var output: VertexOut;
    output.position = vec4f(2.0, 2.0, 2.0, 1.0);
    output.color = vec4f(0.0);
    output.coord = vec2f(0.0);
    output.length_px = 0.0;
    output.line_width = 0.0;
    output.caps = vec2i(0);
    return output;
}

@vertex
fn main(input: VertexIn, @builtin(vertex_index) vertex_index: u32) -> VertexOut {
    if (input.start_end == ENV_EMPTY || input.end_end == ENV_EMPTY) {
        return env_dead();
    }
    var start_cap = ENV_CAP_ROUND;
    if ((input.start_end & ENV_CAP_FLAG) != 0u) {
        start_cap = i32(round(material.params.x));
    }
    var end_cap = ENV_CAP_ROUND;
    if ((input.end_end & ENV_CAP_FLAG) != 0u) {
        end_cap = i32(round(material.params.y));
    }

    var start_clip = transform(input.position_start);
    var end_clip = transform(input.position_end);
    let line_width = max(input.line_width, 0.0);
    let lateral_margin = max(
        dvz_stroke_cap_clip_radius(start_cap, line_width),
        dvz_stroke_cap_clip_radius(end_cap, line_width));
    if (!dvz_stroke_clip_to_view(&start_clip, &end_clip, lateral_margin, viewport.rect.zw)) {
        return env_dead();
    }

    let start_px = device_clip_to_top_left_pixel(start_clip);
    let end_px = device_clip_to_top_left_pixel(end_clip);
    var tangent = end_px - start_px;
    let length_px = length(tangent);
    if (length_px <= 1e-6) {
        tangent = vec2f(1.0, 0.0);
    } else {
        tangent = tangent / length_px;
    }
    let normal = vec2f(-tangent.y, tangent.x);

    let start_extension = dvz_stroke_cap_extension(start_cap, line_width);
    let end_extension = dvz_stroke_cap_extension(end_cap, line_width);
    let start_half_width = dvz_stroke_cap_half_width(start_cap, line_width);
    let end_half_width = dvz_stroke_cap_half_width(end_cap, line_width);

    // Two triangles per instance: corners 0, 1, 2 and 0, 2, 3 of the segment quad.
    var corners = array<u32, 6>(0u, 1u, 2u, 0u, 2u, 3u);
    let corner = corners[vertex_index % 6u];
    var pixel = start_px;
    var clip = start_clip;
    var coord = vec2f(0.0);
    if (corner == 0u) {
        pixel = start_px - tangent * start_extension + normal * start_half_width;
        coord = vec2f(-start_extension, start_half_width);
    } else if (corner == 1u) {
        pixel = start_px - tangent * start_extension - normal * start_half_width;
        coord = vec2f(-start_extension, -start_half_width);
    } else if (corner == 2u) {
        pixel = end_px + tangent * end_extension - normal * end_half_width;
        coord = vec2f(length_px + end_extension, -end_half_width);
        clip = end_clip;
    } else {
        pixel = end_px + tangent * end_extension + normal * end_half_width;
        coord = vec2f(length_px + end_extension, end_half_width);
        clip = end_clip;
    }

    var output: VertexOut;
    output.position = top_left_pixel_to_device_clip(pixel, clip);
    output.color = input.color;
    output.coord = coord;
    output.length_px = length_px;
    output.line_width = line_width;
    output.caps = vec2i(start_cap, end_cap);
    return output;
}
