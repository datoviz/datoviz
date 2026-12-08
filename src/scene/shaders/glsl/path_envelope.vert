#version 450

// Path envelope draw: one capped stroke quad per envelope instance, using the segment stroke
// coverage. Instances are 32-byte rows written by the envelope compute passes (instance rate);
// the uniform colour and physical width come from six identical per-vertex style rows. Ends
// flagged in bit 31 are run ends and take the path caps; other ends are round joins.

#include "common.glsl"
#include "stroke.glsl"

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

layout(location = 0) in vec3 inPositionStart;
layout(location = 1) in uint inStart;
layout(location = 2) in vec3 inPositionEnd;
layout(location = 3) in uint inEnd;
layout(location = 4) in vec4 inColor;
layout(location = 5) in float inLineWidth;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragCoord;
layout(location = 2) out float fragLength;
layout(location = 3) out float fragLineWidth;
layout(location = 4) flat out ivec2 fragCaps;

const uint ENV_EMPTY = 0xFFFFFFFFu;
const uint ENV_CAP_FLAG = 0x80000000u;
const int ENV_CAP_ROUND = 1;

void envDead()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    fragColor = vec4(0.0);
    fragCoord = vec2(0.0);
    fragLength = 0.0;
    fragLineWidth = 0.0;
    fragCaps = ivec2(0);
}

void main()
{
    if (inStart == ENV_EMPTY || inEnd == ENV_EMPTY)
    {
        envDead();
        return;
    }
    int startCap =
        (inStart & ENV_CAP_FLAG) != 0u ? int(round(material.params.x)) : ENV_CAP_ROUND;
    int endCap = (inEnd & ENV_CAP_FLAG) != 0u ? int(round(material.params.y)) : ENV_CAP_ROUND;

    vec4 startClip = transform(inPositionStart);
    vec4 endClip = transform(inPositionEnd);
    float strokeWidth = max(inLineWidth, 0.0);
    float lateralMarginPx = max(
        dvz_stroke_cap_clip_radius(startCap, strokeWidth),
        dvz_stroke_cap_clip_radius(endCap, strokeWidth));
    if (!dvz_stroke_clip_to_view(startClip, endClip, lateralMarginPx, viewport.rect.zw))
    {
        envDead();
        return;
    }

    vec2 startPx = deviceClipToTopLeftPixel(startClip);
    vec2 endPx = deviceClipToTopLeftPixel(endClip);
    vec2 tangent = endPx - startPx;
    float lengthPx = length(tangent);
    if (lengthPx <= 1e-6)
        tangent = vec2(1.0, 0.0);
    else
        tangent /= lengthPx;
    vec2 normal = vec2(-tangent.y, tangent.x);

    float startExtension = dvz_stroke_cap_extension(startCap, strokeWidth);
    float endExtension = dvz_stroke_cap_extension(endCap, strokeWidth);
    float startHalfWidth = dvz_stroke_cap_half_width(startCap, strokeWidth);
    float endHalfWidth = dvz_stroke_cap_half_width(endCap, strokeWidth);

    // Two triangles per instance: corners 0, 1, 2 and 0, 2, 3 of the segment quad.
    const int CORNERS[6] = int[6](0, 1, 2, 0, 2, 3);
    int corner = CORNERS[gl_VertexIndex % 6];
    vec2 pixel = startPx;
    vec4 clip = startClip;
    if (corner == 0)
    {
        pixel = startPx - tangent * startExtension + normal * startHalfWidth;
        fragCoord = vec2(-startExtension, startHalfWidth);
    }
    else if (corner == 1)
    {
        pixel = startPx - tangent * startExtension - normal * startHalfWidth;
        fragCoord = vec2(-startExtension, -startHalfWidth);
    }
    else if (corner == 2)
    {
        pixel = endPx + tangent * endExtension - normal * endHalfWidth;
        fragCoord = vec2(lengthPx + endExtension, -endHalfWidth);
        clip = endClip;
    }
    else
    {
        pixel = endPx + tangent * endExtension + normal * endHalfWidth;
        fragCoord = vec2(lengthPx + endExtension, endHalfWidth);
        clip = endClip;
    }

    gl_Position = topLeftPixelToDeviceClip(pixel, clip);
    fragColor = inColor;
    fragLength = lengthPx;
    fragLineWidth = strokeWidth;
    fragCaps = ivec2(startCap, endCap);
}
