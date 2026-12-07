#include "color.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
}

@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
    let color = semantic_color_to_linear(input.color);
    return vec4f(color.rgb, scene_opaque_alpha(color.a));
}
