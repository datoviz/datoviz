#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"
#include "path_gap.wgsl"
#include "path_join.wgsl"
// DVZ_PATH_DASH begin
#include "path_dash.wgsl"
// DVZ_PATH_DASH end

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
// DVZ_PATH_DASH begin
    @location(11) @interpolate(flat) dash_arc: f32,
// DVZ_PATH_DASH end
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn, @builtin(position) position: vec4f) -> @location(0) vec4f {
//#polar     if (!dvz_polar_inside(position.xy)) {
//#polar         discard;
//#polar     }
    // Coverage uses the raster pixel, avoiding cancellation when huge proxy quads are clipped.
    let pixel = position.xy - viewport.rect.xy;
// DVZ_PATH_SOLID begin
//     var alpha = dvz_path_coverage(
//         pixel, input.points01, input.points23, input.nears, input.widths, input.next_widths,
//         input.ends, material.params);
// DVZ_PATH_SOLID end
// DVZ_PATH_DASH begin
    // Solid coverage and joint ownership first, then the dash mask: alpha stays applied once.
    let solid = dvz_path_coverage_edge(
        pixel, input.points01, input.points23, input.nears, input.widths, input.next_widths,
        input.ends, material.params);
    let edge = max(solid.x, dvz_path_dash_mask(
        material.path_dash, pixel, input.points01, input.points23, input.widths, input.ends,
        input.dash_arc));
    var alpha = solid.z * (1.0 - smoothstep(-DVZ_STROKE_AA_HALF, DVZ_STROKE_AA_HALF, edge));
    if (solid.y > 0.5) {
        alpha = -1.0;
    }
// DVZ_PATH_DASH end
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
