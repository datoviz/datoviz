// datoviz-builtin-shader: scene.sphere gbuffer capture vertex v1

#include "common.wgsl"
#include "sphere_vertex.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) color: vec4f,
    @location(2) radius: f32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) color: vec4f,
    @location(1) center_view: vec4f,
    @location(2) radius: f32,
    @location(3) ndc: vec2f,
}

@vertex
fn main(@builtin(vertex_index) vertex_id: u32, input: VertexIn) -> VertexOut {
    let center_view = mvp.view * mvp.model * vec4f(input.position, 1.0);
    let radius = max(sphere_transform_radius(input.radius), 1e-6);
    let quad = sphere_quad_vertex(center_view.xyz, radius, vertex_id);

    var output: VertexOut;
    output.position = quad.position;
    output.color = input.color;
    output.center_view = center_view;
    output.radius = radius;
    output.ndc = quad.ndc;
    return output;
}
