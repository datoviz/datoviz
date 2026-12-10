#include "path_dash_scan_common.wgsl"

// Dash pass 3: the arc at each segment start. Each of the segment's four stroke vertices gets
// one (path flags, arc bits) pair, so dashed draws read flags and arc from one vertex buffer
// and stay within the eight vertex buffers WebGPU guarantees.
// WGSL port of glsl/path_dash_resolve.comp.

@group(0) @binding(3) var<storage, read> flags: array<u32>;
@group(0) @binding(4) var<storage, read> scratch: array<vec2u>;
@group(0) @binding(5) var<storage, read> blocks: array<vec4f>;
@group(0) @binding(6) var<storage, read_write> flags_arc: array<vec2u>;

@compute @workgroup_size(256)
fn main(
    @builtin(workgroup_id) group_id: vec3u, @builtin(num_workgroups) groups: vec3u,
    @builtin(local_invocation_id) lid3: vec3u) {
    let n = params.counts.x;
    let period = params.viewport.z;
    let group = dash_linear_group(group_id, groups);
    // Padding workgroups of a 2D grid own no tile: the whole workgroup leaves uniformly.
    if (group >= params.counts.y) {
        return;
    }
    let base = group * DASH_TILE + lid3.x * DASH_ITEMS;
    let carry = blocks[group].z;
    for (var k = 0u; k < DASH_ITEMS; k++) {
        let s = base + k;
        if (s >= n) {
            return;
        }
        let e = scratch[s];
        let value = bitcast<f32>(e.x);
        var u = value;
        if ((e.y & 2u) != 0u) {
            u = 0.0;
        } else if ((e.y & 1u) == 0u) {
            u = dash_add(carry, value, period);
        }
        let bits = bitcast<u32>(u);
        for (var j = 0u; j < 4u; j++) {
            flags_arc[4u * s + j] = vec2u(flags[4u * s + j], bits);
        }
    }
}
