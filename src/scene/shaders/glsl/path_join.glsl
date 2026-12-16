// Join geometry shared by the path color, pick and query stages. Requires stroke.glsl.
//
// Every segment has a canonical frame: its two endpoints, clipped by
// dvz_path_frame() against the near plane and a lateral margin. The margin is
// computed from that segment's own endpoint widths and the material, so the
// segment and both of its neighbours obtain the same frame, and a joint inside
// both frames is the same point for both of its segments. The margin covers the
// segment's whole footprint (body, caps, miter tips), so the frame never drops
// visible coverage; its 8192 px floor only keeps clipped coordinates bounded.
// Widths may differ across a joint (coincident rows keep their own styles), so
// the two frames of a joint may disagree on it. Two facts are then kept apart.
// Join pieces: a segment draws its half of the join only when its own frame
// keeps the joint; when only one frame keeps it, that segment draws its half
// alone, since a narrow neighbour's footprint says nothing about a wider
// incident join. Body ownership: whenever both segments are drawn, their
// canonical bodies (and the pieces they draw) take part in the joint ownership
// test, wherever the joint lies, so long bodies that overlap in the view
// still apply alpha once.
//
// The vertex stage passes the four frame points of a segment (previous far,
// start, end, next far), the near ends of both neighbour frames, and the six
// endpoint widths (start, end, previous joint, previous far, next joint, next
// far) as flat values, and the fragment stage derives everything from them at
// the exact pixel centre.
//
// Coverage is an edge distance: negative inside the stroke, alpha
// 1 - smoothstep(-DVZ_STROKE_AA_HALF, DVZ_STROKE_AA_HALF, distance), as dvz_stroke_alpha(). A segment is the
// union of its body (screen-space linear width between its endpoint widths)
// and one piece per end: an authored cap, nothing at a frustum cut, or its half
// of the join. The bisector splits the join shape into two halves, so every
// joint shape is drawn by exactly one segment.
//
// Edge distances use the ramp width dvz_stroke_ramp_width() of every width, and the
// coverage of the piece that draws a pixel is scaled by dvz_stroke_width_opacity() of
// its own width, as dvz_stroke_alpha() does: a sub-pixel stroke is the one-pixel stroke
// of the same joints, ownership included, at the opacity of its width. Caps are the
// authored caps dilated across the segment (dvz_stroke_ramp_dilation()), so they keep
// their authored reach along it. Ownership compares these edges and stays complementary;
// where sub-pixel widths differ across a joint, the owner draws at its own opacity.
// Widths of at least one pixel are unchanged.
//
// At a joint between two drawn segments, both evaluate the same ownership test
// with the same flat inputs: the segment with the smaller joint-local edge distance owns the
// pixel, ties go to the lower segment index (the incoming one, except across
// the closing joint of a ring). The owner covers the pixel at least as well as
// the other segment, whatever the widths and turn angle, so no coverage is
// lost, and the decision is exactly complementary, so ordinary joins and
// subdivisions apply authored alpha once. A segment keeps an owned-away pixel
// only when its other end piece covers it better than its own side of the
// joint and at least as well as the owner: that layers the overlap of a sharp
// turn beside a short segment, the bounded tradeoff of a local stroker, and
// never adds a fainter layer (whose depth could hide the owner in 3D).
//
// A turn whose bisector is below the float resolution of two unit vectors is a
// true reversal: there is no split, round joins keep both disks and miter or
// bevel joins end flat. Every resolvable turn evaluates the miter limit, so
// long finite miters below the limit are drawn; miters beyond it fall back to
// bevel joins.
//
// GLSL keeps the shared arithmetic precise. Both segments run the same
// functions on the same flat values at the same pixel centre, so their
// decisions are bitwise complementary.

