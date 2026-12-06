// Endpoint-gap coverage for stroked paths. WGSL port of the fragment half of glsl/path_gap.glsl.
//
// Each input holds the pixel offset from one authored subpath endpoint (xy) and the gap radius
// in physical pixels (z). The vertex stage computes these offsets in the same pixel plane as the
// stroke extrusion. A zero radius leaves coverage unchanged. This file declares no bindings, so
// fragment stages can include it without common.wgsl.

fn dvz_path_endpoint_coverage(start: vec3f, end: vec3f) -> f32 {
    var coverage = 1.0;
    if (start.z > 0.0) {
        coverage = min(coverage, smoothstep(0.0, 1.0, length(start.xy) - start.z));
    }
    if (end.z > 0.0) {
        coverage = min(coverage, smoothstep(0.0, 1.0, length(end.xy) - end.z));
    }
    return coverage;
}
