// Analytic sphere proxy for canonical scene cameras. common.wgsl must be included first.
// The unflipped scene NDC stays unchanged in WebGPU; only depth changes to [0,w].
struct SphereQuad {
    position: vec4f,
    ndc: vec2f,
}

fn sphere_transform_radius(radius: f32) -> f32 {
    return radius * max(max(length(mvp.model[0].xyz), length(mvp.model[1].xyz)),
        length(mvp.model[2].xyz));
}

fn sphere_quad_vertex(center_view: vec3f, radius: f32, vertex_id: u32) -> SphereQuad {
    let corners = array<vec2f, 6>(vec2f(-1.0, -1.0), vec2f(1.0, -1.0),
        vec2f(-1.0, 1.0), vec2f(-1.0, 1.0), vec2f(1.0, -1.0), vec2f(1.0, 1.0));
    let corner = corners[min(vertex_id, 5u)];
    let scale = vec2f(mvp.proj[0][0], mvp.proj[1][1]);
    let depth_term = vec2f(mvp.proj[2][0], mvp.proj[2][1]);
    let const_term = vec2f(mvp.proj[3][0], mvp.proj[3][1]);
    var lower = vec2f(-1.0);
    var upper = vec2f(1.0);
    var bounded = false;
    if (abs(mvp.proj[3][3]) > 0.5) {
        let center = scale * center_view.xy + depth_term * center_view.z + const_term;
        let extent = (abs(scale) + abs(depth_term)) * radius;
        lower = center - extent;
        upper = center + extent;
        bounded = true;
    } else {
        let z = -center_view.z;
        if (z > radius * (1.0 + 1e-4)) {
            let safe_scale = select(vec2f(1e-6), scale, abs(scale) > vec2f(1e-6));
            let center = center_view.xy + const_term / safe_scale;
            let denom = max(z * z - radius * radius, 1e-12);
            let tangent = sqrt(max(center * center + vec2f(z * z - radius * radius), vec2f(0.0)));
            let ndc0 = scale * (center * z - radius * tangent) / denom - depth_term;
            let ndc1 = scale * (center * z + radius * tangent) / denom - depth_term;
            lower = min(ndc0, ndc1);
            upper = max(ndc0, ndc1);
            bounded = true;
        }
    }
    if (bounded) {
        let pad = vec2f(4.0) / max(viewport.rect.zw, vec2f(1.0));
        lower = clamp(lower - pad, vec2f(-1.0), vec2f(1.0));
        upper = clamp(upper + pad, vec2f(-1.0), vec2f(1.0));
    }
    let ndc = mix(lower, upper, 0.5 * (corner + vec2f(1.0)));
    return SphereQuad(vec4f(ndc, 0.5, 1.0), ndc);
}
