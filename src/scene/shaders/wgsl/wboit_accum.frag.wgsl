// datoviz-builtin-shader: scene.primitive wboit accumulation fragment v1

#include "color.wgsl"
#include "wboit.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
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
    let color = semantic_color_to_linear(input.color);
    // Hidden or zero-alpha fragments (including item-state alpha 0) contribute nothing.
    if (!(color.a > 0.0)) { discard; }
    var output: FragmentOut;
    output.accum = scene_wboit_accum(color);
    output.weight = scene_wboit_weight(color.a);
    return output;
}
