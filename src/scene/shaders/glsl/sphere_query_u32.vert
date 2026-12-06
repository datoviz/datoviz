#version 450

#include "common.glsl"
#include "sphere_vertex.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in uvec2 inIdentity;
layout(location = 2) in float inSize;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 fragCenterView;
layout(location = 2) out float fragRadius;
layout(location = 3) out vec2 fragNdc;
layout(location = 4) flat out uint fragId;

// Identity-pass token: bits 8..31 of mvp.flags hold the token offset, bit 7 marks a blocker that
// writes one reserved token for every covered fragment. Standalone queries use offset 0.
uint queryToken(uint localIndex)
{
    uint offset = mvp.flags >> 8u;
    if ((mvp.flags & 0x80u) != 0u)
        return offset + 1u;
    return localIndex + 1u + offset;
}

void main()
{
    vec4 centerView = mvp.view * mvp.model * vec4(inPos, 1.0);
    float radius = max(transform_radius(inSize), 1e-6);
    vec4 clipPosition;
    vec2 ndc;
    sphereQuadVertex(centerView.xyz, radius, gl_VertexIndex, clipPosition, ndc);

    gl_Position = clipPosition;
    fragColor = vec4(1.0, 1.0, 1.0, uintBitsToFloat(inIdentity.y));
    fragCenterView = centerView;
    fragRadius = radius;
    fragNdc = ndc;
    fragId = inIdentity.x;
}
