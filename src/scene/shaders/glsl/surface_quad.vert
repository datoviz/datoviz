#version 450
#include "common.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 fill;
layout(location = 2) in vec4 a;
layout(location = 3) in vec4 b;
layout(location = 4) in vec4 c;
layout(location = 5) in vec4 d;
layout(location = 6) in vec4 edge;
layout(location = 0) flat out vec4 ring[5];
layout(location = 5) flat out vec4 style;
layout(location = 6) flat out vec4 fillColor;
layout(location = 7) flat out vec4 edgeColor;

void main()
{
    // Clip before dividing by w. The fourth component marks authored outgoing edges.
    vec4 clip[4] = vec4[](transform(a.xyz), transform(b.xyz), transform(c.xyz), transform(d.xyz));
    vec2 lo = vec2(1e30), hi = -lo;
    int count = 0;
    for (int i = 0; i < 5; i++)
        ring[i] = vec4(0);
    for (int i = 0; i < 4; i++) {
        vec4 p = clip[i], q = clip[(i + 1) % 4];
        if (p.z >= 0.0 && count < 5) {
            float authored = float(p.z > 0.0 || q.z >= 0.0);
            ring[count++] = vec4(deviceClipToTopLeftPixel(p), p.z / p.w, authored);
        }
        if (p.z != 0.0 && q.z != 0.0 && ((p.z < 0.0) != (q.z < 0.0)) && count < 5) {
            vec4 r = mix(p, q, p.z / (p.z - q.z));
            ring[count++] = vec4(deviceClipToTopLeftPixel(r), 0.0, float(q.z >= 0.0));
        }
    }
    for (int i = 0; i < count; i++) {
        lo = min(lo, ring[i].xy);
        hi = max(hi, ring[i].xy);
        ring[i].xy += viewport.rect.xy;
    }
    style = vec4(a.w, b.w, c.w, float(count));
    fillColor = fill;
    edgeColor = edge;
    float pad = a.w * (b.w == 0.0 ? c.w : 1.0);
    int index = gl_VertexIndex % 6;
    vec2 corner = vec2(index == 1 || index == 2 || index == 4, index == 2 || index >= 4);
    vec2 pixel = mix(lo - pad, hi + pad, corner);
    gl_Position = count >= 3 ? topLeftPixelToDeviceClip(pixel, vec4(0, 0, 0, 1)) : vec4(0, 0, 0, 1);
}
