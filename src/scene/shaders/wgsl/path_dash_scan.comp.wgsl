#include "path_dash_scan_common.wgsl"
#include "path_dash_scan_geometry.wgsl"

// Dash pass 1: projected segment lengths and a segmented exclusive scan inside one tile. WGSL
// port of glsl/path_dash_scan.comp.

@group(0) @binding(4) var<storage, read_write> scratch: array<vec2u>;
@group(0) @binding(5) var<storage, read_write> blocks: array<vec4f>;

var<workgroup> s_value: array<f32, 256>;
var<workgroup> s_flag: array<u32, 256>;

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
    let lid = lid3.x;
    let base = group * DASH_TILE + lid * DASH_ITEMS;

    var len: array<f32, 4>;
    var head: array<bool, 4>;
    var acc = 0.0;
    var acc_flag = 0u;
    for (var k = 0u; k < DASH_ITEMS; k++) {
        let s = base + k;
        len[k] = 0.0;
        head[k] = false;
        if (s < n) {
            len[k] = dash_segment_length(s);
            head[k] = dash_is_head(s);
        }
        if (head[k]) {
            acc = len[k];
            acc_flag = 1u;
        } else {
            acc = dash_add(acc, len[k], period);
        }
    }

    s_value[lid] = acc;
    s_flag[lid] = acc_flag;
    workgroupBarrier();
    for (var offset = 1u; offset < DASH_THREADS; offset <<= 1u) {
        var pv = 0.0;
        var pf = 0u;
        let has = lid >= offset;
        if (has) {
            pv = s_value[lid - offset];
            pf = s_flag[lid - offset];
        }
        workgroupBarrier();
        if (has && s_flag[lid] == 0u) {
            s_value[lid] = dash_add(pv, s_value[lid], period);
            s_flag[lid] = pf;
        }
        workgroupBarrier();
    }

    var run_value = 0.0;
    var run_flag = 0u;
    if (lid > 0u) {
        run_value = s_value[lid - 1u];
        run_flag = s_flag[lid - 1u];
    }
    for (var k = 0u; k < DASH_ITEMS; k++) {
        let s = base + k;
        if (s < n) {
            var bits = run_flag;
            if (head[k]) {
                bits |= 2u;
            }
            scratch[s] = vec2u(bitcast<u32>(run_value), bits);
        }
        if (head[k]) {
            run_value = len[k];
            run_flag = 1u;
        } else {
            run_value = dash_add(run_value, len[k], period);
        }
    }
    if (lid == DASH_THREADS - 1u) {
        blocks[group] = vec4f(s_value[lid], f32(s_flag[lid]), 0.0, 0.0);
    }
}
