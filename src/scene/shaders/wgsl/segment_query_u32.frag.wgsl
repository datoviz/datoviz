// datoviz-builtin-shader: scene.segment query_u32 fragment v1

#include "scene_material.wgsl"
#include "stroke.wgsl"

// WGSL port of glsl/segment_query_u32.frag: report the identity where the capped stroke has
// nonzero coverage.

struct FragmentIn {
    @location(0) coord: vec2f,
    @location(1) length_px: f32,
    @location(2) line_width: f32,
    @location(3) @interpolate(flat) id: u32,
}

@fragment
fn main(input: FragmentIn) -> @location(0) u32 {
    var alpha = dvz_stroke_alpha(input.coord.y, input.line_width);
    if (input.coord.x < 0.0) {
        alpha = dvz_stroke_cap_alpha(
            i32(round(material.params.x)), -input.coord.x, input.coord.y, input.line_width);
    } else if (input.coord.x > input.length_px) {
        alpha = dvz_stroke_cap_alpha(
            i32(round(material.params.y)), input.coord.x - input.length_px, input.coord.y,
            input.line_width);
    }

    // ID zero marks content that renders nothing (transparent); it never occludes.
    if (alpha <= 0.0 || input.id == 0u) {
        discard;
    }
    return input.id;
}
