// Join geometry shared by the path color and query stages. WGSL port of glsl/path_join.glsl;
// see that file for the segment model, the ownership rule at a joint and its coverage argument.
// Vertex and fragment helpers both live here because WGSL has no preprocessor conditionals.
// Requires stroke.wgsl and declares no bindings.
//
// WGSL has no precise qualifier. Both segments of a joint still run the same functions on the
// same flat values at the same pixel centre; the GLSL stages additionally forbid the compiler
// from contracting that arithmetic differently at the two call sites.

const DVZ_PATH_EDGE_NONE: f32 = 1e6;
// |dir_in + dir_out| below this is rounding noise of two f32 unit vectors (about 8 ulp of 1).
const DVZ_PATH_SPLIT_EPS: f32 = 1e-6;
const DVZ_PATH_FRAME_MARGIN_PX: f32 = 8192.0;
// Proxy quad padding at joined and cut ends; see glsl/path_join.glsl.
const DVZ_PATH_QUAD_PAD_PX: f32 = 1.0;

const DVZ_PATH_END_JOIN_PREV: u32 = 0x01u;
const DVZ_PATH_END_JOIN_NEXT: u32 = 0x02u;
const DVZ_PATH_END_CAP_START: u32 = 0x04u;
const DVZ_PATH_END_CAP_END: u32 = 0x08u;
const DVZ_PATH_END_WRAP_START: u32 = 0x10u;
const DVZ_PATH_END_WRAP_END: u32 = 0x20u;
// The neighbour across the end is drawn: its canonical body takes part in ownership.
const DVZ_PATH_END_LINK_PREV: u32 = 0x40u;
const DVZ_PATH_END_LINK_NEXT: u32 = 0x80u;
// The neighbour's frame keeps the joint: it draws its half of the join.
const DVZ_PATH_END_OTHER_JOIN_PREV: u32 = 0x100u;
const DVZ_PATH_END_OTHER_JOIN_NEXT: u32 = 0x200u;

const DVZ_PATH_SHAPE_NONE: i32 = 0;
const DVZ_PATH_SHAPE_DISK: i32 = 1;
const DVZ_PATH_SHAPE_POLYGON: i32 = 2;

struct DvzPathJoint {
    split: bool,
    joint: vec2f,
    dir_in: vec2f,
    dir_out: vec2f,
    normal: vec2f,
    shape: i32,
    clip_normal: vec2f,
    clip_factor: f32,
    reach_factor: f32,
}

// Unit direction in xy and length in z; (1, 0) for a degenerate delta.
fn dvz_path_direction(delta: vec2f) -> vec3f {
    let n = length(delta);
    if (n <= 1e-6) {
        return vec3f(1.0, 0.0, n);
    }
    return vec3f(delta / n, n);
}

// Joint between the segment from far_in to joint and the segment from joint to far_out. Both
// segments and the vertex stage call this with the same points.
fn dvz_path_joint(
    far_in: vec2f, joint: vec2f, far_out: vec2f, join_type: i32, miter_limit: f32) -> DvzPathJoint {
    var j: DvzPathJoint;
    let incoming = dvz_path_direction(joint - far_in);
    let outgoing = dvz_path_direction(far_out - joint);
    j.joint = joint;
    j.dir_in = incoming.xy;
    j.dir_out = outgoing.xy;
    let bisector = j.dir_in + j.dir_out;
    let bisector_length = length(bisector);
    j.split = bisector_length > DVZ_PATH_SPLIT_EPS && incoming.z > 1e-6 && outgoing.z > 1e-6;
    j.normal = vec2f(0.0);
    j.clip_normal = vec2f(0.0);
    j.clip_factor = 0.0;
    j.reach_factor = select(0.0, 1.0, join_type == 1);
    j.shape = select(DVZ_PATH_SHAPE_NONE, DVZ_PATH_SHAPE_DISK, join_type == 1);
    if (!j.split) {
        return j;
    }
    j.normal = bisector / bisector_length;
    if (join_type == 1) {
        return j;
    }

    // Turn angle a: cos(a / 2) = |dir_in + dir_out| / 2, sin(a / 2) = |dir_in - dir_out| / 2.
    let outer = j.dir_in - j.dir_out;
    let outer_length = length(outer);
    let cos_half = 0.5 * bisector_length;
    j.shape = DVZ_PATH_SHAPE_POLYGON;
    if (outer_length > 1e-6) {
        j.clip_normal = outer / outer_length;
    }
    // SVG miter ratio: 1 / cos(a / 2) <= miter_limit.
    if (join_type == 0 && cos_half * miter_limit >= 1.0) {
        j.clip_factor = 1.0 - miter_limit;
        j.reach_factor = outer_length / bisector_length;
        return j;
    }
    j.clip_factor = 1.0 - cos_half;
    j.reach_factor = 0.5 * outer_length;
    return j;
}

