// datoviz-builtin-shader: scene.segment query_u32 vertex v1

#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"

// WGSL port of glsl/segment_query_u32.vert. Keep the clipped, capped quad identical to the GLSL
// stage so picking agrees with rendering.

struct VertexIn {
    @builtin(vertex_index) vertex_index: u32,
    @location(0) position_start: vec3f,
    @location(1) position_end: vec3f,
    @location(2) id: u32,
    @location(3) line_width: f32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) coord: vec2f,
    @location(1) length_px: f32,
    @location(2) line_width: f32,
    @location(3) @interpolate(flat) id: u32,
}

@vertex
fn main(input: VertexIn) -> VertexOut {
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
    let vertex = input.vertex_index & 3u;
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
