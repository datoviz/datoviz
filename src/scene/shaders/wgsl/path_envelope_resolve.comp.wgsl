#include "path_envelope_common.wgsl"

// P4: copy the positions of active instance endpoints owned by one window. WGSL port of
// glsl/path_envelope_resolve.comp.

@group(0) @binding(0) var<storage, read> params: array<u32, 16>;
@group(0) @binding(1) var<storage, read> pos: array<f32>;
@group(0) @binding(4) var<storage, read_write> inst: array<u32>;

fn env_resolve_end(word: u32, end: u32) {
    if (end == ENV_EMPTY) {
        return;
    }
    let i = end & ENV_INDEX_MASK;
    if (i < params[ENV_OWN_LO] || i >= params[ENV_OWN_HI]) {
        return;
    }
    let local = i - params[ENV_WINDOW_BASE];
    inst[word + 0u] = bitcast<u32>(pos[3u * local]);
    inst[word + 1u] = bitcast<u32>(pos[3u * local + 1u]);
    inst[word + 2u] = bitcast<u32>(pos[3u * local + 2u]);
}

@compute @workgroup_size(128)
fn main(
    @builtin(workgroup_id) group: vec3u, @builtin(num_workgroups) groups: vec3u,
    @builtin(local_invocation_id) lid: vec3u) {
    let j = env_linear_group(group, groups) * ENV_WORKGROUP + lid.x;
    if (j >= 4u * params[ENV_SLOTS]) {
        return;
    }
    let base = 8u * j;
    let a = inst[base + 3u];
    if (a == ENV_EMPTY) {
        return;
    }
    env_resolve_end(base, a);
    env_resolve_end(base + 4u, inst[base + 7u]);
}
