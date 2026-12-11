#include "common.wgsl"
#include "scene_material.wgsl"
#include "stroke.wgsl"

// WGSL port of glsl/path_envelope.frag: segment stroke coverage with per-instance end caps.

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) coord: vec2f,
    @location(2) length_px: f32,
    @location(3) line_width: f32,
    @location(4) @interpolate(flat) caps: vec2i,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    var alpha = dvz_stroke_alpha(input.coord.y, input.line_width);
    if (input.coord.x < 0.0) {
        alpha = dvz_stroke_cap_alpha(input.caps.x, -input.coord.x, input.coord.y, input.line_width);
    } else if (input.coord.x > input.length_px) {
        alpha = dvz_stroke_cap_alpha(
            input.caps.y, input.coord.x - input.length_px, input.coord.y, input.line_width);
    }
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
