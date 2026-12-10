#include "path_dash_scan_common.wgsl"

// Dash pass 2: one workgroup scans the tile aggregates in chunks and stores each tile's carry-in
// arc. WGSL port of glsl/path_dash_carry.comp.

@group(0) @binding(5) var<storage, read_write> blocks: array<vec4f>;

var<workgroup> s_value: array<f32, 256>;
var<workgroup> s_flag: array<u32, 256>;

@compute @workgroup_size(256)
fn main(@builtin(local_invocation_id) lid3: vec3u) {
    let block_count = params.counts.y;
    let period = params.viewport.z;
    let lid = lid3.x;
    var carry_value = 0.0;
    for (var first = 0u; first < block_count; first += DASH_THREADS) {
        let b = first + lid;
        var block = vec4f(0.0);
        if (b < block_count) {
            block = blocks[b];
        }
        s_value[lid] = block.x;
        s_flag[lid] = select(0u, 1u, block.y > 0.5);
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
        var ev = 0.0;
        var ef = 0u;
        if (lid > 0u) {
            ev = s_value[lid - 1u];
            ef = s_flag[lid - 1u];
        }
        var exclusive = ev;
        if (ef == 0u) {
            exclusive = dash_add(carry_value, ev, period);
        }
        if (b < block_count) {
            blocks[b].z = exclusive;
        }
        let last_value = s_value[DASH_THREADS - 1u];
        let last_flag = s_flag[DASH_THREADS - 1u];
        if (last_flag != 0u) {
            carry_value = last_value;
        } else {
            carry_value = dash_add(carry_value, last_value, period);
        }
        workgroupBarrier();
    }
}
