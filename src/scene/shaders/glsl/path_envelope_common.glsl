// Shared definitions of the path envelope compute passes (see spec/scene/visuals/PATH.md).
//
// Binding model, one bind group per pass:
//   binding 0: one 64-byte parameter record (16 u32 words), at a 256-byte aligned offset
//   binding 1: packed float positions of one window, read as pos[3 * (i - window_base) + c]
//   binding 2: the complete run table, (start, end) u32 pairs
//   binding 3: the slots, 10 u32 words each, reduced with 32-bit atomics
//   binding 4: the instances, 8 u32 words each: p0 at word 0, a at 3, p1 at 4, b at 7
//
// The status word is the pad word of slot 0. P0 clears it, later passes only set bits.

#define ENV_P_LO 0
#define ENV_P_HI 1
#define ENV_OWN_LO 2
#define ENV_OWN_HI 3
#define ENV_WINDOW_BASE 4
#define ENV_R_LO 5
#define ENV_R_COUNT 6
#define ENV_BINS 7
#define ENV_SLOTS 8
#define ENV_LEFT 9
#define ENV_RIGHT 10
#define ENV_SIGMA 11
#define ENV_A_BITS 12
#define ENV_C_BITS 13
#define ENV_DISPATCH_X 14 // informative: the first grid width planned for the record
#define ENV_FLAGS 15

#define ENV_EMPTY 0xFFFFFFFFu
#define ENV_CAP_FLAG 0x80000000u
#define ENV_INDEX_MASK 0x7FFFFFFFu
#define ENV_SLOT_WORDS 10u
#define ENV_WORKGROUP 128u

#define ENV_W_FIRST 0u
#define ENV_W_LAST 1u
#define ENV_W_YMIN 2u
#define ENV_W_YMAX 3u
#define ENV_W_ARGMIN 4u
#define ENV_W_ARGMAX 5u
#define ENV_W_RUN_MIN 6u
#define ENV_W_RUN_MAX 7u
#define ENV_W_EDGE 8u
#define ENV_W_PAD 9u

// Sticky status bits in slot 0's pad word.
#define ENV_STATUS_COLLISION 1u
#define ENV_STATUS_ARG_MISS 2u
#define ENV_STATUS_SPAN_MISS 4u
#define ENV_STATUS_SLOT_RANGE 8u

// Linear workgroup index over a 2D grid of 128-wide workgroups. The grid width comes from the
// dispatch itself, so passes with different grids can share one parameter record.
uint envLinearGroup()
{
    return gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x;
}

// Order-preserving u32 key of a finite float; -0 and +0 map to the same key.
uint envYKey(float y)
{
    uint bits = floatBitsToUint(y);
    if ((bits & 0x7FFFFFFFu) == 0u)
        bits = 0u;
    return (bits & 0x80000000u) != 0u ? ~bits : (bits | 0x80000000u);
}

// Group of one screen x: 0 is the source-first virtual group, 1..bins the mirrored interior
// columns and bins + 1 the source-last virtual group.
int envGroup(float sx, int left, int right, int bins, int sigma)
{
    if (sigma > 0)
    {
        if (sx < float(left))
            return 0;
        if (sx >= float(right))
            return bins + 1;
        return int(floor(sx)) - left + 1;
    }
    if (sx >= float(right))
        return 0;
    if (sx < float(left))
        return bins + 1;
    return bins - (int(floor(sx)) - left);
}
