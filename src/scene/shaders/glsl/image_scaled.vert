#version 450

#include "common.glsl"

// Image quad on nonlinear axes: positions are already scaled (log/symlog per axis). The quad is
// an axis-aligned rectangle in scaled space; the fragment stage samples the texture at the DATA
// coordinate of each fragment (inverse sampling) instead of interpolating UVs in scaled space.

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUV;
// Per-axis warp: kind (0 linear, 1 log, 2 symlog), linthresh, symlog slope, log10(base).
layout(location = 2) in vec4 inWarpX;
layout(location = 3) in vec4 inWarpY;
// DATA rectangle (x0, x1, y0, y1) and texture rectangle (u0, v0, u1, v1) of the item.
layout(location = 4) in vec4 inDataRect;
layout(location = 5) in vec4 inUVRect;

layout(location = 0) out vec2 fragUV;
layout(location = 1) out vec2 fragScaled;
layout(location = 2) flat out vec4 fragWarpX;
layout(location = 3) flat out vec4 fragWarpY;
layout(location = 4) flat out vec4 fragDataRect;
layout(location = 5) flat out vec4 fragUVRect;

void main()
{
    gl_Position = transform(inPos);
    fragUV = inUV;
    fragScaled = inPos.xy;
    fragWarpX = inWarpX;
    fragWarpY = inWarpY;
    fragDataRect = inDataRect;
    fragUVRect = inUVRect;
}
