#version 450

#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inSize;
layout(location = 3) in float inAngle;
layout(location = 4) in uint inShape;
layout(location = 6) in vec4 inTexRect;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out float fragSize;
layout(location = 2) out float fragAngle;
layout(location = 3) flat out uint fragShape;
layout(location = 4) out float fragSpriteScale;
layout(location = 5) out vec4 fragTexRect;

layout(location = 6) out vec2 localCoord;

void main()
{
    float spriteScale = max(abs(cos(inAngle)) + abs(sin(inAngle)), 1.0);
    // A clipped quad retains the visible part even when the center is outside the viewport.
    const vec2 corners[6] = vec2[6](
        vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(-1, 1), vec2(1, -1), vec2(1, 1));
    localCoord = corners[gl_VertexIndex];
    vec4 center = transform(inPos);
    gl_Position = center;
    gl_Position.xy += localCoord * max(inSize, 0.0) * spriteScale / viewport.rect.zw * center.w;
    fragColor = inColor;
    fragSize = max(inSize, 1.0);
    fragAngle = inAngle;
    fragShape = inShape;
    fragSpriteScale = spriteScale;
    fragTexRect = inTexRect;
}
