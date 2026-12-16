#version 450

#include "common.glsl"
#include "color.glsl"
#include "surface_depth.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

// Depth-writing strokes shaded per sample use a smaller filter footprint. The
// default keeps the pixel-frequency profile, including on single-sample devices.
layout(constant_id = 0) const float pathFilterWidth = 1.0;
#define DVZ_STROKE_FILTER_WIDTH pathFilterWidth
#include "stroke.glsl"
#include "path_gap.glsl"
#include "path_join.glsl"
// DVZ_PATH_DASH begin
#include "path_dash.glsl"
// DVZ_PATH_DASH end

layout(location = 0) in vec4 fragColor;
layout(location = 1) noperspective in vec2 fragPixel;
layout(location = 2) flat in vec4 fragPoints01;
layout(location = 3) flat in vec4 fragPoints23;
layout(location = 4) flat in vec4 fragWidths;
layout(location = 5) flat in vec2 fragNextWidths;
layout(location = 6) flat in uint fragEnds;

layout(location = 8) noperspective in vec3 fragGapStart;
layout(location = 9) noperspective in vec3 fragGapEnd;
layout(location = 10) flat in vec4 fragNears;
// DVZ_PATH_DASH begin
layout(location = 11) flat in float fragDashArc;
// DVZ_PATH_DASH end

layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform SceneMaterial {
    vec4 params;
    vec4 model;
    vec4 baseColorFactor;
    vec4 standardParams;
    vec4 emissiveRim;
// DVZ_PATH_DASH begin
    vec4 limbParams;
// DVZ_PATH_DASH end
    vec4 depthCue;
    vec4 depthCueColor;
    vec4 depthCueExtra;
// DVZ_PATH_DASH begin
    vec4 pathDash[5];
// DVZ_PATH_DASH end
} material;

#include "polar_clip.glsl"

void main()
{
    // Coverage uses the raster pixel, avoiding cancellation when huge proxy quads are clipped.
    vec2 pixel = gl_FragCoord.xy - viewport.rect.xy;
// DVZ_PATH_SOLID begin
//     float alpha = dvz_path_coverage(
//         pixel, fragPoints01, fragPoints23, fragNears, fragWidths, fragNextWidths, fragEnds,
//         material.params);
// DVZ_PATH_SOLID end
// DVZ_PATH_DASH begin
    // Solid coverage and joint ownership first, then the dash mask: alpha stays applied once.
    bool ownedAway = false;
    float opacity = 0.0;
    float edge = dvz_path_coverage_edge(
        pixel, fragPoints01, fragPoints23, fragNears, fragWidths, fragNextWidths, fragEnds,
        material.params, ownedAway, opacity);
    edge = max(edge, dvz_path_dash_mask(
        material.pathDash, pixel, fragPoints01, fragPoints23, fragWidths, fragEnds, fragDashArc));
    float alpha = 1.0 - smoothstep(-DVZ_STROKE_AA_HALF, DVZ_STROKE_AA_HALF, edge);
    alpha = ownedAway ? -1.0 : opacity * alpha;
// DVZ_PATH_DASH end
    alpha *= dvz_path_endpoint_coverage(fragGapStart, fragGapEnd);
    if (alpha <= 0.0)
        discard;
    vec4 linearColor = semanticColorToLinear(fragColor);
    outColor = vec4(linearColor.rgb, sceneOpaqueAlpha(linearColor.a) * alpha);
    if (outColor.a <= 0.0)
        discard;
#ifdef DVZ_SCENE_OCCLUSION
    applySceneOcclusion(outColor);
#endif
#ifdef DVZ_SURFACE_DEPTH_OUTPUT
    writeSurfaceDepthFromDevice();
#endif
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl). The test runs
    // last, after every derivative and implicit-LOD sample (PA5).
    DVZ_POLAR_CLIP_FRAGMENT();
}
