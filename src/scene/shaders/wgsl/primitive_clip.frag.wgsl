#include "mesh_fragment_clip.wgsl"
#include "color.wgsl"

struct FragmentIn {
    @location(5) clip_distance: f32,
    @location(6) @interpolate(flat) clip_include_zero: u32,
    @location(0) color: vec4f,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    if (!mesh_fragment_covered(input.clip_distance, input.clip_include_zero)) { discard; }
    let color = semantic_color_to_linear(input.color);
    return vec4f(color.rgb, scene_opaque_alpha(color.a));
}
