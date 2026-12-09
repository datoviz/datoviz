// datoviz-builtin-shader: scene.gtao raw visibility fragment v1

#include "gtao_common.wgsl"

@group(0) @binding(0) var normal_tex: texture_2d<f32>;
@group(0) @binding(1) var depth_tex: dvz_unfilterable_texture_2d;
@group(0) @binding(2) var coverage_tex: texture_2d<f32>;
@group(0) @binding(4) var<uniform> gtao: GtaoParams;

const PI: f32 = 3.14159265358979323846;
const MAX_DIRECTIONS: i32 = 6;
const MAX_STEPS: i32 = 8;

// gtao.viewport is the geometry viewport in product-local pixels. The product may be a padded
// allocation, so NDC comes from that viewport, never from the full product extent.
fn geometry_viewport_extent() -> vec2f {
    return max(gtao.viewport.zw, vec2f(1.0));
}

// Return the view-space position in xyz, with w = 1 when the reconstruction is valid.
fn reconstruct_view_position(texel: vec2i, depth: f32) -> vec4f {
    if (!(depth > 0.0) || !gtao_finite(depth)) {
        return vec4f(0.0);
    }
    let uv = (vec2f(texel) + vec2f(0.5) - gtao.viewport.xy) / geometry_viewport_extent();
    let ndc = uv * 2.0 - 1.0;
    let a4 = gtao.inv_proj * vec4f(ndc.x, -ndc.y, -1.0, 1.0);
    let b4 = gtao.inv_proj * vec4f(ndc.x, -ndc.y, 1.0, 1.0);
    if (abs(a4.w) <= 1e-8 || abs(b4.w) <= 1e-8) {
        return vec4f(0.0);
    }
    let a = a4.xyz / a4.w;
    let b = b4.xyz / b4.w;
    let dz = b.z - a.z;
    if (abs(dz) <= 1e-8) {
        return vec4f(0.0);
    }
    let position = a + (b - a) * ((-depth - a.z) / dz);
    if (!gtao_finite3(position)) {
        return vec4f(0.0);
    }
    return vec4f(position, 1.0);
}

fn projected_radius_pixels(radius: f32, depth: f32, size: vec2i) -> f32 {
    var projected =
        0.5 * radius * abs(vec2f(gtao.proj[0][0], gtao.proj[1][1])) * geometry_viewport_extent();
    if (abs(gtao.proj[3][3]) < 0.5) {
        projected = projected / max(depth, 1e-4);
    }
    return clamp(max(projected.x, projected.y), 1.0, f32(max(size.x, size.y)));
}

@fragment
fn main(input: GtaoFragmentIn) -> @location(0) f32 {
    let size = vec2i(textureDimensions(depth_tex));
    if (any(size <= vec2i(0))) {
        return 1.0;
    }
    let p = gtao_texel(input.local_uv, size);
    let center_coverage = clamp(textureLoad(coverage_tex, p, 0).r, 0.0, 1.0);
    let center_depth = textureLoad(depth_tex, p, 0).r;
    var center_normal = textureLoad(normal_tex, p, 0).xyz;
    let center = reconstruct_view_position(p, center_depth);
    if (center_coverage <= 0.0 || dot(center_normal, center_normal) <= 1e-8 || center.w == 0.0) {
        return 1.0;
    }
    center_normal = normalize(center_normal);
    let center_position = center.xyz;

    let radius = max(gtao.appearance.x, 1e-4);
    let intensity = max(gtao.appearance.y, 0.0);
    let thickness = max(gtao.appearance.z, 1e-4);
    let min_visibility = clamp(gtao.appearance.w, 0.0, 1.0);
    let falloff_scale = max(gtao.sampling.x, radius);
    let bias = max(gtao.sampling.y, 0.0);
    let direction_count = clamp(gtao.mode.x, 1, MAX_DIRECTIONS);
    let step_count = clamp(gtao.mode.y, 1, MAX_STEPS);
    let radius_pixels = projected_radius_pixels(radius, center_depth, size);

    var horizon_sum = 0.0;
    for (var direction_index = 0; direction_index < MAX_DIRECTIONS; direction_index++) {
        if (direction_index >= direction_count) {
            break;
        }
        let theta = PI * (f32(direction_index) + 0.5) / f32(direction_count);
        let axis = vec2f(cos(theta), sin(theta));
        for (var side = -1; side <= 1; side += 2) {
            var ray_horizon = 0.0;
            for (var step_index = 0; step_index < MAX_STEPS; step_index++) {
                if (step_index >= step_count) {
                    break;
                }
                let t = (f32(step_index) + 1.0) / f32(step_count);
                let q = p + vec2i(round(axis * f32(side) * radius_pixels * t));
                if (!gtao_inside(q, size)) {
                    continue;
                }
                let sample_coverage = clamp(textureLoad(coverage_tex, q, 0).r, 0.0, 1.0);
                let sample_depth = textureLoad(depth_tex, q, 0).r;
                let sample_view = reconstruct_view_position(q, sample_depth);
                if (sample_coverage <= 0.0 || sample_view.w == 0.0) {
                    continue;
                }
                let delta = sample_view.xyz - center_position;
                let distance_to_sample = length(delta);
                if (distance_to_sample <= 1e-5 || distance_to_sample > radius + thickness) {
                    continue;
                }
                let angular = max(dot(center_normal, delta / distance_to_sample) - bias, 0.0);
                let distance_weight =
                    1.0 - smoothstep(radius, radius + thickness, distance_to_sample);
                let falloff = 1.0 - smoothstep(0.0, falloff_scale, distance_to_sample);
                ray_horizon =
                    max(ray_horizon, angular * distance_weight * falloff * sample_coverage);
            }
            horizon_sum += ray_horizon;
        }
    }

    let raw_visibility = clamp(1.0 - horizon_sum / (2.0 * f32(direction_count)), 0.0, 1.0);
    let mapped_visibility =
        clamp(1.0 - intensity * (1.0 - raw_visibility), min_visibility, 1.0);
    return mix(1.0, mapped_visibility, center_coverage);
}
