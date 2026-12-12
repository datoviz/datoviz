struct FragmentIn {
    @location(0) uv: vec2f,
    @location(1) color: vec4f,
    @location(2) @interpolate(flat) rule: vec4f,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

#include "color.wgsl"

@group(1) @binding(0) var tex: texture_2d<f32>;
@group(1) @binding(1) var samp: sampler;
@group(1) @binding(2) var<uniform> glyph: vec4f;

const GLYPH_ENCODING_SDF_ALPHA: i32 = 1;
const GLYPH_ENCODING_MSDF_RGB: i32 = 2;

fn median3(r: f32, g: f32, b: f32) -> f32 {
    return max(min(r, g), min(max(r, g), b));
}

fn screenPixelRange(uv: vec2f) -> f32 {
    let pixelRange = max(glyph.x, 1.0);
    let dims = vec2f(textureDimensions(tex, 0));
    let unitRange = vec2f(pixelRange) / dims;
    let screenTexSize = vec2f(1.0) / fwidth(uv);
    return max(0.5 * dot(unitRange, screenTexSize), 1.0);
}

fn distanceOpacity(uv: vec2f, sd: f32) -> f32 {
    let screenPxDistance = screenPixelRange(uv) * (sd - 0.5);
    return clamp(screenPxDistance + 0.5, 0.0, 1.0);
}

//#polar-include "polar_clip.wgsl"

// Box-filter coverage of [0, size] by a pixel footprint of width fw centred on p.
fn ruleCoverage1(p: f32, size: f32, fw: f32) -> f32 {
    let lo = max(p - 0.5 * fw, 0.0);
    let hi = min(p + 0.5 * fw, size);
    return clamp((hi - lo) / fw, 0.0, 1.0);
}
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
    let fw = max(fwidth(input.uv), vec2f(1e-6));
    let texel = textureSample(tex, samp, input.uv);
    var opacity = texel.a;
    let encoding = i32(glyph.y + 0.5);
    if (encoding == GLYPH_ENCODING_MSDF_RGB) {
        // The generated atlas is MTSDF: RGB carries sharp MSDF, alpha guards sign artifacts.
        let msdf = median3(texel.r, texel.g, texel.b);
        let sdf = texel.a;
        var sd = msdf;
        if ((msdf - 0.5) * (sdf - 0.5) < 0.0) {
            sd = sdf;
        }
        opacity = distanceOpacity(input.uv, sd);
    } else if (encoding == GLYPH_ENCODING_SDF_ALPHA) {
        opacity = distanceOpacity(input.uv, texel.a);
    }
    if (input.rule.x > 0.5) {
        opacity = ruleCoverage1(input.uv.x, input.rule.y, fw.x) * ruleCoverage1(input.uv.y, input.rule.z, fw.y);
    }
    let color = semantic_color_to_linear(input.color);
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    return vec4f(color.rgb, scene_opaque_alpha(color.a) * opacity);
}
