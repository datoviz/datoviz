#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"
#include "path_gap.wgsl"
#include "path_join.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) @interpolate(linear) pixel: vec2f,
    @location(2) @interpolate(flat) points01: vec4f,
    @location(3) @interpolate(flat) points23: vec4f,
    @location(4) @interpolate(flat) widths: vec4f,
    @location(5) @interpolate(flat) next_widths: vec2f,
    @location(6) @interpolate(flat) ends: u32,
    @location(8) @interpolate(linear) gap_start: vec3f,
    @location(9) @interpolate(linear) gap_end: vec3f,
    @location(10) @interpolate(flat) nears: vec4f,
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn, @builtin(position) position: vec4f) -> @location(0) vec4f {
//#polar     if (!dvz_polar_inside(position.xy)) {
//#polar         discard;
//#polar     }
    // Coverage uses the raster pixel, avoiding cancellation when huge proxy quads are clipped.
    let pixel = position.xy - viewport.rect.xy;
    var alpha = dvz_path_coverage(
        pixel, input.points01, input.points23, input.nears, input.widths, input.next_widths,
        input.ends, material.params);
    alpha *= dvz_path_endpoint_coverage(input.gap_start, input.gap_end);
    if (alpha <= 0.0) {
        discard;
    }
    let linear_color = semantic_color_to_linear(input.color);
    let color = vec4f(linear_color.rgb, scene_opaque_alpha(linear_color.a) * alpha);
    if (color.a <= 0.0) {
        discard;
    }
    return color;
}
