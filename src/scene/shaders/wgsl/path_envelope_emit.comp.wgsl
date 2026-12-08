#include "path_envelope_common.wgsl"

// P3: emit at most four segments per slot into its four fixed instances. WGSL port of
// glsl/path_envelope_emit.comp; keep the representative and segment rules identical.

@group(0) @binding(0) var<storage, read> params: array<u32, 16>;
@group(0) @binding(2) var<storage, read> runs: array<u32>;
@group(0) @binding(3) var<storage, read_write> slots: array<atomic<u32>>;
@group(0) @binding(4) var<storage, read_write> inst: array<u32>;

fn env_write_instance(j: u32, a: u32, b: u32) {
    let base = 8u * j;
    inst[base + 0u] = 0u;
    inst[base + 1u] = 0u;
    inst[base + 2u] = 0u;
    inst[base + 3u] = a;
    inst[base + 4u] = 0u;
    inst[base + 5u] = 0u;
    inst[base + 6u] = 0u;
    inst[base + 7u] = b;
}

@compute @workgroup_size(128)
fn main(
    @builtin(workgroup_id) group: vec3u, @builtin(num_workgroups) groups: vec3u,
    @builtin(local_invocation_id) lid: vec3u) {
    let si = env_linear_group(group, groups) * ENV_WORKGROUP + lid.x;
    if (si >= params[ENV_SLOTS]) {
        return;
    }
    let base = si * ENV_SLOT_WORDS;
    let first = atomicLoad(&slots[base + ENV_W_FIRST]);
    var seg_a = array<u32, 4>(ENV_EMPTY, ENV_EMPTY, ENV_EMPTY, ENV_EMPTY);
    var seg_b = array<u32, 4>(ENV_EMPTY, ENV_EMPTY, ENV_EMPTY, ENV_EMPTY);
    var count = 0u;

    if (first != ENV_EMPTY) {
        let rank = atomicLoad(&slots[base + ENV_W_RUN_MIN]);
        if (rank != atomicLoad(&slots[base + ENV_W_RUN_MAX])) {
            atomicOr(&slots[ENV_W_PAD], ENV_STATUS_COLLISION);
        } else {
            let bins = i32(params[ENV_BINS]);
            let k = i32(si) - i32(rank);
            let r = params[ENV_R_LO] + rank;
            let rs = runs[2u * r];
            let re = runs[2u * r + 1u];
            let last = atomicLoad(&slots[base + ENV_W_LAST]);
            let amin = atomicLoad(&slots[base + ENV_W_ARGMIN]);
            let amax = atomicLoad(&slots[base + ENV_W_ARGMAX]);

            var reps = array<u32, 4>(first, ENV_EMPTY, ENV_EMPTY, ENV_EMPTY);
            var rep_count = 1u;
            if (k == 0) {
                reps[0] = last;
            } else if (k != bins + 1) {
                if (amin == ENV_EMPTY || amax == ENV_EMPTY) {
                    atomicOr(&slots[ENV_W_PAD], ENV_STATUS_ARG_MISS);
                }
                let cand = array<u32, 3>(amin, amax, last);
                for (var c = 0u; c < 3u; c++) {
                    let v = cand[c];
                    if (v == ENV_EMPTY) {
                        continue;
                    }
                    var seen = false;
                    for (var q = 0u; q < rep_count; q++) {
                        seen = seen || reps[q] == v;
                    }
                    if (seen) {
                        continue;
                    }
                    var at = rep_count;
                    loop {
                        if (at == 0u || reps[at - 1u] <= v) {
                            break;
                        }
                        reps[at] = reps[at - 1u];
                        at--;
                    }
                    reps[at] = v;
                    rep_count++;
                }
            }

            if (k != 0 && reps[0] == first && first > rs) {
                seg_a[count] = first - 1u;
                seg_b[count] = first;
                count++;
            }
            for (var q = 0u; q + 1u < rep_count; q++) {
                seg_a[count] = reps[q];
                seg_b[count] = reps[q + 1u];
                count++;
            }
            if (atomicLoad(&slots[base + ENV_W_EDGE]) != 0u && count < 4u) {
                let sigma = i32(params[ENV_SIGMA]);
                if (sigma > 0 && k == bins + 1 && first == rs) {
                    seg_a[count] = first;
                    seg_b[count] = first + 1u;
                    count++;
                }
                if (sigma < 0 && k == 0 && last == re - 1u) {
                    seg_a[count] = last - 1u;
                    seg_b[count] = last;
                    count++;
                }
            }

            let p_lo = params[ENV_P_LO];
            let p_hi = params[ENV_P_HI];
            for (var q = 0u; q < count; q++) {
                let ok = rs <= seg_a[q] && seg_a[q] < seg_b[q] && seg_b[q] < re &&
                    p_lo <= seg_a[q] && seg_b[q] <= p_hi;
                if (!ok) {
                    atomicOr(&slots[ENV_W_PAD], ENV_STATUS_SPAN_MISS);
                    seg_a[q] = ENV_EMPTY;
                    seg_b[q] = ENV_EMPTY;
                    continue;
                }
                if (seg_a[q] == rs) {
                    seg_a[q] = seg_a[q] | ENV_CAP_FLAG;
                }
                if (seg_b[q] == re - 1u) {
                    seg_b[q] = seg_b[q] | ENV_CAP_FLAG;
                }
            }
        }
    }

    for (var q = 0u; q < 4u; q++) {
        env_write_instance(4u * si + q, seg_a[q], seg_b[q]);
    }
}
