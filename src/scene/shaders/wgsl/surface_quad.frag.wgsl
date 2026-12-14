#include "color.wgsl"

struct FragmentIn {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(flat) a: vec4f,
    @location(1) @interpolate(flat) b: vec4f,
    @location(2) @interpolate(flat) c: vec4f,
    @location(3) @interpolate(flat) d: vec4f,
    @location(4) @interpolate(flat) e: vec4f,
    @location(5) @interpolate(flat) style: vec4f,
    @location(6) @interpolate(flat) fill: vec4f,
    @location(7) @interpolate(flat) edge: vec4f,
}

struct FragmentOut {
    @location(0) color: vec4f,
    @builtin(frag_depth) depth: f32,
}

@fragment
fn main(input: FragmentIn) -> FragmentOut {
    var ring = array<vec4f, 5>(input.a, input.b, input.c, input.d, input.e);
    let style = input.style;
    let count = i32(style.w);
    let pixel = input.position.xy;
    var plane = vec3f(0);
    for (var i = 1; i + 1 < count; i++) {
        let n = cross(ring[i].xyz - ring[0].xyz, ring[i + 1].xyz - ring[0].xyz);
        if (abs(n.z) > abs(plane.z)) {
            plane = n;
        }
    }
    if (plane.z == 0.0) { discard; }

    let radius = style.x;
    var nearest = 1e30;
    var edgeDepth = 0.0;
    var inside = true;
    for (var i = 0; i < count; i++) {
        let a = ring[i];
        let b = ring[(i + 1) % count];
        let c = ring[(i + 2) % count];
        let v = b.xy - a.xy;
        if (dot(v, v) == 0.0) { continue; }
        let normal = sign(plane.z) * normalize(vec2f(v.y, -v.x));
        let outside = dot(pixel - a.xy, normal);
        if (outside > a.w * radius) { discard; }
        inside = inside && outside <= 0.0;
        if (a.w == 0.0) { continue; }

        let next = c.xy - b.xy;
        if (b.w != 0.0 && dot(next, next) > 0.0) {
            let other = sign(plane.z) * normalize(vec2f(next.y, -next.x));
            let cosine = clamp(dot(normal, other), -1.0, 1.0);
            let bevel = style.y == 2.0 ||
                (style.y == 0.0 && (1.0 + cosine) * style.z * style.z < 2.0);
            if (bevel && dot(pixel - b.xy, normal + other) > radius * (1.0 + cosine)) {
                discard;
            }
        }
        let t = clamp(dot(pixel - a.xy, v) / dot(v, v), 0.0, 1.0);
        let distancePx = length(pixel - (a.xy + t * v));
        if (distancePx < nearest) {
            nearest = distancePx;
            edgeDepth = mix(a.z, b.z, t);
        }
    }
    if (!inside && style.y == 1.0 && nearest > radius) { discard; }

    // One depth result per face, including its centered authored ring.
    let depth = select(edgeDepth, ring[0].z - dot(plane.xy, pixel - ring[0].xy) / plane.z, inside);
    if (depth < 0.0 || depth > 1.0) { discard; }
    let stroke = radius > 0.0 && (!inside || nearest <= radius);
    return FragmentOut(semantic_color_to_linear(select(input.fill, input.edge, stroke)), depth);
}
