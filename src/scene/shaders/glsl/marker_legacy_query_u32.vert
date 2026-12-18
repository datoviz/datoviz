#version 450

#include "common.glsl"
layout(set=1,binding=0,std140) uniform MarkerDrawParams { vec4 legacy[14]; vec4 scale; } markerDraw;


layout(location = 0) in vec3 inPos;
layout(location = 1) in uvec2 inIdentity;
layout(location = 2) in float inSize;
layout(location = 0) flat out uint fragId;

layout(location = 1) out float fragAlpha;

void main()
{
    gl_Position = transform(inPos);
    if (markerDraw.scale.x == 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    gl_PointSize = inSize * markerDraw.scale.x;
    fragId = inIdentity.x;
    fragAlpha = uintBitsToFloat(inIdentity.y);
}
