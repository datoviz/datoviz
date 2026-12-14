#include "common.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) fill: vec4f,
    @location(2) a: vec4f,
    @location(3) b: vec4f,
    @location(4) c: vec4f,
    @location(5) d: vec4f,
    @location(6) edge: vec4f,
    @builtin(vertex_index) index: u32,
}

struct VertexOut {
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

@vertex
fn main(input: VertexIn) -> VertexOut {
    var output: VertexOut;
    var clip = array<vec4f, 4>(transform(input.a.xyz), transform(input.b.xyz),
                              transform(input.c.xyz), transform(input.d.xyz));
    var ring: array<vec4f, 5>;
    var count = 0;
    var lo = vec2f(1e30);
    var hi = -lo;
    // Clip before dividing by w. Only authored outgoing edges carry a stroke.
    for (var i = 0; i < 4; i++) {
        let p = clip[i];
        let q = clip[(i + 1) % 4];
        if (p.z >= 0.0 && count < 5) {
            let authored = select(0.0, 1.0, p.z > 0.0 || q.z >= 0.0);
            ring[count] = vec4f(device_clip_to_top_left_pixel(p), p.z / p.w, authored);
            count++;
        }
        if (p.z != 0.0 && q.z != 0.0 && ((p.z < 0.0) != (q.z < 0.0)) && count < 5) {
            let r = mix(p, q, p.z / (p.z - q.z));
            ring[count] = vec4f(device_clip_to_top_left_pixel(r), 0.0, select(0.0, 1.0, q.z >= 0.0));
            count++;
        }
    }
    for (var i = 0; i < count; i++) {
        lo = min(lo, ring[i].xy);
        hi = max(hi, ring[i].xy);
        ring[i] += vec4f(viewport.rect.xy, 0.0, 0.0);
    }
    output.a = ring[0];
    output.b = ring[1];
    output.c = ring[2];
    output.d = ring[3];
    output.e = ring[4];
    output.style = vec4f(input.a.w, input.b.w, input.c.w, f32(count));
    output.fill = input.fill;
    output.edge = input.edge;
    let pad = input.a.w * select(1.0, input.c.w, input.b.w == 0.0);
    let index = input.index % 6u;
    let corner = vec2f(select(0.0, 1.0, index == 1u || index == 2u || index == 4u),
                       select(0.0, 1.0, index == 2u || index >= 4u));
    let pixel = mix(lo - vec2f(pad), hi + vec2f(pad), corner);
    let reference = vec4f(0, 0, 0, 1);
    output.position = select(reference, top_left_pixel_to_device_clip(pixel, reference), count >= 3);
    return output;
}
