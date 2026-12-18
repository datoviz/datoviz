#version 450

#include "common.glsl"
// Prefix matches DvzSceneMaterialParams; scale follows its 224-byte legacy payload.
layout(set = 1, binding = 0, std140) uniform PointDrawParams {
    vec4 legacy[14];
    vec4 sizeScale;
} pointDraw;


layout(location = 0) in vec3 inPos;
layout(location = 1) in uvec2 inIdentity;
layout(location = 2) in float inDiameter;

layout(location = 0) flat out uint fragId;
layout(location = 1) flat out float fragAlpha;
layout(location = 2) flat out vec2 fragCenter;
layout(location = 3) flat out float fragRadius;

void main()
{
    // A clipped quad keeps the visible part of a disc whose center is outside the viewport.
    const vec2 corners[6] = vec2[6](
        vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(-1, 1), vec2(1, -1), vec2(1, 1));
    vec4 center = transform(inPos);
    // A minimum hit radius must never make hidden rows selectable.
    vec4 scale = pointDraw.sizeScale;
    float radius = min(1e8, max(scale.w, 0.5 * inDiameter * scale.x * scale.y * scale.z));
    vec2 offset = corners[gl_VertexIndex] * (radius + 1.0);
    gl_Position = center + vec4(2.0 * offset / viewport.rect.zw * center.w, 0, 0);
    fragId = inIdentity.x;
    fragAlpha = scale.x > 0.0 ? uintBitsToFloat(inIdentity.y) : 0.0;
    fragCenter = viewport.rect.xy + deviceClipToTopLeftPixel(center);
    fragRadius = radius;
}
