#include "common.wgsl"
struct PointDrawParams {
    legacy: array<vec4f, 14>,
    size_scale: vec4f,
}
@group(1) @binding(0) var<uniform> point_draw: PointDrawParams;


struct VertexIn {
    @location(0) position: vec3f,
    @location(1) identity: vec2u,
    @location(2) size: f32,
}

struct VertexOut {
    @location(3) alpha: f32,
    @builtin(position) position: vec4f,
    @location(0) @interpolate(flat) id: u32,
    @location(1) corner: vec2f,
    @location(2) size: f32,
}

fn quad_corner(vertex_id: u32) -> vec2f {
    let corners = array<vec2f, 6>(
        vec2f(-1.0, -1.0),
        vec2f( 1.0, -1.0),
        vec2f(-1.0,  1.0),
        vec2f(-1.0,  1.0),
        vec2f( 1.0, -1.0),
        vec2f( 1.0,  1.0),
    );
    return corners[vertex_id];
}

@vertex
fn main(
    @builtin(instance_index) instance_id: u32,
    @builtin(vertex_index) vertex_id: u32,
    input: VertexIn,
) -> VertexOut {
    let corner = quad_corner(vertex_id);
    let center = transform(input.position);
    let sprite_size = max(input.size * point_draw.size_scale.x + 4.0, 1.0);
    let radius = vec2f(sprite_size / viewport.rect.z, sprite_size / viewport.rect.w);

    var output: VertexOut;
    output.position = vec4f(center.xy + corner * radius * center.w, center.zw);
    output.id = input.identity.x;
    output.alpha = bitcast<f32>(input.identity.y);
    output.corner = corner;
    output.size = input.size * point_draw.size_scale.x;
    if (point_draw.size_scale.x == 0.0) { output.position = vec4f(2.0, 2.0, 2.0, 1.0); }
    return output;
}