// Largest distance from the centreline at which a segment with these endpoint widths can draw:
// body, caps or miter tips, plus antialiasing and the quad padding.
fn dvz_path_footprint(start_width: f32, end_width: f32, params: vec4f) -> f32 {
    let width = max(max(start_width, end_width), 0.0);
    var reach = dvz_stroke_outer_half_width(width);
    if (i32(round(params.z)) == 0) {
        reach = max(reach, dvz_stroke_miter_length_limit(width, max(params.w, 1.0)));
    }
    reach = max(reach, dvz_stroke_cap_clip_radius(i32(round(params.x)), width));
    reach = max(reach, dvz_stroke_cap_clip_radius(i32(round(params.y)), width));
    return reach + DVZ_PATH_QUAD_PAD_PX;
}

// Canonical frame of the segment from start_clip to end_clip with these widths: clipped against
// the near plane and a margin that holds the segment's footprint. The segment itself and both
// neighbours call this with the same clip positions and widths in the same order.
fn dvz_path_frame(
    start_clip: ptr<function, vec4f>, end_clip: ptr<function, vec4f>, viewport_size: vec2f,
    start_width: f32, end_width: f32, params: vec4f) -> bool {
    var margin = max(DVZ_PATH_FRAME_MARGIN_PX, 4.0 * max(viewport_size.x, viewport_size.y));
    margin = max(margin, dvz_path_footprint(start_width, end_width, params));
    return dvz_stroke_clip_to_view(start_clip, end_clip, margin, viewport_size);
}

// Neighbour across one end of a segment, from dvz_path_neighbour().
struct DvzPathNeighbour {
    link: bool,
    other_join: bool,
    self_join: bool,
    far_clip: vec4f,
    near_clip: vec4f,
}

// Neighbour across one end of this segment, framed with its own widths exactly as it frames
// itself: drawn (link, ownership against its body) and whether its frame keeps the joint (it
// draws its half of the join). An undrawn neighbour beside a joint this frame keeps is reframed
// with this segment's margin for the join direction only. See glsl/path_join.glsl.
fn dvz_path_neighbour(
    start_clip: vec4f, end_clip: vec4f, joint_at_end: bool, exists: bool, self_keeps: bool,
    viewport_size: vec2f, start_width: f32, end_width: f32, self_start_width: f32,
    self_end_width: f32, params: vec4f) -> DvzPathNeighbour {
    var n: DvzPathNeighbour;
    var start = start_clip;
    var end = end_clip;
    n.link = exists &&
        dvz_path_frame(&start, &end, viewport_size, start_width, end_width, params);
    n.other_join =
        n.link && select(all(start == start_clip), all(end == end_clip), joint_at_end);
    n.self_join = exists && self_keeps;
    if (!n.link && n.self_join) {
        start = start_clip;
        end = end_clip;
        n.self_join = dvz_path_frame(
            &start, &end, viewport_size, self_start_width, self_end_width, params);
    }
    n.far_clip = select(end, start, joint_at_end);
    n.near_clip = select(start, end, joint_at_end);
    return n;
}

// Edge distance of the body of the segment from a to b, with widths wa and wb at its endpoints.
// Always called with the segment's own endpoint order.
fn dvz_path_body_edge(a: vec2f, b: vec2f, wa: f32, wb: f32, p: vec2f) -> f32 {
    let frame = dvz_path_direction(b - a);
    let dir = frame.xy;
    let length_px = frame.z;
    let q = p - a;
    let along = dot(q, dir);
    if (along < 0.0 || along > length_px) {
        return DVZ_PATH_EDGE_NONE;
    }
    let across = dot(q, vec2f(-dir.y, dir.x));
    let t = select(0.0, along / length_px, length_px > 1e-6);
    let width = mix(wa, wb, t);
    return abs(across) - 0.5 * dvz_stroke_ramp_width(width);
}

