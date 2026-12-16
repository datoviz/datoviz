#include "common.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) identity: vec2u,
    @location(2) diameter: f32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(flat) id: u32,
    @location(1) @interpolate(flat) alpha: f32,
    @location(2) @interpolate(flat) center: vec2f,
    @location(3) @interpolate(flat) radius: f32,
}

@vertex
fn main(@builtin(vertex_index) vertex_id: u32, input: VertexIn) -> VertexOut {
    // A clipped quad keeps the visible part of a disc whose center is outside the viewport.
    let corners = array<vec2f, 6>(
        vec2f(-1.0, -1.0),
        vec2f( 1.0, -1.0),
        vec2f(-1.0,  1.0),
        vec2f(-1.0,  1.0),
        vec2f( 1.0, -1.0),
        vec2f( 1.0,  1.0),
    );
    let center = transform(input.position);
    let radius = 0.5 * input.diameter;
    let offset = corners[vertex_id] * (radius + 1.0);

    var output: VertexOut;
    output.position = center + vec4f(2.0 * offset / viewport.rect.zw * center.w, 0.0, 0.0);
    output.id = input.identity.x;
    output.alpha = bitcast<f32>(input.identity.y);
    output.center = viewport.rect.xy + device_clip_to_top_left_pixel(center);
    output.radius = radius;
    return output;
}