const float DVZ_PATH_EDGE_NONE = 1e6;
// |dirIn + dirOut| below this is rounding noise of two float unit vectors (about 8 ulp of 1).
const float DVZ_PATH_SPLIT_EPS = 1e-6;
const float DVZ_PATH_FRAME_MARGIN_PX = 8192.0;
// Padding of the proxy quad at joined and cut ends: a pixel centre on the exact joint (for
// example at a collinear miter, whose reach is zero) must rasterize in both segments, since
// either may own it. Coverage is analytic, so the padding adds fragments, not ink.
const float DVZ_PATH_QUAD_PAD_PX = 1.0;

const uint DVZ_PATH_END_JOIN_PREV = 0x01u;
const uint DVZ_PATH_END_JOIN_NEXT = 0x02u;
const uint DVZ_PATH_END_CAP_START = 0x04u;
const uint DVZ_PATH_END_CAP_END = 0x08u;
const uint DVZ_PATH_END_WRAP_START = 0x10u;
const uint DVZ_PATH_END_WRAP_END = 0x20u;
// The neighbour across the end is drawn: its canonical body takes part in ownership.
const uint DVZ_PATH_END_LINK_PREV = 0x40u;
const uint DVZ_PATH_END_LINK_NEXT = 0x80u;
// The neighbour's frame keeps the joint: it draws its half of the join.
const uint DVZ_PATH_END_OTHER_JOIN_PREV = 0x100u;
const uint DVZ_PATH_END_OTHER_JOIN_NEXT = 0x200u;

const int DVZ_PATH_SHAPE_NONE = 0;
const int DVZ_PATH_SHAPE_DISK = 1;
const int DVZ_PATH_SHAPE_POLYGON = 2;


struct DvzPathJoint
{
    bool split;        // the bisector exists: the turn is resolvable
    vec2 joint;        // joint pixel
    vec2 dirIn;        // incoming direction, towards the joint
    vec2 dirOut;       // outgoing direction, away from the joint
    vec2 normal;       // bisector normal, pointing into the outgoing segment
    int shape;         // join piece shape
    vec2 clipNormal;   // outer bisector direction of a miter or bevel
    float clipFactor;  // clip coordinate offset at the joint, in units of half the width
    float reachFactor; // reach beyond the joint, in units of the outer half width
};


vec2 dvz_path_direction(vec2 delta, out float lengthPx)
{
    precise float n = length(delta);
    lengthPx = n;
    if (n <= 1e-6)
        return vec2(1.0, 0.0);
    precise vec2 unit = delta / n;
    return unit;
}


/* Joint between the segment from farIn to joint and the segment from joint to
 * farOut. Both segments and the vertex stage call this with the same points.
 */
DvzPathJoint dvz_path_joint(vec2 farIn, vec2 joint, vec2 farOut, int joinType, float miterLimit)
{
    DvzPathJoint j;
    float lengthIn = 0.0;
    float lengthOut = 0.0;
    j.joint = joint;
    j.dirIn = dvz_path_direction(joint - farIn, lengthIn);
    j.dirOut = dvz_path_direction(farOut - joint, lengthOut);
    precise vec2 bisector = j.dirIn + j.dirOut;
    precise float bisectorLength = length(bisector);
    j.split = bisectorLength > DVZ_PATH_SPLIT_EPS && lengthIn > 1e-6 && lengthOut > 1e-6;
    j.normal = vec2(0.0);
    j.clipNormal = vec2(0.0);
    j.clipFactor = 0.0;
    j.reachFactor = 0.0;
    j.shape = joinType == 1 ? DVZ_PATH_SHAPE_DISK : DVZ_PATH_SHAPE_NONE;
    if (joinType == 1)
        j.reachFactor = 1.0;
    if (!j.split)
        return j;
    precise vec2 normal = bisector / bisectorLength;
    j.normal = normal;
    if (joinType == 1)
        return j;

    // Turn angle a: cos(a / 2) = |dirIn + dirOut| / 2, sin(a / 2) = |dirIn - dirOut| / 2.
    precise vec2 outer = j.dirIn - j.dirOut;
    precise float outerLength = length(outer);
    precise float cosHalf = 0.5 * bisectorLength;
    j.shape = DVZ_PATH_SHAPE_POLYGON;
    if (outerLength > 1e-6)
    {
        precise vec2 clipNormal = outer / outerLength;
        j.clipNormal = clipNormal;
    }
    // SVG miter ratio: 1 / cos(a / 2) <= miterLimit.
    if (joinType == 0 && cosHalf * miterLimit >= 1.0)
    {
        // The miter tip reaches halfWidth * tan(a / 2) beyond the joint. The clip at the limit
        // length only bounds the antialiasing fringe beyond the tip.
        j.clipFactor = 1.0 - miterLimit;
        j.reachFactor = outerLength / bisectorLength;
        return j;
    }
    // Bevel: the clip coordinate equals the half width on the bevel edge.
    j.clipFactor = 1.0 - cosHalf;
    j.reachFactor = 0.5 * outerLength;
    return j;
}


