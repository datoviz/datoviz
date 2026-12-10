// Per-view screen arc length of stroked path segments: shared by the three dash scan passes.
// WGSL port of glsl/path_dash_scan_common.glsl; keep the two identical.

const DASH_THREADS: u32 = 256u;
const DASH_ITEMS: u32 = 4u;
const DASH_TILE: u32 = 1024u;
const DASH_HAS_PREV: u32 = 0x04u;
const DASH_WRAP_START: u32 = 0x40u;

struct DashParams {
    model: mat4x4f,
    view: mat4x4f,
    proj: mat4x4f,
    // Physical viewport width and height, period, unused.
    viewport: vec4f,
    // Segment count, block count, unused, unused.
    counts: vec4u,
}

@group(0) @binding(0) var<storage, read> params: DashParams;

fn dash_add(a: f32, b: f32, period: f32) -> f32 {
    var r = a + b;
    if (r >= period) {
        r -= period;
    }
    if (r >= period || r < 0.0) {
        r = 0.0;
    }
    return r;
}

fn dash_linear_group(group: vec3u, groups: vec3u) -> u32 {
    return group.x + group.y * groups.x;
}
