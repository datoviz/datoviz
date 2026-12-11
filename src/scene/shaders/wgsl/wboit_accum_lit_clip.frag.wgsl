#include "mesh_fragment_clip.wgsl"
#include "scene_material.wgsl"
#include "wboit.wgsl"

struct FragmentIn {
    @location(5) clip_distance: f32,
    @location(6) @interpolate(flat) clip_include_zero: u32,
    @location(0) color: vec4f,
    @location(1) normal: vec3f,
    @location(2) world_position: vec3f,
    @location(3) camera_position: vec3f,
    @location(4) depth: f32,
    @builtin(front_facing) front_facing: bool,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

struct FragmentOut {
    @location(0) accum: vec4f,
    @location(1) weight: f32,
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> FragmentOut {
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    if (!mesh_fragment_covered(input.clip_distance, input.clip_include_zero)) { discard; }
    let normal = select(-normalize(input.normal), normalize(input.normal), input.front_facing);
    let shaded = evaluate_scene_material(
        input.color, normal, input.world_position, input.camera_position);
    let cue = vec3f(input.depth, length(input.camera_position - input.world_position),
        length(input.world_position));
    let color = vec4f(apply_depth_cue(shaded.rgb, cue), clamp(shaded.a, 0.0, 1.0));
    // Hidden or zero-alpha fragments (including item-state alpha 0) contribute nothing.
    if (!(color.a > 0.0)) { discard; }
    var output: FragmentOut;
    output.accum = scene_wboit_accum(color);
    output.weight = scene_wboit_weight(color.a);
    return output;
}
