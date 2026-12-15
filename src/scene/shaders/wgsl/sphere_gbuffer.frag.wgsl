// datoviz-builtin-shader: scene.sphere gbuffer capture fragment v1

#include "common.wgsl"
#include "sphere_analytic.wgsl"

// WebGPU has no alpha-to-coverage capture variant: the emitter drops the WGSL source for that
// variant, so it fails closed. This shader is the single-sample stochastic capture path.

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) center_view: vec4f,
    @location(2) radius: f32,
    @location(3) ndc: vec2f,
}

struct FragmentOut {
    @builtin(frag_depth) frag_depth: f32,
    @location(0) depth: vec4f,
    @location(1) normal: vec4f,
    @location(2) coverage: f32,
}

fn coverage_threshold(position: vec4f) -> f32 {
    return fract(52.9829189 * fract(0.06711056 * position.x + 0.00583715 * position.y));
}

@fragment
fn main(input: FragmentIn, @builtin(position) frag_position: vec4f) -> FragmentOut {
    let hit = sphere_intersect(input.center_view, input.radius, input.ndc);
    if (!hit.valid || hit.coverage <= coverage_threshold(frag_position)) {
        discard;
    }
    let coverage = 1.0;
    var output: FragmentOut;
    output.frag_depth = hit.device_depth;
    output.depth = vec4f(hit.linear_depth, 0.0, 0.0, coverage);
    output.normal = vec4f(hit.normal_view, 0.0);
    output.coverage = coverage;
    return output;
}
