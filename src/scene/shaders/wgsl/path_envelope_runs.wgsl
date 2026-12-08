// Run lookup of the path envelope P1 and P2 passes. WGSL port of glsl/path_envelope_runs.glsl.
// Requires the module-scope `params` and `runs` storage arrays.

var<workgroup> env_tile_run: array<i32, 2>;

// Largest run r in [lo, hi] whose start is at most i, or lo - 1 when there is none.
fn env_last_run_at_or_before(i: u32, lo_in: i32, hi_in: i32) -> i32 {
    var lo = lo_in;
    var hi = hi_in;
    var found = lo_in - 1;
    loop {
        if (lo > hi) {
            break;
        }
        let mid = (lo + hi) >> 1u;
        if (runs[u32(2 * mid)] <= i) {
            found = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return found;
}

// Resolve the tile bounds. Every invocation of the workgroup must call this exactly once.
fn env_tile_begin(local: u32, tile_first: u32, tile_last: u32) {
    let r_lo = i32(params[ENV_R_LO]);
    let r_hi = r_lo + i32(params[ENV_R_COUNT]) - 1;
    if (local == 0u) {
        env_tile_run[0] = env_last_run_at_or_before(tile_first, r_lo, r_hi);
    }
    if (local == 1u) {
        env_tile_run[1] = env_last_run_at_or_before(tile_last, r_lo, r_hi);
    }
    workgroupBarrier();
}

// Rank of the run holding sample i, or -1 when i is a gap row.
fn env_run_rank(i: u32) -> i32 {
    let r_lo = i32(params[ENV_R_LO]);
    let r = env_last_run_at_or_before(i, max(env_tile_run[0], r_lo), env_tile_run[1]);
    if (r < r_lo || i >= runs[u32(2 * r + 1)]) {
        return -1;
    }
    return r - r_lo;
}
