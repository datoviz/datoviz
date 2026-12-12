#version 450

#include "common.glsl"

layout(location = 0) in vec3 inAnchor;
layout(location = 1) in vec4 inBounds;
layout(location = 2) in vec4 inUVBounds;
layout(location = 3) in vec4 inColor;
layout(location = 4) in float inAngle;

layout(location = 0) out vec2 fragUV;
layout(location = 1) out vec4 fragColor;
// Formula rules (fraction bars, radical overbars): x = 1, yz = rule size in pixels.
layout(location = 2) flat out vec4 fragRule;

vec2 corner(uint vertex_index)
{
    uint k = vertex_index % 6u;
    if (k == 0u) return vec2(0.0, 0.0);
    if (k == 1u) return vec2(0.0, 1.0);
    if (k == 2u) return vec2(1.0, 0.0);
    if (k == 3u) return vec2(1.0, 0.0);
    if (k == 4u) return vec2(0.0, 1.0);
    return vec2(1.0, 1.0);
}

vec2 local_pixel_delta(vec2 local)
{
    float c = cos(inAngle);
    float s = sin(inAngle);
    vec2 rotated = vec2(c * local.x + s * local.y, -s * local.x + c * local.y);
    return vec2(
        viewport.rect.z > 0.0 ? 2.0 * rotated.x / viewport.rect.z : 0.0,
        viewport.rect.w > 0.0 ? 2.0 * rotated.y / viewport.rect.w : 0.0);
}

void main()
{
    vec2 k = corner(uint(gl_VertexIndex));
    vec2 local = mix(inBounds.xy, inBounds.zw, k);
    vec2 uv = mix(inUVBounds.xy, inUVBounds.zw, k);
    gl_Position = transform(inAnchor);
    gl_Position.xy += local_pixel_delta(local) * gl_Position.w;
    fragUV = uv;
    fragRule = vec4(0.0);
    // A negative first UV bound marks an analytic rule quad: the bounds hold the rule padded by
    // inUVBounds.y pixels on each side and fragUV carries pixels from the rule's top-left corner.
    if (inUVBounds.x < 0.0)
    {
        float pad = inUVBounds.y;
        vec2 size = max(inBounds.zw - inBounds.xy - vec2(2.0 * pad), vec2(0.0));
        fragUV = local - inBounds.xy - vec2(pad);
        fragRule = vec4(1.0, size, 0.0);
    }
    fragColor = inColor;
}
