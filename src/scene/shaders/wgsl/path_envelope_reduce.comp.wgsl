#include "path_envelope_common.wgsl"
#include "path_envelope_runs.wgsl"

// P1: assign each owned run member of one window to its slot once. WGSL port of
// glsl/path_envelope_reduce.comp.

@group(0) @binding(0) var<storage, read> params: array<u32, 16>;
@group(0) @binding(1) var<storage, read> pos: array<f32>;
@group(0) @binding(2) var<storage, read> runs: array<u32>;
@group(0) @binding(3) var<storage, read_write> slots: array<atomic<u32>>;

@compute @workgroup_size(128)
fn main(
    @builtin(workgroup_id) group: vec3u, @builtin(num_workgroups) groups: vec3u,
    @builtin(local_invocation_id) lid: vec3u) {
    let own_lo = params[ENV_OWN_LO];
    let own_hi = params[ENV_OWN_HI];
    let tile_first = own_lo + env_linear_group(group, groups) * ENV_WORKGROUP;
    let tile_last = min(tile_first + ENV_WORKGROUP - 1u, own_hi - 1u);
    env_tile_begin(lid.x, tile_first, tile_last);

    let i = tile_first + lid.x;
    if (tile_first >= own_hi || i >= own_hi) {
        return;
    }
    let rank = env_run_rank(i);
    if (rank < 0) {
        return;
    }

    let local = i - params[ENV_WINDOW_BASE];
    let x = pos[3u * local];
    let y = pos[3u * local + 1u];
    let sx = x * bitcast<f32>(params[ENV_A_BITS]) + bitcast<f32>(params[ENV_C_BITS]);
    let right = i32(params[ENV_RIGHT]);
    let k = env_group(
        sx, i32(params[ENV_LEFT]), right, i32(params[ENV_BINS]), i32(params[ENV_SIGMA]));
    if (k < 0 || u32(k + rank) >= params[ENV_SLOTS]) {
        atomicOr(&slots[ENV_W_PAD], ENV_STATUS_SLOT_RANGE);
        return;
    }
    let base = u32(k + rank) * ENV_SLOT_WORDS;
    let key = env_y_key(y);
    atomicMin(&slots[base + ENV_W_FIRST], i);
    atomicMax(&slots[base + ENV_W_LAST], i);
    atomicMin(&slots[base + ENV_W_YMIN], key);
    atomicMax(&slots[base + ENV_W_YMAX], key);
    atomicMin(&slots[base + ENV_W_RUN_MIN], u32(rank));
    atomicMax(&slots[base + ENV_W_RUN_MAX], u32(rank));
    if (sx == f32(right)) {
        atomicOr(&slots[base + ENV_W_EDGE], 1u);
    }
}