/* Largest distance from the centreline at which a segment with endpoint widths
 * startWidth and endWidth can draw: its body, either authored cap, or a miter
 * tip up to the miter limit, plus antialiasing and the quad padding. params is
 * the material (start cap, end cap, join, miter limit).
 */
float dvz_path_footprint(float startWidth, float endWidth, vec4 params)
{
    float width = max(max(startWidth, endWidth), 0.0);
    float reach = dvz_stroke_outer_half_width(width);
    if (int(round(params.z)) == 0)
        reach = max(reach, dvz_stroke_miter_length_limit(width, max(params.w, 1.0)));
    reach = max(reach, dvz_stroke_cap_clip_radius(int(round(params.x)), width));
    reach = max(reach, dvz_stroke_cap_clip_radius(int(round(params.y)), width));
    return reach + DVZ_PATH_QUAD_PAD_PX;
}


/* Canonical frame of the segment from startClip to endClip, with widths
 * startWidth and endWidth: clipped against the near plane and a margin that
 * holds the segment's footprint. The segment itself and both neighbours call
 * this with the same clip positions and widths in the same order.
 */
bool dvz_path_frame(
    inout vec4 startClip, inout vec4 endClip, vec2 viewportSize, float startWidth,
    float endWidth, vec4 params)
{
    float margin = max(DVZ_PATH_FRAME_MARGIN_PX, 4.0 * max(viewportSize.x, viewportSize.y));
    margin = max(margin, dvz_path_footprint(startWidth, endWidth, params));
    return dvz_stroke_clip_to_view(startClip, endClip, margin, viewportSize);
}


/* Neighbour across one end of a segment, from dvz_path_neighbour(). */
struct DvzPathNeighbour
{
    bool link;      // drawn: its canonical body takes part in ownership
    bool otherJoin; // its canonical frame keeps the joint: it draws its half of the join
    bool selfJoin;  // this segment draws its half of the join
    vec4 farClip;   // far end of its frame (reframed with this segment's margin when unlinked)
    vec4 nearClip;  // near end of its canonical frame: the joint when otherJoin
};


/* Neighbour across one end of this segment. startClip and endClip are the
 * neighbour's endpoints in its own order, the joint at its end when
 * jointAtEnd, startWidth and endWidth its widths; selfStartWidth and
 * selfEndWidth are this segment's widths and selfKeeps whether this segment's
 * own frame keeps the joint.
 *
 * The neighbour is framed with its own widths, exactly as it frames itself, so
 * both segments of a joint agree on whether each is drawn and whether each
 * frame keeps the joint. A frame that moves the joint puts the joint beyond
 * that segment's footprint: its half of the join is invisible and its end is a
 * frustum cut, but its body stays drawn and linked. When the neighbour is not
 * drawn at all and this frame keeps the joint, the neighbour is reframed with
 * this segment's margin, which keeps the joint, for the join direction only.
 */
