#version 450

#include "stroke.glsl"
#include "path_gap.glsl"

layout(location = 0) noperspective in vec2 fragCoord;
layout(location = 1) in float fragLength;
layout(location = 2) noperspective in float fragLineWidth;
layout(location = 3) in float fragHasPrev;
layout(location = 4) in float fragHasNext;
layout(location = 5) noperspective in vec2 fragBevelDistance;
layout(location = 6) in float fragJoinSplitDistance;
layout(location = 7) flat in uint fragId;

layout(location = 8) noperspective in vec3 fragGapStart;
layout(location = 9) noperspective in vec3 fragGapEnd;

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
    float distance = fragCoord.y;
    float alpha = dvz_stroke_alpha(distance, fragLineWidth);
    int joinType = int(round(material.params.z));
    // Bias the shared boundary identically on both sides. Request-centered
    // queries can put a pixel exactly on a joint; interpolation roundoff must
    // not make both adjacent segments reject that pixel.
    const float splitBoundary = -1e-4;
    if (joinType == 1 &&
        (fragBevelDistance.x < splitBoundary || fragBevelDistance.y >= splitBoundary))
        discard;
    float aa = 1.0;
    if (fragCoord.x < 0.0)
    {
        if (fragHasPrev >= 0.5 && joinType == 1)
        {
            distance = length(fragCoord);
            alpha = dvz_stroke_alpha(distance, fragLineWidth);
        }
        else if (fragHasPrev < 0.5)
        {
            int capType = int(round(material.params.x));
            alpha = dvz_stroke_cap_alpha(capType, -fragCoord.x, fragCoord.y, fragLineWidth);
            distance = dvz_stroke_cap_distance(capType, fragCoord.x, fragCoord.y, fragLineWidth);
        }
    }
    else if (fragCoord.x > fragLength)
    {
        if (fragHasNext >= 0.5 && joinType == 1)
        {
            distance = length(fragCoord - vec2(fragLength, 0.0));
            alpha = dvz_stroke_alpha(distance, fragLineWidth);
        }
        else if (fragHasNext < 0.5)
        {
            int capType = int(round(material.params.y));
            alpha = dvz_stroke_cap_alpha(
                capType, fragCoord.x - fragLength, fragCoord.y, fragLineWidth);
            distance = dvz_stroke_cap_distance(
                capType, fragCoord.x - fragLength, fragCoord.y, fragLineWidth);
        }
    }

    float miterLimit = max(material.params.w, 1.0);
    float miterClip = (miterLimit - 1.0) * (fragLineWidth * 0.5) + aa;
    float bevelClip = aa;
    bool startBevel = joinType == 2 && fragCoord.x < 0.0 && fragHasPrev >= 0.5;
    bool endBevel = joinType == 2 && fragCoord.x > fragLength && fragHasNext >= 0.5;
    if (startBevel)
    {
        if (fragBevelDistance.x > abs(distance) + bevelClip)
            distance = fragBevelDistance.x - bevelClip;
        alpha = dvz_stroke_alpha(distance, fragLineWidth);
    }
    else if (endBevel)
    {
        if (fragBevelDistance.y > abs(distance) + bevelClip)
            distance = fragBevelDistance.y - bevelClip;
        alpha = dvz_stroke_alpha(distance, fragLineWidth);
    }
    else if (fragCoord.x < 0.0 && fragHasPrev >= 0.5 && joinType == 0)
    {
        if (fragBevelDistance.x > abs(distance) + miterClip)
            distance = fragBevelDistance.x - miterClip;
        alpha = dvz_stroke_alpha(distance, fragLineWidth);
    }
    else if (fragCoord.x > fragLength && fragHasNext >= 0.5 && joinType == 0)
    {
        if (fragBevelDistance.y > abs(distance) + miterClip)
            distance = fragBevelDistance.y - miterClip;
        alpha = dvz_stroke_alpha(distance, fragLineWidth);
    }
    alpha *= dvz_path_endpoint_coverage(fragGapStart, fragGapEnd);
    // ID zero marks content that renders nothing (transparent); it never occludes.
    if (alpha <= 0.0 || fragId == 0u)
        discard;
    outId = fragId;
}
