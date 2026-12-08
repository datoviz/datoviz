#include "common.wgsl"
#include "sphere_vertex.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) identity: vec2u,
    @location(2) radius: f32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) color: vec4f,
    @location(1) center_view: vec4f,
    @location(2) radius: f32,
    @location(3) ndc: vec2f,
    @location(4) @interpolate(flat) id: u32,
}

@vertex
fn main(
    @builtin(instance_index) instance_id: u32,
    @builtin(vertex_index) vertex_id: u32,
    input: VertexIn,
) -> VertexOut {
    let center_view = mvp.view * mvp.model * vec4f(input.position, 1.0);
    let radius = max(sphere_transform_radius(input.radius), 1e-6);
    let quad = sphere_quad_vertex(center_view.xyz, radius, vertex_id);

    var output: VertexOut;
    output.position = quad.position;
    output.color = vec4f(1.0, 1.0, 1.0, bitcast<f32>(input.identity.y));
    output.center_view = center_view;
    output.radius = radius;
    output.id = input.identity.x;
    output.ndc = quad.ndc;
    return output;
}
