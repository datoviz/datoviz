#version 450
#include "common.glsl"
layout(location=0) in vec3 position;
layout(location=1) in vec4 face;
layout(location=2) in float diameter;
layout(location=3) in float width;
layout(location=4) in vec4 edge;
layout(location=5) in float angle;
// Vertex-rate rows, identical for the six corners and shared by every instance: topology, join,
// cap and split nibbles, vertex count << 16, packed alternate color, then the outline.
layout(location=6) in uvec2 style;
layout(location=7) in vec4 outline[8];
layout(location=0) flat out vec4 paintFace;
layout(location=1) flat out vec4 paintEdge;
layout(location=2) flat out vec4 paintAlternate;
layout(location=3) out vec2 local;
// Disc radius, stroke half width, and the normal of the disc half that keeps the face color.
layout(location=4) flat out vec4 measures;
layout(location=5) flat out uint code;
layout(location=6) flat out vec4 points[8];
void main()
{
    const vec2 corners[6] = vec2[6](vec2(-1,-1),vec2(1,-1),vec2(-1,1),
        vec2(-1,1),vec2(1,-1),vec2(1,1));
    const vec2 normals[5] = vec2[5](vec2(1,0),vec2(-1,0),vec2(1,0),vec2(0,1),vec2(0,-1));
    float c = cos(angle), s = sin(angle);
    mat2 rotation = mat2(c,s,-s,c);
    float halfWidth = .5*width;
    float radius = (style.x&15u)==0u ? .5*diameter : 0.0;
    float reach = radius;
    for(int i=0;i<8;i++)
    {
        vec2 a = diameter*(rotation*outline[i].xy), b = diameter*(rotation*outline[i].zw);
        points[i] = vec4(a,b);
        reach = max(reach,max(length(a),length(b)));
    }
    // A miter tip is at most four half widths away, a projecting corner sqrt(2).
    reach += ((style.x>>4)&15u)==1u ? 4.0*halfWidth : 1.5*halfWidth;
    // Pixel coordinates have y up. A hidden item collapses to a point.
    local = diameter>0.0 ? corners[gl_VertexIndex]*(reach+1.0) : vec2(0);
    vec4 center = transform(position);
    gl_Position = center + vec4(2.0*vec2(local.x,-local.y)/viewport.rect.zw*center.w,0,0);
    measures = vec4(radius,halfWidth,rotation*normals[(style.x>>12)&15u]);
    code = style.x;
    paintFace = face;
    paintEdge = edge;
    paintAlternate = unpackUnorm4x8(style.y);
}
