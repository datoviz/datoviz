#version 450
#include "common.glsl"
layout(location=0) in vec3 position;
layout(location=1) in vec4 face;
layout(location=2) in float diameter;
layout(location=3) in float width;
layout(location=4) in uint profile;
layout(location=5) in vec4 edge;
layout(location=0) out vec4 paintFace;
layout(location=1) out vec4 paintEdge;
layout(location=2) out vec2 local;
layout(location=3) flat out vec2 lengths;
layout(location=4) flat out uint code;
void main()
{
    const vec2 corners[6] = vec2[6](vec2(-1,-1),vec2(1,-1),vec2(-1,1),
        vec2(-1,1),vec2(1,-1),vec2(1,1));
    // Four half-widths contain every qualified triangle miter tip; AA adds two pixels.
    float extent = diameter*.5 + 2.0*width + 2.0;
    vec2 p = corners[gl_VertexIndex] * extent;
    vec4 center = transform(position);
    gl_Position = center + vec4(2.0*p/viewport.rect.zw*center.w,0,0);
    local = vec2(p.x,-p.y);
    lengths = vec2(diameter,width);
    code = profile;
    paintFace = face;
    paintEdge = edge;
}
