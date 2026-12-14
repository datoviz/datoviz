#version 450

#include "common.glsl"
#include "stroke.glsl"
#define DVZ_PATH_GAP_VERTEX
#include "path_gap.glsl"
#define DVZ_PATH_JOIN_VERTEX
#include "path_join.glsl"

layout(set = 1, binding = 0) uniform SceneMaterial {
    vec4 params;
    vec4 model;
    vec4 baseColorFactor;
    vec4 standardParams;
    vec4 emissiveRim;
// DVZ_PATH_DASH begin
    vec4 limbParams;
// DVZ_PATH_DASH end
    vec4 depthCue;
    vec4 depthCueColor;
    vec4 depthCueExtra;
// DVZ_PATH_DASH begin
    vec4 pathDash[5];
// DVZ_PATH_DASH end
} material;

layout(location = 0) in vec3 inPositionPrev;
layout(location = 1) in vec3 inPositionStart;
layout(location = 2) in vec3 inPositionEnd;
layout(location = 3) in vec3 inPositionNext;
layout(location = 4) in vec4 inColor;
// Start, end, previous joint and previous far widths; the next widths follow at location 10.
layout(location = 5) in vec4 inWidths;
layout(location = 6) in uint inPathFlags;
layout(location = 7) in float inPathDistance;
layout(location = 8) in vec4 inEndpointStart;
layout(location = 9) in vec4 inEndpointEnd;
layout(location = 10) in vec2 inNextWidths;
// DVZ_PATH_DASH begin
// Screen arc at the segment start, reduced modulo the dash period (dash scan passes).
layout(location = 11) in float inPathArc;
// DVZ_PATH_DASH end

layout(location = 0) out vec4 fragColor;
layout(location = 1) noperspective out vec2 fragPixel;
layout(location = 2) flat out vec4 fragPoints01;
layout(location = 3) flat out vec4 fragPoints23;
layout(location = 4) flat out vec4 fragWidths;
layout(location = 5) flat out vec2 fragNextWidths;
layout(location = 6) flat out uint fragEnds;

layout(location = 8) noperspective out vec3 fragGapStart;
layout(location = 9) noperspective out vec3 fragGapEnd;
// Near ends of the previous and next frames.
layout(location = 10) flat out vec4 fragNears;
// DVZ_PATH_DASH begin
// Arc at the frame start q1, reduced modulo the dash period.
layout(location = 11) flat out float fragDashArc;
// DVZ_PATH_DASH end

const uint SIDE_NEGATIVE = 0x01u;
const uint ENDPOINT_END = 0x02u;
const uint HAS_PREV = 0x04u;
const uint HAS_NEXT = 0x08u;
const uint WRAP_START = 0x40u;
const uint WRAP_END = 0x80u;

