// datoviz-builtin-shader: scene.primitive lit_item_state vertex v1

#include "common.wgsl"
#include "camera.wgsl"
#include "item_state_style.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) color: vec4f,
    @location(2) normal: vec3f,
    @location(7) item_state: u32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) color: vec4f,
    @location(1) normal: vec3f,
    @location(2) world_position: vec3f,
    @location(3) camera_position: vec3f,
    @location(4) depth: f32,
}

@vertex
fn main(input: VertexIn) -> VertexOut {
    let scale = apply_item_state_scale(1.0, input.item_state);
    let world = mvp.model * vec4f(input.position * scale, 1.0);
    let clip = scene_clip_to_device_clip(mvp.proj * mvp.view * world);

    var output: VertexOut;
    output.position = clip;
    output.color = apply_item_state_color(input.color, input.item_state);
    output.normal = transpose(dvz_inverse_mat3x3f(mat3x3f(
        mvp.model[0].xyz,
        mvp.model[1].xyz,
        mvp.model[2].xyz,
    ))) * input.normal;
    output.world_position = world.xyz;
    output.camera_position = camera_position_from_view();
    output.depth = clip.z / max(abs(clip.w), 1e-6);
    return output;
}
