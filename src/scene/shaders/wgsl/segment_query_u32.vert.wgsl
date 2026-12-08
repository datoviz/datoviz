// datoviz-builtin-shader: scene.segment query_u32 vertex v1

#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"

// WGSL port of glsl/segment_query_u32.vert. Keep the clipped, capped quad identical to the GLSL
// stage so picking agrees with rendering.

// Storage-pulled rows (see _storage_window.h): group 1 binds one storage window of every input at
// an aligned offset, and the window-local index list gives item vertex_index >> 2, corner & 3.
// vec3 rows are read as packed floats: array<vec3f> would pad rows to 16 bytes.
@group(1) @binding(5) var<storage, read> segment_start_rows: array<f32>;
@group(1) @binding(6) var<storage, read> segment_end_rows: array<f32>;
@group(1) @binding(7) var<storage, read> segment_id_rows: array<u32>;
@group(1) @binding(8) var<storage, read> segment_width_rows: array<f32>;

struct VertexIn {
    position_start: vec3f,
    position_end: vec3f,
    id: u32,
    line_width: f32,
}

fn segment_pull(item: u32) -> VertexIn {
    var input: VertexIn;
    input.position_start = vec3f(
        segment_start_rows[3u * item], segment_start_rows[3u * item + 1u],
        segment_start_rows[3u * item + 2u]);
    input.position_end = vec3f(
        segment_end_rows[3u * item], segment_end_rows[3u * item + 1u],
        segment_end_rows[3u * item + 2u]);
    // One-based query identity; zero never writes the target.
    input.id = segment_id_rows[item];
    input.line_width = segment_width_rows[item];
    return input;
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) coord: vec2f,
    @location(1) length_px: f32,
    @location(2) line_width: f32,
    @location(3) @interpolate(flat) id: u32,
}

@vertex
fn main(@builtin(vertex_index) vertex_index: u32) -> VertexOut {
    let input = segment_pull(vertex_index >> 2u);
    var output: VertexOut;
    var start_clip = transform(input.position_start);
    var end_clip = transform(input.position_end);
    let stroke_width = max(input.line_width, 0.0);
    let start_cap = i32(round(material.params.x));
    let end_cap = i32(round(material.params.y));
    let lateral_margin_px = max(
        dvz_stroke_cap_clip_radius(start_cap, stroke_width),
        dvz_stroke_cap_clip_radius(end_cap, stroke_width));
    if (!dvz_stroke_clip_to_view(&start_clip, &end_clip, lateral_margin_px, viewport.rect.zw)) {
        output.position = vec4f(2.0, 2.0, 1.0, 1.0);
        output.coord = vec2f(0.0);
        output.length_px = 0.0;
        output.line_width = 0.0;
        output.id = 0u;
        return output;
    }

    let start_px = device_clip_to_top_left_pixel(start_clip);
    let end_px = device_clip_to_top_left_pixel(end_clip);

    var tangent = end_px - start_px;
    let length_px = length(tangent);
    if (length_px <= 1e-6) {
        tangent = vec2f(1.0, 0.0);
    } else {
        tangent /= length_px;
    }
    let normal = vec2f(-tangent.y, tangent.x);

    let start_extension = dvz_stroke_cap_extension(start_cap, stroke_width);
    let end_extension = dvz_stroke_cap_extension(end_cap, stroke_width);
    let start_half_width = dvz_stroke_cap_half_width(start_cap, stroke_width);
    let end_half_width = dvz_stroke_cap_half_width(end_cap, stroke_width);
    let vertex = vertex_index & 3u;
    var pixel = start_px;
    var clip = start_clip;

    if (vertex == 0u) {
        pixel = start_px - tangent * start_extension + normal * start_half_width;
        output.coord = vec2f(-start_extension, start_half_width);
    } else if (vertex == 1u) {
        pixel = start_px - tangent * start_extension - normal * start_half_width;
        output.coord = vec2f(-start_extension, -start_half_width);
    } else if (vertex == 2u) {
        pixel = end_px + tangent * end_extension - normal * end_half_width;
        output.coord = vec2f(length_px + end_extension, -end_half_width);
        clip = end_clip;
    } else {
        pixel = end_px + tangent * end_extension + normal * end_half_width;
        output.coord = vec2f(length_px + end_extension, end_half_width);
        clip = end_clip;
    }

    output.position = top_left_pixel_to_device_clip(pixel, clip);
    output.length_px = length_px;
    output.line_width = stroke_width;
    output.id = input.id;
    return output;
}
