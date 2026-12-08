// Shared definitions of the path envelope compute passes. WGSL port of
// glsl/path_envelope_common.glsl; keep the parameter words, slot words and status bits equal.

const ENV_P_LO: u32 = 0u;
const ENV_P_HI: u32 = 1u;
const ENV_OWN_LO: u32 = 2u;
const ENV_OWN_HI: u32 = 3u;
const ENV_WINDOW_BASE: u32 = 4u;
const ENV_R_LO: u32 = 5u;
const ENV_R_COUNT: u32 = 6u;
const ENV_BINS: u32 = 7u;
const ENV_SLOTS: u32 = 8u;
const ENV_LEFT: u32 = 9u;
const ENV_RIGHT: u32 = 10u;
const ENV_SIGMA: u32 = 11u;
const ENV_A_BITS: u32 = 12u;
const ENV_C_BITS: u32 = 13u;
const ENV_DISPATCH_X: u32 = 14u;
const ENV_FLAGS: u32 = 15u;

const ENV_EMPTY: u32 = 0xFFFFFFFFu;
const ENV_CAP_FLAG: u32 = 0x80000000u;
const ENV_INDEX_MASK: u32 = 0x7FFFFFFFu;
const ENV_SLOT_WORDS: u32 = 10u;
const ENV_WORKGROUP: u32 = 128u;

const ENV_W_FIRST: u32 = 0u;
const ENV_W_LAST: u32 = 1u;
const ENV_W_YMIN: u32 = 2u;
const ENV_W_YMAX: u32 = 3u;
const ENV_W_ARGMIN: u32 = 4u;
const ENV_W_ARGMAX: u32 = 5u;
const ENV_W_RUN_MIN: u32 = 6u;
const ENV_W_RUN_MAX: u32 = 7u;
const ENV_W_EDGE: u32 = 8u;
const ENV_W_PAD: u32 = 9u;

const ENV_STATUS_COLLISION: u32 = 1u;
const ENV_STATUS_ARG_MISS: u32 = 2u;
const ENV_STATUS_SPAN_MISS: u32 = 4u;
const ENV_STATUS_SLOT_RANGE: u32 = 8u;

// Linear workgroup index over a 2D grid; the grid width comes from the dispatch itself.
fn env_linear_group(group: vec3u, groups: vec3u) -> u32 {
    return group.y * groups.x + group.x;
}

// Order-preserving u32 key of a finite float; -0 and +0 map to the same key.
fn env_y_key(y: f32) -> u32 {
    var bits = bitcast<u32>(y);
    if ((bits & 0x7FFFFFFFu) == 0u) {
        bits = 0u;
    }
    if ((bits & 0x80000000u) != 0u) {
        return ~bits;
    }
    return bits | 0x80000000u;
}

fn env_group(sx: f32, left: i32, right: i32, bins: i32, sigma: i32) -> i32 {
    if (sigma > 0) {
        if (sx < f32(left)) {
            return 0;
        }
        if (sx >= f32(right)) {
            return bins + 1;
        }
        return i32(floor(sx)) - left + 1;
    }
    if (sx >= f32(right)) {
        return 0;
    }
    if (sx < f32(left)) {
        return bins + 1;
    }
    return bins - (i32(floor(sx)) - left);
}
