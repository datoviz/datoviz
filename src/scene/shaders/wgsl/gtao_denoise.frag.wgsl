// datoviz-builtin-shader: scene.gtao denoise fragment v1

#include "gtao_common.wgsl"

// The emitter prepends `const DVZ_GTAO_DENOISE_AXIS: i32 = 1;` (x) or `= 2;` (y) to each
// variant, matching the GLSL DVZ_GTAO_DENOISE_AXIS define.

@group(0) @binding(0) var visibility_tex: dvz_unfilterable_texture_2d;
@group(0) @binding(1) var normal_tex: texture_2d<f32>;
@group(0) @binding(2) var depth_tex: dvz_unfilterable_texture_2d;
@group(0) @binding(3) var coverage_tex: texture_2d<f32>;
@group(0) @binding(5) var<uniform> gtao: GtaoParams;

@fragment
fn main(input: GtaoFragmentIn) -> @location(0) f32 {
    let size = vec2i(textureDimensions(visibility_tex));
    if (any(size <= vec2i(0))) {
        return 1.0;
    }
    let p = gtao_texel(input.local_uv, size);
    let center_coverage = clamp(textureLoad(coverage_tex, p, 0).r, 0.0, 1.0);
    let center_depth = textureLoad(depth_tex, p, 0).r;
    var center_normal = textureLoad(normal_tex, p, 0).xyz;
    let center_visibility = textureLoad(visibility_tex, p, 0).r;
    if (center_coverage <= 0.0 || !(center_depth > 0.0) ||
        dot(center_normal, center_normal) <= 1e-8) {
        return 1.0;
    }
    center_normal = normalize(center_normal);

    var axis_index = gtao.mode.z;
    if (DVZ_GTAO_DENOISE_AXIS != 0) {
        axis_index = DVZ_GTAO_DENOISE_AXIS;
    }
    var axis = vec2i(1, 0);
    if (axis_index == 2) {
        axis = vec2i(0, 1);
    }
    let radius = max(gtao.appearance.x, 1e-4);
    // Projection scale follows the product-local geometry viewport, not the padded product.
    let viewport_extent = max(gtao.viewport.zw, vec2f(1.0));
    var projected = 0.5 * radius *
        max(abs(gtao.proj[0][0]) * viewport_extent.x, abs(gtao.proj[1][1]) * viewport_extent.y);
    if (abs(gtao.proj[3][3]) < 0.5) {
        projected = projected / max(center_depth, 1e-4);
    }
    let filter_radius = i32(clamp(ceil(projected * 0.08), 1.0, 4.0));
    let depth_sigma = max(gtao.sampling.z, 1e-4);
    let normal_sigma = clamp(gtao.sampling.w, 1e-4, 1.0);

    var weighted_visibility = center_visibility;
    var total_weight = 1.0;
    for (var offset = -4; offset <= 4; offset++) {
        if (offset == 0 || abs(offset) > filter_radius) {
            continue;
        }
        let q = p + axis * offset;
        if (!gtao_inside(q, size)) {
            continue;
        }
        let sample_coverage = clamp(textureLoad(coverage_tex, q, 0).r, 0.0, 1.0);
        let sample_depth = textureLoad(depth_tex, q, 0).r;
        var sample_normal = textureLoad(normal_tex, q, 0).xyz;
        if (sample_coverage <= 0.0 || !(sample_depth > 0.0) ||
            dot(sample_normal, sample_normal) <= 1e-8) {
            continue;
        }
        sample_normal = normalize(sample_normal);
        let spatial = exp(-0.5 * f32(offset * offset) /
                          max(f32(filter_radius * filter_radius), 1.0));
        let depth_weight =
            exp(-abs(sample_depth - center_depth) / max(depth_sigma * radius, 1e-4));
        let normal_weight =
            smoothstep(1.0 - normal_sigma, 1.0, dot(center_normal, sample_normal));
        let weight = spatial * depth_weight * normal_weight * sample_coverage;
        weighted_visibility += textureLoad(visibility_tex, q, 0).r * weight;
        total_weight += weight;
    }
    return mix(1.0, clamp(weighted_visibility / total_weight, 0.0, 1.0), center_coverage);
}