// Width of the segment from a to b at the projection of p on the segment, clamped to the segment.
fn dvz_path_body_width(a: vec2f, b: vec2f, wa: f32, wb: f32, p: vec2f) -> f32 {
    let frame = dvz_path_direction(b - a);
    let t = select(0.0, clamp(dot(p - a, frame.xy) / frame.z, 0.0, 1.0), frame.z > 1e-6);
    return mix(wa, wb, t);
}

// Whether two linked frames form a resolvable turn, as dvz_path_joint() decides it; used when
// neither frame keeps the joint. Both segments call it with the same points.
fn dvz_path_frames_split(in_start: vec2f, in_end: vec2f, out_start: vec2f, out_end: vec2f) -> bool {
    let incoming = dvz_path_direction(in_end - in_start);
    let outgoing = dvz_path_direction(out_end - out_start);
    return length(incoming.xy + outgoing.xy) > DVZ_PATH_SPLIT_EPS && incoming.z > 1e-6 &&
        outgoing.z > 1e-6;
}

fn dvz_path_joint_side(j: DvzPathJoint, p: vec2f) -> f32 {
    return dot(p - j.joint, j.normal);
}

// Edge distance of the join piece of one segment at a joint, for the side of the bisector that
// segment owns (all of it without a split). incoming selects the incoming segment; width is that
// segment's width at the joint.
fn dvz_path_join_piece_edge(
    j: DvzPathJoint, incoming: bool, width: f32, p: vec2f, side: f32) -> f32 {
    if (j.split && select((side < 0.0), (side >= 0.0), incoming)) {
        return DVZ_PATH_EDGE_NONE;
    }
    let half_width = 0.5 * dvz_stroke_ramp_width(width);
    let q = p - j.joint;
    if (j.shape == DVZ_PATH_SHAPE_DISK) {
        return length(q) - half_width;
    }
    if (j.shape == DVZ_PATH_SHAPE_NONE) {
        return DVZ_PATH_EDGE_NONE;
    }
    let dir = select(j.dir_out, j.dir_in, incoming);
    let beyond = select(-dot(q, dir), dot(q, dir), incoming);
    if (beyond <= 0.0) {
        return DVZ_PATH_EDGE_NONE;
    }
    let across = dot(q, vec2f(-dir.y, dir.x));
    let clip = dot(q, j.clip_normal) + half_width * j.clip_factor;
    return max(abs(across), clip) - half_width;
}

// Edge distance of an authored cap past an open endpoint, beyond >= 0.
fn dvz_path_cap_edge(cap_type: i32, beyond: f32, across: f32, width: f32) -> f32 {
    if (cap_type == DVZ_STROKE_CAP_TRIANGLE_OUT) {
        let length_px = dvz_stroke_triangle_head_length(width);
        let head_half_width = dvz_stroke_triangle_head_half_width(width);
        let scale = min(length_px, head_half_width);
        let x = max(beyond, 0.0);
        let edge =
            (x / max(length_px, 1e-6) + abs(across) / max(head_half_width, 1e-6) - 1.0) * scale;
        return max(edge, x - length_px);
    }
    let lateral = max(abs(across) - dvz_stroke_ramp_dilation(width), 0.0);
    return dvz_stroke_cap_distance(cap_type, beyond, lateral, width) - 0.5 * max(width, 0.0);
}

// Opacity of an end piece: the width opacity, except for triangle-out heads, which are sized from
// the outer half width and never sub-pixel.
fn dvz_path_piece_opacity(triangle_head: bool, width: f32) -> f32 {
    return select(dvz_stroke_width_opacity(width), 1.0, triangle_head);
}

