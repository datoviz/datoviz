#include "color.wgsl"

struct FragmentIn {
    @location(0) uv: vec2f,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

#include "image_sample.wgsl"
//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
    // Derivatives and the implicit-derivative sample stay in uniform control flow.
    let duv_dx = dpdx(input.uv);
    let duv_dy = dpdy(input.uv);
    var texel = textureSample(tex, samp, input.uv);
    if (texture_params.y > 0.5) {
        texel = hanning_resample(input.uv, duv_dx, duv_dy);
    }
    let color = sampled_texture_color_to_linear(texel, texture_params);
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    return vec4f(color.rgb, scene_opaque_alpha(color.a));
}
