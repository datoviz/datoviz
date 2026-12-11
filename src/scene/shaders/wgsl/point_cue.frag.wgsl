#include "scene_material.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) corner: vec2f,
    @location(2) cue: vec3f,
    @location(3) size: f32,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

#include "point_disc.wgsl"
//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    let dist = point_disc_distance(input.corner, input.size);
    let alpha = point_disc_coverage(dist);
    if (alpha <= 0.0) {
        discard;
    }
    let color = semantic_color_to_linear(input.color);
    let authored = scene_opaque_alpha(color.a);
    if (authored * alpha <= 0.0) {
        discard;
    }
    return vec4f(apply_depth_cue(color.rgb, input.cue), authored * alpha);
}
