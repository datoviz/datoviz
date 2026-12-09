// datoviz-builtin-shader: scene.mesh textured fragment v1

#include "mesh_surface.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) normal: vec3f,
    @location(2) uv: vec2f,
    @location(3) depth: f32,
    @location(4) world_position: vec3f,
    @location(5) camera_position: vec3f,
}

@fragment
fn main(input: FragmentIn, @builtin(position) frag_position: vec4f) -> @location(0) vec4f {
    dvz_scene_fragment_position = frag_position;
    let color = evaluate_mesh_surface(
        input.color, input.normal, input.uv, input.depth,
        input.world_position, input.camera_position);
    if (!scene_alpha_covered(color.a)) {
        discard;
    }
    return vec4f(color.rgb, scene_alpha_output(color.a));
}
