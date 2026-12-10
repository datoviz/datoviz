// Per-view screen arc length of stroked path segments: shared by the three dash scan passes.
//
// Each stroke segment s owns vertices 4s..4s+3. Its projected length uses the same matrices,
// expression order and pixel mapping as transform() and deviceClipToTopLeftPixel() in the path
// vertex stage, on the unclipped endpoints, so the phase never depends on clipping or panning.
// Lengths and sums are reduced modulo the dash period P, which keeps fp32 precision bounded by
// the period on long paths; modular addition stays associative, so the segmented scan below is
// exact up to rounding at any chunk or workgroup boundary. A segment without HAS_PREV, or with
// WRAP_START (first segment of a closed ring), starts a run: its arc is 0.

#ifndef DVZ_PATH_DASH_SCAN_COMMON_GLSL
#define DVZ_PATH_DASH_SCAN_COMMON_GLSL

#define DASH_THREADS 256u
#define DASH_ITEMS 4u
#define DASH_TILE 1024u

const uint DASH_HAS_PREV = 0x04u;
const uint DASH_WRAP_START = 0x40u;

layout(std430, set = 0, binding = 0) readonly buffer DashParams
{
    mat4 model;
    mat4 view;
    mat4 proj;
    // Physical viewport width and height, period, unused.
    vec4 viewport;
    // Segment count, block count, unused, unused.
    uvec4 counts;
} params;

float dashAdd(float a, float b, float period)
{
    float r = a + b;
    if (r >= period)
        r -= period;
    if (r >= period || r < 0.0)
        r = 0.0;
    return r;
}

uint dashLinearGroup()
{
    return gl_WorkGroupID.x + gl_WorkGroupID.y * gl_NumWorkGroups.x;
}

#ifdef DASH_READ_GEOMETRY
layout(std430, set = 0, binding = 1) readonly buffer DashStart { float startPos[]; };
layout(std430, set = 0, binding = 2) readonly buffer DashEnd { float endPos[]; };
layout(std430, set = 0, binding = 3) readonly buffer DashFlags { uint flags[]; };

bool dashPixel(vec3 pos, out vec2 pixel)
{
    vec4 clip = params.proj * params.view * params.model * vec4(pos, 1.0);
    clip.y = -clip.y;
    pixel = vec2(0.0);
    if (!(clip.w > 1e-6))
        return false;
    vec2 ndc = clip.xy / max(abs(clip.w), 1e-6);
    pixel = (0.5 * ndc + 0.5) * params.viewport.xy;
    return true;
}

// Projected length of segment s, reduced modulo the period.
float dashSegmentLength(uint s)
{
    uint row = 4u * s;
    vec3 a = vec3(startPos[3u * row + 0u], startPos[3u * row + 1u], startPos[3u * row + 2u]);
    vec3 b = vec3(endPos[3u * row + 0u], endPos[3u * row + 1u], endPos[3u * row + 2u]);
    vec2 pa;
    vec2 pb;
    // An endpoint behind the camera contributes no arc length.
    if (!dashPixel(a, pa) || !dashPixel(b, pb))
        return 0.0;
    float len = length(pb - pa);
    float period = params.viewport.z;
    if (!(len < 3.0e38))
        return 0.0;
    float r = len - period * floor(len / period);
    if (r >= period || r < 0.0)
        r = 0.0;
    return r;
}

bool dashIsHead(uint s)
{
    uint f = flags[4u * s];
    return (f & DASH_HAS_PREV) == 0u || (f & DASH_WRAP_START) != 0u;
}
#endif

#endif
