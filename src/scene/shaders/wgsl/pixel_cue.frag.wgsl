#include "scene_material.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) cue: vec3f,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    let color = semantic_color_to_linear(input.color);
    return vec4f(apply_depth_cue(color.rgb, input.cue), scene_opaque_alpha(color.a));
}
