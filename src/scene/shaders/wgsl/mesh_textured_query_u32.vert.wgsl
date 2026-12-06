// datoviz-builtin-shader: scene.mesh textured_query_u32 vertex v1

// Mirrors mesh_textured.vert.wgsl with the query layout: location 1 carries the flat u32
// identity token and location 2 packs the normal with the vertex color alpha in w.

#include "common.wgsl"
#include "camera.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) id: u32,
    @location(2) normal_alpha: vec4f,
    @location(3) uv: vec2f,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) normal: vec3f,
    @location(1) uv: vec2f,
    @location(2) vertex_alpha: f32,
    @location(3) world_position: vec3f,
    @location(4) camera_position: vec3f,
    @location(5) @interpolate(flat) id: u32,
}

@vertex
fn main(input: VertexIn) -> VertexOut {
    var output: VertexOut;
    let world = mvp.model * vec4f(input.position, 1.0);
    output.position = transform(input.position);
    output.normal = mat3x3f(
        mvp.model[0].xyz,
        mvp.model[1].xyz,
        mvp.model[2].xyz
    ) * input.normal_alpha.xyz;
    output.uv = input.uv;
    output.vertex_alpha = input.normal_alpha.w;
    output.world_position = world.xyz;
    output.camera_position = camera_position_from_view();
    output.id = input.id;
    return output;
}
