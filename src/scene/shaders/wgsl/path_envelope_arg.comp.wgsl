#include "path_envelope_common.wgsl"
#include "path_envelope_runs.wgsl"

// P2: record the smallest source index reaching each slot's y extrema. WGSL port of
// glsl/path_envelope_arg.comp: the containment search recovers P1's slot even when this
// pipeline rounds sx differently.

@group(0) @binding(0) var<storage, read> params: array<u32, 16>;
@group(0) @binding(1) var<storage, read> pos: array<f32>;
@group(0) @binding(2) var<storage, read> runs: array<u32>;
@group(0) @binding(3) var<storage, read_write> slots: array<atomic<u32>>;

fn env_slot_holds(t: i32, i: u32, rank: u32) -> bool {
    let base = u32(t) * ENV_SLOT_WORDS;
    return atomicLoad(&slots[base + ENV_W_FIRST]) <= i &&
        i <= atomicLoad(&slots[base + ENV_W_LAST]) &&
        atomicLoad(&slots[base + ENV_W_RUN_MIN]) == rank &&
        atomicLoad(&slots[base + ENV_W_RUN_MAX]) == rank;
}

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
    let k = env_group(
        sx, i32(params[ENV_LEFT]), i32(params[ENV_RIGHT]), i32(params[ENV_BINS]),
        i32(params[ENV_SIGMA]));
    let s2 = k + rank;
    let last = i32(params[ENV_SLOTS]) - 1;

    var found = -1;
    if (env_slot_holds(clamp(s2, 0, last), i, u32(rank))) {
        found = clamp(s2, 0, last);
    } else if (env_slot_holds(clamp(s2 - 1, 0, last), i, u32(rank))) {
        found = clamp(s2 - 1, 0, last);
    } else if (env_slot_holds(clamp(s2 + 1, 0, last), i, u32(rank))) {
        found = clamp(s2 + 1, 0, last);
    }
    if (found < 0) {
        atomicOr(&slots[ENV_W_PAD], ENV_STATUS_ARG_MISS);
        return;
    }

    let base = u32(found) * ENV_SLOT_WORDS;
    let key = env_y_key(y);
    if (key == atomicLoad(&slots[base + ENV_W_YMIN])) {
        atomicMin(&slots[base + ENV_W_ARGMIN], i);
    }
    if (key == atomicLoad(&slots[base + ENV_W_YMAX])) {
        atomicMin(&slots[base + ENV_W_ARGMAX], i);
    }
}
