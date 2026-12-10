// Geometry reads of the dash scan: WGSL port of the DASH_READ_GEOMETRY part of
// glsl/path_dash_scan_common.glsl.

@group(0) @binding(1) var<storage, read> start_pos: array<f32>;
@group(0) @binding(2) var<storage, read> end_pos: array<f32>;
@group(0) @binding(3) var<storage, read> flags: array<u32>;

// Pixel of one position in front of the camera (w > 0), else z = 0.
fn dash_pixel(pos: vec3f) -> vec3f {
    var clip = params.proj * params.view * params.model * vec4f(pos, 1.0);
    clip.y = -clip.y;
    if (!(clip.w > 1e-6)) {
        return vec3f(0.0);
    }
    let ndc = clip.xy / max(abs(clip.w), 1e-6);
    return vec3f((0.5 * ndc + 0.5) * params.viewport.xy, 1.0);
}

// Projected length of segment s, reduced modulo the period.
fn dash_segment_length(s: u32) -> f32 {
    let row = 4u * s;
    let a = vec3f(start_pos[3u * row + 0u], start_pos[3u * row + 1u], start_pos[3u * row + 2u]);
    let b = vec3f(end_pos[3u * row + 0u], end_pos[3u * row + 1u], end_pos[3u * row + 2u]);
    let pa = dash_pixel(a);
    let pb = dash_pixel(b);
    // An endpoint behind the camera contributes no arc length.
    if (pa.z == 0.0 || pb.z == 0.0) {
        return 0.0;
    }
    let len = length(pb.xy - pa.xy);
    let period = params.viewport.z;
    if (!(len < 3.0e38)) {
        return 0.0;
    }
    var r = len - period * floor(len / period);
    if (r >= period || r < 0.0) {
        r = 0.0;
    }
    return r;
}

fn dash_is_head(s: u32) -> bool {
    let f = flags[4u * s];
    return (f & DASH_HAS_PREV) == 0u || (f & DASH_WRAP_START) != 0u;
}
