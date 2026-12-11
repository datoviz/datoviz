#include "color.wgsl"
#include "image_sample.wgsl"

struct FragmentIn {
    @location(0) uv: vec2f,
    @location(1) scaled: vec2f,
    @location(2) @interpolate(flat) warp_x: vec4f,
    @location(3) @interpolate(flat) warp_y: vec4f,
    @location(4) @interpolate(flat) data_rect: vec4f,
    @location(5) @interpolate(flat) uv_rect: vec4f,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

// Inverse axis scale: scaled value to DATA value (log: 10^s; symlog: Matplotlib's inverse).
fn inverse_scale(warp: vec4f, s: f32) -> f32 {
    if (warp.x < 1.5) {
        return pow(10.0, s);
    }
    let linthresh = warp.y;
    let slope = warp.z;
    let a = abs(s);
    var x = a / slope;
    if (a > linthresh * slope) {
        x = linthresh * pow(10.0, warp.w * (a / linthresh - slope));
    }
    return select(x, -x, s < 0.0);
}

// Texture coordinate of one axis: linear in DATA across the item's DATA rectangle.
fn axis_uv(warp: vec4f, s: f32, d0: f32, d1: f32, u0: f32, u1: f32, linear_uv: f32) -> f32 {
    if (warp.x < 0.5) {
        return linear_uv;
    }
    let t = (inverse_scale(warp, s) - d0) / (d1 - d0);
    return mix(u0, u1, t);
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
    let uv = vec2f(
        axis_uv(input.warp_x, input.scaled.x, input.data_rect.x, input.data_rect.y,
                input.uv_rect.x, input.uv_rect.z, input.uv.x),
        axis_uv(input.warp_y, input.scaled.y, input.data_rect.z, input.data_rect.w,
                input.uv_rect.y, input.uv_rect.w, input.uv.y));
    // Derivatives and the implicit-derivative sample stay in uniform control flow.
    let duv_dx = dpdx(uv);
    let duv_dy = dpdy(uv);
    var texel = textureSample(tex, samp, uv);
    if (texture_params.y > 0.5) {
        texel = hanning_resample(uv, duv_dx, duv_dy);
    }
    let color = sampled_texture_color_to_linear(texel, texture_params);
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    return vec4f(color.rgb, scene_opaque_alpha(color.a));
}