// Stroke coverage of one path fragment before endpoint gaps. pixel is the interpolated viewport
// pixel, points01 and points23 the frame points (previous far, start, end, next far), nears the
// near ends of the previous and next frames, widths (start, end, previous joint, previous far),
// next_widths (next joint, next far), ends the DVZ_PATH_END_* flags and params the material
// (start cap, end cap, join, miter limit). A negative result means a neighbouring segment owns
// the fragment.
// Edge distance of one path fragment before endpoint gaps, whether a neighbouring segment owns
// it (y > 0.5), and the width opacity of the piece of this segment that gives the edge distance
// (z): see dvz_path_coverage().
fn dvz_path_coverage_edge(
    pixel: vec2f, points01: vec4f, points23: vec4f, nears: vec4f, widths: vec4f,
    next_widths: vec2f, ends: u32, params: vec4f) -> vec3f {
    // The exact pixel centre: both segments of a joint evaluate the same point.
    let p = floor(pixel) + 0.5;
    let q0 = points01.xy;
    let q1 = points01.zw;
    let q2 = points23.xy;
    let q3 = points23.zw;
    // Near ends of the neighbour frames: the joint when that frame keeps it.
    let r1 = nears.xy;
    let r2 = nears.zw;
    let join_type = i32(round(params.z));
    let miter_limit = max(params.w, 1.0);

    let body = dvz_path_body_edge(q1, q2, widths.x, widths.y, p);
    let dir = dvz_path_direction(q2 - q1).xy;
    let across = vec2f(-dir.y, dir.x);

    // Start end: previous joint, authored cap or frustum cut. The join pieces exist only on the
    // frames that keep the joint; ownership runs whenever the previous segment is drawn.
    var start_piece = DVZ_PATH_EDGE_NONE;
    var start_head = false;
    var start_owned = false;
    var start_self = DVZ_PATH_EDGE_NONE;
    var previous = DVZ_PATH_EDGE_NONE;
    var contest_prev = false;
    let self_join_prev = (ends & DVZ_PATH_END_JOIN_PREV) != 0u;
    let other_join_prev = (ends & DVZ_PATH_END_OTHER_JOIN_PREV) != 0u;
    let link_prev = (ends & DVZ_PATH_END_LINK_PREV) != 0u;
    if (self_join_prev || other_join_prev) {
        let j = dvz_path_joint(q0, select(r1, q1, self_join_prev), q2, join_type, miter_limit);
        let side = dvz_path_joint_side(j, p);
        if (self_join_prev) {
            start_piece = dvz_path_join_piece_edge(j, false, widths.x, p, side);
        }
        if (link_prev && j.split) {
            var other_piece = DVZ_PATH_EDGE_NONE;
            if (other_join_prev) {
                other_piece = dvz_path_join_piece_edge(j, true, widths.z, p, side);
            }
            previous = min(dvz_path_body_edge(q0, r1, widths.w, widths.z, p), other_piece);
            contest_prev = true;
        }
    } else if (link_prev && dvz_path_frames_split(q0, r1, q1, q2)) {
        previous = dvz_path_body_edge(q0, r1, widths.w, widths.z, p);
        contest_prev = true;
    } else if ((ends & DVZ_PATH_END_CAP_START) != 0u) {
        let q = p - q1;
        let beyond = -dot(q, dir);
        if (beyond > 0.0) {
            start_piece =
                dvz_path_cap_edge(i32(round(params.x)), beyond, dot(q, across), widths.x);
        }
        start_head = i32(round(params.x)) == DVZ_STROKE_CAP_TRIANGLE_OUT;
    }
    if (contest_prev) {
        start_self = min(body, start_piece);
        let tie_to_self = (ends & DVZ_PATH_END_WRAP_START) != 0u;
        start_owned = previous < start_self || (previous == start_self && !tie_to_self);
    }

    // End end: next joint, authored cap or frustum cut.
    var end_piece = DVZ_PATH_EDGE_NONE;
    var end_head = false;
    var end_owned = false;
    var end_self = DVZ_PATH_EDGE_NONE;
    var next = DVZ_PATH_EDGE_NONE;
    var contest_next = false;
    let self_join_next = (ends & DVZ_PATH_END_JOIN_NEXT) != 0u;
    let other_join_next = (ends & DVZ_PATH_END_OTHER_JOIN_NEXT) != 0u;
    let link_next = (ends & DVZ_PATH_END_LINK_NEXT) != 0u;
    if (self_join_next || other_join_next) {
        let j = dvz_path_joint(q1, select(r2, q2, self_join_next), q3, join_type, miter_limit);
        let side = dvz_path_joint_side(j, p);
        if (self_join_next) {
            end_piece = dvz_path_join_piece_edge(j, true, widths.y, p, side);
        }
        if (link_next && j.split) {
            var other_piece = DVZ_PATH_EDGE_NONE;
            if (other_join_next) {
                other_piece = dvz_path_join_piece_edge(j, false, next_widths.x, p, side);
            }
            next = min(dvz_path_body_edge(r2, q3, next_widths.x, next_widths.y, p), other_piece);
            contest_next = true;
        }
    } else if (link_next && dvz_path_frames_split(q1, q2, r2, q3)) {
        next = dvz_path_body_edge(r2, q3, next_widths.x, next_widths.y, p);
        contest_next = true;
    } else if ((ends & DVZ_PATH_END_CAP_END) != 0u) {
        let q = p - q2;
        let beyond = dot(q, dir);
        if (beyond > 0.0) {
            end_piece = dvz_path_cap_edge(i32(round(params.y)), beyond, dot(q, across), widths.y);
        }
        end_head = i32(round(params.y)) == DVZ_STROKE_CAP_TRIANGLE_OUT;
    }
    if (contest_next) {
        end_self = min(body, end_piece);
        let tie_to_next = (ends & DVZ_PATH_END_WRAP_END) != 0u;
        end_owned = next < end_self || (next == end_self && tie_to_next);
    }

    // Hand the pixel over unless the other end piece of a short segment covers it better than
    // this side of the joint and at least as well as the owner; then both keep it.
    if (start_owned && !(end_piece < start_self && end_piece <= previous)) {
        return vec3f(DVZ_PATH_EDGE_NONE, 1.0, 0.0);
    }
    if (end_owned && !(start_piece < end_self && start_piece <= next)) {
        return vec3f(DVZ_PATH_EDGE_NONE, 1.0, 0.0);
    }
    let edge = min(body, min(start_piece, end_piece));
    var opacity = dvz_path_piece_opacity(end_head, widths.y);
    if (edge == body) {
        opacity = dvz_stroke_width_opacity(dvz_path_body_width(q1, q2, widths.x, widths.y, p));
    } else if (edge == start_piece) {
        opacity = dvz_path_piece_opacity(start_head, widths.x);
    }
    return vec3f(edge, 0.0, opacity);
}