DvzPathNeighbour dvz_path_neighbour(
    vec4 startClip, vec4 endClip, bool jointAtEnd, bool exists, bool selfKeeps,
    vec2 viewportSize, float startWidth, float endWidth, float selfStartWidth,
    float selfEndWidth, vec4 params)
{
    DvzPathNeighbour n;
    vec4 start = startClip;
    vec4 end = endClip;
    n.link =
        exists && dvz_path_frame(start, end, viewportSize, startWidth, endWidth, params);
    n.otherJoin = n.link && (jointAtEnd ? end == endClip : start == startClip);
    n.selfJoin = exists && selfKeeps;
    if (!n.link && n.selfJoin)
    {
        start = startClip;
        end = endClip;
        n.selfJoin =
            dvz_path_frame(start, end, viewportSize, selfStartWidth, selfEndWidth, params);
    }
    n.farClip = jointAtEnd ? start : end;
    n.nearClip = jointAtEnd ? end : start;
    return n;
}


// Single-paint rectangles preserve four distinct segment IDs. Their coverage is the
// exact intersection of a unit pixel with the outer box minus the open inner box.
// Private query MVP convention; it never changes the color rendering path.
const uint DVZ_PATH_QUERY_PIXEL_FRAME = 0x02u;
const uint DVZ_RECT_PAINT = 0x400u;
const uint DVZ_RECT_HORIZONTAL = 0x800u;

#ifndef DVZ_PATH_JOIN_VERTEX
float dvz_rect_area(vec2 p, vec2 lo, vec2 hi)
{
    vec2 span = max(min(p + 0.5, hi) - max(p - 0.5, lo), vec2(0));
    return span.x * span.y;
}

float dvz_rect_coverage(vec2 p, vec4 a, vec4 b, float width, uint flags)
{
    // The nearest side owns the whole pixel, with ties going to the first authored edge.
    // The four projections are shared even when a pair collapses to one pixel coordinate.
    vec4 delta = (flags & DVZ_RECT_HORIZONTAL) != 0u
        ? abs(p.yxyx - vec4(a.w, b.x, b.w, a.x))
        : abs(p.xyxy - vec4(a.z, b.y, b.z, a.y));
    uint index = (flags >> 12u) & 3u;
    for (uint i = 1u; i < 4u; i++) {
        if (delta[i] < delta.x || (delta[i] == delta.x && ((index + i) & 3u) < index))
            return 0.0;
    }
    vec2 lo = min(a.zw, b.zw);
    vec2 hi = max(a.zw, b.zw);
    float r = width * 0.5;
    return clamp(dvz_rect_area(p, lo - r, hi + r) - dvz_rect_area(p, lo + r, hi - r), 0.0, 1.0);
}

/* Edge distance of the body of the segment from a to b, with widths wa and wb
 * at its endpoints. Always called with the segment's own endpoint order, so the
 * segment and both neighbours obtain bitwise identical values.
 */
float dvz_path_body_edge(vec2 a, vec2 b, float wa, float wb, vec2 p)
{
    float lengthPx = 0.0;
    vec2 dir = dvz_path_direction(b - a, lengthPx);
    precise vec2 q = p - a;
    precise float along = dot(q, dir);
    if (along < 0.0 || along > lengthPx)
        return DVZ_PATH_EDGE_NONE;
    precise float across = dot(q, vec2(-dir.y, dir.x));
    precise float t = lengthPx > 1e-6 ? along / lengthPx : 0.0;
    precise float width = mix(wa, wb, t);
    precise float edge = abs(across) - 0.5 * dvz_stroke_ramp_width(width);
    return edge;
}


/* Width of the segment from a to b, with widths wa and wb at its endpoints, at the projection of
 * p on the segment, clamped to the segment.
 */
float dvz_path_body_width(vec2 a, vec2 b, float wa, float wb, vec2 p)
{
    float lengthPx = 0.0;
    vec2 dir = dvz_path_direction(b - a, lengthPx);
    float t = lengthPx > 1e-6 ? clamp(dot(p - a, dir) / lengthPx, 0.0, 1.0) : 0.0;
    return mix(wa, wb, t);
}


