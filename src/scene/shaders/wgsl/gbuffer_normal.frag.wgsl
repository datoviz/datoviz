// datoviz-builtin-shader: scene.gbuffer normal capture fragment v1

#include "common.wgsl"
#include "camera.wgsl"
#include "scene_material.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) normal: vec3f,
    @location(2) world_position: vec3f,
    @location(3) camera_position: vec3f,
    @location(4) depth: f32,
}

struct FragmentOut {
    @location(0) depth: vec4f,
    @location(1) normal: vec4f,
    @location(2) coverage: f32,
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn, @builtin(position) frag_position: vec4f) -> FragmentOut {
//#polar     if (!dvz_polar_inside(frag_position.xy)) {
//#polar         discard;
//#polar     }
    let shaded = evaluate_scene_material_with_ambient_visibility(
        input.color, input.normal, input.world_position, input.camera_position, 1.0);
    if (shaded.a <= 0.0) {
        discard;
    }

    let view_position = (mvp.view * vec4f(input.world_position, 1.0)).xyz;
    let view_linear = mat3x3f(mvp.view[0].xyz, mvp.view[1].xyz, mvp.view[2].xyz);
    let view_normal = normalize(transpose(dvz_inverse_mat3x3f(view_linear)) * input.normal);
    let coverage = 1.0;
    var output: FragmentOut;
    output.depth = vec4f(max(-view_position.z, 0.0), 0.0, 0.0, coverage);
    output.normal = vec4f(view_normal, 0.0);
    output.coverage = coverage;
    return output;
}
