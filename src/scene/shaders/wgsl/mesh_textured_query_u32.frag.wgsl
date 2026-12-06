// datoviz-builtin-shader: scene.mesh textured_query_u32 fragment v1

// A fragment carries identity and depth only where rendering covers it: the effective alpha is
// texture x vertex x material, exactly as in mesh_textured.frag.wgsl, and scene_alpha_covered()
// rejects zero alpha and, in mask mode, alpha below the cutoff (equality is covered).

#include "scene_material.wgsl"
#include "scene_alpha.wgsl"

@group(1) @binding(1) var tex: texture_2d<f32>;
@group(1) @binding(2) var samp: sampler;
@group(1) @binding(3) var<uniform> texture_params: vec4f;

struct FragmentIn {
    @location(0) normal: vec3f,
    @location(1) uv: vec2f,
    @location(2) vertex_alpha: f32,
    @location(3) world_position: vec3f,
    @location(4) camera_position: vec3f,
    @location(5) @interpolate(flat) id: u32,
}

@fragment
fn main(input: FragmentIn) -> @location(0) u32 {
    let texel = sampled_texture_color_to_linear(textureSample(tex, samp, input.uv), texture_params);
    let base = vec4f(texel.rgb, texel.a * clamp(input.vertex_alpha, 0.0, 1.0));
    let alpha = evaluate_scene_material_linear_item(
        base, input.normal, input.world_position, input.camera_position).a;
    // ID zero marks content that renders nothing (transparent or hidden); it never occludes.
    if (input.id == 0u || !scene_alpha_covered(alpha)) {
        discard;
    }
    return input.id;
}