// Match the single-paint rectangle area and authored segment ownership in GLSL.
// Private query MVP convention; it never changes the color rendering path.
const DVZ_PATH_QUERY_PIXEL_FRAME: u32 = 0x02u;
const DVZ_RECT_PAINT: u32 = 0x400u;
const DVZ_RECT_HORIZONTAL: u32 = 0x800u;

fn dvz_rect_area(p: vec2f, lo: vec2f, hi: vec2f) -> f32 {
    let span = max(min(p + vec2f(0.5), hi) - max(p - vec2f(0.5), lo), vec2f(0));
    return span.x * span.y;
}

fn dvz_rect_coverage(p: vec2f, a: vec4f, b: vec4f, width: f32, flags: u32) -> f32 {
    let delta = select(abs(p.xyxy - vec4f(a.z, b.y, b.z, a.y)),
                       abs(p.yxyx - vec4f(a.w, b.x, b.w, a.x)),
                       (flags & DVZ_RECT_HORIZONTAL) != 0u);
    let index = (flags >> 12u) & 3u;
    for (var i = 1u; i < 4u; i++) {
        if (delta[i] < delta.x || (delta[i] == delta.x && ((index + i) & 3u) < index)) {
            return 0.0;
        }
    }
    let lo = min(a.zw, b.zw);
    let hi = max(a.zw, b.zw);
    let r = vec2f(width * 0.5);
    return clamp(dvz_rect_area(p, lo - r, hi + r) - dvz_rect_area(p, lo + r, hi - r), 0.0, 1.0);
}

fn dvz_path_coverage(
    pixel: vec2f, points01: vec4f, points23: vec4f, nears: vec4f, widths: vec4f,
    next_widths: vec2f, ends: u32, params: vec4f) -> f32 {
    if ((ends & DVZ_RECT_PAINT) != 0u) {
        return dvz_rect_coverage(pixel, points01, points23, widths.x, ends);
    }
    let edge = dvz_path_coverage_edge(
        pixel, points01, points23, nears, widths, next_widths, ends, params);
    if (edge.y > 0.5) {
        return -1.0;
    }
    return edge.z * (1.0 - smoothstep(-DVZ_STROKE_AA_HALF, DVZ_STROKE_AA_HALF, edge.x));
}
