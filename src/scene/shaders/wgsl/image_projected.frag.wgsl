#include "color.wgsl"
#include "image_sample.wgsl"

// Image item on a POLAR panel (vertex stage: image_scaled.vert.wgsl). The quad covers the
// projected sector of the item in the projected plane (u, v). Each fragment inverts the projection
// (theta = atan2(v, u), rho = |(u, v)|) and the radius scale, samples the texture linearly in
// DATA, and is discarded outside the item.

struct FragmentIn {
    @location(0) uv: vec2f,
    // Projected plane position (u, v), before the affine fit.
    @location(1) scaled: vec2f,
    // (3 = POLAR, item start angle in [0, 2 pi), signed angle extent x1 - x0, scaled r_origin).
    @location(2) @interpolate(flat) polar: vec4f,
    // Radius warp: kind (0 linear, 1 log, 2 symlog), linthresh, symlog slope, log10(base).
    @location(3) @interpolate(flat) warp_r: vec4f,
    // (rho_a, rho_b) projected radii of the item's y0 and y1, then its DATA radii (y0, y1).
    @location(4) @interpolate(flat) radial: vec4f,
    @location(5) @interpolate(flat) uv_rect: vec4f,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

const TWO_PI: f32 = 6.28318530717958647692;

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

// exp(x) - 1 without cancellation for small x.
fn expm1_stable(x: f32) -> f32 {
    if (abs(x) < 0.1) {
        return x * (1.0 + x * (0.5 + x * (1.0 / 6.0 + x * (1.0 / 24.0 + x / 120.0))));
    }
    return exp(x) - 1.0;
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
    let p = input.scaled;
    // The projected position is an affine varying: its derivatives are smooth everywhere.
    let dp_dx = dpdx(p);
    let dp_dy = dpdy(p);
    let rho = length(p);
    // The pole has no angle: read it at the item start.
    let angle = select(input.polar.y, atan2(p.y, p.x), rho > 0.0);
    var d = angle - input.polar.y;
    d = d - TWO_PI * floor(d / TWO_PI);
    let extent = input.polar.z;
    var tx = d / abs(extent);
    tx = select(tx, 1.0 - tx, extent < 0.0);
    let dtx_dangle = select(1.0, -1.0, extent < 0.0) / abs(extent);
    let rho_a = input.radial.x;
    let rho_b = input.radial.y;
    // Linear radius: linear in the projected radius (no r_origin offset in float32).
    var dty_drho = 1.0 / (rho_b - rho_a);
    var ty = (rho - rho_a) * dty_drho;
    if (input.warp_r.x >= 0.5 && input.warp_r.x < 1.5) {
        // Log radius: (10^(rho + rho0) - y0) / (y1 - y0) rewritten relative to y0, which stays
        // exact for narrow ranges far from 1.
        let ln10 = 2.30258509299404568402;
        let den = expm1_stable(ln10 * (rho_b - rho_a));
        ty = expm1_stable(ln10 * (rho - rho_a)) / den;
        dty_drho = ln10 * exp(ln10 * (rho - rho_a)) / den;
    } else if (input.warp_r.x >= 1.5) {
        let span = input.radial.w - input.radial.z;
        ty = (inverse_scale(input.warp_r, rho + input.polar.w) - input.radial.z) / span;
        let h = max(1e-3 * abs(rho_b - rho_a), 1e-6);
        dty_drho = (inverse_scale(input.warp_r, rho + h + input.polar.w) -
                    inverse_scale(input.warp_r, rho - h + input.polar.w)) / (2.0 * h * span);
    }
    let inside = tx >= 0.0 && tx <= 1.0 && ty >= 0.0 && ty <= 1.0;
    let uv = vec2f(mix(input.uv_rect.x, input.uv_rect.z, tx),
                   mix(input.uv_rect.y, input.uv_rect.w, ty));
    // Analytic texture-coordinate gradients: the wrapped angle jumps at the item start, so the
    // implicit derivatives of uv would give a huge Hanning footprint along that edge.
    var g_angle = vec2f(0.0);
    var g_rho = vec2f(0.0);
    if (rho > 0.0) {
        g_angle = vec2f(-p.y, p.x) / (rho * rho);
        g_rho = p / rho;
    }
    let uv_span = input.uv_rect.zw - input.uv_rect.xy;
    let duv_dx = uv_span * vec2f(dtx_dangle * dot(g_angle, dp_dx), dty_drho * dot(g_rho, dp_dx));
    let duv_dy = uv_span * vec2f(dtx_dangle * dot(g_angle, dp_dy), dty_drho * dot(g_rho, dp_dy));
    // The implicit-derivative sample stays in uniform control flow.
    var texel = textureSample(tex, samp, uv);
    if (texture_params.y > 0.5) {
        texel = hanning_resample(uv, duv_dx, duv_dy);
    }
    let color = sampled_texture_color_to_linear(texel, texture_params);
    if (!inside) {
        discard;
    }
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    return vec4f(color.rgb, scene_opaque_alpha(color.a));
}
