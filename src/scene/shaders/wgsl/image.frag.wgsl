#include "color.wgsl"

struct FragmentIn {
    @location(0) uv: vec2f,
}

@group(1) @binding(0) var tex: texture_2d<f32>;
@group(1) @binding(1) var samp: sampler;
@group(1) @binding(2) var<uniform> texture_params: vec4f;

// Agg image_filter_hanning (radius 1), as used by Matplotlib's 'hanning' interpolation.
fn hanning_weight(x: f32) -> f32 {
    if (abs(x) < 1.0) {
        return 0.5 + 0.5 * cos(3.14159265358979 * x);
    }
    return 0.0;
}

// Resample like Agg's span_image_resample_rgba_affine with the Hanning filter. The kernel radius
// along each texture axis is the screen pixel footprint in texels, clamped to at least one texel,
// so upsampling reduces to cosine interpolation between the two nearest texel centres. Edges are
// clamped and colours are averaged with premultiplied alpha, like Matplotlib's RGBA stage.
fn hanning_resample(uv: vec2f, dx: vec2f, dy: vec2f) -> vec4f {
    let size = vec2i(textureDimensions(tex, 0));
    let st = uv * vec2f(size);
    var scale = vec2f(length(vec2f(dx.x, dy.x)), length(vec2f(dx.y, dy.y))) * vec2f(size);
    // Agg's scale limit (span_image_resample_affine::m_scale_limit).
    let limit = 200.0;
    if (scale.x * scale.y > limit) {
        scale.x = scale.x * limit / (scale.x * scale.y);
        scale.y = scale.y * limit / (scale.x * scale.y);
    }
    scale = clamp(scale, vec2f(1.0), vec2f(limit));

    let center = st - 0.5;
    let lo = vec2i(ceil(center - scale));
    let hi = vec2i(floor(center + scale));
    let last = size - vec2i(1);
    var acc = vec4f(0.0);
    var total = 0.0;
    for (var j = lo.y; j <= hi.y; j++) {
        let wy = hanning_weight((f32(j) - center.y) / scale.y);
        let row = clamp(j, 0, last.y);
        for (var i = lo.x; i <= hi.x; i++) {
            let w = wy * hanning_weight((f32(i) - center.x) / scale.x);
            let t = textureLoad(tex, vec2i(clamp(i, 0, last.x), row), 0);
            acc += w * vec4f(t.rgb * t.a, t.a);
            total += w;
        }
    }
    acc /= max(total, 1e-12);
    if (acc.a > 0.0) {
        acc = vec4f(acc.rgb / acc.a, acc.a);
    }
    return acc;
}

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
