// Shared GTAO declarations for the WGSL GTAO passes; ported from the GLSL GTAO shaders.
//
// Surface depth and GTAO visibility are r32float products. Core WebGPU cannot filter them, so the
// executor binds textures declared with this alias as unfilterable-float and the passes read them
// only with textureLoad().
alias dvz_unfilterable_texture_2d = texture_2d<f32>;

struct GtaoParams {
    proj: mat4x4f,
    inv_proj: mat4x4f,
    viewport: vec4f,
    extent: vec4f,
    appearance: vec4f,
    sampling: vec4f,
    mode: vec4i,
}

struct GtaoFragmentIn {
    @location(0) local_uv: vec2f,
}

// WGSL implementations may assume finite floats, so test the exponent bits explicitly.
fn gtao_finite(value: f32) -> bool {
    return (bitcast<u32>(value) & 0x7f800000u) != 0x7f800000u;
}

fn gtao_finite3(value: vec3f) -> bool {
    return gtao_finite(value.x) && gtao_finite(value.y) && gtao_finite(value.z);
}

// Map product-local UVs to the clamped texel under this fragment, as the GLSL passes do.
fn gtao_texel(local_uv: vec2f, size: vec2i) -> vec2i {
    return clamp(vec2i(local_uv * vec2f(size)), vec2i(0), size - vec2i(1));
}

fn gtao_inside(q: vec2i, size: vec2i) -> bool {
    return all(q >= vec2i(0)) && all(q < size);
}
