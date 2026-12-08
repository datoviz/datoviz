// Run lookup of the path envelope P1 and P2 passes. Requires params[] and runs[].
//
// One tile is the 128 consecutive samples of one workgroup. Two invocations bisect the span's
// runs for the tile's first and last samples; every sample then bisects only the runs between
// them, so the per-sample search stays short whatever the total run count.

shared int envTileRun[2];

// Largest run r in [lo, hi] whose start is at most i, or lo - 1 when there is none.
int envLastRunAtOrBefore(uint i, int lo, int hi)
{
    int found = lo - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) >> 1;
        if (runs[2 * mid] <= i)
        {
            found = mid;
            lo = mid + 1;
        }
        else
        {
            hi = mid - 1;
        }
    }
    return found;
}

// Resolve the tile bounds. Every invocation of the workgroup must call this exactly once.
void envTileBegin(uint tileFirst, uint tileLast)
{
    int rLo = int(params[ENV_R_LO]);
    int rHi = rLo + int(params[ENV_R_COUNT]) - 1;
    if (gl_LocalInvocationID.x == 0u)
        envTileRun[0] = envLastRunAtOrBefore(tileFirst, rLo, rHi);
    if (gl_LocalInvocationID.x == 1u)
        envTileRun[1] = envLastRunAtOrBefore(tileLast, rLo, rHi);
    barrier();
}

// Rank of the run holding sample i, or -1 when i is a gap row.
int envRunRank(uint i)
{
    int rLo = int(params[ENV_R_LO]);
    int r = envLastRunAtOrBefore(i, max(envTileRun[0], rLo), envTileRun[1]);
    if (r < rLo || i >= runs[2 * r + 1])
        return -1;
    return r - rLo;
}