/* Whether two linked frames, the incoming from inStart to inEnd and the
 * outgoing from outStart to outEnd, form a resolvable turn, as
 * dvz_path_joint() decides it at a joint. Used when neither frame keeps the
 * joint; both segments call it with the same points.
 */
bool dvz_path_frames_split(vec2 inStart, vec2 inEnd, vec2 outStart, vec2 outEnd)
{
    float inLength = 0.0;
    float outLength = 0.0;
    vec2 dirIn = dvz_path_direction(inEnd - inStart, inLength);
    vec2 dirOut = dvz_path_direction(outEnd - outStart, outLength);
    return length(dirIn + dirOut) > DVZ_PATH_SPLIT_EPS && inLength > 1e-6 && outLength > 1e-6;
}


float dvz_path_joint_side(DvzPathJoint j, vec2 p)
{
    precise float side = dot(p - j.joint, j.normal);
    return side;
}


/* Edge distance of the join piece of one segment at a joint, for the side of
 * the bisector that segment owns (all of it without a split). incoming selects
 * the incoming segment; width is that segment's width at the joint.
 */
float dvz_path_join_piece_edge(DvzPathJoint j, bool incoming, float width, vec2 p, float side)
{
    if (j.split && (incoming ? side >= 0.0 : side < 0.0))
        return DVZ_PATH_EDGE_NONE;
    precise float halfWidth = 0.5 * dvz_stroke_ramp_width(width);
    precise vec2 q = p - j.joint;
    if (j.shape == DVZ_PATH_SHAPE_DISK)
    {
        precise float disk = length(q) - halfWidth;
        return disk;
    }
    if (j.shape == DVZ_PATH_SHAPE_NONE)
        return DVZ_PATH_EDGE_NONE;
    vec2 dir = incoming ? j.dirIn : j.dirOut;
    // Beyond the joint along this segment; the body covers the rest.
    precise float beyond = incoming ? dot(q, dir) : -dot(q, dir);
    if (beyond <= 0.0)
        return DVZ_PATH_EDGE_NONE;
    precise float across = dot(q, vec2(-dir.y, dir.x));
    precise float clip = dot(q, j.clipNormal) + halfWidth * j.clipFactor;
    precise float edge = max(abs(across), clip) - halfWidth;
    return edge;
}


/* Edge distance of an authored cap past an open endpoint, beyond >= 0. */
float dvz_path_cap_edge(int capType, float beyond, float across, float width)
{
    if (capType == DVZ_STROKE_CAP_TRIANGLE_OUT)
    {
        float lengthPx = dvz_stroke_triangle_head_length(width);
        float headHalfWidth = dvz_stroke_triangle_head_half_width(width);
        float scale = min(lengthPx, headHalfWidth);
        float x = max(beyond, 0.0);
        float edge =
            (x / max(lengthPx, 1e-6) + abs(across) / max(headHalfWidth, 1e-6) - 1.0) * scale;
        return max(edge, x - lengthPx);
    }
    float lateral = max(abs(across) - dvz_stroke_ramp_dilation(width), 0.0);
    return dvz_stroke_cap_distance(capType, beyond, lateral, width) - 0.5 * max(width, 0.0);
}


/* Opacity of an end piece: the width opacity, except for triangle-out heads, which are sized
 * from the outer half width and never sub-pixel.
 */
float dvz_path_piece_opacity(bool triangleHead, float width)
{
    return triangleHead ? 1.0 : dvz_stroke_width_opacity(width);
}


/* Edge distance of one path fragment before endpoint gaps. pixel is the
 * interpolated viewport pixel, points01 and points23 the frame points (previous
 * far, start, end, next far), nears the near ends of the previous and next
 * frames, widths (start, end, previous joint, previous far), nextWidths (next
 * joint, next far), ends the DVZ_PATH_END_* flags and params the material
 * (start cap, end cap, join, miter limit). ownedAway is set when a
 * neighbouring segment owns the fragment; opacity is the width opacity of the
 * piece of this segment that gives the edge distance.
 */
