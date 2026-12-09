#include "common.wgsl"
#include "camera.wgsl"
#include "scene_material.wgsl"
#include "sphere_analytic.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) center_view: vec4f,
    @location(2) radius: f32,
    @location(3) ndc: vec2f,
}

struct FragmentOut {
    @builtin(frag_depth) depth: f32,
    @location(0) color: vec4f,
}

fn coverage_threshold(position: vec4f) -> f32 {
    return fract(52.9829189 * fract(0.06711056 * position.x + 0.00583715 * position.y));
}

fn view_to_world_position(view_position: vec3f) -> vec3f {
    let linear = mat3x3f(mvp.view[0].xyz, mvp.view[1].xyz, mvp.view[2].xyz);
    let inv_linear = dvz_inverse_mat3x3f(linear);
    return inv_linear * (view_position - mvp.view[3].xyz);
}

fn view_to_world_direction(view_direction: vec3f) -> vec3f {
    let linear = mat3x3f(mvp.view[0].xyz, mvp.view[1].xyz, mvp.view[2].xyz);
    return dvz_inverse_mat3x3f(linear) * view_direction;
}

@fragment
fn main(input: FragmentIn, @builtin(position) frag_position: vec4f) -> FragmentOut {
    dvz_scene_fragment_position = frag_position;
    let hit = sphere_intersect(input.center_view, input.radius, input.ndc);
    if (!hit.valid || hit.coverage <= coverage_threshold(frag_position)) { discard; }
    let surface_view = hit.position_view;
    let normal_view = hit.normal_view;
    let depth = hit.device_depth;
    let world_position = view_to_world_position(surface_view.xyz);
    let camera_position = camera_position_from_view();
    let normal_world = normalize(view_to_world_direction(normal_view));
    let shaded = evaluate_scene_material(input.color, normal_world, world_position, camera_position);
    let cue = vec3f(depth, length(camera_position - world_position), length(world_position));
    let color = vec4f(apply_depth_cue(shaded.rgb, cue), scene_opaque_alpha(shaded.a));
    if (color.a <= 0.0) {
        discard;
    }
    return FragmentOut(depth, color);
}
