#version 450

#include "common.glsl"
#include "sphere_analytic.glsl"

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec4 fragCenterView;
layout(location = 2) in float fragRadius;
layout(location = 3) in vec2 fragNdc;
layout(location = 4) flat in uint fragId;
layout(location = 0) out uint outId;

void main()
{
    if (!(fragColor.a > 0.0) || isinf(fragColor.a) || fragId == 0u)
        discard;
    DvzSphereHit hit;
    if (!sphereIntersect(fragCenterView, fragRadius, fragNdc, hit))
        discard;
    gl_FragDepth = hit.deviceDepth;
    outId = fragId;
}
