// Analytic hit for finite canonical perspective/orthographic camera projections.
// XY offsets from camera bounds and query recentering are retained. This helper does not
// introduce an arbitrary projection-matrix API. common.wgsl must be included first.
struct SphereHit {
    position_view: vec4f,
    normal_view: vec3f,
    linear_depth: f32,
    device_depth: f32,
    coverage: f32,
    valid: bool,
}

fn sphere_unproject(ndc: vec3f) -> vec3f {
    // Invert the canonical camera block directly: XY scales/offsets and a Z/W depth block.
    let z = (mvp.proj[3][2] - ndc.z * mvp.proj[3][3]) /
        (ndc.z * mvp.proj[2][3] - mvp.proj[2][2]);
    let w = mvp.proj[2][3] * z + mvp.proj[3][3];
    return vec3f((ndc.x * w - mvp.proj[2][0] * z - mvp.proj[3][0]) / mvp.proj[0][0],
        (ndc.y * w - mvp.proj[2][1] * z - mvp.proj[3][1]) / mvp.proj[1][1], z);
}

fn sphere_intersect(center_view: vec4f, radius: f32, ndc: vec2f) -> SphereHit {
    let near_view = sphere_unproject(vec3f(ndc, -1.0));
    // Constant clip-XY offsets move the perspective pole in the view plane.
    var origin = vec3f(-mvp.proj[3][0] / mvp.proj[0][0],
        -mvp.proj[3][1] / mvp.proj[1][1], 0.0);
    var direction = normalize(near_view - origin);
    if (abs(mvp.proj[3][3]) > 0.5) {
        origin = near_view;
        direction = normalize(sphere_unproject(vec3f(ndc, 1.0)) - near_view);
    }
    let oc = origin - center_view.xyz;
    let b = dot(oc, direction);
    let c = dot(oc, oc) - radius * radius;
    let discriminant = b * b - c;
    let transition = max(fwidth(discriminant), 1e-8);
    var hit: SphereHit;
    hit.coverage = clamp(discriminant / transition + 0.5, 0.0, 1.0);
    if (discriminant < 0.0) { return hit; }
    let root = sqrt(max(discriminant, 0.0));
    let near_distance = -b - root;
    let far_distance = -b + root;
    let distance = select(far_distance, near_distance, near_distance > 1e-6);
    if (distance <= 1e-6) { return hit; }
    hit.position_view = vec4f(origin + distance * direction, 1.0);
    hit.normal_view = normalize(hit.position_view.xyz - center_view.xyz);
    hit.linear_depth = max(-hit.position_view.z, 0.0);
    let depth_clip = scene_clip_to_device_clip(mvp.proj * hit.position_view);
    if (depth_clip.w <= 1e-6) { return hit; }
    hit.device_depth = depth_clip.z / depth_clip.w;
    if (hit.device_depth < 0.0 || hit.device_depth > 1.0) { return hit; }
    hit.valid = true;
    return hit;
}
