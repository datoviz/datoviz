#include "path_envelope_common.wgsl"

// P0: reset every slot of one attachment. WGSL port of glsl/path_envelope_clear.comp.

@group(0) @binding(0) var<storage, read> params: array<u32, 16>;
@group(0) @binding(3) var<storage, read_write> slots: array<atomic<u32>>;

@compute @workgroup_size(128)
fn main(
    @builtin(workgroup_id) group: vec3u, @builtin(num_workgroups) groups: vec3u,
    @builtin(local_invocation_id) lid: vec3u) {
    let si = env_linear_group(group, groups) * ENV_WORKGROUP + lid.x;
    if (si >= params[ENV_SLOTS]) {
        return;
    }
    let base = si * ENV_SLOT_WORDS;
    atomicStore(&slots[base + ENV_W_FIRST], ENV_EMPTY);
    atomicStore(&slots[base + ENV_W_LAST], 0u);
    atomicStore(&slots[base + ENV_W_YMIN], ENV_EMPTY);
    atomicStore(&slots[base + ENV_W_YMAX], 0u);
    atomicStore(&slots[base + ENV_W_ARGMIN], ENV_EMPTY);
    atomicStore(&slots[base + ENV_W_ARGMAX], ENV_EMPTY);
    atomicStore(&slots[base + ENV_W_RUN_MIN], ENV_EMPTY);
    atomicStore(&slots[base + ENV_W_RUN_MAX], 0u);
    atomicStore(&slots[base + ENV_W_EDGE], 0u);
    atomicStore(&slots[base + ENV_W_PAD], 0u);
}
