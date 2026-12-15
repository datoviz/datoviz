#include "mesh_fragment_clip.wgsl"
// datoviz-builtin-shader: scene.primitive lit fragment v1

#include "scene_material.wgsl"

struct FragmentIn {
    @location(5) clip_distance: f32,
    @location(6) @interpolate(flat) clip_include_zero: u32,
    @location(0) color: vec4f,
    @location(1) normal: vec3f,
    @location(2) world_position: vec3f,
    @location(3) camera_position: vec3f,
    @location(4) depth: f32,
}

//#polar-include "polar_clip.wgsl"
// The single @builtin(position) input feeds both the ambient visibility lookup and the polar clip.
@fragment
fn main(input: FragmentIn, @builtin(position) frag_position: vec4f) -> @location(0) vec4f {
    dvz_scene_fragment_position = frag_position;
//#polar     if (!dvz_polar_inside(frag_position.xy)) {
//#polar         discard;
//#polar     }
    if (!mesh_fragment_covered(input.clip_distance, input.clip_include_zero)) { discard; }
    let color = evaluate_scene_material(
        input.color, input.normal, input.world_position, input.camera_position);
    return vec4f(color.rgb, scene_opaque_alpha(color.a));
}