float dvz_path_coverage_edge(
    vec2 pixel, vec4 points01, vec4 points23, vec4 nears, vec4 widths, vec2 nextWidths,
    uint ends, vec4 params, out bool ownedAway, out float opacity)
{
    ownedAway = false;
    opacity = 0.0;
    // Both segments must evaluate the same position. Sample shading supplies the exact
    // raster sample in gl_FragCoord, which must retain its subpixel offset.
    vec2 p = DVZ_STROKE_FILTER_WIDTH < 1.0 ? pixel : floor(pixel) + 0.5;
    vec2 q0 = points01.xy;
    vec2 q1 = points01.zw;
    vec2 q2 = points23.xy;
    vec2 q3 = points23.zw;
    // Near ends of the neighbour frames: the joint when that frame keeps it.
    vec2 r1 = nears.xy;
    vec2 r2 = nears.zw;
    int joinType = int(round(params.z));
    float miterLimit = max(params.w, 1.0);

    float body = dvz_path_body_edge(q1, q2, widths.x, widths.y, p);
    float lengthPx = 0.0;
    vec2 dir = dvz_path_direction(q2 - q1, lengthPx);
    vec2 across = vec2(-dir.y, dir.x);

    // Start end: previous joint, authored cap or frustum cut. The join pieces exist only on
    // the frames that keep the joint; ownership runs whenever the previous segment is drawn.
    float startPiece = DVZ_PATH_EDGE_NONE;
    bool startHead = false;
    bool startOwned = false;
    float startSelf = DVZ_PATH_EDGE_NONE;
    float previous = DVZ_PATH_EDGE_NONE;
    bool contestPrev = false;
    bool selfJoinPrev = (ends & DVZ_PATH_END_JOIN_PREV) != 0u;
    bool otherJoinPrev = (ends & DVZ_PATH_END_OTHER_JOIN_PREV) != 0u;
    bool linkPrev = (ends & DVZ_PATH_END_LINK_PREV) != 0u;
    if (selfJoinPrev || otherJoinPrev)
    {
        DvzPathJoint j =
            dvz_path_joint(q0, selfJoinPrev ? q1 : r1, q2, joinType, miterLimit);
        float side = dvz_path_joint_side(j, p);
        if (selfJoinPrev)
            startPiece = dvz_path_join_piece_edge(j, false, widths.x, p, side);
        if (linkPrev && j.split)
        {
            float otherPiece = otherJoinPrev
                                   ? dvz_path_join_piece_edge(j, true, widths.z, p, side)
                                   : DVZ_PATH_EDGE_NONE;
            previous = min(dvz_path_body_edge(q0, r1, widths.w, widths.z, p), otherPiece);
            contestPrev = true;
        }
    }
    else if (linkPrev && dvz_path_frames_split(q0, r1, q1, q2))
    {
        previous = dvz_path_body_edge(q0, r1, widths.w, widths.z, p);
        contestPrev = true;
    }
    else if ((ends & DVZ_PATH_END_CAP_START) != 0u)
    {
        vec2 q = p - q1;
        float beyond = -dot(q, dir);
        if (beyond > 0.0)
            startPiece = dvz_path_cap_edge(int(round(params.x)), beyond, dot(q, across), widths.x);
        startHead = int(round(params.x)) == DVZ_STROKE_CAP_TRIANGLE_OUT;
    }
    if (contestPrev)
    {
        startSelf = min(body, startPiece);
        bool tieToSelf = (ends & DVZ_PATH_END_WRAP_START) != 0u;
        startOwned = previous < startSelf || (previous == startSelf && !tieToSelf);
    }

    // End end: next joint, authored cap or frustum cut.
    float endPiece = DVZ_PATH_EDGE_NONE;
    bool endHead = false;
    bool endOwned = false;
    float endSelf = DVZ_PATH_EDGE_NONE;
    float next = DVZ_PATH_EDGE_NONE;
    bool contestNext = false;
    bool selfJoinNext = (ends & DVZ_PATH_END_JOIN_NEXT) != 0u;
    bool otherJoinNext = (ends & DVZ_PATH_END_OTHER_JOIN_NEXT) != 0u;
    bool linkNext = (ends & DVZ_PATH_END_LINK_NEXT) != 0u;
    if (selfJoinNext || otherJoinNext)
    {
        DvzPathJoint j =
            dvz_path_joint(q1, selfJoinNext ? q2 : r2, q3, joinType, miterLimit);
        float side = dvz_path_joint_side(j, p);
        if (selfJoinNext)
            endPiece = dvz_path_join_piece_edge(j, true, widths.y, p, side);
        if (linkNext && j.split)
        {
            float otherPiece = otherJoinNext
                                   ? dvz_path_join_piece_edge(j, false, nextWidths.x, p, side)
                                   : DVZ_PATH_EDGE_NONE;
            next = min(dvz_path_body_edge(r2, q3, nextWidths.x, nextWidths.y, p), otherPiece);
            contestNext = true;
        }
    }
    else if (linkNext && dvz_path_frames_split(q1, q2, r2, q3))
    {
        next = dvz_path_body_edge(r2, q3, nextWidths.x, nextWidths.y, p);
        contestNext = true;
    }
    else if ((ends & DVZ_PATH_END_CAP_END) != 0u)
    {
        vec2 q = p - q2;
        float beyond = dot(q, dir);
        if (beyond > 0.0)
            endPiece = dvz_path_cap_edge(int(round(params.y)), beyond, dot(q, across), widths.y);
        endHead = int(round(params.y)) == DVZ_STROKE_CAP_TRIANGLE_OUT;
    }
    if (contestNext)
    {
        endSelf = min(body, endPiece);
        bool tieToNext = (ends & DVZ_PATH_END_WRAP_END) != 0u;
        endOwned = next < endSelf || (next == endSelf && tieToNext);
    }

    // Hand the pixel over unless the other end piece of a short segment covers it better than
    // this side of the joint and at least as well as the owner; then both keep it. The owner
    // then covers at least as well as everything this segment discards, so no coverage is lost.
    if ((startOwned && !(endPiece < startSelf && endPiece <= previous)) ||
        (endOwned && !(startPiece < endSelf && startPiece <= next)))
    {
        ownedAway = true;
        return DVZ_PATH_EDGE_NONE;
    }
    float edge = min(body, min(startPiece, endPiece));
    if (edge == body)
        opacity = dvz_stroke_width_opacity(dvz_path_body_width(q1, q2, widths.x, widths.y, p));
    else if (edge == startPiece)
        opacity = dvz_path_piece_opacity(startHead, widths.x);
    else
        opacity = dvz_path_piece_opacity(endHead, widths.y);
    return edge;
}


/* Stroke coverage of one path fragment before endpoint gaps: see dvz_path_coverage_edge(). A
 * negative result means a neighbouring segment owns the fragment.
 */
float dvz_path_coverage(
    vec2 pixel, vec4 points01, vec4 points23, vec4 nears, vec4 widths, vec2 nextWidths,
    uint ends, vec4 params)
{
    if ((ends & DVZ_RECT_PAINT) != 0u)
        return dvz_rect_coverage(pixel, points01, points23, widths.x, ends);
    bool ownedAway = false;
    float opacity = 0.0;
    float edge = dvz_path_coverage_edge(
        pixel, points01, points23, nears, widths, nextWidths, ends, params, ownedAway, opacity);
    if (ownedAway)
        return -1.0;
    return opacity * (1.0 - smoothstep(-DVZ_STROKE_AA_HALF, DVZ_STROKE_AA_HALF, edge));
}
#endif
