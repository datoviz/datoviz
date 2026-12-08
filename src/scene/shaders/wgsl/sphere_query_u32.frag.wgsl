#include "common.wgsl"
#include "sphere_analytic.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) center_view: vec4f,
    @location(2) radius: f32,
    @location(3) ndc: vec2f,
    @location(4) @interpolate(flat) id: u32,
}

struct FragmentOut {
    @builtin(frag_depth) depth: f32,
    @location(0) id: u32,
}

@fragment
fn main(input: FragmentIn) -> FragmentOut {
    if (!(input.color.a > 0.0) || input.color.a > 3.402823466e38 || input.id == 0u) { discard; }
    let hit = sphere_intersect(input.center_view, input.radius, input.ndc);
    if (!hit.valid) { discard; }
    return FragmentOut(hit.device_depth, input.id);
}
