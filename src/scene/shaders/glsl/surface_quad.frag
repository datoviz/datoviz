#version 450
#include "color.glsl"

layout(location = 0) flat in vec4 ring[5];
layout(location = 5) flat in vec4 style;
layout(location = 6) flat in vec4 fillColor;
layout(location = 7) flat in vec4 edgeColor;
layout(location = 0) out vec4 outColor;

void main()
{
    int count = int(style.w);
    vec2 pixel = gl_FragCoord.xy;
    vec3 plane = vec3(0);
    for (int i = 1; i + 1 < count; i++) {
        vec3 n = cross(ring[i].xyz - ring[0].xyz, ring[i + 1].xyz - ring[0].xyz);
        if (abs(n.z) > abs(plane.z))
            plane = n;
    }
    if (plane.z == 0.0)
        discard;

    float radius = style.x;
    float nearest = 1e30, edgeDepth = 0.0;
    bool inside = true;
    for (int i = 0; i < count; i++) {
        vec4 a = ring[i], b = ring[(i + 1) % count], c = ring[(i + 2) % count];
        vec2 v = b.xy - a.xy;
        if (dot(v, v) == 0.0)
            continue;
        vec2 normal = sign(plane.z) * normalize(vec2(v.y, -v.x));
        float outside = dot(pixel - a.xy, normal);
        if (outside > a.w * radius)
            discard;
        inside = inside && outside <= 0.0;
        if (a.w == 0.0)
            continue;

        // Bevel at the two outer offsets, including over-limit miters.
        vec2 next = c.xy - b.xy;
        if (b.w != 0.0 && dot(next, next) > 0.0) {
            vec2 other = sign(plane.z) * normalize(vec2(next.y, -next.x));
            float cosine = clamp(dot(normal, other), -1.0, 1.0);
            bool bevel = style.y == 2.0 ||
                (style.y == 0.0 && (1.0 + cosine) * style.z * style.z < 2.0);
            if (bevel && dot(pixel - b.xy, normal + other) > radius * (1.0 + cosine))
                discard;
        }
        float t = clamp(dot(pixel - a.xy, v) / dot(v, v), 0.0, 1.0);
        float distancePx = length(pixel - (a.xy + t * v));
        if (distancePx < nearest) {
            nearest = distancePx;
            edgeDepth = mix(a.z, b.z, t);
        }
    }
    if (!inside && style.y == 1.0 && nearest > radius)
        discard;

    // Fill and edge compete for color, never depth. Outside the source face
    // use the closest point on its boundary, without biasing unrelated surfaces.
    float depth = inside ? ring[0].z - dot(plane.xy, pixel - ring[0].xy) / plane.z : edgeDepth;
    if (depth < 0.0 || depth > 1.0)
        discard;
    gl_FragDepth = depth;
    bool stroke = radius > 0.0 && (!inside || nearest <= radius);
    outColor = semanticColorToLinear(stroke ? edgeColor : fillColor);
}
