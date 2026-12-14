#version 450

#include "common.glsl"
#include "stroke.glsl"
#include "path_gap.glsl"
#include "path_join.glsl"

layout(location = 0) noperspective in vec2 fragPixel;
layout(location = 1) flat in vec4 fragPoints01;
layout(location = 2) flat in vec4 fragPoints23;
layout(location = 3) flat in vec4 fragWidths;
layout(location = 4) flat in vec2 fragNextWidths;
layout(location = 5) flat in uint fragEnds;
layout(location = 7) flat in uint fragId;

layout(location = 8) noperspective in vec3 fragGapStart;
layout(location = 9) noperspective in vec3 fragGapEnd;
layout(location = 10) flat in vec4 fragNears;

layout(location = 0) out uint outId;

layout(set = 1, binding = 0) uniform SceneMaterial {
    vec4 params;
    vec4 model;
    vec4 baseColorFactor;
    vec4 standardParams;
    vec4 emissiveRim;
    vec4 depthCue;
    vec4 depthCueColor;
    vec4 depthCueExtra;
} material;

void main()
{
    // Coverage uses the raster pixel, avoiding cancellation when huge proxy quads are clipped.
    vec2 pixel = gl_FragCoord.xy - viewport.rect.xy;
    if ((mvp.flags & DVZ_PATH_QUERY_PIXEL_FRAME) != 0u && (fragEnds & DVZ_RECT_PAINT) != 0u)
        pixel = material.standardParams.xy;
    float alpha = dvz_path_coverage(
        pixel, fragPoints01, fragPoints23, fragNears, fragWidths, fragNextWidths, fragEnds,
        material.params);
    alpha *= dvz_path_endpoint_coverage(fragGapStart, fragGapEnd);
    // ID zero marks content that renders nothing (transparent); it never occludes.
    if (alpha <= 0.0 || fragId == 0u)
        discard;
    outId = fragId;
}
