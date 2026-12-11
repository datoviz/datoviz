#include "color.wgsl"

struct FragmentIn {
    @location(0) uv: vec2f,
}

#include "image_sample.wgsl"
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
    return vec4f(color.rgb, scene_opaque_alpha(color.a));
}