void main()
{
    fragGapStart = vec3(0.0);
    fragGapEnd = vec3(0.0);
    bool sideNegative = (inPathFlags & SIDE_NEGATIVE) != 0u;
    bool endpointEnd = (inPathFlags & ENDPOINT_END) != 0u;
    bool hasPrev = (inPathFlags & HAS_PREV) != 0u;
    bool hasNext = (inPathFlags & HAS_NEXT) != 0u;
    float side = sideNegative ? -1.0 : 1.0;
    float startWidth = max(inWidths.x, 0.0);
    float endWidth = max(inWidths.y, 0.0);
    int joinType = int(round(material.params.z));
    float miterLimit = max(material.params.w, 1.0);
    int startCap = int(round(material.params.x));
    int endCap = int(round(material.params.y));

    precise vec4 p0Clip = transform(inPositionPrev);
    precise vec4 p1Clip = transform(inPositionStart);
    precise vec4 p2Clip = transform(inPositionEnd);
    precise vec4 p3Clip = transform(inPositionNext);

    if ((inPathFlags & DVZ_RECT_PAINT) != 0u) {
        // Bound only the raster proxy. Keep all four projected source corners for coverage.
        vec2 q0 = deviceClipToTopLeftPixel(p0Clip);
        vec2 q1 = deviceClipToTopLeftPixel(p1Clip);
        vec2 q2 = deviceClipToTopLeftPixel(p2Clip);
        vec2 q3 = deviceClipToTopLeftPixel(p3Clip);
        float pad = startWidth * 0.5 + 1.0;
        vec2 pixel = mix(min(q1, q2) - pad, max(q1, q2) + pad, bvec2(endpointEnd, sideNegative));
        pixel = clamp(pixel, vec2(-1), viewport.rect.zw + 1.0);
        gl_Position = topLeftPixelToDeviceClip(pixel, p1Clip);
        fragColor = inColor;
        fragPixel = pixel;
        fragPoints01 = vec4(q0, q1);
        fragPoints23 = vec4(q2, q3);
        fragNears = vec4(0);
        fragWidths = inWidths;
        fragNextWidths = inNextWidths;
        fragEnds = inPathFlags;
        return;
    }

    // Canonical frames: this segment, and each neighbour exactly as it frames itself.
    // Nothing is projected before it is clipped: deviceClipToTopLeftPixel() mirrors a
    // behind-camera vertex through the viewport centre rather than discarding it.
    vec4 startClip = p1Clip;
    vec4 endClip = p2Clip;
    if (!dvz_path_frame(
            startClip, endClip, viewport.rect.zw, startWidth, endWidth, material.params))
    {
        gl_Position = vec4(2.0, 2.0, 1.0, 1.0);
        fragColor = vec4(0.0);
        fragPixel = vec2(0.0);
        fragPoints01 = vec4(0.0);
        fragPoints23 = vec4(0.0);
        fragNears = vec4(0.0);
        fragWidths = vec4(0.0);
        fragNextWidths = vec2(0.0);
        fragEnds = 0u;
// DVZ_PATH_DASH begin
        fragDashArc = 0.0;
// DVZ_PATH_DASH end
        return;
    }
    // An end the frustum cut is neither a join nor a cap: it ends flat on the boundary. A
    // joint inside both frames is the same point for both of its segments.
    bool keptStart = startClip == p1Clip;
    bool keptEnd = endClip == p2Clip;
    bool capStart = !hasPrev && keptStart;
    bool capEnd = !hasNext && keptEnd;
    // Each neighbour frames itself with its own widths, and both segments of a joint derive
    // the same facts from the same values: whether each is drawn (then both bodies take part
    // in ownership) and whether each frame keeps the joint (then it draws its half of the
    // join). See dvz_path_neighbour().
    DvzPathNeighbour prev = dvz_path_neighbour(
        p0Clip, p1Clip, true, hasPrev, keptStart, viewport.rect.zw, max(inWidths.w, 0.0),
        max(inWidths.z, 0.0), startWidth, endWidth, material.params);
    DvzPathNeighbour next = dvz_path_neighbour(
        p2Clip, p3Clip, false, hasNext, keptEnd, viewport.rect.zw, max(inNextWidths.x, 0.0),
        max(inNextWidths.y, 0.0), startWidth, endWidth, material.params);
    bool joinPrev = prev.selfJoin;
    bool joinNext = next.selfJoin;

    vec2 q1 = deviceClipToTopLeftPixel(startClip);
    vec2 q2 = deviceClipToTopLeftPixel(endClip);
    vec2 q0 = prev.link || joinPrev ? deviceClipToTopLeftPixel(prev.farClip) : q1;
    vec2 q3 = next.link || joinNext ? deviceClipToTopLeftPixel(next.farClip) : q2;
    // A joint both frames keep is this segment's own endpoint.
    vec2 r1 = prev.otherJoin && joinPrev ? q1 : deviceClipToTopLeftPixel(prev.nearClip);
    vec2 r2 = next.otherJoin && joinNext ? q2 : deviceClipToTopLeftPixel(next.nearClip);

    float lengthPx = 0.0;
    vec2 v1 = dvz_path_direction(q2 - q1, lengthPx);
    vec2 n1 = vec2(-v1.y, v1.x);

    // The quad holds the body at its widest, the join halves and the caps: see path_join.glsl.
    float halfWidth = dvz_stroke_outer_half_width(max(startWidth, endWidth));
    vec2 pixel = q1;
    if (!endpointEnd)
    {
        // A cut end needs only the padding; a join end its reach plus the padding.
        float extension = capStart ? 0.0 : DVZ_PATH_QUAD_PAD_PX;
        float lateral = halfWidth;
        if (joinPrev)
        {
            DvzPathJoint j = dvz_path_joint(q0, q1, q2, joinType, miterLimit);
            extension += j.reachFactor * dvz_stroke_outer_half_width(startWidth);
        }
        else if (capStart)
        {
            extension = dvz_stroke_cap_extension(startCap, startWidth);
            lateral = max(lateral, dvz_stroke_cap_half_width(startCap, startWidth));
        }
        pixel = q1 - extension * v1 + side * lateral * n1;
    }
    else
    {
        float extension = capEnd ? 0.0 : DVZ_PATH_QUAD_PAD_PX;
        float lateral = halfWidth;
        if (joinNext)
        {
            DvzPathJoint j = dvz_path_joint(q1, q2, q3, joinType, miterLimit);
            extension += j.reachFactor * dvz_stroke_outer_half_width(endWidth);
        }
        else if (capEnd)
        {
            extension = dvz_stroke_cap_extension(endCap, endWidth);
            lateral = max(lateral, dvz_stroke_cap_half_width(endCap, endWidth));
        }
        pixel = q2 + extension * v1 + side * lateral * n1;
    }

    fragGapStart = dvz_path_endpoint_delta(pixel, inEndpointStart);
    fragGapEnd = dvz_path_endpoint_delta(pixel, inEndpointEnd);
    vec4 referenceClip = endpointEnd ? endClip : startClip;
    gl_Position = topLeftPixelToDeviceClip(pixel, referenceClip);

    uint ends = 0u;
    ends |= joinPrev ? DVZ_PATH_END_JOIN_PREV : 0u;
    ends |= joinNext ? DVZ_PATH_END_JOIN_NEXT : 0u;
    ends |= capStart ? DVZ_PATH_END_CAP_START : 0u;
    ends |= capEnd ? DVZ_PATH_END_CAP_END : 0u;
    ends |= prev.link ? DVZ_PATH_END_LINK_PREV : 0u;
    ends |= next.link ? DVZ_PATH_END_LINK_NEXT : 0u;
    ends |= prev.otherJoin ? DVZ_PATH_END_OTHER_JOIN_PREV : 0u;
    ends |= next.otherJoin ? DVZ_PATH_END_OTHER_JOIN_NEXT : 0u;
    ends |= (inPathFlags & WRAP_START) != 0u ? DVZ_PATH_END_WRAP_START : 0u;
    ends |= (inPathFlags & WRAP_END) != 0u ? DVZ_PATH_END_WRAP_END : 0u;

    fragColor = inColor;
    fragPixel = pixel;
    fragPoints01 = vec4(q0, q1);
    fragPoints23 = vec4(q2, q3);
    fragNears = vec4(prev.link ? r1 : q1, next.link ? r2 : q2);
    fragWidths = vec4(startWidth, endWidth, max(inWidths.z, 0.0), max(inWidths.w, 0.0));
    fragNextWidths = max(inNextWidths, vec2(0.0));
    fragEnds = ends;
// DVZ_PATH_DASH begin
    // The scan measured the unclipped projected segment: a frame cut at the start moves q1
    // along the segment, so the arc at q1 adds the cut length.
    float dashPeriod = material.pathDash[0].y;
    float dashArc = inPathArc + length(q1 - deviceClipToTopLeftPixel(p1Clip));
    if (dashPeriod > 0.0)
        dashArc -= dashPeriod * floor(dashArc / dashPeriod);
    fragDashArc = dashArc;
// DVZ_PATH_DASH end
}
