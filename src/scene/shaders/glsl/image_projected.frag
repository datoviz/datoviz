#version 450

#include "color.glsl"
#include "image_sample.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

// Image item on a POLAR panel (vertex stage: image_scaled.vert). The quad covers the projected
// sector of the item in the projected plane (u, v). Each fragment inverts the projection
// (theta = atan2(v, u), rho = |(u, v)|) and the radius scale, samples the texture linearly in
// DATA, and is discarded outside the item.

layout(location = 0) in vec2 fragUV;
// Projected plane position (u, v), before the affine fit.
layout(location = 1) in vec2 fragScaled;
// (3 = POLAR, item start angle in [0, 2 pi), signed angle extent x1 - x0, scaled r_origin).
layout(location = 2) flat in vec4 fragPolar;
// Radius warp: kind (0 linear, 1 log, 2 symlog), linthresh, symlog slope, log10(base).
layout(location = 3) flat in vec4 fragWarpR;
// (rho_a, rho_b) projected radii of the item's y0 and y1, then its DATA radii (y0, y1).
layout(location = 4) flat in vec4 fragRadial;
layout(location = 5) flat in vec4 fragUVRect;
layout(location = 0) out vec4 outColor;

const float TWO_PI = 6.28318530717958647692;

// Inverse axis scale: scaled value to DATA value (log: 10^s; symlog: Matplotlib's inverse).
float inverseScale(vec4 warp, float s)
{
    if (warp.x < 1.5)
        return pow(10.0, s);
    float linthresh = warp.y;
    float slope = warp.z;
    float a = abs(s);
    float x = a <= linthresh * slope ? a / slope
                                     : linthresh * pow(10.0, warp.w * (a / linthresh - slope));
    return s < 0.0 ? -x : x;
}

// exp(x) - 1 without cancellation for small x (float32 has no expm1).
float expm1Stable(float x)
{
    return abs(x) < 0.1 ? x * (1.0 + x * (0.5 + x * (1.0 / 6.0 + x * (1.0 / 24.0 + x / 120.0))))
                        : exp(x) - 1.0;
}

#include "polar_clip.glsl"

void main()
{
    vec2 p = fragScaled;
    // The projected position is an affine varying: its derivatives are smooth everywhere.
    vec2 dp_dx = dFdx(p);
    vec2 dp_dy = dFdy(p);
    float rho = length(p);
    // The pole has no angle: read it at the item start.
    float angle = rho > 0.0 ? atan(p.y, p.x) : fragPolar.y;
    float d = angle - fragPolar.y;
    d -= TWO_PI * floor(d / TWO_PI);
    float extent = fragPolar.z;
    float tx = d / abs(extent);
    tx = extent < 0.0 ? 1.0 - tx : tx;
    float dtx_dangle = (extent < 0.0 ? -1.0 : 1.0) / abs(extent);
    float ty;
    float dty_drho;
    float rho_a = fragRadial.x;
    float rho_b = fragRadial.y;
    if (fragWarpR.x < 0.5)
    {
        // Linear radius: linear in the projected radius (no r_origin offset in float32).
        dty_drho = 1.0 / (rho_b - rho_a);
        ty = (rho - rho_a) * dty_drho;
    }
    else if (fragWarpR.x < 1.5)
    {
        // Log radius: (10^(rho + rho0) - y0) / (y1 - y0) rewritten relative to y0, which stays
        // exact for narrow ranges far from 1.
        const float LN10 = 2.30258509299404568402;
        float den = expm1Stable(LN10 * (rho_b - rho_a));
        ty = expm1Stable(LN10 * (rho - rho_a)) / den;
        dty_drho = LN10 * exp(LN10 * (rho - rho_a)) / den;
    }
    else
    {
        float span = fragRadial.w - fragRadial.z;
        ty = (inverseScale(fragWarpR, rho + fragPolar.w) - fragRadial.z) / span;
        float h = max(1e-3 * abs(rho_b - rho_a), 1e-6);
        dty_drho = (inverseScale(fragWarpR, rho + h + fragPolar.w) -
                    inverseScale(fragWarpR, rho - h + fragPolar.w)) /
                   (2.0 * h * span);
    }
    bool inside = tx >= 0.0 && tx <= 1.0 && ty >= 0.0 && ty <= 1.0;
    vec2 uv = vec2(mix(fragUVRect.x, fragUVRect.z, tx), mix(fragUVRect.y, fragUVRect.w, ty));
    // Analytic texture-coordinate gradients: the wrapped angle jumps at the item start, so the
    // implicit derivatives of uv would give a huge Hanning footprint along that edge.
    vec2 g_angle = rho > 0.0 ? vec2(-p.y, p.x) / (rho * rho) : vec2(0.0);
    vec2 g_rho = rho > 0.0 ? p / rho : vec2(0.0);
    vec2 uv_span = fragUVRect.zw - fragUVRect.xy;
    vec2 duv_dx = uv_span * vec2(dtx_dangle * dot(g_angle, dp_dx), dty_drho * dot(g_rho, dp_dx));
    vec2 duv_dy = uv_span * vec2(dtx_dangle * dot(g_angle, dp_dy), dty_drho * dot(g_rho, dp_dy));
    vec4 texel = textureParams.params.y > 0.5 ? hanningResampleGrad(uv, duv_dx, duv_dy)
                                              : texture(sampler2D(tex, samp), uv);
    outColor = sampledTextureColorToLinear(texel, textureParams.params);
    outColor.a = sceneOpaqueAlpha(outColor.a);
#ifdef DVZ_SCENE_OCCLUSION
    applySceneOcclusion(outColor);
#endif
    // Discard after the implicit-derivative sample, which needs uniform control flow.
    if (!inside)
        discard;
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl). The test runs
    // last, after every derivative and implicit-LOD sample (PA5).
    DVZ_POLAR_CLIP_FRAGMENT();
}
